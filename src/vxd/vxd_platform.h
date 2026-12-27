/* SPDX-License-Identifier: MIT */
#ifndef NV9X_VXD_PLATFORM_H
#define NV9X_VXD_PLATFORM_H

#include <errno.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Fallback POSIX-compatible negative errno constants for Open Watcom Ring-0. */
#ifndef EPERM
#define EPERM       1
#endif
#ifndef ENOENT
#define ENOENT      2
#endif
#ifndef EIO
#define EIO         5
#endif
#ifndef ENOMEM
#define ENOMEM      12
#endif
#ifndef ENODEV
#define ENODEV      19
#endif
#ifndef EINVAL
#define EINVAL      22
#endif
#ifndef ENOSPC
#define ENOSPC      28
#endif
#ifndef ERANGE
#define ERANGE      34
#endif
#ifndef ENOSYS
#define ENOSYS      38
#endif
#ifndef ETIMEDOUT
#define ETIMEDOUT   110
#endif

/* x86 memory types (IA32_CR_PAT and MTRR encodings). */
#define NV9X_MEM_TYPE_UC            0x00u
#define NV9X_MEM_TYPE_WC            0x01u
#define NV9X_MEM_TYPE_WT            0x04u
#define NV9X_MEM_TYPE_WP            0x05u
#define NV9X_MEM_TYPE_WB            0x06u
#define NV9X_MEM_TYPE_UC_MINUS      0x07u

/* x86 CPUID feature bits (leaf 1, EDX). */
#define NV9X_CPUID_FEAT_EDX_MTRR    (1u << 12)
#define NV9X_CPUID_FEAT_EDX_PAT     (1u << 16)

/* x86 PAT and MTRR MSR addresses. */
#define NV9X_MSR_IA32_MTRRCAP       0x000000FEu
#define NV9X_MSR_IA32_MTRR_PHYSBASE0 0x00000200u
#define NV9X_MSR_IA32_MTRR_PHYSMASK0 0x00000201u
#define NV9X_MSR_IA32_PAT           0x00000277u
#define NV9X_MSR_IA32_MTRR_DEF_TYPE 0x000002FFu

#define NV9X_MTRRCAP_VCNT_MASK      0xFFULL
#define NV9X_MTRRCAP_WC             (1ULL << 10)
#define NV9X_MTRR_DEF_TYPE_ENABLE   (1ULL << 11)
#define NV9X_MTRR_PHYSMASK_VALID    (1ULL << 11)

/* PCI configuration space offsets and command register flags. */
#define NV9X_PCI_REG_VENDOR_ID      0x00u
#define NV9X_PCI_REG_COMMAND        0x04u
#define NV9X_PCI_REG_CLASS_REV      0x08u
#define NV9X_PCI_REG_HEADER_TYPE    0x0Cu
#define NV9X_PCI_REG_BAR0           0x10u
#define NV9X_PCI_REG_IRQ_LINE       0x3Cu

#define NV9X_PCI_CMD_IO             0x0001u
#define NV9X_PCI_CMD_MEM            0x0002u
#define NV9X_PCI_CMD_BUSMASTER      0x0004u
#define NV9X_PCI_CMD_VGA_PAL_SNOOP  0x0020u /* VGA Palette Snoop (NOT bridge VGA Enable 0x3E bit 3). */

#define NV9X_PCI_CLASS_DISPLAY      0x03u
#define NV9X_PCI_SUBCLASS_VGA       0x00u

/* NVIDIA BAR0 master control identification registers (Ampere/Ada). */
#define NV9X_PMC_BOOT_0             0x00000000u
#define NV9X_PMC_BOOT_42            0x00000A00u

/* Serial COM1 base port for optional boot-log mirroring (SerialLog=1). */
#define NV9X_COM1_PORT              0x03F8u

/* Bring-up stage numbers (HKLM\Software\NV9X\Display\BringupStage). */
#define NV9X_STAGE_NONE             0u
#define NV9X_STAGE_PCI_BAR          1u
#define NV9X_STAGE_PAT              2u
#define NV9X_STAGE_FW_LOAD          3u
#define NV9X_STAGE_FWSEC            4u
#define NV9X_STAGE_GSP_BOOT         5u
#define NV9X_STAGE_DISPLAY          6u
#define NV9X_STAGE_FULL             7u

