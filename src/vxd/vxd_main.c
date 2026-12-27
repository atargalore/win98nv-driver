/* SPDX-License-Identifier: MIT */
/*
 * Core Ring-0 VxD lifecycle (BringupStage 1..7) and IOCTL dispatcher.
 * Strictly integer-only with small stack frames (<= 512 bytes).
 */

#include "vxd_platform.h"

#include <string.h>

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

    /* Stages 3..7 (FW_LOAD, FWSEC, GSP_BOOT, DISPLAY, FULL) wired by Tasks 4-7. */
    (void)nv9x_log_write(dev, "INIT",
                         "stages > 2 not wired yet (requested=%u)", max_stage);
    return 0;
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

int nv9x_vxd_ioctl(nv9x_device_t *dev, uint32_t pid, uint32_t code,
                   const void *in_buf, uint32_t in_len,
                   void *out_buf, uint32_t out_len, uint32_t *bytes_ret)
{
    (void)pid;
    (void)in_buf;
    (void)in_len;

    if (bytes_ret != NULL) {
        *bytes_ret = 0u;
    }
    if (dev == NULL) {
        return -EINVAL;
    }

    switch (code) {
    case NV9X_IOCTL_GET_CAPS:
        return nv9x_ioctl_get_caps(dev, out_buf, out_len, bytes_ret);
    case NV9X_IOCTL_RELOAD_CONFIG:
        return nv9x_ioctl_reload_config(dev, out_buf, out_len, bytes_ret);
    default:
        return -ENOSYS;
    }
}
