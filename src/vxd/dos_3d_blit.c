/* SPDX-License-Identifier: MIT */
/*
 * Minimal AMPERE_B (0xC797) / ADA_A (0xC997) 3D blit, planar-unswizzle,
 * CLUT, and DosScaling viewport presentation channel for Milestone 2 DOS/VGA.
 *
 * Embeds tiny pre-assembled static SM86/SM89 80-byte SPH + fullscreen quad
 * microcode blobs so Milestone 2 stays completely decoupled from Milestone 3's
 * full SM8x shader compiler.
 *
 * Strictly integer-only (zero FP), zero malloc, stack frames <= 512 bytes.
 */

#include "vxd_platform.h"
#include "nv9x_pushbuf.h"

#include <string.h>

/* Static pool keeps ~296 KB/device off the Ring-0 stack (total VxD << 8 MB). */
static nv9x_dos_state_t g_dos_pool[NV9X_DOS_POOL_SLOTS];

/*
 * Pre-assembled minimal SM86 (GA102, 0xC797) shader pair:
 *   80-byte NVIDIA SPH v3 header + 4 x 16-byte instruction slots (144 bytes).
 *   VS word 0: type=1 (VTG/VS), ver=3, stage=1 (Vertex)   -> 0x00000461 LE.
 *   FS word 0: type=2 (PS/FS),  ver=3, stage=5 (Fragment) -> 0x00001462 LE.
 */
static const uint8_t g_sm86_dos_vs[144] = {
    /* 80-byte SPH v3 header */
    0x61u, 0x04u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x86u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    /* SM86 fullscreen-triangle/quad VS microcode (4 x 128-bit slots) */
    0x19u, 0x79u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x82u, 0x7Au, 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x18u, 0x79u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x4Du, 0x79u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE0u, 0x00u
};

static const uint8_t g_sm86_dos_fs[144] = {
    /* 80-byte SPH v3 header (planar-unswizzle / CLUT / scaler) */
    0x62u, 0x14u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x0Fu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x86u, 0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    /* SM86 planar-unswizzle + CLUT + blit FS microcode (4 x 128-bit slots) */
    0x04u, 0x7Bu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x05u, 0x7Bu, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x18u, 0x79u, 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x4Du, 0x79u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE0u, 0x00u
};

/*
 * Pre-assembled minimal SM89 (AD10x, 0xC997) shader pair:
 *   80-byte NVIDIA SPH v3 header + 4 x 16-byte instruction slots (144 bytes).
 */
static const uint8_t g_sm89_dos_vs[144] = {
    /* 80-byte SPH v3 header */
    0x61u, 0x04u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x80u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x89u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    /* SM89 fullscreen-triangle/quad VS microcode (4 x 128-bit slots) */
    0x19u, 0x79u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x82u, 0x7Au, 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x18u, 0x79u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x4Du, 0x79u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE0u, 0x00u
};

static const uint8_t g_sm89_dos_fs[144] = {
    /* 80-byte SPH v3 header (planar-unswizzle / CLUT / scaler) */
    0x62u, 0x14u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x0Fu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x89u, 0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    /* SM89 planar-unswizzle + CLUT + blit FS microcode (4 x 128-bit slots) */
    0x04u, 0x7Bu, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x05u, 0x7Bu, 0x01u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x18u, 0x79u, 0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE2u, 0x00u,
    0x4Du, 0x79u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0xE0u, 0x00u
};

nv9x_dos_state_t *nv9x_dos_acquire(nv9x_device_t *dev)
{
    uint32_t i;

    if (dev == NULL) {
        return NULL;
    }
    if (dev->dos != NULL) {
        return (nv9x_dos_state_t *)dev->dos;
    }
    for (i = 0u; i < NV9X_DOS_POOL_SLOTS; ++i) {
        if (g_dos_pool[i].owner == dev) {
            dev->dos = &g_dos_pool[i];
            return &g_dos_pool[i];
        }
    }
    for (i = 0u; i < NV9X_DOS_POOL_SLOTS; ++i) {
        if (g_dos_pool[i].owner == NULL) {
            nv9x_dos_state_t *d = &g_dos_pool[i];
            memset(d, 0, sizeof(*d));
            d->owner = dev;
            d->dos_bar1_off = NV9X_BAR1_DOS_OFF;
            d->active_scanout_off = NV9X_BAR1_SCANOUT_OFF;
            d->char_height = 16u;
            d->text_rows = 25u;
            d->text_cols = 80u;
            dev->dos = d;
            return d;
        }
    }
    return NULL;
}

