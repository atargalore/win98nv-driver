/* SPDX-License-Identifier: MIT */
#ifndef NV9X_PCI_IDS_H
#define NV9X_PCI_IDS_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NV9X_PCI_VENDOR_NVIDIA      0x10DEu

/* Shared GPU hardware classes across GA10x (GA102/GA103/GA104/GA106/GA107) and AD10x. */
#define NV9X_CLS_2D                 0x902Du /* FERMI_TWOD_A */
#define NV9X_CLS_I2M                0xA140u /* KEPLER_INLINE_TO_MEMORY_B */
#define NV9X_CLS_CE                 0xC7B5u /* AMPERE_DMA_COPY_B (never 0xC8B5) */
#define NV9X_CLS_USERMODE           0xC561u /* AMPERE_USERMODE_A */
#define NV9X_CLS_GPFIFO             0xC56Fu /* AMPERE_CHANNEL_GPFIFO_A */
#define NV9X_CLS_DISP_CAPS          0xC373u /* GV100_DISP_CAPS */
#define NV9X_CLS_DISP_CURSOR        0xC67Au /* GA102_DISP_CURSOR */
#define NV9X_CLS_DISP_WIN_IMM       0xC67Bu /* GA102_DISP_WINDOW_IMM_CHANNEL_DMA */
#define NV9X_CLS_DISP_WIN           0xC67Eu /* GA102_DISP_WINDOW_CHANNEL_DMA */

/* Divergent classes: GA10x (GA102/GA103/GA104/GA106/GA107; ga1xx_gpu, SM86). */
#define NV9X_CLS_DISP_GA102         0xC670u /* GA102_DISP */
#define NV9X_CLS_DISP_CORE_GA102    0xC67Du /* GA102_DISP_CORE_CHANNEL_DMA */
#define NV9X_CLS_3D_AMPERE_B        0xC797u /* AMPERE_B */
#define NV9X_CLS_COMPUTE_AMPERE_B   0xC7C0u /* AMPERE_COMPUTE_B */

/* Divergent classes: AD10x (ad10x_gpu, SM89). */
#define NV9X_CLS_DISP_AD102         0xC770u /* AD102_DISP */
#define NV9X_CLS_DISP_CORE_AD102    0xC77Du /* AD102_DISP_CORE_CHANNEL_DMA */
#define NV9X_CLS_3D_ADA_A           0xC997u /* ADA_A */
#define NV9X_CLS_COMPUTE_ADA_A      0xC9C0u /* ADA_COMPUTE_A */

#define NV9X_SM_ARCH_GA102          0x86u
#define NV9X_SM_ARCH_GA10X          NV9X_SM_ARCH_GA102
#define NV9X_SM_ARCH_AD10X          0x89u

typedef struct nv9x_gpu_desc {
    uint16_t    vendor_id;
    uint16_t    device_id;
    uint8_t     sm_arch;
    uint8_t     is_ada;
    uint16_t    reserved;
    uint32_t    cls_3d;
    uint32_t    cls_compute;
    uint32_t    cls_disp;
    uint32_t    cls_disp_core;
    uint32_t    cls_ce;
    uint32_t    cls_2d;
    uint32_t    cls_i2m;
    uint32_t    cls_gpfifo;
    uint32_t    cls_usermode;
    uint32_t    cls_disp_caps;
    uint32_t    cls_disp_cursor;
    uint32_t    cls_disp_win_imm;
    uint32_t    cls_disp_win;
    const char *profile_name;
    const char *family;
    const char *marketing_name;
} nv9x_gpu_desc_t;

extern const nv9x_gpu_desc_t nv9x_pci_table[];
extern const size_t nv9x_pci_table_count;

const nv9x_gpu_desc_t *nv9x_lookup_pci_id(uint16_t vendor, uint16_t device);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_PCI_IDS_H */
