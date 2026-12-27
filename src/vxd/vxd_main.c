/* SPDX-License-Identifier: MIT */
/*
 * Core Ring-0 VxD lifecycle (BringupStage 1..7) and IOCTL dispatcher.
 * Strictly integer-only with small stack frames (<= 512 bytes).
 */

#include "vxd_platform.h"

#include <string.h>

/* Matches g_nv9x_dev_storage (1024 bytes) in src/vxd/vxd_entry.asm. */
NV9X_STATIC_ASSERT(sizeof(nv9x_device_t) <= 1024u, "nv9x_device_t must fit g_nv9x_dev_storage");

void nv9x_vxd_init_device(nv9x_device_t *dev, const nv9x_vxd_ops_t *ops)
{
    if (dev == NULL) {
        return;
    }
    memset(dev, 0, sizeof(*dev));
    dev->ops = ops;
    nv9x_config_init_defaults(&dev->cfg);
    dev->config_gen = 1u;
}

int nv9x_vxd_init_to_stage(nv9x_device_t *dev, uint32_t max_stage)
{
    int rc;

    if (dev == NULL || dev->ops == NULL) {
        return -EINVAL;
    }
    if (max_stage == 0u) {
        return -EINVAL;
    }
    if (max_stage > NV9X_STAGE_FULL) {
        max_stage = NV9X_STAGE_FULL;
    }
    dev->bringup_max_stage = max_stage;

    /* Stage 1: PCI primary VGA claim & < 4 GB BAR0/BAR1 mapping. */
    if (dev->init_stage < NV9X_STAGE_PCI_BAR) {
        rc = nv9x_pci_claim_and_map(dev);
        if (rc != 0) {
            return rc;
        }
        dev->init_stage = NV9X_STAGE_PCI_BAR;
    }
    if (max_stage <= NV9X_STAGE_PCI_BAR) {
        (void)nv9x_log_write(dev, "INIT", "BringupStage=1 halt after PCI/BAR");
        return 0;
    }

    /* Stage 2: PAT slot 4 WC (with MTRR fallback) on BAR1 WC partitions. */
    if (dev->init_stage < NV9X_STAGE_PAT) {
        rc = nv9x_pat_enable_wc(dev);
        if (rc != 0) {
            return rc;
        }
        dev->init_stage = NV9X_STAGE_PAT;
    }
    if (max_stage <= NV9X_STAGE_PAT) {
        (void)nv9x_log_write(dev, "INIT", "BringupStage=2 halt after PAT");
        return 0;
    }

    /* Stage 3: 4 KB PAGEFIXED radix3 GSP firmware load & validation. */
    if (dev->init_stage < NV9X_STAGE_FW_LOAD) {
        rc = nv9x_gsp_stage_fw(dev, NV9X_GSP_DEFAULT_FW_PATH);
        if (rc != 0) {
            return rc;
        }
        dev->init_stage = NV9X_STAGE_FW_LOAD;
    }
    if (max_stage <= NV9X_STAGE_FW_LOAD) {
        nv9x_gsp_release_staging(dev);
        (void)nv9x_log_write(dev, "INIT", "BringupStage=3 halt after FW_LOAD");
        return 0;
    }

    /* Stage 4: VBIOS FWSEC-FRTS validation and WPR2 carveout. */
    if (dev->init_stage < NV9X_STAGE_FWSEC) {
        uint64_t wpr2_lo = 0ULL;
        uint64_t wpr2_hi = 0ULL;
        rc = nv9x_fwsec_carve_wpr2(dev, &wpr2_lo, &wpr2_hi);
        if (rc != 0) {
            nv9x_gsp_release_staging(dev);
            return rc;
        }
        dev->init_stage = NV9X_STAGE_FWSEC;
    }
    if (max_stage <= NV9X_STAGE_FWSEC) {
        nv9x_gsp_release_staging(dev);
        (void)nv9x_log_write(dev, "INIT", "BringupStage=4 halt after FWSEC");
        return 0;
    }

    /* Stage 5: GSP-RM r570 boot, GSP_INIT_DONE handshake, staging free & MM init. */
    if (dev->init_stage < NV9X_STAGE_GSP_BOOT) {
        if (dev->gsp == NULL || dev->gsp->radix3.valid == 0u) {
            rc = nv9x_gsp_stage_fw(dev, NV9X_GSP_DEFAULT_FW_PATH);
            if (rc != 0) {
                return rc;
            }
        }
        rc = nv9x_gsp_start_and_handshake(dev);
        if (rc != 0) {
            nv9x_gsp_release_staging(dev);
            return rc;
        }
        dev->init_stage = NV9X_STAGE_GSP_BOOT;
    }
    if (max_stage <= NV9X_STAGE_GSP_BOOT) {
        (void)nv9x_log_write(dev, "INIT", "BringupStage=5 halt after GSP_BOOT");
        return 0;
    }

    /* Stage 6: NVDisplay EDID probe, scanout BO, and initial desktop modeset. */
    if (dev->init_stage < NV9X_STAGE_DISPLAY) {
        rc = nv9x_disp_init(dev);
        if (rc != 0) {
            return rc;
        }
        dev->init_stage = NV9X_STAGE_DISPLAY;
    }
    if (max_stage <= NV9X_STAGE_DISPLAY) {
        (void)nv9x_log_write(dev, "INIT", "BringupStage=6 halt after DISPLAY");
        return 0;
    }

    /* Stage 7: Minimal 3D blit/CLUT channel and MiniVDD VGA/Mode-X hook. */
    if (dev->init_stage < NV9X_STAGE_FULL) {
        rc = nv9x_dos3d_init(dev);
        if (rc != 0) {
            return rc;
        }
        rc = nv9x_minivdd_init(dev);
        if (rc != 0) {
            nv9x_dos3d_destroy(dev);
            return rc;
        }
        dev->init_stage = NV9X_STAGE_FULL;
    }
    (void)nv9x_log_write(dev, "INIT", "BringupStage=7 FULL ready");
    return 0;
}

