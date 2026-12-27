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
#ifndef EBUSY
#define EBUSY       16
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
#ifndef EBADMSG
#define EBADMSG     74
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

    /* Optional linear-to-physical translation for GSP cmdq/msgq rings. */
    uint64_t (*virt_to_phys)(void *ctx, const void *lin);

    /* Optional x86 port I/O output for legacy VGA mode 03h register restore. */
    void     (*io_out8)(void *ctx, uint16_t port, uint8_t val);

    /* Optional BAR1 VRAM write hook (when NULL, direct memcpy into bar1_lin runs). */
    void     (*bar1_write)(void *ctx, void *bar1_lin, uint32_t offset,
                           const void *src, uint32_t len);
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

/* ------------------------------------------------------------------ */
/* Task 4: 4 KB PAGEFIXED radix3, FWSEC-FRTS, GSP-RM r570 & Channels  */
/* ------------------------------------------------------------------ */

#define NV9X_GSP_DEFAULT_FW_PATH        "C:\\WINDOWS\\SYSTEM\\GSPGA10X.BIN"

/*
 * Verified BAR0 MMIO register offsets from MIT NVIDIA/open-gpu-kernel-modules
 * release 570.144 (ga102/dev_gsp.h, dev_sec_pri.h, dev_falcon_v4.h,
 * dev_gc6_island.h, dev_gc6_island_addendum.h, tu102/dev_fb.h).
 */
#define NV9X_VBIOS_ROM_OFF              0x00300000u
#define NV9X_VBIOS_ROM_MAX_SIZE         0x00100000u /* 1 MB BAR0 expansion ROM */

#define NV9X_PFB_PRI_MMU_WPR2_ADDR_LO   0x001FA824u
#define NV9X_PFB_PRI_MMU_WPR2_ADDR_HI   0x001FA828u

#define NV9X_PGSP_FALCON_BASE           0x00110000u
#define NV9X_PGSP_FALCON_MAILBOX0       0x00110040u
#define NV9X_PGSP_FALCON_MAILBOX1       0x00110044u
#define NV9X_PGSP_FALCON_OS             0x00110080u
#define NV9X_PGSP_FALCON_CPUCTL         0x00110100u
#define NV9X_PGSP_QUEUE_HEAD(i)         (0x00110C00u + ((uint32_t)(i) * 8u))
#define NV9X_PGSP_QUEUE_TAIL(i)         (0x00110C04u + ((uint32_t)(i) * 8u))

#define NV9X_PSEC_FALCON_BASE           0x00840000u
#define NV9X_PSEC_FALCON_MAILBOX0       0x00840040u
#define NV9X_PSEC_FALCON_MAILBOX1       0x00840044u
#define NV9X_PSEC_FALCON_OS             0x00840080u
#define NV9X_PSEC_FALCON_CPUCTL         0x00840100u
#define NV9X_PSEC_FALCON_ENGINE         0x008403C0u

#define NV9X_PFALCON_CPUCTL_STARTCPU    (1u << 1)
#define NV9X_PFALCON_ENGINE_RESET       (1u << 0)

#define NV9X_PGC6_BSI_SECURE_SCRATCH_14 0x001180F8u
#define NV9X_PGC6_BSI_BOOT_STAGE_3_DONE (1u << 26)
#define NV9X_PGC6_AON_FRTS_WPR_SIZE     0x00118214u /* SECURE_SCRATCH_GROUP_03(0) */
#define NV9X_PGC6_AON_GFW_BOOT          0x00118234u /* SECURE_SCRATCH_GROUP_05(0) */
#define NV9X_PGC6_AON_GFW_BOOT_DONE     0x000000FFu
#define NV9X_PGC6_USABLE_FB_SIZE_MB     0x001183A4u /* SECURE_SCRATCH_GROUP_42 */

#define NV9X_FRTS_DEFAULT_SIZE_4K       0x00000100u /* 1 MB in 4 KB units */
#define NV9X_FWSEC_FRTS_MAGIC           0x53545246u /* 'FRTS' LE */
#define NV9X_PCIR_SIGNATURE             0x52494350u /* 'PCIR' LE */
#define NV9X_BOOTER_UNLOAD_CMD          0x554E4C44u /* 'UNLD' LE */
#define NV9X_FW_DIGEST_MAGIC            0x31474953u /* 'SIG1' LE */
#define NV9X_GSP_BOOT_ARGS_MAGIC        0x52414247u /* 'GBAR' LE */

/* Helper encoding/decoding for 4 KB-aligned 40-bit WPR2 addresses in bits 31:4. */
#define NV9X_WPR2_ENCODE_ADDR(addr) \
    ((uint32_t)((((uint64_t)(addr)) >> 12) << 4) & 0xFFFFFFF0u)
#define NV9X_WPR2_DECODE_ADDR(reg) \
    (((uint64_t)(((uint32_t)(reg)) >> 4)) << 12)

/*
 * Verified GSP-RM r570 RPC protocol constants & function IDs from
 * MIT NVIDIA/open-gpu-kernel-modules 570.144
 * (rpc_headers.h, rpc_global_enums.h, message_queue_priv.h).
 */
#define NV9X_GSP_RPC_HDR_VERSION        0x03000000u
#define NV9X_GSP_RPC_SIGNATURE          0x43505256u /* 'VRPC' LE */

#define NV9X_RPC_FN_FREE                    10u
#define NV9X_RPC_FN_UNLOADING_GUEST_DRIVER  47u
#define NV9X_RPC_FN_GET_GSP_STATIC_INFO     65u
#define NV9X_RPC_FN_CONTINUATION_RECORD     71u
#define NV9X_RPC_FN_GSP_SET_SYSTEM_INFO     72u
#define NV9X_RPC_FN_SET_REGISTRY            73u
#define NV9X_RPC_FN_GSP_RM_CONTROL          76u
#define NV9X_RPC_FN_GSP_RM_ALLOC            103u
#define NV9X_RPC_EV_GSP_INIT_DONE           0x1001u
#define NV9X_RPC_EV_GSP_POST_NOCAT_RECORD   0x1020u

