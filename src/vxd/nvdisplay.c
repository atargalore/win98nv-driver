/* SPDX-License-Identifier: MIT */
/*
 * NVDisplay modesetting, 64x64 ARGB cursor (0xC67A), 256x16-bit RGB gamma LUT,
 * and head scanline/vblank helpers.
 *
 * Strictly integer-only (zero FP), zero malloc, stack frames <= 512 bytes.
 */

#include "vxd_platform.h"

#include <string.h>

#define NV9X_DISP_POOL_SLOTS        4u
#define NV9X_DISP_MAX_POLL_NO_CLOCK 4096u
#define NV9X_DISP_STUCK_CLOCK_LIMIT 1000000u
#define NV9X_DISP_DEFAULT_NATIVE_W  2560u
#define NV9X_DISP_DEFAULT_NATIVE_H  1440u
#define NV9X_DISP_DEFAULT_NATIVE_HZ 60u
#define NV9X_DISP_RM_CLIENT_HANDLE  0xC1000001u
#define NV9X_DISP_RM_OBJECT_HANDLE  0xD2000001u

/* Static pool keeps ~20 KB/device off Ring-0 stack. */
static nv9x_disp_state_t g_disp_pool[NV9X_DISP_POOL_SLOTS];

typedef struct nv9x_disp_res {
    uint32_t w;
    uint32_t h;
    uint32_t hz;
} nv9x_disp_res_t;

static const nv9x_disp_res_t g_vesa_resolutions[] = {
    {  640u,  480u, 60u },
    {  800u,  600u, 60u },
    { 1024u,  768u, 60u },
    { 1280u,  960u, 60u },
    { 1280u, 1024u, 60u },
    { 1600u, 1200u, 60u },
    { 1920u, 1080u, 60u },
    { 2560u, 1440u, 60u },
    { 3840u, 2160u, 60u }
};

static const uint32_t g_vesa_bpps[] = { 8u, 16u, 24u, 32u };

static int disp_ptr_valid(const void *ptr, size_t bytes, size_t align_mask)
{
    uintptr_t addr = (uintptr_t)ptr;
    uintptr_t max_addr = ~(uintptr_t)0u;

    if (ptr == NULL) {
        return 0;
    }
    if (addr < (uintptr_t)0x10000u) {
        return 0;
    }
    if ((addr & (uintptr_t)align_mask) != 0u) {
        return 0;
    }
    if (addr > (max_addr - (uintptr_t)4095u)) {
        return 0;
    }
    if (bytes > (size_t)(max_addr - addr)) {
        return 0;
    }
    return 1;
}

static nv9x_disp_state_t *disp_acquire(nv9x_device_t *dev)
{
    uint32_t i;

    if (dev == NULL) {
        return NULL;
    }
    if (dev->disp != NULL) {
        return (nv9x_disp_state_t *)dev->disp;
    }
    for (i = 0u; i < NV9X_DISP_POOL_SLOTS; ++i) {
        if (g_disp_pool[i].owner == dev) {
            dev->disp = &g_disp_pool[i];
            return &g_disp_pool[i];
        }
    }
    for (i = 0u; i < NV9X_DISP_POOL_SLOTS; ++i) {
        if (g_disp_pool[i].owner == NULL) {
            nv9x_disp_state_t *d = &g_disp_pool[i];
            memset(d, 0, sizeof(*d));
            d->owner = dev;
            d->native_width = NV9X_DISP_DEFAULT_NATIVE_W;
            d->native_height = NV9X_DISP_DEFAULT_NATIVE_H;
            d->native_refresh_hz = NV9X_DISP_DEFAULT_NATIVE_HZ;
            d->phys_width = d->native_width;
            d->phys_height = d->native_height;
            d->phys_refresh_hz = d->native_refresh_hz;
            d->cursor_vram_off = NV9X_BAR1_SCANOUT_OFF + NV9X_DISP_CURSOR_OFF;
            dev->disp = d;
            return d;
        }
    }
    return NULL;
}