int nv9x_vxd_system_exit(nv9x_device_t *dev)
{
    if (dev == NULL) {
        return -EINVAL;
    }
    nv9x_dos3d_destroy(dev);
    nv9x_disp_destroy(dev);
    return nv9x_gsp_warm_unload(dev, NV9X_WARM_UNLOAD_TIMEOUT_MS);
}

static int nv9x_ioctl_get_caps(const nv9x_device_t *dev,
                               void *out_buf, uint32_t out_len,
                               uint32_t *bytes_ret)
{
    nv9x_caps_t caps;

    if (out_buf == NULL || out_len < (uint32_t)sizeof(nv9x_caps_t)) {
        return -EINVAL;
    }

    memset(&caps, 0, sizeof(caps));
    caps.abi_magic = NV9X_ABI_MAGIC;
    caps.abi_version = NV9X_ABI_VERSION;
    caps.vxd_id = NV9X_VXD_ID;
    caps.config_gen = dev->config_gen;
    caps.pci_vendor = dev->pci_vendor;
    caps.pci_device = dev->pci_device;
    if (dev->gpu_desc != NULL) {
        caps.sm_arch = dev->gpu_desc->sm_arch;
        caps.cls_3d = dev->gpu_desc->cls_3d;
        caps.cls_disp = dev->gpu_desc->cls_disp;
        caps.cls_disp_core = dev->gpu_desc->cls_disp_core;
        caps.cls_compute = dev->gpu_desc->cls_compute;
        caps.cls_ce = dev->gpu_desc->cls_ce;
        caps.cls_2d = dev->gpu_desc->cls_2d;
    }
    caps.pat_wc_active = dev->pat_wc_active;
    caps.gsp_ready = dev->gsp_ready;
    caps.active_head = dev->active_head;
    caps.bar0_phys = dev->bar0_phys;
    caps.bar1_phys = dev->bar1_phys;
    caps.vram_total_bytes = dev->vram_total_bytes;
    caps.vram_free_bytes = dev->vram_free_bytes;
    caps.wpr2_lo = dev->wpr2_lo;
    caps.bar1_size = (uint32_t)dev->bar1_size;
    caps.bar1_scanout_off = NV9X_BAR1_SCANOUT_OFF;
    caps.bar1_dos_off = NV9X_BAR1_DOS_OFF;
    caps.bar1_flip_off = NV9X_BAR1_FLIP_OFF;
    caps.bar1_lockable_off = NV9X_BAR1_LOCKABLE_OFF;
    caps.bar1_uc_off = NV9X_BAR1_UC_OFF;
    caps.active_width = dev->active_width;
    caps.active_height = dev->active_height;
    caps.active_bpp = dev->active_bpp;
    caps.active_refresh_hz = dev->active_refresh_hz;

    memcpy(out_buf, &caps, sizeof(caps));
    if (bytes_ret != NULL) {
        *bytes_ret = (uint32_t)sizeof(caps);
    }
    return 0;
}