#define NV9X_GSP_MSGQ_PAGE_SIZE         4096u
#define NV9X_GSP_MSGQ_NUM_PAGES         16u     /* 64 KB cmdq + 64 KB msgq */
#define NV9X_GSP_RPC_ELEM_HDR_SIZE      48u     /* GSP_MSG_QUEUE_ELEMENT aligned header */
#define NV9X_GSP_RPC_MSG_HDR_SIZE       32u     /* rpc_message_header_v */
#define NV9X_GSP_RPC_MAX_CHUNK_DATA     (NV9X_GSP_MSGQ_PAGE_SIZE - NV9X_GSP_RPC_ELEM_HDR_SIZE - NV9X_GSP_RPC_MSG_HDR_SIZE) /* 4016 bytes */
#define NV9X_GSP_RPC_DEFAULT_TIMEOUT_MS 5000u
#define NV9X_MAX_CHANNELS               32u
#define NV9X_RADIX3_ENTRIES_PER_PAGE    512u    /* 4096 / sizeof(uint64_t) */
#define NV9X_RADIX3_TRACK_CAP           254u    /* (4096 - 24) / 16 */

#pragma pack(push, 1)

/* Optional integrity section ".fwdigest" verified strictly when present. */
typedef struct nv9x_fw_digest {
    uint32_t magic;         /* NV9X_FW_DIGEST_MAGIC ('SIG1') */
    uint32_t version;       /* 1 */
    uint32_t fwimage_crc32;
    uint32_t fwsig_crc32;
    uint32_t fwver_crc32;
    uint32_t reserved[3];
} nv9x_fw_digest_t;

/* VBIOS expansion ROM FWSEC-FRTS descriptor layout parsed before SEC2 launch. */
typedef struct nv9x_fwsec_frts_hdr {
    uint32_t magic;         /* NV9X_FWSEC_FRTS_MAGIC ('FRTS') */
    uint32_t version;       /* >= 1 */
    uint32_t imem_off;
    uint32_t imem_size;
    uint32_t dmem_off;
    uint32_t dmem_size;
    uint32_t frts_size_4k;  /* e.g. 0x100 = 1 MB */
    uint32_t checksum;      /* 32-bit additive sum of header dwords == 0 */
} nv9x_fwsec_frts_hdr_t;

/* Wire-format RPC header matching rpc_message_header_v (32 bytes). */
typedef struct nv9x_rpc_msg_hdr {
    uint32_t header_version;
    uint32_t signature;
    uint32_t length;        /* sizeof(nv9x_rpc_msg_hdr_t) + chunk payload bytes */
    uint32_t function;
    uint32_t rpc_result;
    uint32_t rpc_result_private;
    uint32_t sequence;
    uint32_t spare;         /* total length on chunk 0 if chunked, or offset on continuation */
} nv9x_rpc_msg_hdr_t;

/* Wire-format queue element matching GSP_MSG_QUEUE_ELEMENT (48-byte prefix). */
typedef struct nv9x_gsp_msgq_elem {
    uint8_t            auth_tag[16];
    uint8_t            aad[16];
    uint32_t           checksum;   /* makes 32-bit dword sum of element == 0 */
    uint32_t           seq_num;
    uint32_t           elem_count;
    uint32_t           pad_align;  /* aligns rpc to 8 bytes */
    nv9x_rpc_msg_hdr_t rpc;
} nv9x_gsp_msgq_elem_t;

/* Payload for GET_GSP_STATIC_INFO (function 65). */
typedef struct nv9x_gsp_static_info {
    uint64_t fb_length;
    uint64_t wpr2_lo;
    uint64_t wpr2_hi;
    uint32_t pmc_boot_0;
    uint32_t branch_major;
    uint32_t gpc_count;
    uint32_t tpc_count;
    uint32_t active_head_mask;
    uint32_t reserved;
} nv9x_gsp_static_info_t;

/* Payload for GSP_SET_SYSTEM_INFO (function 72). */
typedef struct nv9x_gsp_sys_info {
    uint64_t bar0_phys;
    uint64_t bar1_phys;
    uint32_t bar1_size;
    uint32_t pci_dev_id;
    uint32_t branch_major;
    uint32_t warm_unload_enabled;
} nv9x_gsp_sys_info_t;

/* Payload for GSP_RM_ALLOC (function 103) channel create request. */
typedef struct nv9x_gsp_rm_alloc_req {
    uint32_t client_handle;
    uint32_t parent_handle;
    uint32_t object_handle;
    uint32_t hclass;
    uint32_t cls_3d;
    uint32_t pid;
    uint64_t notifier_gpu_va;
} nv9x_gsp_rm_alloc_req_t;

/* Payload for FREE (function 10). */
typedef struct nv9x_gsp_rm_free_req {
    uint32_t client_handle;
    uint32_t object_handle;
} nv9x_gsp_rm_free_req_t;

/* Boot arguments struct passed to GSP Falcon MAILBOX0/MAILBOX1. */
typedef struct nv9x_gsp_boot_args {
    uint32_t magic;         /* NV9X_GSP_BOOT_ARGS_MAGIC ('GBAR') */
    uint32_t branch_major;  /* 570 */
    uint64_t radix3_lvl0_phys;
    uint64_t fw_size;
    uint64_t wpr2_lo;
    uint64_t wpr2_hi;
    uint64_t cmdq_addr;
    uint64_t msgq_addr;
    uint32_t cmdq_num_pages;
    uint32_t msgq_num_pages;
} nv9x_gsp_boot_args_t;