/* Register frame passed to real-mode VBIOS / MiniVDD INT 10h hooks (Tasks 6-7). */
typedef struct nv9x_x86_regs {
    uint32_t eax;
    uint32_t ebx;
    uint32_t ecx;
    uint32_t edx;
    uint32_t esi;
    uint32_t edi;
    uint32_t eflags;
    uint16_t ds;
    uint16_t es;
    uint16_t fs;
    uint16_t gs;
} nv9x_x86_regs_t;

/*
 * Portable Ring-0 OS / hardware abstraction vtable.
 * Implemented by Win98 SE VMM/ConfigMg/IFSMgr/VPICD, *VDD shims on target and
 * by tests/mock/nv9x_mock_hw.c in host-side unit tests.
 */
typedef struct nv9x_vxd_ops {
    void *ctx;

    /* PCI configuration space enumeration and read/write. */
    int      (*pci_enum)(void *ctx, uint32_t index,
                         uint8_t *out_bus, uint8_t *out_dev, uint8_t *out_fn);
    uint32_t (*pci_read32)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn,
                           uint16_t offset);
    void     (*pci_write32)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn,
                            uint16_t offset, uint32_t val);
    /* Optional BAR override hooks; when NULL, standard PCI config probes run. */
    uint64_t (*pci_bar_base)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn,
                             uint32_t bar_index);
    uint64_t (*pci_bar_size)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn,
                             uint32_t bar_index);
    /*
     * Bridge/ConfigMg primary VGA Enable check (PCI-to-PCI Bridge Control 0x3E
     * bit 3 = 0x0008). Production Win98 SE VxD must implement this callback
     * rather than relying on the legacy Command bit 5 (VGA_PAL_SNOOP) fallback.
     */
    int      (*pci_is_vga_enabled)(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn);

    /* Physical-to-linear mapping (VMM _MapPhysToLinear). */
    void    *(*map_phys)(void *ctx, uint64_t phys, uint32_t size, uint32_t mem_type);
    void     (*unmap_phys)(void *ctx, void *lin, uint32_t size);

    /* CPUID and MSR access (IA32_CR_PAT 0x277, MTRRs). */
    void     (*cpuid)(void *ctx, uint32_t leaf, uint32_t subleaf,
                      uint32_t *eax, uint32_t *ebx, uint32_t *ecx, uint32_t *edx);
    uint64_t (*msr_read)(void *ctx, uint32_t msr);
    void     (*msr_write)(void *ctx, uint32_t msr, uint64_t val);

    /* Page-table memory type modification (PAT/PCD/PWT). */
    int      (*pte_set_mem_type)(void *ctx, void *lin_base, uint32_t size,
                                 uint32_t mem_type);

    /* VMM PAGEFIXED 4 KB allocator (plus tracked PAGECONTIG guard). */
    void    *(*alloc_page_4k)(void *ctx, uint64_t *out_phys);
    void     (*free_page_4k)(void *ctx, void *lin, uint64_t phys);
    void    *(*alloc_contig)(void *ctx, uint32_t bytes, uint64_t *out_phys);

    /* IFSMgr Ring-0 file I/O (R0_OpenFile / R0_ReadFile / R0_CloseFile). */
    int      (*r0_open)(void *ctx, const char *path, void **out_handle);
    int      (*r0_read)(void *ctx, void *handle, uint64_t offset,
                        void *buf, uint32_t len, uint32_t *out_read);
    void     (*r0_close)(void *ctx, void *handle);

    /* BAR0 MMIO access. */
    uint32_t (*mmio_read32)(void *ctx, void *bar0_lin, uint32_t offset);
    void     (*mmio_write32)(void *ctx, void *bar0_lin, uint32_t offset, uint32_t val);

    /* Boot log output sink and COM1 serial mirror. */
    void     (*log_emit)(void *ctx, const char *data, uint32_t len);
    void     (*serial_putc)(void *ctx, uint16_t port, uint8_t ch);

    /* Monotonic clock in milliseconds. */
    uint64_t (*now_ms)(void *ctx);

    /* Optional *vdd MiniVDD registration, IRQ hook, and VBIOS INT 10h trap. */
    int      (*vdd_register)(void *ctx, void *vdd_callbacks);
    int      (*irq_hook)(void *ctx, uint8_t irq_line,
                         int (*handler)(void *dev), void *dev);
    void     (*irq_unhook)(void *ctx, uint8_t irq_line);
    int      (*real_vbios_int10)(void *ctx, nv9x_x86_regs_t *regs);

    /* Optional HKLM\Software\NV9X configuration reload hook. */
    int      (*config_load)(void *ctx, nv9x_config_t *cfg);
} nv9x_vxd_ops_t;