static int disp_compute_mode(const nv9x_disp_state_t *disp,
                             const nv9x_device_t *dev,
                             uint32_t w, uint32_t h,
                             uint32_t bpp, uint32_t refresh_hz,
                             nv9x_mode_info_t *out_mode,
                             uint32_t *out_scanout_bpp)
{
    uint32_t scanout_bpp;
    uint32_t bpp_bytes;
    uint32_t pitch;
    uint64_t raw_frame;
    uint64_t frame_bytes;
    uint32_t buf_count;
    uint32_t flags = 0u;
    uint32_t eff_hz = (refresh_hz == 0u) ? 60u : refresh_hz;

    if (w < 320u || h < 200u || w > 7680u || h > 4320u) {
        return -EINVAL;
    }

    if (bpp == 8u || bpp == 24u) {
        /* NVDisplay does not scan out P8 or packed 24bpp natively. */
        scanout_bpp = 32u;
        flags |= NV9X_MODE_FLAG_CLUT_CONV;
    } else if (bpp == 16u || bpp == 32u) {
        scanout_bpp = bpp;
    } else {
        return -EINVAL;
    }

    bpp_bytes = scanout_bpp / 8u;
    pitch = (w * bpp_bytes + 255u) & ~255u;
    raw_frame = (uint64_t)pitch * (uint64_t)h;
    frame_bytes = (raw_frame + 65535ULL) & ~65535ULL;

    if (frame_bytes == 0ULL || frame_bytes > (uint64_t)NV9X_DISP_SCANOUT_BUDGET) {
        return -ENOMEM;
    }

    if ((frame_bytes * 2ULL) <= (uint64_t)NV9X_DISP_SCANOUT_BUDGET) {
        buf_count = 2u;
    } else {
        buf_count = 1u;
    }

    if (dev->cfg.scale_all_modes != 0u) {
        flags |= NV9X_MODE_FLAG_SCALED;
    } else if (w == disp->native_width && h == disp->native_height &&
               eff_hz == disp->native_refresh_hz) {
        flags |= NV9X_MODE_FLAG_NATIVE;
    }

    memset(out_mode, 0, sizeof(*out_mode));
    out_mode->width = w;
    out_mode->height = h;
    out_mode->bpp = bpp;
    out_mode->refresh_hz = eff_hz;
    out_mode->pitch_bytes = pitch;
    out_mode->buffer_count = buf_count;
    out_mode->flags = flags;
    out_mode->scanout_off = NV9X_BAR1_SCANOUT_OFF;

    if (out_scanout_bpp != NULL) {
        *out_scanout_bpp = scanout_bpp;
    }
    return 0;
}

static void disp_populate_modes(nv9x_disp_state_t *disp, const nv9x_device_t *dev)
{
    uint32_t r;
    uint32_t b;
    uint32_t count = 0u;
    const uint32_t res_n = (uint32_t)(sizeof(g_vesa_resolutions) / sizeof(g_vesa_resolutions[0]));
    const uint32_t bpp_n = (uint32_t)(sizeof(g_vesa_bpps) / sizeof(g_vesa_bpps[0]));

    for (r = 0u; r < res_n && count < NV9X_DISP_MAX_MODES; ++r) {
        for (b = 0u; b < bpp_n && count < NV9X_DISP_MAX_MODES; ++b) {
            nv9x_mode_info_t info;
            if (disp_compute_mode(disp, dev,
                                  g_vesa_resolutions[r].w,
                                  g_vesa_resolutions[r].h,
                                  g_vesa_bpps[b],
                                  g_vesa_resolutions[r].hz,
                                  &info, NULL) == 0) {
                disp->modes[count++] = info;
            }
        }
    }
    disp->mode_count = count;
}

static int disp_ensure_scanout_bo(nv9x_device_t *dev, nv9x_disp_state_t *disp)
{
    int rc;

    if (disp->scanout_bo_valid != 0u) {
        return 0;
    }
    if (dev->mm == NULL) {
        /* Host unit tests without MM attached still keep relative offsets. */
        disp->scanout_vram_off = NV9X_BAR1_SCANOUT_OFF;
        disp->scanout_gpu_va = NV9X_GPU_VA_VRAM_BASE + NV9X_BAR1_SCANOUT_OFF;
        disp->cursor_vram_off = NV9X_BAR1_SCANOUT_OFF + NV9X_DISP_CURSOR_OFF;
        disp->cursor_gpu_va = disp->scanout_gpu_va + NV9X_DISP_CURSOR_OFF;
        return 0;
    }

    rc = nv9x_bo_alloc(dev, NV9X_DISP_KERNEL_PID, NV9X_HEAP_BAR1_SCANOUT,
                       (uint64_t)NV9X_BAR1_SCANOUT_SIZE, 65536u,
                       &disp->scanout_bo_handle,
                       &disp->scanout_gpu_va,
                       &disp->scanout_vram_off);
    if (rc != 0) {
        return rc;
    }
    disp->scanout_bo_valid = 1u;
    disp->cursor_vram_off = (uint32_t)disp->scanout_vram_off + NV9X_DISP_CURSOR_OFF;
    disp->cursor_gpu_va = disp->scanout_gpu_va + (uint64_t)NV9X_DISP_CURSOR_OFF;
    return 0;
}