#pragma pack(pop)

NV9X_STATIC_ASSERT(sizeof(nv9x_rpc_msg_hdr_t) == 32u, "nv9x_rpc_msg_hdr_t must be 32 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_gsp_msgq_elem_t) == 80u, "nv9x_gsp_msgq_elem_t must be 80 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_fw_digest_t) == 32u, "nv9x_fw_digest_t must be 32 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_fwsec_frts_hdr_t) == 32u, "nv9x_fwsec_frts_hdr_t must be 32 bytes");

/* 2-level radix3 descriptor (lvl0 -> lvl1 -> lvl2 -> 4 KB data pages). */
typedef struct nv9x_radix3 {
    void    *lvl0_lin;
    uint64_t lvl0_phys;
    void    *lvl1_first_lin;
    uint64_t lvl1_first_phys;
    void    *lvl2_first_lin;
    uint64_t lvl2_first_phys;
    void    *tracker_head_lin;
    uint64_t tracker_head_phys;
    void    *tracker_cur_lin;
    uint64_t fw_size;
    uint32_t data_pages;
    uint32_t lvl2_pages;
    uint32_t lvl1_pages;
    uint32_t tracker_pages;
    uint32_t total_pages_allocated;
    uint32_t fw_version_major;
    uint32_t fw_version_minor;
    uint32_t fw_version_patch;
    uint32_t fwimage_offset;
    uint32_t fwimage_size;
    uint32_t sig_offset;
    uint32_t sig_size;
    uint32_t bootloader_offset;
    uint32_t bootloader_size;
    uint32_t digest_verified;
    uint32_t valid;
} nv9x_radix3_t;

typedef struct nv9x_channel {
    uint64_t notifier_gpu_va;
    uint64_t last_fence;
    uint64_t completed_fence;
    uint32_t handle;
    uint32_t pid;
    uint32_t cls_3d;
    uint32_t notifier_bo_handle;
    uint32_t submitted_dwords;
    uint32_t last_cmd_dwords;
    uint8_t  in_use;
    uint8_t  pad[7];
} nv9x_channel_t;

typedef struct nv9x_gsp_state {
    void                  *owner;
    nv9x_radix3_t          radix3;
    nv9x_gsp_boot_args_t   boot_args;
    nv9x_gsp_static_info_t static_info;
    uint64_t               wpr2_lo;
    uint64_t               wpr2_hi;
    uint32_t               cmdq_head;
    uint32_t               msgq_tail;
    uint32_t               tx_seq;
    uint32_t               rpc_seq;
    uint32_t               next_chan_gen;
    uint32_t               fault_count;
    uint32_t               last_xid;
    uint32_t               staging_freed_on_init;
    uint8_t                wpr2_unlocked;
    uint8_t                vga_text03_restored;
    uint8_t                pad0[2];

    /* Coherent steady-state cmdq/msgq rings (~128 KB total, << 8 MB budget). */
    uint8_t                cmdq[NV9X_GSP_MSGQ_NUM_PAGES][NV9X_GSP_MSGQ_PAGE_SIZE];
    uint8_t                msgq[NV9X_GSP_MSGQ_NUM_PAGES][NV9X_GSP_MSGQ_PAGE_SIZE];
    uint8_t                rpc_work_elem[NV9X_GSP_MSGQ_PAGE_SIZE];

    nv9x_channel_t         channels[NV9X_MAX_CHANNELS];
    uint32_t               live_channel_count;
    uint32_t               pad1;
} nv9x_gsp_state_t;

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
    nv9x_gsp_state_t      *gsp;   /* Task 4: gsp_boot_rpc.c */
    void                  *disp;  /* Task 5: nvdisplay.c */
    void                  *dos;   /* Task 6: dos_3d_blit.c / minivdd_vga.c */
    void                  *vbe;   /* Task 7: vbe30.c */
} nv9x_device_t;

void     nv9x_vxd_init_device(nv9x_device_t *dev, const nv9x_vxd_ops_t *ops);
int      nv9x_log_write(nv9x_device_t *dev, const char *stage, const char *fmt, ...);
int      nv9x_pci_claim_and_map(nv9x_device_t *dev);
int      nv9x_pat_enable_wc(nv9x_device_t *dev);
int      nv9x_vxd_init_to_stage(nv9x_device_t *dev, uint32_t max_stage);
int      nv9x_vxd_system_exit(nv9x_device_t *dev);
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

/* Task 4: 4 KB PAGEFIXED radix3 loader, FWSEC-FRTS, GSP-RM r570 RPC, channels, warm unload. */
int      nv9x_radix3_build_from_file(nv9x_device_t *dev, const char *path,
                                     uint32_t expected_branch, nv9x_radix3_t *out);
void     nv9x_radix3_free(nv9x_device_t *dev, nv9x_radix3_t *r);
int      nv9x_fwsec_carve_wpr2(nv9x_device_t *dev, uint64_t *out_wpr2_lo,
                               uint64_t *out_wpr2_hi);
int      nv9x_gsp_stage_fw(nv9x_device_t *dev, const char *fw_path);
void     nv9x_gsp_release_staging(nv9x_device_t *dev);
int      nv9x_gsp_start_and_handshake(nv9x_device_t *dev);
int      nv9x_gsp_boot_r570(nv9x_device_t *dev, const char *fw_path);
int      nv9x_gsp_rpc_call(nv9x_device_t *dev, uint32_t fn,
                           const void *req, uint32_t req_len,
                           void *rsp, uint32_t *rsp_len);