/* ------------------------------------------------------------------ */
/* Task 3: BAR1 4-Partition + High-VRAM Buddy Allocator & 40-bit VMM  */
/* ------------------------------------------------------------------ */

#define NV9X_MM_MAX_ORDERS          24u
#define NV9X_MM_IDX_NONE            0xFFFFu
#define NV9X_MM_MAX_BUDDY_NODES     4096u
#define NV9X_MM_MAX_SLABS           64u
#define NV9X_MM_SLAB_SLOTS          16u     /* 16 x 4 KB = 64 KB slab */
#define NV9X_MM_MAX_VA_DIRS         2048u
#define NV9X_MM_MAX_VA_LEAVES       1024u
#define NV9X_MM_MAX_BOS             1024u
#define NV9X_MM_CMD_RING_DWORDS     1024u   /* 4 KB kernel pushbuffer capture ring */

#define NV9X_MM_PAGE_SHIFT_4K       12u
#define NV9X_MM_PAGE_SHIFT_64K      16u
#define NV9X_MM_PAGE_SIZE_4K        0x1000ULL
#define NV9X_MM_PAGE_SIZE_64K       0x10000ULL

/* Dedicated 40-bit GPU virtual address windows (non-zero, strictly < 1 TB). */
#define NV9X_GPU_VA_VRAM_BASE       0x000100000000ULL /* 4 GB + vram_off */
#define NV9X_GPU_VA_GART_BASE       0x002000000000ULL /* 128 GB + gart_off */
#define NV9X_GPU_VA_LIMIT           0x010000000000ULL /* 1 TB (40-bit limit) */
#define NV9X_GART_APERTURE_SIZE     0x000010000000ULL /* 256 MB coherent GART */

/* 4-level 40-bit VA descriptor flags. */
#define NV9X_VA_FLAG_VALID          (1u << 0)
#define NV9X_VA_FLAG_WC             (1u << 1)
#define NV9X_VA_FLAG_UC             (1u << 2)
#define NV9X_VA_FLAG_BIG_PAGE       (1u << 3)
#define NV9X_VA_FLAG_GART           (1u << 4)

/*
 * Verified hardware method offsets from NVIDIA/open-gpu-kernel-modules:
 *   clc7b5.h (AMPERE_DMA_COPY_B, class 0xC7B5)
 *   cl902d.h (FERMI_TWOD_A,      class 0x902D)
 */
#define NV9X_METH_SET_OBJECT                    0x0000u

#define NVC7B5_METH_LAUNCH_DMA                  0x0300u
#define NVC7B5_METH_OFFSET_IN_UPPER             0x0400u
#define NVC7B5_METH_OFFSET_IN_LOWER             0x0404u
#define NVC7B5_METH_OFFSET_OUT_UPPER            0x0408u
#define NVC7B5_METH_OFFSET_OUT_LOWER            0x040Cu
#define NVC7B5_METH_PITCH_IN                    0x0410u
#define NVC7B5_METH_PITCH_OUT                   0x0414u
#define NVC7B5_METH_LINE_LENGTH_IN              0x0418u
#define NVC7B5_METH_LINE_COUNT                  0x041Cu
#define NVC7B5_LAUNCH_XFER_NON_PIPELINED        (2u << 0)
#define NVC7B5_LAUNCH_FLUSH_ENABLE              (1u << 2)
#define NVC7B5_LAUNCH_SRC_LAYOUT_PITCH          (1u << 7)
#define NVC7B5_LAUNCH_DST_LAYOUT_PITCH          (1u << 8)
#define NVC7B5_LAUNCH_SRC_TYPE_VIRTUAL          (0u << 12)
#define NVC7B5_LAUNCH_DST_TYPE_VIRTUAL          (0u << 13)