static uint32_t disp_cls(const nv9x_device_t *dev)
{
    if (dev->gpu_desc != NULL && dev->gpu_desc->cls_disp != 0u) {
        return dev->gpu_desc->cls_disp;
    }
    return NV9X_CLS_DISP_GA102;
}

int nv9x_disp_init(nv9x_device_t *dev)
{
    nv9x_disp_state_t *disp;
    int rc;

    if (dev == NULL || dev->ops == NULL) {
        return -EINVAL;
    }
    disp = disp_acquire(dev);
    if (disp == NULL) {
        return -ENOSPC;
    }

    if (dev->gsp_ready != 0u) {
        nv9x_disp_rm_ctrl_hdr_t req;
        uint32_t rsp_len = 0u;

        memset(&req, 0, sizeof(req));
        req.client_handle = NV9X_DISP_RM_CLIENT_HANDLE;
        req.object_handle = NV9X_DISP_RM_OBJECT_HANDLE;
        req.hclass = disp_cls(dev);
        req.cmd = NV9X_DISP_CTRL_GET_EDID;
        req.head = dev->active_head;
        req.payload_bytes = 0u;
        rc = nv9x_gsp_rpc_call(dev, NV9X_RPC_FN_GSP_RM_CONTROL,
                               &req, (uint32_t)sizeof(req),
                               NULL, &rsp_len);
        if (rc != 0) {
            (void)nv9x_log_write(dev, "DISPLAY",
                                 "EDID probe RPC failed rc=%d, using default %ux%u@%u",
                                 rc, disp->native_width, disp->native_height,
                                 disp->native_refresh_hz);
        }
    }

    rc = disp_ensure_scanout_bo(dev, disp);
    if (rc != 0) {
        return rc;
    }

    disp_populate_modes(disp, dev);
    rc = nv9x_disp_probe_and_modeset(dev, 1024u, 768u, 32u, 60u);
    if (rc != 0) {
        return rc;
    }

    disp->initialized = 1u;
    (void)nv9x_log_write(dev, "DISPLAY",
                         "NVDisplay ready cls=0x%04X native=%ux%u@%u modes=%u",
                         disp_cls(dev), disp->native_width, disp->native_height,
                         disp->native_refresh_hz, disp->mode_count);
    return 0;
}

void nv9x_disp_destroy(nv9x_device_t *dev)
{
    nv9x_disp_state_t *disp;

    if (dev == NULL || dev->disp == NULL) {
        return;
    }
    disp = (nv9x_disp_state_t *)dev->disp;
    if (disp->scanout_bo_valid != 0u && dev->mm != NULL) {
        (void)nv9x_bo_free(dev, NV9X_DISP_KERNEL_PID, disp->scanout_bo_handle);
    }
    memset(disp, 0, sizeof(*disp));
    dev->disp = NULL;
}

