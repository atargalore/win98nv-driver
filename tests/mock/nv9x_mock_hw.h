/* SPDX-License-Identifier: MIT */
#ifndef NV9X_MOCK_HW_H
#define NV9X_MOCK_HW_H

#include <stddef.h>
#include <stdint.h>

#include "vxd_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NV9X_MOCK_MAX_PCI_DEVS      8u
#define NV9X_MOCK_MAX_MAPS          16u
#define NV9X_MOCK_MAX_PTE_RANGES    32u
#define NV9X_MOCK_MAX_MTRRS         16u
#define NV9X_MOCK_MMIO_LOG_CAP      256u
#define NV9X_MOCK_MAX_FILES         8u
#define NV9X_MOCK_LOG_BUF_CAP       (NV9X_BOOT_LOG_MAX_BYTES + 65536u)
#define NV9X_MOCK_COM1_BUF_CAP      (NV9X_BOOT_LOG_MAX_BYTES + 65536u)

typedef struct nv9x_mock_pci_dev {
    uint8_t  present;
    uint8_t  bus;
    uint8_t  dev;
    uint8_t  fn;
    uint8_t  vga_enable;
    uint8_t  irq_line;
    uint16_t reserved;
    uint8_t  cfg[256];
    uint64_t bar_base[6];
    uint64_t bar_size[6];
    uint8_t  bar_is_64[6];
    uint8_t  bar_prefetch[6];
    uint8_t  bar_sizing_lo[6];
    uint8_t  bar_sizing_hi[6];
    uint32_t bar_reg_off[6];
} nv9x_mock_pci_dev_t;

typedef struct nv9x_mock_map {
    uint8_t  valid;
    uint64_t phys;
    uint64_t lin;
    uint32_t size;
    uint32_t mem_type;
} nv9x_mock_map_t;

typedef struct nv9x_mock_pte_range {
    uint8_t  valid;
    uint64_t lin;
    uint64_t phys;
    uint32_t size;
    uint32_t mem_type;
} nv9x_mock_pte_range_t;

typedef struct nv9x_mock_mmio_entry {
    uint32_t offset;
    uint32_t value;
    uint8_t  is_write;
    uint8_t  pad[3];
} nv9x_mock_mmio_entry_t;

typedef struct nv9x_mock_file {
    uint8_t        in_use;
    const char    *path;
    const uint8_t *data;
    uint64_t       size;
} nv9x_mock_file_t;

typedef struct nv9x_mock_hw nv9x_mock_hw_t;

typedef int      (*nv9x_mock_r0_open_fn)(nv9x_mock_hw_t *hw, const char *path,
                                         void **out_handle);
typedef int      (*nv9x_mock_r0_read_fn)(nv9x_mock_hw_t *hw, void *handle,
                                         uint64_t offset, void *buf,
                                         uint32_t len, uint32_t *out_read);
typedef void     (*nv9x_mock_r0_close_fn)(nv9x_mock_hw_t *hw, void *handle);
typedef uint32_t (*nv9x_mock_mmio_read_fn)(nv9x_mock_hw_t *hw, uint32_t offset,
                                           int *handled);
typedef int      (*nv9x_mock_mmio_write_fn)(nv9x_mock_hw_t *hw, uint32_t offset,
                                            uint32_t val);

struct nv9x_mock_hw {
    nv9x_vxd_ops_t         ops;

    /* PCI configuration space state */
    nv9x_mock_pci_dev_t    pci_devs[NV9X_MOCK_MAX_PCI_DEVS];
    uint32_t               pci_count;
    uint32_t               bar_probe_writes;
    uint32_t               bar_probe_decode_active_writes;
    uint64_t               vram_bytes;
    uint32_t               pmc_boot_0;
    uint32_t               pmc_boot_42;