#define NV902D_METH_SET_DST_FORMAT              0x0200u
#define NV902D_METH_SET_DST_MEMORY_LAYOUT       0x0204u
#define NV902D_METH_SET_DST_PITCH               0x0214u
#define NV902D_METH_SET_DST_WIDTH               0x0218u
#define NV902D_METH_SET_DST_HEIGHT              0x021Cu
#define NV902D_METH_SET_DST_OFFSET_UPPER        0x0220u
#define NV902D_METH_SET_DST_OFFSET_LOWER        0x0224u
#define NV902D_METH_SET_SRC_FORMAT              0x0230u
#define NV902D_METH_SET_SRC_MEMORY_LAYOUT       0x0234u
#define NV902D_METH_SET_SRC_PITCH               0x0244u
#define NV902D_METH_SET_SRC_WIDTH               0x0248u
#define NV902D_METH_SET_SRC_HEIGHT              0x024Cu
#define NV902D_METH_SET_SRC_OFFSET_UPPER        0x0250u
#define NV902D_METH_SET_SRC_OFFSET_LOWER        0x0254u
#define NV902D_METH_SET_COLOR_KEY_FORMAT        0x0294u
#define NV902D_METH_SET_COLOR_KEY               0x0298u
#define NV902D_METH_SET_COLOR_KEY_ENABLE        0x029Cu
#define NV902D_METH_SET_ROP                     0x02A0u
#define NV902D_METH_SET_OPERATION               0x02ACu
#define NV902D_METH_RENDER_SOLID_PRIM_MODE      0x0580u
#define NV902D_METH_SET_SOLID_PRIM_COLOR_FMT    0x0584u
#define NV902D_METH_SET_SOLID_PRIM_COLOR        0x0588u
#define NV902D_METH_RENDER_SOLID_PRIM_X0        0x0600u
#define NV902D_METH_RENDER_SOLID_PRIM_Y0        0x0604u
#define NV902D_METH_RENDER_SOLID_PRIM_X1        0x0608u
#define NV902D_METH_RENDER_SOLID_PRIM_Y1        0x060Cu
#define NV902D_METH_PIXELS_SAFE_OVERLAP         0x0888u
#define NV902D_METH_PIXELS_SAMPLE_MODE          0x088Cu
#define NV902D_METH_PIXELS_DST_X0               0x08B0u
#define NV902D_METH_PIXELS_SRC_Y0_INT           0x08DCu

#define NV902D_FMT_A8R8G8B8                     0x000000CFu
#define NV902D_LAYOUT_PITCH                     0x00000001u
#define NV902D_COLOR_KEY_FMT_A8R8G8B8           0x00000002u
#define NV902D_OP_SRCCOPY                       0x00000003u
#define NV902D_OP_ROP                           0x00000004u
#define NV902D_PRIM_MODE_RECTS                  0x00000004u
#define NV902D_SAMPLE_CORNER_POINT              0x00000001u
#define NV902D_SAMPLE_CORNER_BILINEAR           0x00000011u

typedef struct nv9x_buddy_node {
    uint64_t addr;
    uint16_t next;
    uint16_t prev;
    uint8_t  order;
    uint8_t  heap_id;
    uint8_t  in_use;
    uint8_t  pad;
} nv9x_buddy_node_t;

typedef struct nv9x_mm_heap {
    uint64_t base;
    uint64_t end;
    uint64_t total_bytes;
    uint64_t free_bytes;
    uint16_t free_head[NV9X_MM_MAX_ORDERS];
    uint8_t  min_shift;
    uint8_t  max_order;
    uint8_t  pad[6];
} nv9x_mm_heap_t;