int nv9x_disp_probe_and_modeset(nv9x_device_t *dev, uint32_t w, uint32_t h,
                                uint32_t bpp, uint32_t refresh_hz)
{
    nv9x_disp_state_t *disp;
    nv9x_mode_info_t mode;
    uint32_t scanout_bpp = 32u;
    uint32_t phys_w;
    uint32_t phys_h;
    uint32_t phys_hz;
    int rc;

    if (dev == NULL) {
        return -EINVAL;
    }
    disp = disp_acquire(dev);
    if (disp == NULL) {
        return -ENOSPC;
    }

    rc = disp_compute_mode(disp, dev, w, h, bpp, refresh_hz,
                           &mode, &scanout_bpp);
    if (rc != 0) {
        return rc;
    }

    rc = disp_ensure_scanout_bo(dev, disp);
    if (rc != 0) {
        return rc;
    }
    mode.scanout_off = (uint32_t)disp->scanout_vram_off;

    if (dev->cfg.scale_all_modes != 0u) {
        /* Keep physical NVDisplay timing locked at native panel timing. */
        phys_w = disp->native_width;
        phys_h = disp->native_height;
        phys_hz = disp->native_refresh_hz;
    } else {
        phys_w = mode.width;
        phys_h = mode.height;
        phys_hz = mode.refresh_hz;
    }

    if (dev->gsp_ready != 0u) {
        nv9x_disp_modeset_ctrl_t ctrl;
        uint32_t rsp_len = 0u;

        memset(&ctrl, 0, sizeof(ctrl));
        ctrl.hdr.client_handle = NV9X_DISP_RM_CLIENT_HANDLE;
        ctrl.hdr.object_handle = NV9X_DISP_RM_OBJECT_HANDLE;
        ctrl.hdr.hclass = disp_cls(dev);
        ctrl.hdr.cmd = NV9X_DISP_CTRL_MODESET;
        ctrl.hdr.head = dev->active_head;
        ctrl.hdr.payload_bytes = (uint32_t)(sizeof(ctrl) - sizeof(ctrl.hdr));
        ctrl.virt_width = mode.width;
        ctrl.virt_height = mode.height;
        ctrl.virt_bpp = mode.bpp;
        ctrl.virt_refresh_hz = mode.refresh_hz;
        ctrl.phys_width = phys_w;
        ctrl.phys_height = phys_h;
        ctrl.phys_refresh_hz = phys_hz;
        ctrl.scanout_bpp = scanout_bpp;
        ctrl.pitch_bytes = mode.pitch_bytes;
        ctrl.buffer_count = mode.buffer_count;
        ctrl.flags = mode.flags;
        ctrl.scanout_off = mode.scanout_off;
        ctrl.scanout_gpu_va = disp->scanout_gpu_va;

        rc = nv9x_gsp_rpc_call(dev, NV9X_RPC_FN_GSP_RM_CONTROL,
                               &ctrl, (uint32_t)sizeof(ctrl),
                               NULL, &rsp_len);
        if (rc != 0) {
            return rc;
        }
    }

    disp->active_mode = mode;
    disp->active_scanout_bpp = scanout_bpp;
    disp->phys_width = phys_w;
    disp->phys_height = phys_h;
    disp->phys_refresh_hz = phys_hz;

    dev->active_width = mode.width;
    dev->active_height = mode.height;
    dev->active_bpp = mode.bpp;
    dev->active_refresh_hz = mode.refresh_hz;

    if (disp->mode_count == 0u) {
        disp_populate_modes(disp, dev);
    }

    (void)nv9x_log_write(dev, "DISPLAY",
                         "modeset %ux%ux%u@%u -> phys=%ux%u@%u scanout=%ubpp bufs=%u flags=0x%X",
                         mode.width, mode.height, mode.bpp, mode.refresh_hz,
                         phys_w, phys_h, phys_hz,
                         scanout_bpp, mode.buffer_count, mode.flags);
    return 0;
}