    /* CPUID / MSR state */
    uint8_t                has_pat;
    uint8_t                has_mtrr;
    uint8_t                has_mtrr_wc;
    uint8_t                mtrr_var_count;
    uint8_t                phys_addr_bits;
    uint8_t                reserved_cpu[3];
    uint64_t               msr_pat;
    uint64_t               msr_mtrr_def_type;
    uint64_t               msr_mtrr_physbase[NV9X_MOCK_MAX_MTRRS];
    uint64_t               msr_mtrr_physmask[NV9X_MOCK_MAX_MTRRS];
    uint32_t               msr_write_count;
    uint32_t               mock_seq;
    uint32_t               pat_restore_calls;
    uint32_t               pat_restore_seq;

    /* Physical mappings & PTE memory types */
    nv9x_mock_map_t        maps[NV9X_MOCK_MAX_MAPS];
    nv9x_mock_pte_range_t  pte_ranges[NV9X_MOCK_MAX_PTE_RANGES];
    uint32_t               pte_range_count;
    uint32_t               pte_call_count;
    uint32_t               pte_last_uc_seq;
    uint32_t               pte_fail_on_call;
    uint32_t               pte_fail_on_call_2;
    int                    pte_fail_rc;
    uint64_t               next_lin_base;

    /* 4 KB PAGEFIXED & PAGECONTIG allocation tracking */
    uint64_t               next_page_phys;
    uint32_t               live_staging_pages;
    uint32_t               total_page_allocs;
    uint32_t               total_page_frees;
    uint32_t               contig_alloc_calls;

    /* Hookable R0 file reader */
    nv9x_mock_file_t       files[NV9X_MOCK_MAX_FILES];
    nv9x_mock_r0_open_fn   r0_open_hook;
    nv9x_mock_r0_read_fn   r0_read_hook;
    nv9x_mock_r0_close_fn  r0_close_hook;
    uint32_t               r0_open_calls;
    uint32_t               r0_read_calls;
    uint32_t               r0_close_calls;

    /* MMIO read32/write32 log + hooks */
    nv9x_mock_mmio_entry_t mmio_log[NV9X_MOCK_MMIO_LOG_CAP];
    uint32_t               mmio_log_count;
    uint32_t               mmio_read_count;
    uint32_t               mmio_write_count;
    nv9x_mock_mmio_read_fn mmio_read_hook;
    nv9x_mock_mmio_write_fn mmio_write_hook;

    /* Boot log & COM1 0x3F8 capture buffers */
    char                   log_buf[NV9X_MOCK_LOG_BUF_CAP + 1u];
    uint32_t               log_len;
    uint32_t               log_total_emitted;
    char                   com1_buf[NV9X_MOCK_COM1_BUF_CAP + 1u];
    uint32_t               com1_len;
    uint32_t               com1_total_emitted;
    uint32_t               com1_port_mismatch;

    /* Monotonic clock */
    uint64_t               clock_ms;
    uint64_t               clock_step_ms;

    /* Config reload mock */
    nv9x_config_t          next_cfg;
    uint8_t                has_next_cfg;
    uint8_t                reserved_cfg[3];
    uint32_t               config_load_calls;

    /* Optional *vdd / IRQ tracking */
    uint32_t               vdd_register_calls;
    uint32_t               irq_hook_calls;
    uint32_t               real_vbios_calls;

    /* Task 4: VBIOS FWSEC-FRTS, SEC2/GSP/WPR2, cmdq/msgq, warm unload & VGA IO */
    uint8_t                vbios_rom[4096];
    uint8_t                vbios_present;
    uint8_t                gsp_mock_enabled;
    uint8_t                gsp_booted;
    uint8_t                gsp_unload_pending;
    uint8_t                gsp_unload_stall;
    uint8_t                wpr2_unlocked_seen;
    uint8_t                vga_misc_reg;
    uint8_t                vga_mode_03_restored;

    uint32_t               wpr2_lo_reg;
    uint32_t               wpr2_hi_reg;
    uint32_t               frts_wpr_size_reg;
    uint32_t               gsp_mailbox0;
    uint32_t               gsp_mailbox1;
    uint32_t               gsp_os_reg;
    uint32_t               gsp_cpuctl_reg;
    uint32_t               gsp_queue_head[2];
    uint32_t               gsp_queue_tail[2];
    uint32_t               sec2_mailbox0;
    uint32_t               sec2_mailbox1;
    uint32_t               sec2_os_reg;
    uint32_t               sec2_cpuctl_reg;