typedef struct nv9x_mm_slab {
    uint64_t base;
    uint64_t gpu_va;
    uint16_t used_mask;
    uint8_t  active;
    uint8_t  pad[5];
} nv9x_mm_slab_t;

/* 4-level 40-bit VA directory node (level 1 = PDE1 [37:29], level 0 = PDE0 [28:21]). */
typedef struct nv9x_va_dir {
    uint16_t pde2_idx;
    uint16_t pde1_idx;
    uint16_t pde0_idx;
    uint16_t refcount;
    uint8_t  level;
    uint8_t  in_use;
    uint8_t  pad[6];
} nv9x_va_dir_t;

/* Per-BO 40-bit GPU VA extent leaf anchored at its 4-level GMMU coordinates. */
typedef struct nv9x_va_pt_desc {
    uint64_t gpu_va;
    uint64_t phys_addr;
    uint64_t size;
    uint16_t pde2_idx;
    uint16_t pde1_idx;
    uint16_t pde0_idx;
    uint16_t pte_idx;
    uint16_t pde1_dir_idx;
    uint16_t pde0_dir_idx;
    uint8_t  page_shift;
    uint8_t  heap_id;
    uint8_t  flags;
    uint8_t  pad;
} nv9x_va_pt_desc_t;

typedef struct nv9x_bo {
    uint64_t vram_off;
    uint64_t gpu_va;
    uint64_t size;
    uint64_t alloc_size;
    uint32_t handle;
    uint32_t pid;
    uint32_t heap_id;
    uint32_t align;
    uint16_t va_idx;
    uint16_t slab_idx;
    uint8_t  order;
    uint8_t  slab_slot;
    uint8_t  is_slab;
    uint8_t  in_use;
    uint8_t  mapped;
    uint8_t  pad[3];
} nv9x_bo_t;

typedef struct nv9x_mm {
    void             *owner;
    uint64_t          total_vram;
    uint64_t          wpr2_lo;
    uint64_t          last_fence;
    uint32_t          next_gen;
    uint32_t          live_bo_count;
    uint32_t          slab_active_count;
    uint32_t          va_leaf_count;
    uint32_t          va_dir_count;
    uint32_t          free_node_count;
    uint32_t          live_buddy_allocs;
    uint16_t          pde2_ref[4];
    uint16_t          node_free_head;
    uint16_t          pad0[3];

    nv9x_mm_heap_t    heaps[NV9X_HEAP_COUNT];
    nv9x_buddy_node_t buddy_nodes[NV9X_MM_MAX_BUDDY_NODES];
    nv9x_mm_slab_t    slabs[NV9X_MM_MAX_SLABS];
    nv9x_va_dir_t     va_dirs[NV9X_MM_MAX_VA_DIRS];
    nv9x_va_pt_desc_t va_leaves[NV9X_MM_MAX_VA_LEAVES];
    nv9x_bo_t         bos[NV9X_MM_MAX_BOS];

    /* Contiguous-packet capture ring for kernel CE (0xC7B5) & 2D (0x902D) submissions. */
    uint32_t          cmd_ring[NV9X_MM_CMD_RING_DWORDS];
    uint32_t          cmd_write_pos;
    uint32_t          cmd_total_dwords;
    uint32_t          last_cmd_offset;
    uint32_t          last_cmd_dwords;
} nv9x_mm_t;

/*
 * Central Ring-0 device instance.
 * Subsystem pointers (mm, gsp, disp, dos, vbe) keep private state off the
 * Ring-0 stack so Tasks 3-7 attach cleanly without breaking earlier ABI.
 */