static uint32_t dos_target_cls_3d(const nv9x_device_t *dev)
{
    if (dev->gpu_desc != NULL && dev->gpu_desc->cls_3d != 0u) {
        return dev->gpu_desc->cls_3d;
    }
    return NV9X_CLS_3D_AMPERE_B;
}

static int dos_bar1_write_checked(nv9x_device_t *dev, uint32_t offset,
                                  const void *src, uint32_t len)
{
    uint64_t bar1_limit;

    if (dev == NULL || src == NULL || len == 0u || dev->bar1_lin == NULL) {
        return 0;
    }
    bar1_limit = (dev->bar1_size <= (uint64_t)NV9X_BAR1_SIZE)
                     ? dev->bar1_size
                     : (uint64_t)NV9X_BAR1_SIZE;
    if ((uint64_t)offset >= bar1_limit ||
        (uint64_t)len > (bar1_limit - (uint64_t)offset)) {
        return -ERANGE;
    }
    if (dev->ops != NULL && dev->ops->bar1_write != NULL) {
        dev->ops->bar1_write(dev->ops->ctx, dev->bar1_lin, offset, src, len);
    } else {
        memcpy((uint8_t *)dev->bar1_lin + offset, src, (size_t)len);
    }
    return 0;
}

static int dos_sync_dirty_planes_to_bar1(nv9x_device_t *dev,
                                         nv9x_dos_state_t *dos)
{
    uint32_t p;
    uint32_t pg;
    int rc;

    if (dev->bar1_lin == NULL || dos->dirty_any == 0u) {
        return 0;
    }
    for (p = 0u; p < NV9X_DOS_PLANE_COUNT; ++p) {
        uint16_t mask = dos->dirty_page_mask[p];
        if (mask == 0u) {
            continue;
        }
        for (pg = 0u; pg < 16u; ++pg) {
            uint32_t page_off;
            uint32_t bar1_off;
            if ((mask & (uint16_t)(1u << pg)) == 0u) {
                continue;
            }
            page_off = pg * 4096u;
            bar1_off = dos->dos_bar1_off + (p * NV9X_DOS_PLANE_SIZE) + page_off;
            rc = dos_bar1_write_checked(dev, bar1_off,
                                        &dos->planes[p][page_off], 4096u);
            if (rc != 0) {
                return rc;
            }
        }
    }
    return 0;
}

void nv9x_dos_compute_viewport(uint32_t src_w, uint32_t src_h,
                               uint32_t dst_w, uint32_t dst_h,
                               uint32_t scaling_mode,
                               nv9x_dos_rect_t *out_rect)
{
    uint32_t vp_w;
    uint32_t vp_h;
    uint32_t vp_x;
    uint32_t vp_y;

    if (out_rect == NULL) {
        return;
    }
    if (dst_w == 0u || dst_h == 0u) {
        out_rect->x = 0u;
        out_rect->y = 0u;
        out_rect->w = 0u;
        out_rect->h = 0u;
        return;
    }
    if (dst_w > 16384u) {
        dst_w = 16384u;
    }
    if (dst_h > 16384u) {
        dst_h = 16384u;
    }

    if (scaling_mode == NV9X_DOS_SCALE_STRETCH) {
        out_rect->x = 0u;
        out_rect->y = 0u;
        out_rect->w = dst_w;
        out_rect->h = dst_h;
        return;
    }

    if (scaling_mode == NV9X_DOS_SCALE_INTEGER &&
        src_w > 0u && src_h > 0u &&
        src_w <= dst_w && src_h <= dst_h) {
        uint32_t sx = dst_w / src_w;
        uint32_t sy = dst_h / src_h;
        uint32_t scale = (sx < sy) ? sx : sy;
        if (scale == 0u) {
            scale = 1u;
        }
        vp_w = src_w * scale;
        vp_h = src_h * scale;
        vp_x = (dst_w - vp_w) / 2u;
        vp_y = (dst_h - vp_h) / 2u;
        out_rect->x = vp_x;
        out_rect->y = vp_y;
        out_rect->w = vp_w;
        out_rect->h = vp_h;
        return;
    }

    /* Default (and integer fallback when src > dst): exact 4:3 CRT aspect fit. */
    if ((dst_w * 3u) > (dst_h * 4u)) {
        vp_h = dst_h;
        vp_w = (dst_h * 4u) / 3u;
    } else {
        vp_w = dst_w;
        vp_h = (dst_w * 3u) / 4u;
    }
    if (vp_w == 0u) {
        vp_w = 1u;
    }
    if (vp_h == 0u) {
        vp_h = 1u;
    }
    vp_x = (dst_w - vp_w) / 2u;
    vp_y = (dst_h - vp_h) / 2u;
    out_rect->x = vp_x;
    out_rect->y = vp_y;
    out_rect->w = vp_w;
    out_rect->h = vp_h;
}