int      nv9x_chan_create(nv9x_device_t *dev, uint32_t pid, uint32_t cls_3d,
                          uint32_t *out_chan_handle);
int      nv9x_chan_destroy(nv9x_device_t *dev, uint32_t pid, uint32_t chan_handle);
int      nv9x_chan_submit(nv9x_device_t *dev, uint32_t pid,
                          const nv9x_chan_submit_req_t *req, uint64_t *out_fence);
int      nv9x_chan_wait_fence(nv9x_device_t *dev, uint32_t pid, nv9x_fence_req_t *req);
int      nv9x_chan_query_fence(const nv9x_device_t *dev, uint32_t pid, nv9x_fence_req_t *req);
uint32_t nv9x_chan_pid_cleanup(nv9x_device_t *dev, uint32_t pid);
int      nv9x_gsp_warm_unload(nv9x_device_t *dev, uint32_t timeout_ms);
void     nv9x_gsp_destroy(nv9x_device_t *dev);

/* ------------------------------------------------------------------ */
/* Task 5: NVDisplay modesetting, cursor (0xC67A), gamma LUT, vblank  */
/* ------------------------------------------------------------------ */

#define NV9X_DISP_KERNEL_PID            0u
#define NV9X_DISP_MAX_MODES             64u
#define NV9X_DISP_CURSOR_BYTES          (NV9X_CURSOR_DIM * NV9X_CURSOR_DIM * 4u)
#define NV9X_DISP_CURSOR_SLOT_SIZE      0x00010000u /* 64 KB aligned top slot */
#define NV9X_DISP_CURSOR_OFF            (NV9X_BAR1_SCANOUT_SIZE - NV9X_DISP_CURSOR_SLOT_SIZE)
#define NV9X_DISP_SCANOUT_BUDGET        NV9X_DISP_CURSOR_OFF
#define NV9X_DISP_DEFAULT_VBLANK_LINES  45u
#define NV9X_DISP_WAIT_VBLANK_DEF_MS    50u

/* Symbolic BAR0 NVDisplay head scanline counter register offset (NV9X mock/shim). */
#define NV9X_PDISP_RG_LINE_COUNTER(h)   (0x00616300u + ((uint32_t)(h) * 0x800u))

/* NV9X RM_CONTROL sub-commands carried via NV9X_RPC_FN_GSP_RM_CONTROL (fn 76). */
#define NV9X_DISP_CTRL_GET_EDID         0x00730101u
#define NV9X_DISP_CTRL_MODESET          0x00730201u
#define NV9X_DISP_CTRL_SET_CURSOR       0xC67A0101u
#define NV9X_DISP_CTRL_SET_GAMMA_LUT    0x00730301u

#pragma pack(push, 1)

typedef struct nv9x_disp_rm_ctrl_hdr {
    uint32_t client_handle;
    uint32_t object_handle;
    uint32_t hclass;
    uint32_t cmd;
    uint32_t head;
    uint32_t payload_bytes;
} nv9x_disp_rm_ctrl_hdr_t;

typedef struct nv9x_disp_modeset_ctrl {
    nv9x_disp_rm_ctrl_hdr_t hdr;
    uint32_t                virt_width;
    uint32_t                virt_height;
    uint32_t                virt_bpp;
    uint32_t                virt_refresh_hz;
    uint32_t                phys_width;
    uint32_t                phys_height;
    uint32_t                phys_refresh_hz;
    uint32_t                scanout_bpp;
    uint32_t                pitch_bytes;
    uint32_t                buffer_count;
    uint32_t                flags;
    uint32_t                scanout_off;
    uint64_t                scanout_gpu_va;
} nv9x_disp_modeset_ctrl_t;

typedef struct nv9x_disp_cursor_ctrl {
    nv9x_disp_rm_ctrl_hdr_t hdr;
    int32_t                 x;
    int32_t                 y;
    uint32_t                visible;
    uint32_t                dim;
    uint64_t                cursor_gpu_va;
    uint32_t                cursor_vram_off;
    uint32_t                reserved;
} nv9x_disp_cursor_ctrl_t;

typedef struct nv9x_disp_gamma_ctrl {
    nv9x_disp_rm_ctrl_hdr_t hdr;
    nv9x_gamma_lut_t        lut;
} nv9x_disp_gamma_ctrl_t;

#pragma pack(pop)

typedef struct nv9x_disp_state {
    void                  *owner;
    uint8_t                initialized;
    uint8_t                scanout_bo_valid;
    uint8_t                cursor_uploaded;
    uint8_t                cursor_visible;
    uint8_t                cursor_bar1_synced;
    uint8_t                gamma_valid;
    uint8_t                pad0[2];

    uint32_t               native_width;
    uint32_t               native_height;
    uint32_t               native_refresh_hz;
    uint32_t               phys_width;
    uint32_t               phys_height;
    uint32_t               phys_refresh_hz;

    nv9x_mode_info_t       active_mode;
    uint32_t               active_scanout_bpp;
    uint32_t               scanout_bo_handle;
    uint64_t               scanout_gpu_va;
    uint64_t               scanout_vram_off;

    int32_t                cursor_x;
    int32_t                cursor_y;
    uint32_t               cursor_vram_off;
    uint64_t               cursor_gpu_va;
    uint32_t               last_cursor_class;
    uint32_t               last_scanline;

    uint32_t               mode_count;
    nv9x_mode_info_t       modes[NV9X_DISP_MAX_MODES];

    uint32_t               cursor_argb[NV9X_CURSOR_DIM * NV9X_CURSOR_DIM];
    nv9x_gamma_lut_t       gamma_lut;

    /* Scratch command buffer kept off Ring-0 stack. */
    nv9x_disp_gamma_ctrl_t gamma_ctrl_scratch;
} nv9x_disp_state_t;