typedef struct nv9x_device {
    const nv9x_vxd_ops_t  *ops;
    nv9x_config_t          cfg;
    uint32_t               config_gen;
    uint32_t               init_stage;
    uint32_t               bringup_max_stage;

    /* PCI identity & BAR state */
    uint8_t                pci_bus;
    uint8_t                pci_dev;
    uint8_t                pci_fn;
    uint8_t                irq_line;
    uint16_t               pci_vendor;
    uint16_t               pci_device;
    uint16_t               pci_command;
    uint8_t                pci_claimed;
    uint8_t                active_head;
    const nv9x_gpu_desc_t *gpu_desc;
    uint32_t               pmc_boot_0;
    uint32_t               pmc_boot_42;

    uint64_t               bar0_phys;
    uint64_t               bar0_size;
    void                  *bar0_lin;
    uint64_t               bar1_phys;
    uint64_t               bar1_size;
    void                  *bar1_lin;

    /* VRAM & display summary cached for NV9X_IOCTL_GET_CAPS */
    uint64_t               vram_total_bytes;
    uint64_t               vram_free_bytes;
    uint64_t               wpr2_lo;
    uint32_t               active_width;
    uint32_t               active_height;
    uint32_t               active_bpp;
    uint32_t               active_refresh_hz;

    /* PAT / MTRR status */
    uint8_t                pat_wc_active;
    uint8_t                mtrr_wc_active;
    uint8_t                gsp_ready;
    uint8_t                log_truncated;
    uint64_t               pat_orig_msr;
    uint64_t               pat_cur_msr;

    /* Bounded boot logger state (scratch buffer kept off Ring-0 stack) */
    uint32_t               log_bytes_written;
    char                   log_scratch[256];

    /* Subsystem state hooks attached by Tasks 3-7 */
    nv9x_mm_t             *mm;    /* Task 3: vram_vmm.c */
    void                  *gsp;   /* Task 4: gsp_boot_rpc.c */
    void                  *disp;  /* Task 5: nvdisplay.c */
    void                  *dos;   /* Task 6: dos_3d_blit.c / minivdd_vga.c */
    void                  *vbe;   /* Task 7: vbe30.c */
} nv9x_device_t;

void     nv9x_vxd_init_device(nv9x_device_t *dev, const nv9x_vxd_ops_t *ops);
int      nv9x_log_write(nv9x_device_t *dev, const char *stage, const char *fmt, ...);
int      nv9x_pci_claim_and_map(nv9x_device_t *dev);
int      nv9x_pat_enable_wc(nv9x_device_t *dev);
int      nv9x_vxd_init_to_stage(nv9x_device_t *dev, uint32_t max_stage);
int      nv9x_vxd_ioctl(nv9x_device_t *dev, uint32_t pid, uint32_t code,
                        const void *in_buf, uint32_t in_len,
                        void *out_buf, uint32_t out_len, uint32_t *bytes_ret);

/* Task 3: VRAM/BAR1 buddy allocator, 40-bit VA manager, per-PID table, CE/2D. */
int      nv9x_mm_init(nv9x_device_t *dev, uint64_t total_vram, uint64_t wpr2_lo);
void     nv9x_mm_destroy(nv9x_device_t *dev);
int      nv9x_bo_alloc(nv9x_device_t *dev, uint32_t pid, uint32_t heap,
                       uint64_t size, uint32_t align,
                       uint32_t *out_handle, uint64_t *out_gpu_va,
                       uint64_t *out_vram_off);
int      nv9x_bo_free(nv9x_device_t *dev, uint32_t pid, uint32_t handle);
int      nv9x_bo_map(nv9x_device_t *dev, uint32_t pid, nv9x_bo_map_req_t *req);
int      nv9x_bo_unmap(nv9x_device_t *dev, uint32_t pid, uint32_t handle);
int      nv9x_bo_lookup(const nv9x_device_t *dev, uint32_t pid, uint32_t handle,
                        uint64_t *out_gpu_va, uint64_t *out_vram_off,
                        uint64_t *out_size, uint32_t *out_heap);
int      nv9x_bo_dma_copy(nv9x_device_t *dev, uint32_t pid,
                          const nv9x_dma_copy_req_t *req);
int      nv9x_blit_2d(nv9x_device_t *dev, uint32_t pid,
                      const nv9x_blit2d_req_t *req);
uint32_t nv9x_pid_cleanup(nv9x_device_t *dev, uint32_t pid);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_VXD_PLATFORM_H */