static int nv9x_ioctl_reload_config(nv9x_device_t *dev,
                                    void *out_buf, uint32_t out_len,
                                    uint32_t *bytes_ret)
{
    int rc;

    if (dev->ops != NULL && dev->ops->config_load != NULL) {
        rc = dev->ops->config_load(dev->ops->ctx, &dev->cfg);
        if (rc != 0) {
            return rc;
        }
    }
    dev->config_gen += 1u;
    (void)nv9x_log_write(dev, "CFG", "reloaded config gen=%u", dev->config_gen);

    if (out_buf != NULL && out_len >= (uint32_t)sizeof(uint32_t)) {
        memcpy(out_buf, &dev->config_gen, sizeof(uint32_t));
        if (bytes_ret != NULL) {
            *bytes_ret = (uint32_t)sizeof(uint32_t);
        }
    }
    return 0;
}

static int nv9x_ioctl_bo_alloc(nv9x_device_t *dev, uint32_t pid,
                               const void *in_buf, uint32_t in_len,
                               void *out_buf, uint32_t out_len,
                               uint32_t *bytes_ret)
{
    nv9x_bo_alloc_req_t req;
    int rc;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req) ||
        out_buf == NULL || out_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    req.handle = 0u;
    req.gpu_va = 0ULL;
    req.vram_off = 0ULL;
    req.cpu_ptr = 0ULL;

    rc = nv9x_bo_alloc(dev, pid, req.heap, req.size, req.align,
                       &req.handle, &req.gpu_va, &req.vram_off);
    if (rc != 0) {
        return rc;
    }
    if (req.heap <= NV9X_HEAP_BAR1_UC && dev->bar1_lin != NULL) {
        req.cpu_ptr = (uint64_t)(uintptr_t)dev->bar1_lin + req.vram_off;
    }
    memcpy(out_buf, &req, sizeof(req));
    if (bytes_ret != NULL) {
        *bytes_ret = (uint32_t)sizeof(req);
    }
    return 0;
}

static int nv9x_ioctl_bo_free(nv9x_device_t *dev, uint32_t pid,
                              const void *in_buf, uint32_t in_len)
{
    nv9x_bo_free_req_t req;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    return nv9x_bo_free(dev, pid, req.handle);
}

static int nv9x_ioctl_bo_map(nv9x_device_t *dev, uint32_t pid,
                             const void *in_buf, uint32_t in_len,
                             void *out_buf, uint32_t out_len,
                             uint32_t *bytes_ret)
{
    nv9x_bo_map_req_t req;
    int rc;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req) ||
        out_buf == NULL || out_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    rc = nv9x_bo_map(dev, pid, &req);
    if (rc != 0) {
        return rc;
    }
    memcpy(out_buf, &req, sizeof(req));
    if (bytes_ret != NULL) {
        *bytes_ret = (uint32_t)sizeof(req);
    }
    return 0;
}

static int nv9x_ioctl_bo_unmap(nv9x_device_t *dev, uint32_t pid,
                               const void *in_buf, uint32_t in_len)
{
    nv9x_bo_free_req_t req;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    return nv9x_bo_unmap(dev, pid, req.handle);
}

static int nv9x_ioctl_bo_dma_copy(nv9x_device_t *dev, uint32_t pid,
                                  const void *in_buf, uint32_t in_len,
                                  void *out_buf, uint32_t out_len,
                                  uint32_t *bytes_ret)
{
    nv9x_dma_copy_req_t req;
    int rc;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    rc = nv9x_bo_dma_copy(dev, pid, &req);
    if (rc != 0) {
        return rc;
    }
    if (dev->mm != NULL) {
        req.fence_out = dev->mm->last_fence;
    }
    if (out_buf != NULL && out_len >= (uint32_t)sizeof(req)) {
        memcpy(out_buf, &req, sizeof(req));
        if (bytes_ret != NULL) {
            *bytes_ret = (uint32_t)sizeof(req);
        }
    }
    return 0;
}

static int nv9x_ioctl_blit_2d(nv9x_device_t *dev, uint32_t pid,
                              const void *in_buf, uint32_t in_len)
{
    nv9x_blit2d_req_t req;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    return nv9x_blit_2d(dev, pid, &req);
}