    uint32_t               sec2_write_count;
    uint32_t               gsp_write_count;
    uint32_t               wpr2_write_count;
    uint32_t               frts_write_count;

    uint64_t               gsp_unload_delay_ms;
    uint64_t               gsp_unload_start_ms;
    uint64_t               gsp_boot_args_addr;
    uint32_t               gsp_cmdq_rx_tail;
    uint32_t               gsp_msgq_tx_head;
    uint32_t               gsp_tx_seq;
    uint32_t               gsp_init_done_sent;

    uint32_t               gsp_rpc_rx_count;
    uint32_t               gsp_rpc_rx_fn;
    uint32_t               gsp_rpc_rx_seq;
    uint32_t               gsp_rpc_rx_expected;
    uint32_t               gsp_rpc_rx_len;
    uint32_t               gsp_rpc_rx_frames;
    uint32_t               gsp_rpc_echo_fn;
    uint32_t               gsp_rpc_rsp_len;
    uint8_t                gsp_rpc_rx_buf[16384];
    uint8_t                gsp_rpc_rsp_buf[16384];
    uint8_t                gsp_msgq_work[NV9X_GSP_MSGQ_PAGE_SIZE];

    uint32_t               vga_io_writes;
    uint8_t                vga_crtc_idx;
    uint8_t                vga_seq_idx;
    uint8_t                vga_gc_idx;
    uint8_t                vga_pad;

    /* Task 5: NVDisplay scanline counter & RM_CONTROL observability */
    uint32_t               disp_scanline;
    uint32_t               disp_vtotal;
    uint32_t               last_rm_ctrl_hclass;
    uint32_t               last_rm_ctrl_cmd;

    /* Task 5 Fix Round 1: BAR1 cursor VRAM write capture (avoids 256 MB mock alloc) */
    uint32_t               bar1_write_count;
    uint32_t               bar1_last_write_off;
    uint32_t               bar1_last_write_len;
    uint8_t                bar1_cursor_shadow[NV9X_CURSOR_DIM * NV9X_CURSOR_DIM * 4u];

    /* Task 6: BAR1 DOS shadow capture (0x02000000..0x0203FFFF, 4 x 64 KB planes) */
    uint32_t               bar1_dos_write_count;
    uint32_t               bar1_dos_last_off;
    uint32_t               bar1_dos_last_len;
    uint8_t                bar1_dos_shadow[NV9X_DOS_PLANE_COUNT * NV9X_DOS_PLANE_SIZE];
};

void     nv9x_mock_hw_init(nv9x_mock_hw_t *hw, uint16_t pci_dev_id,
                           uint64_t bar0, uint64_t bar1,
                           uint64_t bar1_size, uint64_t vram_bytes);

int      nv9x_mock_hw_add_pci_dev(nv9x_mock_hw_t *hw,
                                  uint8_t bus, uint8_t dev, uint8_t fn,
                                  uint16_t vendor, uint16_t device,
                                  uint32_t class_rev, uint16_t command,
                                  uint8_t vga_enable,
                                  uint64_t bar0, uint64_t bar0_size,
                                  uint64_t bar1, uint64_t bar1_size);

uint32_t nv9x_mock_hw_query_mem_type(const nv9x_mock_hw_t *hw,
                                     uint64_t phys_addr);

int      nv9x_mock_hw_register_file(nv9x_mock_hw_t *hw, const char *path,
                                    const uint8_t *data, uint64_t size);

void     nv9x_mock_hw_install_vbios_fwsec(nv9x_mock_hw_t *hw,
                                          uint32_t frts_size_4k);
void     nv9x_mock_hw_clear_vbios(nv9x_mock_hw_t *hw);
void     nv9x_mock_hw_set_unload_behavior(nv9x_mock_hw_t *hw,
                                          uint64_t delay_ms, uint8_t stall);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_MOCK_HW_H */