int      nv9x_disp_init(nv9x_device_t *dev);
void     nv9x_disp_destroy(nv9x_device_t *dev);
int      nv9x_disp_probe_and_modeset(nv9x_device_t *dev, uint32_t w, uint32_t h,
                                     uint32_t bpp, uint32_t refresh_hz);
int      nv9x_disp_set_cursor(nv9x_device_t *dev, int32_t x, int32_t y,
                              const uint32_t *argb64, int visible);
int      nv9x_disp_set_gamma_lut(nv9x_device_t *dev,
                                 const nv9x_gamma_lut_t *lut);
uint32_t nv9x_disp_get_scanline(nv9x_device_t *dev);
int      nv9x_disp_wait_vblank(nv9x_device_t *dev, uint32_t timeout_ms);
int      nv9x_disp_list_modes(const nv9x_device_t *dev,
                              nv9x_mode_info_t *out_modes,
                              uint32_t max_modes, uint32_t *out_count);
int      nv9x_disp_get_mode(const nv9x_device_t *dev,
                            nv9x_mode_info_t *out_mode);

/* ------------------------------------------------------------------ */
/* Task 6: Minimal 3D Blit/CLUT Channel & MiniVDD VGA/Mode-X          */
/* ------------------------------------------------------------------ */

#define NV9X_DOS_KERNEL_PID             0u
#define NV9X_DOS_PLANE_COUNT            4u
#define NV9X_DOS_PLANE_SIZE             65536u
#define NV9X_DOS_TEXT_MEM_SIZE          32768u
#define NV9X_DOS_PB_SCRATCH_DWORDS      128u
#define NV9X_DOS_SPH_SIZE               80u
#define NV9X_DOS_POOL_SLOTS             4u
#define NV9X_DOS_VBLANK_THRESHOLD_MILLI 890u /* ~11% vblank window in 70 Hz frame */

/* DOS frame formats consumed by nv9x_dos3d_present_frame. */
#define NV9X_DOS_FMT_TEXT_4BPP          0u
#define NV9X_DOS_FMT_INDEXED_8          1u
#define NV9X_DOS_FMT_MODEX_PLANAR       2u
#define NV9X_DOS_FMT_RGB555             3u
#define NV9X_DOS_FMT_RGB565             4u
#define NV9X_DOS_FMT_RGB888             5u
#define NV9X_DOS_FMT_XRGB8888           6u

/*
 * Symbolic minimal-blit 3D method offsets on NV9X_SUBC_3D (0xC797 / 0xC997).
 * NV9X_METH_SET_OBJECT (0x0000u) is hardware-verified across all classes.
 */
#define NV9X_DOS3D_METH_SET_VS_ADDR_HI  0x0200u
#define NV9X_DOS3D_METH_SET_VS_ADDR_LO  0x0204u
#define NV9X_DOS3D_METH_SET_FS_ADDR_HI  0x0208u
#define NV9X_DOS3D_METH_SET_FS_ADDR_LO  0x020Cu
#define NV9X_DOS3D_METH_SET_SRC_ADDR_HI 0x0300u
#define NV9X_DOS3D_METH_SET_SRC_ADDR_LO 0x0304u
#define NV9X_DOS3D_METH_SET_SRC_DIM     0x0308u
#define NV9X_DOS3D_METH_SET_SRC_FMT     0x030Cu
#define NV9X_DOS3D_METH_SET_START_OFF   0x0310u
#define NV9X_DOS3D_METH_SET_DST_ADDR_HI 0x0320u
#define NV9X_DOS3D_METH_SET_DST_ADDR_LO 0x0324u
#define NV9X_DOS3D_METH_SET_DST_DIM     0x0328u
#define NV9X_DOS3D_METH_SET_VP_ORIGIN   0x0330u
#define NV9X_DOS3D_METH_SET_VP_SIZE     0x0334u
#define NV9X_DOS3D_METH_SET_FILTER      0x0338u
#define NV9X_DOS3D_METH_SET_DIRTY_PAGES 0x033Cu
#define NV9X_DOS3D_METH_SET_CLUT_GEN    0x0340u
#define NV9X_DOS3D_METH_CLEAR_FIRST     0x037Cu /* Clear dst_gpu_va directly (no BAR1_DOS sample) */
#define NV9X_DOS3D_METH_DRAW_QUAD       0x0380u

typedef struct nv9x_dos_rect {
    uint32_t x;
    uint32_t y;
    uint32_t w;
    uint32_t h;
} nv9x_dos_rect_t;

/* ------------------------------------------------------------------ */
/* Task 7: Synthetic VESA VBE 1.2 / 2.0 / 3.0 Engine (4F00h-4F0Bh)    */
/* ------------------------------------------------------------------ */

#define NV9X_VBE_VERSION_30             0x0300u
#define NV9X_VBE_OK                     0x004Fu
#define NV9X_VBE_FAIL                   0x014Fu
#define NV9X_VBE_UNSUPPORTED            0x024Fu
#define NV9X_VBE_INVALID_MODE           0x034Fu

#define NV9X_VBE_MODE_ATTR_SUPPORTED    (1u << 0)
#define NV9X_VBE_MODE_ATTR_OPT_INFO     (1u << 1)
#define NV9X_VBE_MODE_ATTR_COLOR        (1u << 3)
#define NV9X_VBE_MODE_ATTR_GRAPHICS     (1u << 4)
#define NV9X_VBE_MODE_ATTR_NO_WINDOWED  (1u << 6)
#define NV9X_VBE_MODE_ATTR_LFB          (1u << 7)
#define NV9X_VBE_MODE_ATTR_TRIPLE_BUF   (1u << 10)