static int nv9x_ioctl_chan_create(nv9x_device_t *dev, uint32_t pid,
                                  const void *in_buf, uint32_t in_len,
                                  void *out_buf, uint32_t out_len,
                                  uint32_t *bytes_ret)
{
    nv9x_chan_create_req_t req;
    int rc;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req) ||
        out_buf == NULL || out_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    req.chan_handle = 0u;
    req.notifier_gpu_va = 0ULL;

    rc = nv9x_chan_create(dev, pid, req.cls_3d, &req.chan_handle);
    if (rc != 0) {
        return rc;
    }
    if (dev->gsp != NULL) {
        uint32_t slot = (req.chan_handle & 0x00FFu) - 1u;
        if (slot < NV9X_MAX_CHANNELS &&
            dev->gsp->channels[slot].handle == req.chan_handle) {
            req.notifier_gpu_va = dev->gsp->channels[slot].notifier_gpu_va;
            req.cls_3d = dev->gsp->channels[slot].cls_3d;
        }
    }
    memcpy(out_buf, &req, sizeof(req));
    if (bytes_ret != NULL) {
        *bytes_ret = (uint32_t)sizeof(req);
    }
    return 0;
}

static int nv9x_ioctl_chan_destroy(nv9x_device_t *dev, uint32_t pid,
                                   const void *in_buf, uint32_t in_len)
{
    uint32_t chan_handle = 0u;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(chan_handle)) {
        return -EINVAL;
    }
    memcpy(&chan_handle, in_buf, sizeof(chan_handle));
    return nv9x_chan_destroy(dev, pid, chan_handle);
}

static int nv9x_ioctl_chan_submit(nv9x_device_t *dev, uint32_t pid,
                                  const void *in_buf, uint32_t in_len,
                                  void *out_buf, uint32_t out_len,
                                  uint32_t *bytes_ret)
{
    nv9x_chan_submit_req_t req;
    uint64_t fence = 0ULL;
    int rc;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    rc = nv9x_chan_submit(dev, pid, &req, &fence);
    if (rc != 0) {
        return rc;
    }
    req.fence_out = fence;
    if (out_buf != NULL && out_len >= (uint32_t)sizeof(req)) {
        memcpy(out_buf, &req, sizeof(req));
        if (bytes_ret != NULL) {
            *bytes_ret = (uint32_t)sizeof(req);
        }
    }
    return 0;
}

static int nv9x_ioctl_chan_fence(nv9x_device_t *dev, uint32_t pid, int is_wait,
                                 const void *in_buf, uint32_t in_len,
                                 void *out_buf, uint32_t out_len,
                                 uint32_t *bytes_ret)
{
    nv9x_fence_req_t req;
    int rc;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req) ||
        out_buf == NULL || out_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    rc = is_wait ? nv9x_chan_wait_fence(dev, pid, &req)
                 : nv9x_chan_query_fence(dev, pid, &req);
    memcpy(out_buf, &req, sizeof(req));
    if (bytes_ret != NULL) {
        *bytes_ret = (uint32_t)sizeof(req);
    }
    return rc;
}

static int nv9x_ioctl_mode_list(const nv9x_device_t *dev,
                                void *out_buf, uint32_t out_len,
                                uint32_t *bytes_ret)
{
    uint32_t max_modes;
    uint32_t count = 0u;
    int rc;

    if (out_buf == NULL || out_len < (uint32_t)sizeof(nv9x_mode_info_t)) {
        return -EINVAL;
    }
    max_modes = out_len / (uint32_t)sizeof(nv9x_mode_info_t);
    rc = nv9x_disp_list_modes(dev, (nv9x_mode_info_t *)out_buf,
                              max_modes, &count);
    if (rc != 0) {
        return rc;
    }
    if (bytes_ret != NULL) {
        *bytes_ret = count * (uint32_t)sizeof(nv9x_mode_info_t);
    }
    return 0;
}

static int nv9x_ioctl_mode_set(nv9x_device_t *dev,
                               const void *in_buf, uint32_t in_len,
                               void *out_buf, uint32_t out_len,
                               uint32_t *bytes_ret)
{
    nv9x_mode_info_t req;
    int rc;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    rc = nv9x_disp_probe_and_modeset(dev, req.width, req.height,
                                     req.bpp, req.refresh_hz);
    if (rc != 0) {
        return rc;
    }
    if (out_buf != NULL && out_len >= (uint32_t)sizeof(req)) {
        rc = nv9x_disp_get_mode(dev, (nv9x_mode_info_t *)out_buf);
        if (rc != 0) {
            return rc;
        }
        if (bytes_ret != NULL) {
            *bytes_ret = (uint32_t)sizeof(req);
        }
    }
    return 0;
}