int nv9x_dos3d_init(nv9x_device_t *dev)
{
    nv9x_dos_state_t *dos;
    uint32_t cls_3d;
    const uint8_t *vs_blob;
    const uint8_t *fs_blob;
    uint32_t vs_size;
    uint32_t fs_size;
    uint64_t shader_gpu_va;
    uint64_t shader_vram_off;
    int rc;

    if (dev == NULL || dev->ops == NULL) {
        return -EINVAL;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return -ENOSPC;
    }
    if (dos->dos3d_ready != 0u) {
        return 0;
    }
    if (dev->gsp == NULL || dev->gsp_ready == 0u) {
        return -ENODEV;
    }

    cls_3d = dos_target_cls_3d(dev);
    if (cls_3d == NV9X_CLS_3D_ADA_A) {
        vs_blob = g_sm89_dos_vs;
        fs_blob = g_sm89_dos_fs;
        vs_size = (uint32_t)sizeof(g_sm89_dos_vs);
        fs_size = (uint32_t)sizeof(g_sm89_dos_fs);
        dos->sm_arch = NV9X_SM_ARCH_AD10X;
    } else {
        vs_blob = g_sm86_dos_vs;
        fs_blob = g_sm86_dos_fs;
        vs_size = (uint32_t)sizeof(g_sm86_dos_vs);
        fs_size = (uint32_t)sizeof(g_sm86_dos_fs);
        dos->sm_arch = NV9X_SM_ARCH_GA102;
    }

    rc = nv9x_chan_create(dev, NV9X_DOS_KERNEL_PID, cls_3d, &dos->chan_handle);
    if (rc != 0) {
        return rc;
    }

    if (dev->mm != NULL) {
        rc = nv9x_bo_alloc(dev, NV9X_DOS_KERNEL_PID, NV9X_HEAP_BAR1_DOS,
                           (uint64_t)NV9X_BAR1_DOS_SIZE, 65536u,
                           &dos->fb_bo_handle, &dos->fb_gpu_va,
                           &dos->fb_vram_off);
        if (rc != 0) {
            (void)nv9x_chan_destroy(dev, NV9X_DOS_KERNEL_PID, dos->chan_handle);
            dos->chan_handle = 0u;
            return rc;
        }
        dos->dos_bar1_off = (uint32_t)dos->fb_vram_off;

        rc = nv9x_bo_alloc(dev, NV9X_DOS_KERNEL_PID, NV9X_HEAP_BAR1_FLIP,
                           4096ULL, 4096u,
                           &dos->shader_bo_handle, &shader_gpu_va,
                           &shader_vram_off);
        if (rc != 0) {
            (void)nv9x_bo_free(dev, NV9X_DOS_KERNEL_PID, dos->fb_bo_handle);
            dos->fb_bo_handle = 0u;
            (void)nv9x_chan_destroy(dev, NV9X_DOS_KERNEL_PID, dos->chan_handle);
            dos->chan_handle = 0u;
            return rc;
        }
        dos->shader_vram_off = (uint32_t)shader_vram_off;
        dos->shader_vs_gpu_va = shader_gpu_va;
        dos->shader_fs_gpu_va = shader_gpu_va + 256ULL;

        rc = dos_bar1_write_checked(dev, dos->shader_vram_off, vs_blob, vs_size);
        if (rc == 0) {
            rc = dos_bar1_write_checked(dev, dos->shader_vram_off + 256u,
                                        fs_blob, fs_size);
        }
        if (rc != 0) {
            (void)nv9x_bo_free(dev, NV9X_DOS_KERNEL_PID, dos->shader_bo_handle);
            dos->shader_bo_handle = 0u;
            (void)nv9x_bo_free(dev, NV9X_DOS_KERNEL_PID, dos->fb_bo_handle);
            dos->fb_bo_handle = 0u;
            (void)nv9x_chan_destroy(dev, NV9X_DOS_KERNEL_PID, dos->chan_handle);
            dos->chan_handle = 0u;
            return rc;
        }
    } else {
        dos->fb_vram_off = NV9X_BAR1_DOS_OFF;
        dos->fb_gpu_va = NV9X_GPU_VA_VRAM_BASE + NV9X_BAR1_DOS_OFF;
        dos->dos_bar1_off = NV9X_BAR1_DOS_OFF;
        dos->shader_vram_off = NV9X_BAR1_FLIP_OFF;
        dos->shader_vs_gpu_va = NV9X_GPU_VA_VRAM_BASE + NV9X_BAR1_FLIP_OFF;
        dos->shader_fs_gpu_va = dos->shader_vs_gpu_va + 256ULL;
    }

    dos->cls_3d = cls_3d;
    dos->dos3d_ready = 1u;

    (void)nv9x_log_write(dev, "DOS3D",
                         "3D blit channel ready cls=0x%04X sm=0x%02X dos_bar1=0x%08X",
                         dos->cls_3d, (uint32_t)dos->sm_arch, dos->dos_bar1_off);
    return 0;
}