int nv9x_disp_set_cursor(nv9x_device_t *dev, int32_t x, int32_t y,
                         const uint32_t *argb64, int visible)
{
    nv9x_disp_state_t *disp;
    int need_bar1_write = 0;
    int rc;

    if (dev == NULL) {
        return -EINVAL;
    }
    disp = disp_acquire(dev);
    if (disp == NULL) {
        return -ENOSPC;
    }

    if (argb64 != NULL) {
        if (!disp_ptr_valid(argb64, (size_t)NV9X_DISP_CURSOR_BYTES, 3u)) {
            return -EINVAL;
        }
    } else if (visible != 0 && disp->cursor_uploaded == 0u) {
        return -EINVAL;
    }

    rc = disp_ensure_scanout_bo(dev, disp);
    if (rc != 0) {
        return rc;
    }

    if (argb64 != NULL || (disp->cursor_uploaded != 0u && disp->cursor_bar1_synced == 0u)) {
        need_bar1_write = 1;
    }

    /* Fail closed on out-of-range BAR1 cursor slot before mutating state or issuing RPC. */
    if (dev->bar1_lin != NULL && need_bar1_write != 0) {
        uint64_t bar1_limit = (dev->bar1_size <= (uint64_t)NV9X_BAR1_SIZE)
                                  ? dev->bar1_size
                                  : (uint64_t)NV9X_BAR1_SIZE;
        if ((uint64_t)NV9X_DISP_CURSOR_BYTES > (uint64_t)NV9X_DISP_CURSOR_SLOT_SIZE ||
            (uint64_t)disp->cursor_vram_off >= bar1_limit ||
            (uint64_t)NV9X_DISP_CURSOR_BYTES > (bar1_limit - (uint64_t)disp->cursor_vram_off)) {
            return -ERANGE;
        }
    }

    if (argb64 != NULL) {
        memcpy(disp->cursor_argb, argb64, (size_t)NV9X_DISP_CURSOR_BYTES);
        disp->cursor_uploaded = 1u;
        disp->cursor_bar1_synced = 0u;
    }

    if (dev->bar1_lin != NULL && need_bar1_write != 0) {
        if (dev->ops != NULL && dev->ops->bar1_write != NULL) {
            dev->ops->bar1_write(dev->ops->ctx, dev->bar1_lin,
                                 disp->cursor_vram_off, disp->cursor_argb,
                                 NV9X_DISP_CURSOR_BYTES);
        } else {
            memcpy((uint8_t *)dev->bar1_lin + disp->cursor_vram_off,
                   disp->cursor_argb, (size_t)NV9X_DISP_CURSOR_BYTES);
        }
        disp->cursor_bar1_synced = 1u;
    }

    if (dev->gsp_ready != 0u) {
        nv9x_disp_cursor_ctrl_t ctrl;
        uint32_t rsp_len = 0u;

        memset(&ctrl, 0, sizeof(ctrl));
        ctrl.hdr.client_handle = NV9X_DISP_RM_CLIENT_HANDLE;
        ctrl.hdr.object_handle = NV9X_DISP_RM_OBJECT_HANDLE;
        ctrl.hdr.hclass = NV9X_CLS_DISP_CURSOR; /* GA102_DISP_CURSOR (0xC67A) */
        ctrl.hdr.cmd = NV9X_DISP_CTRL_SET_CURSOR;
        ctrl.hdr.head = dev->active_head;
        ctrl.hdr.payload_bytes = (uint32_t)(sizeof(ctrl) - sizeof(ctrl.hdr));
        ctrl.x = x;
        ctrl.y = y;
        ctrl.visible = (visible != 0) ? 1u : 0u;
        ctrl.dim = NV9X_CURSOR_DIM;
        ctrl.cursor_gpu_va = disp->cursor_gpu_va;
        ctrl.cursor_vram_off = disp->cursor_vram_off;

        rc = nv9x_gsp_rpc_call(dev, NV9X_RPC_FN_GSP_RM_CONTROL,
                               &ctrl, (uint32_t)sizeof(ctrl),
                               NULL, &rsp_len);
        if (rc != 0) {
            return rc;
        }
    }

    disp->cursor_x = x;
    disp->cursor_y = y;
    disp->cursor_visible = (visible != 0) ? 1u : 0u;
    disp->last_cursor_class = NV9X_CLS_DISP_CURSOR;
    return 0;
}

int nv9x_disp_set_gamma_lut(nv9x_device_t *dev, const nv9x_gamma_lut_t *lut)
{
    nv9x_disp_state_t *disp;
    int rc;

    if (dev == NULL) {
        return -EINVAL;
    }
    if (!disp_ptr_valid(lut, sizeof(*lut), 1u)) {
        return -EINVAL;
    }

    disp = disp_acquire(dev);
    if (disp == NULL) {
        return -ENOSPC;
    }

    memcpy(&disp->gamma_lut, lut, sizeof(*lut));

    if (dev->gsp_ready != 0u) {
        nv9x_disp_gamma_ctrl_t *ctrl = &disp->gamma_ctrl_scratch;
        uint32_t rsp_len = 0u;

        memset(&ctrl->hdr, 0, sizeof(ctrl->hdr));
        ctrl->hdr.client_handle = NV9X_DISP_RM_CLIENT_HANDLE;
        ctrl->hdr.object_handle = NV9X_DISP_RM_OBJECT_HANDLE;
        ctrl->hdr.hclass = disp_cls(dev);
        ctrl->hdr.cmd = NV9X_DISP_CTRL_SET_GAMMA_LUT;
        ctrl->hdr.head = dev->active_head;
        ctrl->hdr.payload_bytes = (uint32_t)sizeof(ctrl->lut);
        memcpy(&ctrl->lut, lut, sizeof(ctrl->lut));

        rc = nv9x_gsp_rpc_call(dev, NV9X_RPC_FN_GSP_RM_CONTROL,
                               ctrl, (uint32_t)sizeof(*ctrl),
                               NULL, &rsp_len);
        if (rc != 0) {
            return rc;
        }
    }

    disp->gamma_valid = 1u;
    return 0;
}