static int nv9x_ioctl_mode_get(const nv9x_device_t *dev,
                               void *out_buf, uint32_t out_len,
                               uint32_t *bytes_ret)
{
    nv9x_mode_info_t mode;
    int rc;

    if (out_buf == NULL || out_len < (uint32_t)sizeof(mode)) {
        return -EINVAL;
    }
    rc = nv9x_disp_get_mode(dev, &mode);
    if (rc != 0) {
        return rc;
    }
    memcpy(out_buf, &mode, sizeof(mode));
    if (bytes_ret != NULL) {
        *bytes_ret = (uint32_t)sizeof(mode);
    }
    return 0;
}

static int nv9x_ioctl_get_scanline(nv9x_device_t *dev,
                                   void *out_buf, uint32_t out_len,
                                   uint32_t *bytes_ret)
{
    uint32_t line;

    if (out_buf == NULL || out_len < (uint32_t)sizeof(uint32_t)) {
        return -EINVAL;
    }
    line = nv9x_disp_get_scanline(dev);
    memcpy(out_buf, &line, sizeof(uint32_t));
    if (bytes_ret != NULL) {
        *bytes_ret = (uint32_t)sizeof(uint32_t);
    }
    return 0;
}

static int nv9x_ioctl_wait_vblank(nv9x_device_t *dev,
                                  const void *in_buf, uint32_t in_len)
{
    uint32_t timeout_ms = NV9X_DISP_WAIT_VBLANK_DEF_MS;

    if (in_buf != NULL && in_len >= (uint32_t)sizeof(uint32_t)) {
        memcpy(&timeout_ms, in_buf, sizeof(uint32_t));
    }
    return nv9x_disp_wait_vblank(dev, timeout_ms);
}

static int nv9x_ioctl_cursor_set(nv9x_device_t *dev,
                                 const void *in_buf, uint32_t in_len)
{
    nv9x_cursor_req_t req;
    const uint32_t *argb64 = NULL;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    if (req.argb64_user_ptr != 0ULL) {
        if (sizeof(uintptr_t) == 4u && (req.argb64_user_ptr >> 32) != 0ULL) {
            return -EINVAL;
        }
        argb64 = (const uint32_t *)(uintptr_t)req.argb64_user_ptr;
    }
    return nv9x_disp_set_cursor(dev, req.x, req.y, argb64, (req.visible != 0u) ? 1 : 0);
}

static int nv9x_ioctl_set_gamma_lut(nv9x_device_t *dev,
                                    const void *in_buf, uint32_t in_len)
{
    if (in_buf == NULL || in_len < (uint32_t)sizeof(nv9x_gamma_lut_t)) {
        return -EINVAL;
    }
    return nv9x_disp_set_gamma_lut(dev, (const nv9x_gamma_lut_t *)in_buf);
}

static int nv9x_ioctl_dos_state(nv9x_device_t *dev,
                                const void *in_buf, uint32_t in_len,
                                void *out_buf, uint32_t out_len,
                                uint32_t *bytes_ret)
{
    nv9x_dos_state_req_t req;
    nv9x_dos_state_t *dos;
    int rc = 0;

    if (in_buf == NULL || in_len < (uint32_t)sizeof(req)) {
        return -EINVAL;
    }
    memcpy(&req, in_buf, sizeof(req));
    req.status = 0u;

    switch (req.op) {
    case NV9X_DOS_OP_QUERY:
        dos = nv9x_dos_acquire(dev);
        if (dos == NULL) {
            return -ENOSPC;
        }
        req.vm_id = dos->active_vm_id;
        req.mode = (uint32_t)dos->current_mode;
        req.width = dos->cur_width;
        req.height = dos->cur_height;
        req.bpp = dos->cur_bpp;
        req.flags = (dos->dos3d_ready ? 1u : 0u) |
                    (dos->in_dos_fullscreen ? 2u : 0u) |
                    (dos->unchained ? 4u : 0u) |
                    (dos->vdd_registered ? 8u : 0u);
        break;
    case NV9X_DOS_OP_FOCUS_SWITCH:
        rc = nv9x_minivdd_focus_switch(dev, req.vm_id,
                                       ((req.flags & 1u) != 0u) ? 1 : 0);
        break;
    case NV9X_DOS_OP_SET_MODE: {
        nv9x_x86_regs_t regs;
        memset(&regs, 0, sizeof(regs));
        if (req.mode >= 0x100u) {
            regs.eax = 0x4F02u;
            regs.ebx = req.mode;
        } else {
            regs.eax = req.mode & 0xFFu;
        }
        rc = nv9x_minivdd_int10(dev, &regs);
        break;
    }
    case NV9X_DOS_OP_PRESENT: {
        uint32_t dst_w = (dev->active_width > 0u) ? dev->active_width : 1024u;
        uint32_t dst_h = (dev->active_height > 0u) ? dev->active_height : 768u;
        rc = nv9x_dos3d_present_frame(dev, req.width, req.height,
                                      req.mode, dst_w, dst_h);
        break;
    }
    default:
        return -EINVAL;
    }

    req.status = (rc == 0) ? 0u : (uint32_t)(-rc);
    if (out_buf != NULL && out_len >= (uint32_t)sizeof(req)) {
        memcpy(out_buf, &req, sizeof(req));
        if (bytes_ret != NULL) {
            *bytes_ret = (uint32_t)sizeof(req);
        }
    }
    return rc;
}