#define NV9X_VBE_MODE_FLAG_LFB          0x4000u
#define NV9X_VBE_MODE_FLAG_NO_CLEAR     0x8000u
#define NV9X_VBE_MODE_NUM_MASK          0x01FFu

#define NV9X_VBE_CAP_DAC_SWITCHABLE     0x00000001u
#define NV9X_VBE_VRAM_MIN_MB            8u
#define NV9X_VBE_VRAM_MAX_MB            32u
#define NV9X_VBE_MODE_COUNT             55u
#define NV9X_VBE_OEM_STR                "NV9X Virtual VBE 3.0"
#define NV9X_VBE_VENDOR_STR             "NV9X"
#define NV9X_VBE_PROD_REV_STR           "1.0"
#define NV9X_VBE_MODE_LIST_OFF          0x0022u
#define NV9X_VBE_V12_OEM_OFF            0x0092u
#define NV9X_VBE_OEM_DATA_OFF           0x0100u

/*
 * Trapped virtual VBE byte-wide I/O register interface (ports 0x01CE/0x01CF)
 * driven by the 4F0Ah protected-mode stubs in vbe_pm16.asm.
 * Index port 0x01CE selects the register; data port 0x01CF reads/writes 1 byte:
 *   0x05 BANK_LO       - bits [7:0]  of 16-bit 64 KB Window A bank index (latched)
 *   0x06 BANK_HI       - bits [15:8] of bank index; write commits bank atomically
 *   0x07 START_B0      - bits [7:0]  of 32-bit display start address (latched)
 *   0x08 START_B1      - bits [15:8] of 32-bit display start address (latched)
 *   0x09 START_B2      - bits [23:16] of 32-bit display start address (latched)
 *   0x0A START_B3      - bits [31:24] of 32-bit display start address (latched)
 *   0x0B START_COMMIT  - write commits full 32-bit start address (bit 7 = vsync)
 */
#define NV9X_VBE_IO_PORT_INDEX          0x01CEu
#define NV9X_VBE_IO_PORT_DATA           0x01CFu
#define NV9X_VBE_IO_INDEX_BANK_LO       0x05u
#define NV9X_VBE_IO_INDEX_BANK_HI       0x06u
#define NV9X_VBE_IO_INDEX_START_B0      0x07u
#define NV9X_VBE_IO_INDEX_START_B1      0x08u
#define NV9X_VBE_IO_INDEX_START_B2      0x09u
#define NV9X_VBE_IO_INDEX_START_B3      0x0Au
#define NV9X_VBE_IO_INDEX_START_COMMIT  0x0Bu

#pragma pack(push, 1)

/* Exact 512-byte VESA VBE 3.0 VbeInfoBlock. */
typedef struct nv9x_vbe_info_block {
    uint8_t  vbe_signature[4];          /* +0x000: "VESA" ("VBE2" input) */
    uint16_t vbe_version;               /* +0x004: 0x0300 */
    uint32_t oem_string_ptr;            /* +0x006: seg:off */
    uint32_t capabilities;              /* +0x00A: D0=1 (6/8-bit DAC) */
    uint32_t video_mode_ptr;            /* +0x00E: seg:off */
    uint16_t total_memory;              /* +0x012: 64 KB blocks (<= 512) */
    uint16_t oem_software_rev;          /* +0x014: 0x0300 */
    uint32_t oem_vendor_name_ptr;       /* +0x016: seg:off */
    uint32_t oem_product_name_ptr;      /* +0x01A: seg:off */
    uint32_t oem_product_rev_ptr;       /* +0x01E: seg:off */
    uint8_t  reserved[222];             /* +0x022: mode list & VBE 1.2 OEM */
    uint8_t  oem_data[256];             /* +0x100: VBE 2.0/3.0 OEM strings */
} nv9x_vbe_info_block_t;

/* Exact 256-byte VESA VBE 3.0 ModeInfoBlock. */
typedef struct nv9x_vbe_mode_info {
    uint16_t mode_attributes;           /* +0x00 */
    uint8_t  win_a_attributes;          /* +0x02 */
    uint8_t  win_b_attributes;          /* +0x03 */
    uint16_t win_granularity;           /* +0x04 */
    uint16_t win_size;                  /* +0x06 */
    uint16_t win_a_segment;             /* +0x08 */
    uint16_t win_b_segment;             /* +0x0A */
    uint32_t win_func_ptr;              /* +0x0C */
    uint16_t bytes_per_scan_line;       /* +0x10 */
    uint16_t x_resolution;              /* +0x12 */
    uint16_t y_resolution;              /* +0x14 */
    uint8_t  x_char_size;               /* +0x16 */
    uint8_t  y_char_size;               /* +0x17 */
    uint8_t  number_of_planes;          /* +0x18 */
    uint8_t  bits_per_pixel;            /* +0x19 */
    uint8_t  number_of_banks;           /* +0x1A */
    uint8_t  memory_model;              /* +0x1B */
    uint8_t  bank_size;                 /* +0x1C */
    uint8_t  number_of_image_pages;     /* +0x1D */
    uint8_t  reserved1;                 /* +0x1E */
    uint8_t  red_mask_size;             /* +0x1F */
    uint8_t  red_field_position;        /* +0x20 */
    uint8_t  green_mask_size;           /* +0x21 */
    uint8_t  green_field_position;      /* +0x22 */
    uint8_t  blue_mask_size;            /* +0x23 */
    uint8_t  blue_field_position;       /* +0x24 */
    uint8_t  rsvd_mask_size;            /* +0x25 */
    uint8_t  rsvd_field_position;       /* +0x26 */
    uint8_t  direct_color_mode_info;    /* +0x27 */
    uint32_t phys_base_ptr;             /* +0x28 */
    uint32_t reserved2;                 /* +0x2C */
    uint16_t reserved3;                 /* +0x30 */
    uint16_t lin_bytes_per_scan_line;   /* +0x32 */
    uint8_t  bnk_number_of_image_pages; /* +0x34 */
    uint8_t  lin_number_of_image_pages; /* +0x35 */
    uint8_t  lin_red_mask_size;         /* +0x36 */
    uint8_t  lin_red_field_position;    /* +0x37 */
    uint8_t  lin_green_mask_size;       /* +0x38 */
    uint8_t  lin_green_field_position;  /* +0x39 */
    uint8_t  lin_blue_mask_size;        /* +0x3A */
    uint8_t  lin_blue_field_position;   /* +0x3B */
    uint8_t  lin_rsvd_mask_size;        /* +0x3C */
    uint8_t  lin_rsvd_field_position;   /* +0x3D */
    uint32_t max_pixel_clock;           /* +0x3E */
    uint8_t  reserved4[190];            /* +0x42 */
} nv9x_vbe_mode_info_t;