uint32_t nv9x_disp_get_scanline(nv9x_device_t *dev)
{
    nv9x_disp_state_t *disp;
    uint32_t line = 0u;

    if (dev == NULL) {
        return 0u;
    }
    disp = disp_acquire(dev);

    if (dev->ops != NULL && dev->ops->mmio_read32 != NULL &&
        dev->bar0_lin != NULL) {
        line = dev->ops->mmio_read32(dev->ops->ctx, dev->bar0_lin,
                                     NV9X_PDISP_RG_LINE_COUNTER(dev->active_head));
    } else if (disp != NULL) {
        uint32_t vtotal = ((disp->phys_height > 0u)
                               ? disp->phys_height
                               : NV9X_DISP_DEFAULT_NATIVE_H) +
                          NV9X_DISP_DEFAULT_VBLANK_LINES;
        disp->last_scanline = (disp->last_scanline + 256u) % vtotal;
        line = disp->last_scanline;
    }

    if (disp != NULL) {
        disp->last_scanline = line;
    }
    return line;
}

int nv9x_disp_wait_vblank(nv9x_device_t *dev, uint32_t timeout_ms)
{
    nv9x_disp_state_t *disp;
    uint32_t vactive;
    uint32_t prev_line;
    uint32_t iters = 0u;
    uint64_t deadline_ms = 0ULL;
    uint32_t eff_timeout = (timeout_ms == 0u)
                               ? NV9X_DISP_WAIT_VBLANK_DEF_MS
                               : timeout_ms;

    if (dev == NULL) {
        return -EINVAL;
    }
    disp = disp_acquire(dev);
    if (disp == NULL) {
        return -ENOSPC;
    }

    vactive = (disp->phys_height > 0u)
                  ? disp->phys_height
                  : NV9X_DISP_DEFAULT_NATIVE_H;
    prev_line = nv9x_disp_get_scanline(dev);

    if (dev->ops != NULL && dev->ops->now_ms != NULL) {
        deadline_ms = dev->ops->now_ms(dev->ops->ctx) + (uint64_t)eff_timeout;
    }

    for (;;) {
        uint32_t cur_line = nv9x_disp_get_scanline(dev);
        if (cur_line >= vactive || cur_line < prev_line) {
            return 0;
        }
        prev_line = cur_line;
        iters += 1u;

        if (dev->ops == NULL || dev->ops->now_ms == NULL) {
            if (iters >= NV9X_DISP_MAX_POLL_NO_CLOCK) {
                return -ETIMEDOUT;
            }
        } else {
            if (iters >= NV9X_DISP_STUCK_CLOCK_LIMIT ||
                dev->ops->now_ms(dev->ops->ctx) >= deadline_ms) {
                return -ETIMEDOUT;
            }
        }
    }
}

int nv9x_disp_list_modes(const nv9x_device_t *dev, nv9x_mode_info_t *out_modes,
                         uint32_t max_modes, uint32_t *out_count)
{
    const nv9x_disp_state_t *disp;
    uint32_t n;

    if (dev == NULL || out_modes == NULL || max_modes == 0u) {
        return -EINVAL;
    }
    disp = (const nv9x_disp_state_t *)dev->disp;
    if (disp == NULL || disp->mode_count == 0u) {
        return -ENODEV;
    }

    n = (disp->mode_count < max_modes) ? disp->mode_count : max_modes;
    memcpy(out_modes, disp->modes, (size_t)n * sizeof(nv9x_mode_info_t));
    if (out_count != NULL) {
        *out_count = n;
    }
    return 0;
}

int nv9x_disp_get_mode(const nv9x_device_t *dev, nv9x_mode_info_t *out_mode)
{
    const nv9x_disp_state_t *disp;

    if (dev == NULL || out_mode == NULL) {
        return -EINVAL;
    }
    disp = (const nv9x_disp_state_t *)dev->disp;
    if (disp == NULL || disp->active_mode.width == 0u) {
        return -ENODEV;
    }
    memcpy(out_mode, &disp->active_mode, sizeof(*out_mode));
    return 0;
}