int nv9x_vxd_ioctl(nv9x_device_t *dev, uint32_t pid, uint32_t code,
                   const void *in_buf, uint32_t in_len,
                   void *out_buf, uint32_t out_len, uint32_t *bytes_ret)
{
    if (bytes_ret != NULL) {
        *bytes_ret = 0u;
    }
    if (dev == NULL) {
        return -EINVAL;
    }

    switch (code) {
    case NV9X_IOCTL_GET_CAPS:
        return nv9x_ioctl_get_caps(dev, out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_MODE_LIST:
        return nv9x_ioctl_mode_list(dev, out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_MODE_SET:
        return nv9x_ioctl_mode_set(dev, in_buf, in_len,
                                   out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_MODE_GET:
        return nv9x_ioctl_mode_get(dev, out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_GET_SCANLINE:
        return nv9x_ioctl_get_scanline(dev, out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_WAIT_VBLANK:
        return nv9x_ioctl_wait_vblank(dev, in_buf, in_len);
    case NV9X_IOCTL_CURSOR_SET:
        return nv9x_ioctl_cursor_set(dev, in_buf, in_len);
    case NV9X_IOCTL_RELOAD_CONFIG:
        return nv9x_ioctl_reload_config(dev, out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_BO_ALLOC:
        return nv9x_ioctl_bo_alloc(dev, pid, in_buf, in_len,
                                   out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_BO_FREE:
        return nv9x_ioctl_bo_free(dev, pid, in_buf, in_len);
    case NV9X_IOCTL_BO_MAP:
        return nv9x_ioctl_bo_map(dev, pid, in_buf, in_len,
                                 out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_BO_UNMAP:
        return nv9x_ioctl_bo_unmap(dev, pid, in_buf, in_len);
    case NV9X_IOCTL_BO_DMA_COPY:
        return nv9x_ioctl_bo_dma_copy(dev, pid, in_buf, in_len,
                                      out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_CHAN_CREATE:
        return nv9x_ioctl_chan_create(dev, pid, in_buf, in_len,
                                      out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_CHAN_DESTROY:
        return nv9x_ioctl_chan_destroy(dev, pid, in_buf, in_len);
    case NV9X_IOCTL_CHAN_SUBMIT:
        return nv9x_ioctl_chan_submit(dev, pid, in_buf, in_len,
                                      out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_CHAN_WAIT_FENCE:
        return nv9x_ioctl_chan_fence(dev, pid, 1, in_buf, in_len,
                                     out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_CHAN_QUERY_FENCE:
        return nv9x_ioctl_chan_fence(dev, pid, 0, in_buf, in_len,
                                     out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_BLIT_2D:
        return nv9x_ioctl_blit_2d(dev, pid, in_buf, in_len);
    case NV9X_IOCTL_SET_GAMMA_LUT:
        return nv9x_ioctl_set_gamma_lut(dev, in_buf, in_len);
    case NV9X_IOCTL_DOS_STATE:
        return nv9x_ioctl_dos_state(dev, in_buf, in_len,
                                    out_buf, out_len, bytes_ret);
    default:
        return -ENOSYS;
    }
}