/* VESA VBE 2.0/3.0 4F0Ah Protected Mode Interface Table header. */
typedef struct nv9x_vbe_pm_table_hdr {
    uint16_t set_window_off;            /* +0x00 */
    uint16_t set_display_start_off;     /* +0x02 */
    uint16_t set_palette_off;           /* +0x04 */
    uint16_t io_priv_table_off;         /* +0x06 */
} nv9x_vbe_pm_table_hdr_t;

#pragma pack(pop)

NV9X_STATIC_ASSERT(sizeof(nv9x_vbe_info_block_t) == 512u, "VbeInfoBlock must be 512 bytes");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_info_block_t, vbe_version) == 0x004u, "VbeVersion offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_info_block_t, oem_string_ptr) == 0x006u, "OemStringPtr offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_info_block_t, capabilities) == 0x00Au, "Capabilities offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_info_block_t, video_mode_ptr) == 0x00Eu, "VideoModePtr offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_info_block_t, total_memory) == 0x012u, "TotalMemory offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_info_block_t, oem_data) == 0x100u, "OemData offset");
NV9X_STATIC_ASSERT(sizeof(nv9x_vbe_mode_info_t) == 256u, "ModeInfoBlock must be 256 bytes");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_mode_info_t, bytes_per_scan_line) == 0x10u, "BytesPerScanLine offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_mode_info_t, x_resolution) == 0x12u, "XResolution offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_mode_info_t, y_resolution) == 0x14u, "YResolution offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_mode_info_t, bits_per_pixel) == 0x19u, "BitsPerPixel offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_mode_info_t, phys_base_ptr) == 0x28u, "PhysBasePtr offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_mode_info_t, lin_bytes_per_scan_line) == 0x32u, "LinBytesPerScanLine offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbe_mode_info_t, max_pixel_clock) == 0x3Eu, "MaxPixelClock offset");
NV9X_STATIC_ASSERT(sizeof(nv9x_vbe_pm_table_hdr_t) == 8u, "PM table header must be 8 bytes");

typedef struct nv9x_vbe_saved_regs {
    uint16_t mode;
    uint16_t bank_idx;
    uint32_t cur_width;
    uint32_t cur_height;
    uint32_t cur_bpp;
    uint32_t bytes_per_pixel;
    uint32_t pitch_bytes;
    uint32_t pixels_per_scanline;
    uint32_t max_scanlines;
    uint32_t start_x;
    uint32_t start_y;
    uint32_t start_byte_off;
    uint32_t dos_cur_width;
    uint32_t dos_cur_height;
    uint32_t dos_cur_bpp;
    uint32_t dos_cur_fmt;
    uint32_t dos_start_addr;
    uint32_t dos_start_byte_off;
    uint8_t  dos_unchained;
    uint8_t  lfb_active;
    uint8_t  dac_bits;
    uint8_t  valid;
} nv9x_vbe_saved_regs_t;

typedef struct nv9x_vbe_state {
    uint8_t                initialized;
    uint8_t                lfb_active;
    uint8_t                dac_bits;
    uint8_t                flip_pending;
    uint8_t                flip_occurred;
    uint8_t                io_index;
    uint8_t                io_bank_lo_latch;
    uint8_t                io_start_commit_flags;
    uint8_t                io_start_latch[4];

    uint16_t               current_mode;
    uint16_t               bank_idx;
    uint32_t               bank_byte_off;

    uint32_t               cur_width;
    uint32_t               cur_height;
    uint32_t               cur_bpp;
    uint32_t               bytes_per_pixel;
    uint32_t               bytes_per_scanline;
    uint32_t               pixels_per_scanline;
    uint32_t               max_scanlines;

    uint32_t               display_start_x;
    uint32_t               display_start_y;
    uint32_t               display_start_byte_off;
    uint32_t               scheduled_start_byte_off;
    uint32_t               vsync_flip_count;
    uint32_t               vsync_pal_count;
    uint32_t               native_refresh_hz;
    uint32_t               last_pixel_clock_hz;

    void                  *user_buf;
    uint32_t               user_buf_len;
    uint32_t               pm_table_len;

    nv9x_vbe_saved_regs_t  saved_state;
    nv9x_vbe_info_block_t  info_block;
    nv9x_vbe_mode_info_t   mode_info;
    uint8_t                palette_buf[256][4];
    uint8_t                pm_table_buf[512];
} nv9x_vbe_state_t;