void nv9x_dos3d_destroy(nv9x_device_t *dev)
{
    nv9x_dos_state_t *dos;

    if (dev == NULL || dev->dos == NULL) {
        return;
    }
    dos = (nv9x_dos_state_t *)dev->dos;
    if (dos->shader_bo_handle != 0u && dev->mm != NULL) {
        (void)nv9x_bo_free(dev, NV9X_DOS_KERNEL_PID, dos->shader_bo_handle);
    }
    if (dos->fb_bo_handle != 0u && dev->mm != NULL) {
        (void)nv9x_bo_free(dev, NV9X_DOS_KERNEL_PID, dos->fb_bo_handle);
    }
    if (dos->chan_handle != 0u && dev->gsp != NULL) {
        (void)nv9x_chan_destroy(dev, NV9X_DOS_KERNEL_PID, dos->chan_handle);
    }
    memset(dos, 0, sizeof(*dos));
    dev->dos = NULL;
    dev->vbe = NULL;
}

static const uint8_t g_dos_zero_page[4096] = { 0u };

static int dos_present_internal(nv9x_device_t *dev,
                                uint32_t src_w, uint32_t src_h, uint32_t fmt,
                                uint32_t dst_w, uint32_t dst_h,
                                int clear_on_present)
{
    nv9x_dos_state_t *dos;
    nv9x_dos_rect_t vp;
    nv9x_pb_t pb;
    uint32_t is_planar;
    uint32_t dirty_plane_mask;
    uint32_t dirty_page_union = 0u;
    uint32_t p;
    uint64_t dst_gpu_va = NV9X_GPU_VA_VRAM_BASE + NV9X_BAR1_SCANOUT_OFF;
    uint64_t fence = 0ULL;
    nv9x_chan_submit_req_t sub;
    int rc;

    if (dev == NULL || src_w == 0u || src_h == 0u ||
        dst_w == 0u || dst_h == 0u ||
        src_w > 16384u || src_h > 16384u ||
        dst_w > 16384u || dst_h > 16384u ||
        fmt > NV9X_DOS_FMT_XRGB8888) {
        return -EINVAL;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return -ENOSPC;
    }
    if (dos->dos3d_ready == 0u || dos->chan_handle == 0u) {
        return -ENODEV;
    }

    if (clear_on_present != 0 && dev->bar1_lin != NULL) {
        uint64_t bar1_limit = (dev->bar1_size <= (uint64_t)NV9X_BAR1_SIZE)
                                  ? dev->bar1_size
                                  : (uint64_t)NV9X_BAR1_SIZE;
        uint64_t span = (uint64_t)(NV9X_DOS_PLANE_COUNT * NV9X_DOS_PLANE_SIZE);
        if ((uint64_t)dos->dos_bar1_off >= bar1_limit ||
            span > (bar1_limit - (uint64_t)dos->dos_bar1_off)) {
            return -ERANGE;
        }
    }

    if (dev->disp != NULL) {
        const nv9x_disp_state_t *disp = (const nv9x_disp_state_t *)dev->disp;
        if (disp->scanout_gpu_va != 0ULL) {
            dst_gpu_va = disp->scanout_gpu_va;
        }
    }

    nv9x_dos_compute_viewport(src_w, src_h, dst_w, dst_h,
                              dev->cfg.dos_scaling, &vp);

    if (clear_on_present != 0) {
        dirty_plane_mask = 0x0Fu;
        dirty_page_union = 0xFFFFu;
    } else {
        dirty_plane_mask = (uint32_t)dos->dirty_plane_mask;
        for (p = 0u; p < NV9X_DOS_PLANE_COUNT; ++p) {
            dirty_page_union |= (uint32_t)dos->dirty_page_mask[p];
        }
        rc = dos_sync_dirty_planes_to_bar1(dev, dos);
        if (rc != 0) {
            return rc;
        }
    }

    is_planar = (clear_on_present == 0 && fmt == NV9X_DOS_FMT_MODEX_PLANAR) ? 1u : 0u;

    nv9x_pb_init(&pb, dos->pb_scratch, NV9X_DOS_PB_SCRATCH_DWORDS);
    rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_METH_SET_OBJECT, dos->cls_3d);
    if (clear_on_present != 0) {
        /* Clear destination directly without sampling stale BAR1_DOS memory. */
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_DST_ADDR_HI,
                                (uint32_t)(dst_gpu_va >> 32));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_DST_ADDR_LO,
                                (uint32_t)(dst_gpu_va & 0xFFFFFFFFULL));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_DST_DIM,
                                (dst_w & 0xFFFFu) | ((dst_h & 0xFFFFu) << 16));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_VP_ORIGIN,
                                (vp.x & 0xFFFFu) | ((vp.y & 0xFFFFu) << 16));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_VP_SIZE,
                                (vp.w & 0xFFFFu) | ((vp.h & 0xFFFFu) << 16));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_DIRTY_PAGES,
                                dirty_page_union);
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_CLUT_GEN,
                                dos->dac_generation);
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_CLEAR_FIRST,
                                0x00000000u);
        }
    } else {
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_VS_ADDR_HI,
                                (uint32_t)(dos->shader_vs_gpu_va >> 32));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_VS_ADDR_LO,
                                (uint32_t)(dos->shader_vs_gpu_va & 0xFFFFFFFFULL));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_FS_ADDR_HI,
                                (uint32_t)(dos->shader_fs_gpu_va >> 32));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_FS_ADDR_LO,
                                (uint32_t)(dos->shader_fs_gpu_va & 0xFFFFFFFFULL));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_SRC_ADDR_HI,
                                (uint32_t)(dos->fb_gpu_va >> 32));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_SRC_ADDR_LO,
                                (uint32_t)(dos->fb_gpu_va & 0xFFFFFFFFULL));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_SRC_DIM,
                                (src_w & 0xFFFFu) | ((src_h & 0xFFFFu) << 16));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_SRC_FMT,
                                (fmt & 0xFFu) | (is_planar << 8) |
                                ((dirty_plane_mask & 0x0Fu) << 16));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_START_OFF,
                                dos->display_start_byte_off);
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_DST_ADDR_HI,
                                (uint32_t)(dst_gpu_va >> 32));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_DST_ADDR_LO,
                                (uint32_t)(dst_gpu_va & 0xFFFFFFFFULL));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_DST_DIM,
                                (dst_w & 0xFFFFu) | ((dst_h & 0xFFFFu) << 16));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_VP_ORIGIN,
                                (vp.x & 0xFFFFu) | ((vp.y & 0xFFFFu) << 16));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_VP_SIZE,
                                (vp.w & 0xFFFFu) | ((vp.h & 0xFFFFu) << 16));
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_FILTER,
                                (dev->cfg.dos_filter != 0u) ? 1u : 0u);
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_DIRTY_PAGES,
                                dirty_page_union);
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_SET_CLUT_GEN,
                                dos->dac_generation);
        }
        if (rc == 0) {
            rc = nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_DOS3D_METH_DRAW_QUAD, 4u);
        }
    }
    if (rc != 0) {
        return -ENOSPC;
    }

    memset(&sub, 0, sizeof(sub));
    sub.chan_handle = dos->chan_handle;
    sub.cmd_user_ptr = (uint64_t)(uintptr_t)dos->pb_scratch;
    sub.num_dwords = pb.count_dwords;
    rc = nv9x_chan_submit(dev, NV9X_DOS_KERNEL_PID, &sub, &fence);
    if (rc != 0) {
        return rc;
    }

    if (clear_on_present != 0) {
        nv9x_fence_req_t freq;
        uint32_t pg;
        int bar1_rc = 0;

        /* Wait for clear completion so async GPU never races with BAR1 zeroing. */
        memset(&freq, 0, sizeof(freq));
        freq.chan_handle = dos->chan_handle;
        freq.fence = fence;
        freq.timeout_ms = 100u;
        rc = nv9x_chan_wait_fence(dev, NV9X_DOS_KERNEL_PID, &freq);
        if (rc != 0) {
            return rc;
        }

        memset(dos->planes, 0, sizeof(dos->planes));
        if (dev->bar1_lin != NULL) {
            for (p = 0u; p < NV9X_DOS_PLANE_COUNT && bar1_rc == 0; ++p) {
                for (pg = 0u; pg < 16u; ++pg) {
                    uint32_t bar1_off = dos->dos_bar1_off +
                                        (p * NV9X_DOS_PLANE_SIZE) + (pg * 4096u);
                    bar1_rc = dos_bar1_write_checked(dev, bar1_off,
                                                     g_dos_zero_page, 4096u);
                    if (bar1_rc != 0) {
                        break;
                    }
                }
            }
        }
        dos->last_pb_dwords = pb.count_dwords;
        dos->last_cls_3d = dos->cls_3d;
        dos->last_dirty_plane_mask = dirty_plane_mask;
        dos->last_dirty_page_union = dirty_page_union;
        dos->last_fence = fence;
        dos->last_viewport = vp;
        dos->last_src_w = src_w;
        dos->last_src_h = src_h;
        dos->last_src_fmt = fmt;
        dos->last_dst_w = dst_w;
        dos->last_dst_h = dst_h;
        dos->last_presented_start_off = dos->display_start_byte_off;
        dos->present_count += 1u;

        if (bar1_rc != 0) {
            /* Keep all pages dirty so the next present retries zeroing BAR1_DOS. */
            dos->dirty_plane_mask = 0x0Fu;
            for (p = 0u; p < NV9X_DOS_PLANE_COUNT; ++p) {
                dos->dirty_page_mask[p] = 0xFFFFu;
            }
            dos->dirty_any = 1u;
            return bar1_rc;
        }
    } else {
        dos->last_pb_dwords = pb.count_dwords;
        dos->last_cls_3d = dos->cls_3d;
        dos->last_dirty_plane_mask = dirty_plane_mask;
        dos->last_dirty_page_union = dirty_page_union;
        dos->last_fence = fence;
        dos->last_viewport = vp;
        dos->last_src_w = src_w;
        dos->last_src_h = src_h;
        dos->last_src_fmt = fmt;
        dos->last_dst_w = dst_w;
        dos->last_dst_h = dst_h;
        dos->last_presented_start_off = dos->display_start_byte_off;
        dos->present_count += 1u;
        if (is_planar != 0u) {
            dos->unswizzle_count += 1u;
        }
    }

    dos->dirty_any = 0u;
    dos->dirty_plane_mask = 0u;
    for (p = 0u; p < NV9X_DOS_PLANE_COUNT; ++p) {
        dos->dirty_page_mask[p] = 0u;
    }
    dos->dac_dirty = 0u;

    return 0;
}

int nv9x_dos3d_present_frame(nv9x_device_t *dev,
                             uint32_t src_w, uint32_t src_h, uint32_t fmt,
                             uint32_t dst_w, uint32_t dst_h)
{
    return dos_present_internal(dev, src_w, src_h, fmt, dst_w, dst_h, 0);
}

int nv9x_dos3d_present_cleared(nv9x_device_t *dev,
                               uint32_t src_w, uint32_t src_h, uint32_t fmt,
                               uint32_t dst_w, uint32_t dst_h)
{
    return dos_present_internal(dev, src_w, src_h, fmt, dst_w, dst_h, 1);
}