typedef struct nv9x_dos_state {
    void            *owner;
    uint8_t          dos3d_ready;
    uint8_t          minivdd_ready;
    uint8_t          vdd_registered;
    uint8_t          in_dos_fullscreen;
    uint8_t          unchained;
    uint8_t          current_mode;
    uint8_t          active_page;
    uint8_t          dac_dirty;
    uint8_t          ac_flip_flop;
    uint8_t          ac_idx;
    uint8_t          seq_idx;
    uint8_t          gc_idx;
    uint8_t          crtc_idx;
    uint8_t          misc_out;
    uint8_t          dac_rd_idx;
    uint8_t          dac_rd_comp;
    uint8_t          dac_wr_idx;
    uint8_t          dac_wr_comp;
    uint8_t          dac_state;
    uint8_t          dirty_any;
    uint8_t          dirty_plane_mask;
    uint8_t          hsync_phase;
    uint8_t          char_height;
    uint8_t          text_rows;
    uint8_t          text_cols;
    uint8_t          sm_arch;
    uint8_t          pad0[2];

    uint16_t         dirty_page_mask[NV9X_DOS_PLANE_COUNT];

    uint32_t         active_vm_id;
    uint32_t         cls_3d;
    uint32_t         chan_handle;
    uint32_t         fb_bo_handle;
    uint64_t         fb_gpu_va;
    uint64_t         fb_vram_off;
    uint32_t         shader_bo_handle;
    uint64_t         shader_vs_gpu_va;
    uint64_t         shader_fs_gpu_va;
    uint32_t         shader_vram_off;
    uint32_t         dos_bar1_off;
    uint32_t         active_scanout_off;

    uint32_t         cur_width;
    uint32_t         cur_height;
    uint32_t         cur_bpp;
    uint32_t         cur_fmt;
    uint32_t         display_start_addr;
    uint32_t         display_start_byte_off;
    uint32_t         last_presented_start_off;

    uint32_t         present_count;
    uint32_t         unswizzle_count;
    uint32_t         page_flip_count;
    uint32_t         focus_switch_count;
    uint32_t         desktop_restored_count;
    uint32_t         dac_generation;
    uint32_t         last_pb_dwords;
    uint32_t         last_cls_3d;
    uint32_t         last_dirty_plane_mask;
    uint32_t         last_dirty_page_union;
    uint64_t         last_fence;
    uint64_t         virtual_tick_ms;
    uint32_t         last_retrace_status;
    uint32_t         pad1;

    nv9x_dos_rect_t  last_viewport;
    uint32_t         last_src_w;
    uint32_t         last_src_h;
    uint32_t         last_src_fmt;
    uint32_t         last_dst_w;
    uint32_t         last_dst_h;
    uint32_t         vbe_bank_idx;
    uint32_t         vbe_pitch_bytes;

    uint8_t          seq[8];
    uint8_t          gc[16];
    uint8_t          crtc[32];
    uint8_t          ac[24];
    uint8_t          cursor_row[8];
    uint8_t          cursor_col[8];
    uint8_t          dac_lut[256][3];

    /* Scratch buffers kept off the Ring-0 stack. */
    uint32_t         pb_scratch[NV9X_DOS_PB_SCRATCH_DWORDS];
    nv9x_gamma_lut_t gamma_restore_scratch;
    nv9x_vbe_state_t vbe;
    uint8_t          text_mem[NV9X_DOS_TEXT_MEM_SIZE];
    uint8_t          planes[NV9X_DOS_PLANE_COUNT][NV9X_DOS_PLANE_SIZE];
} nv9x_dos_state_t;

nv9x_dos_state_t *nv9x_dos_acquire(nv9x_device_t *dev);
int               nv9x_dos3d_init(nv9x_device_t *dev);
void              nv9x_dos3d_destroy(nv9x_device_t *dev);
void              nv9x_dos_compute_viewport(uint32_t src_w, uint32_t src_h,
                                            uint32_t dst_w, uint32_t dst_h,
                                            uint32_t scaling_mode,
                                            nv9x_dos_rect_t *out_rect);
int               nv9x_dos3d_present_frame(nv9x_device_t *dev,
                                           uint32_t src_w, uint32_t src_h,
                                           uint32_t fmt,
                                           uint32_t dst_w, uint32_t dst_h);
int               nv9x_dos3d_present_cleared(nv9x_device_t *dev,
                                             uint32_t src_w, uint32_t src_h,
                                             uint32_t fmt,
                                             uint32_t dst_w, uint32_t dst_h);

int               nv9x_minivdd_init(nv9x_device_t *dev);
int               nv9x_minivdd_int10(nv9x_device_t *dev, nv9x_x86_regs_t *r);
uint8_t           nv9x_minivdd_io_in(nv9x_device_t *dev, uint16_t port);
void              nv9x_minivdd_io_out(nv9x_device_t *dev, uint16_t port, uint8_t val);
void              nv9x_minivdd_vga_write8(nv9x_device_t *dev, uint32_t offset, uint8_t val);
uint8_t           nv9x_minivdd_vga_read8(nv9x_device_t *dev, uint32_t offset);
int               nv9x_minivdd_focus_switch(nv9x_device_t *dev, uint32_t vm_id,
                                            int to_dos_fullscreen);

extern const uint8_t  nv9x_vbe_pm_table_blob[];
extern const uint32_t nv9x_vbe_pm_table_size;

nv9x_vbe_state_t *nv9x_vbe_acquire(nv9x_device_t *dev);
void              nv9x_vbe_bind_buffer(nv9x_device_t *dev, void *buf, uint32_t len);
uint8_t           nv9x_vbe_io_in(nv9x_device_t *dev, uint16_t port);
void              nv9x_vbe_io_out(nv9x_device_t *dev, uint16_t port, uint8_t val);
int               nv9x_vbe_dispatch(nv9x_device_t *dev, nv9x_x86_regs_t *r);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_VXD_PLATFORM_H */
