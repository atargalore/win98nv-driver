#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"
#include "vxd_platform.h"
#include "nv9x_mock_hw.h"

static nv9x_mock_hw_t *alloc_mock(void)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)calloc(1u, sizeof(*hw));
    assert(hw != NULL);
    return hw;
}

static void init_dev_default(nv9x_device_t *dev, nv9x_mock_hw_t *hw)
{
    nv9x_vxd_init_device(dev, &hw->ops);
}

static void test_bar_above_4gb_fails_closed(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    int rc;

    /* BAR0 >= 4 GB must fail closed with -ERANGE. */
    nv9x_mock_hw_init(hw, 0x2206u, 0x100000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    init_dev_default(&dev, hw);
    rc = nv9x_pci_claim_and_map(&dev);
    assert(rc == -ERANGE);
    assert(dev.bar0_lin == NULL);
    assert(dev.bar1_lin == NULL);
    assert(strstr(hw->log_buf, "BAR0 >= 4GB") != NULL);

    /* BAR1 >= 4 GB must fail closed with -ERANGE. */
    nv9x_mock_hw_init(hw, 0x2684u, 0xFC000000ULL, 0x200000000ULL,
                      0x10000000ULL, 0x600000000ULL);
    init_dev_default(&dev, hw);
    rc = nv9x_pci_claim_and_map(&dev);
    assert(rc == -ERANGE);
    assert(dev.bar0_lin == NULL);
    assert(dev.bar1_lin == NULL);
    assert(strstr(hw->log_buf, "BAR1 >= 4GB") != NULL);

    /* BAR1 starting below 4 GB but crossing 4 GB boundary fails closed. */
    nv9x_mock_hw_init(hw, 0x2684u, 0xFC000000ULL, 0xF8000000ULL,
                      0x10000000ULL, 0x600000000ULL);
    init_dev_default(&dev, hw);
    rc = nv9x_pci_claim_and_map(&dev);
    assert(rc == -ERANGE);
    assert(dev.bar0_lin == NULL);
    assert(dev.bar1_lin == NULL);
    assert(strstr(hw->log_buf, "BAR1 >= 4GB") != NULL);

    /* BAR1 < 256 MB must fail closed with -ERANGE. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x08000000ULL, 0x280000000ULL);
    init_dev_default(&dev, hw);
    rc = nv9x_pci_claim_and_map(&dev);
    assert(rc == -ERANGE);
    assert(dev.bar0_lin == NULL);
    assert(dev.bar1_lin == NULL);
    assert(strstr(hw->log_buf, "BAR1 < 256 MB") != NULL);

    free(hw);
}

static void test_primary_vga_selection_ignores_secondary_gpu(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    int rc;

    /* Reset mock with zero cards, then register secondary first and primary second. */
    nv9x_mock_hw_init(hw, 0x2684u, 0xFA000000ULL, 0xC0000000ULL,
                      0x10000000ULL, 0x600000000ULL);
    hw->pci_count = 0u;

    /* Secondary 0x10DE card at 01:00.0: IO+MEM set but VGA-enable clear. */
    rc = nv9x_mock_hw_add_pci_dev(hw, 1u, 0u, 0u, 0x10DEu, 0x2684u,
                                  0x030000A1u,
                                  NV9X_PCI_CMD_IO | NV9X_PCI_CMD_MEM,
                                  0u,
                                  0xFA000000ULL, NV9X_BAR0_SIZE,
                                  0xC0000000ULL, NV9X_BAR1_SIZE);
    assert(rc == 0);

    /* Primary 0x10DE card at 02:00.0: IO+MEM set and VGA-enable set. */
    rc = nv9x_mock_hw_add_pci_dev(hw, 2u, 0u, 0u, 0x10DEu, 0x2206u,
                                  0x030000A1u,
                                  NV9X_PCI_CMD_IO | NV9X_PCI_CMD_MEM,
                                  1u,
                                  0xFC000000ULL, NV9X_BAR0_SIZE,
                                  0xE0000000ULL, NV9X_BAR1_SIZE);
    assert(rc == 0);

    init_dev_default(&dev, hw);
    rc = nv9x_pci_claim_and_map(&dev);
    assert(rc == 0);
    assert(dev.pci_bus == 2u && dev.pci_dev == 0u && dev.pci_fn == 0u);
    assert(dev.pci_device == 0x2206u);
    assert(dev.gpu_desc != NULL && dev.gpu_desc->cls_3d == 0xC797u);
    assert(dev.bar0_phys == 0xFC000000ULL);
    assert(dev.bar1_phys == 0xE0000000ULL);
    assert((dev.pci_command & NV9X_PCI_CMD_BUSMASTER) != 0u);
    assert((dev.pci_command & NV9X_PCI_CMD_MEM) != 0u);
    assert(dev.bar0_lin != NULL && dev.bar1_lin != NULL);

    free(hw);
}

static void test_pat_sets_slot4_wc_and_preserves_slots_0_to_3(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    uint64_t pat_before;
    uint64_t pat_after;
    int rc;

    /* Case 1: PAT-capable CPU. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    pat_before = hw->msr_pat;
    init_dev_default(&dev, hw);
    rc = nv9x_pci_claim_and_map(&dev);
    assert(rc == 0);
    rc = nv9x_pat_enable_wc(&dev);
    assert(rc == 0);
    assert(dev.pat_wc_active == 1u);

    pat_after = hw->msr_pat;
    assert((pat_after & 0xFFFFFFFFULL) == (pat_before & 0xFFFFFFFFULL));
    assert(((pat_after >> 32) & 0xFFULL) == 0x01ULL);
    assert((pat_after & 0xFFFFFF0000000000ULL) ==
           (pat_before & 0xFFFFFF0000000000ULL));

    /* BAR1 WC partitions: 0x00000000..0x0FEFFFFF. */
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x00000000ULL) == NV9X_MEM_TYPE_WC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x02000000ULL) == NV9X_MEM_TYPE_WC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x04000000ULL) == NV9X_MEM_TYPE_WC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x08000000ULL) == NV9X_MEM_TYPE_WC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x0FEFF000ULL) == NV9X_MEM_TYPE_WC);

    /* BAR1 UC tail: 0x0FF00000..0x0FFFFFFF, and BAR0 must remain UC. */
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x0FF00000ULL) == NV9X_MEM_TYPE_UC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x0FFFF000ULL) == NV9X_MEM_TYPE_UC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar0_phys + 0x00000000ULL) == NV9X_MEM_TYPE_UC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar0_phys + 0x00FFF000ULL) == NV9X_MEM_TYPE_UC);

    /* Case 2: No-PAT CPU with MTRR WC fallback available. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    hw->has_pat = 0u;
    hw->has_mtrr = 1u;
    hw->has_mtrr_wc = 1u;
    pat_before = hw->msr_pat;
    init_dev_default(&dev, hw);
    assert(nv9x_pci_claim_and_map(&dev) == 0);
    assert(nv9x_pat_enable_wc(&dev) == 0);
    assert(hw->msr_pat == pat_before);
    assert(dev.pat_wc_active == 0u);
    assert(dev.mtrr_wc_active == 1u);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x00000000ULL) == NV9X_MEM_TYPE_WC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x0FF00000ULL) == NV9X_MEM_TYPE_UC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar0_phys + 0x00000000ULL) == NV9X_MEM_TYPE_UC);

    /* Case 3: No-PAT CPU without MTRR logs "WC disabled" without failing init. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    hw->has_pat = 0u;
    hw->has_mtrr = 0u;
    hw->has_mtrr_wc = 0u;
    init_dev_default(&dev, hw);
    assert(nv9x_pci_claim_and_map(&dev) == 0);
    assert(nv9x_pat_enable_wc(&dev) == 0);
    assert(dev.pat_wc_active == 0u);
    assert(dev.mtrr_wc_active == 0u);
    assert(strstr(hw->log_buf, "WC disabled") != NULL);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x00000000ULL) == NV9X_MEM_TYPE_UC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar0_phys + 0x00000000ULL) == NV9X_MEM_TYPE_UC);

    free(hw);
}

static void test_log_caps_at_256kb_and_mirrors_com1(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    char payload[129];
    uint32_t i;

    memset(payload, 'A', 128u);
    payload[128] = '\0';

    /* SerialLog=1 mirrors every emitted byte to COM1 0x3F8 and caps at 256 KB. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    init_dev_default(&dev, hw);
    dev.cfg.serial_log = 1u;

    /* 2400 * ~150 bytes > 300 KB. */
    for (i = 0u; i < 2400u; ++i) {
        (void)nv9x_log_write(&dev, "TEST", "line=%04u %s", i, payload);
    }

    assert(hw->log_total_emitted <= NV9X_BOOT_LOG_MAX_BYTES);
    assert(hw->log_len == NV9X_BOOT_LOG_MAX_BYTES);
    assert(dev.log_bytes_written == NV9X_BOOT_LOG_MAX_BYTES);
    assert(dev.log_truncated == 1u);
    assert(hw->com1_total_emitted == hw->log_len);
    assert(hw->com1_len == hw->log_len);
    assert(memcmp(hw->com1_buf, hw->log_buf, hw->log_len) == 0);
    assert(hw->com1_port_mismatch == 0u);

    /* SerialLog=0 emits nothing to COM1. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    init_dev_default(&dev, hw);
    dev.cfg.serial_log = 0u;
    assert(nv9x_log_write(&dev, "INIT", "hello %s", "nv9x") > 0);
    assert(hw->log_len > 0u);
    assert(hw->com1_total_emitted == 0u);

    free(hw);
}

static void test_bringup_stage_1_and_2_halt_cleanly(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    int rc;

    /* max_stage=1 stops after PCI/BAR with zero MSR writes or FW reads. */
    nv9x_mock_hw_init(hw, 0x2704u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x400000000ULL);
    init_dev_default(&dev, hw);
    rc = nv9x_vxd_init_to_stage(&dev, 1u);
    assert(rc == 0);
    assert(dev.init_stage == 1u);
    assert(dev.bar0_lin != NULL);
    assert(dev.bar1_lin != NULL);
    assert(dev.pat_wc_active == 0u);
    assert(hw->msr_write_count == 0u);
    assert(hw->r0_open_calls == 0u);
    assert(hw->r0_read_calls == 0u);

    /* max_stage=2 stops after PAT with zero firmware file reads. */
    nv9x_mock_hw_init(hw, 0x2704u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x400000000ULL);
    init_dev_default(&dev, hw);
    rc = nv9x_vxd_init_to_stage(&dev, 2u);
    assert(rc == 0);
    assert(dev.init_stage == 2u);
    assert(dev.pat_wc_active == 1u);
    assert(hw->msr_write_count == 1u);
    assert(hw->r0_open_calls == 0u);
    assert(hw->r0_read_calls == 0u);

    free(hw);
}

static void test_ioctl_get_caps_and_reload_config(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    nv9x_caps_t caps;
    uint32_t bytes_ret = 0u;
    uint32_t new_gen = 0u;
    int rc;

    nv9x_mock_hw_init(hw, 0x2783u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x300000000ULL);
    init_dev_default(&dev, hw);
    assert(nv9x_vxd_init_to_stage(&dev, 2u) == 0);

    /* Buffer too small fails cleanly. */
    rc = nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_GET_CAPS,
                        NULL, 0u, &caps, 16u, &bytes_ret);
    assert(rc == -EINVAL);
    assert(bytes_ret == 0u);

    /* GET_CAPS populates frozen ABI payload. */
    memset(&caps, 0xAA, sizeof(caps));
    rc = nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_GET_CAPS,
                        NULL, 0u, &caps, (uint32_t)sizeof(caps), &bytes_ret);
    assert(rc == 0);
    assert(bytes_ret == sizeof(nv9x_caps_t));
    assert(caps.abi_magic == NV9X_ABI_MAGIC);
    assert(caps.abi_version == NV9X_ABI_VERSION);
    assert(caps.vxd_id == NV9X_VXD_ID);
    assert(caps.config_gen == 1u);
    assert(caps.pci_vendor == 0x10DEu);
    assert(caps.pci_device == 0x2783u);
    assert(caps.sm_arch == NV9X_SM_ARCH_AD10X);
    assert(caps.cls_3d == NV9X_CLS_3D_ADA_A);
    assert(caps.cls_disp == NV9X_CLS_DISP_AD102);
    assert(caps.cls_ce == NV9X_CLS_CE);
    assert(caps.pat_wc_active == 1u);
    assert(caps.bar0_phys == 0xFC000000ULL);
    assert(caps.bar1_phys == 0xE0000000ULL);
    assert(caps.bar1_size == NV9X_BAR1_SIZE);
    assert(caps.bar1_scanout_off == NV9X_BAR1_SCANOUT_OFF);
    assert(caps.bar1_dos_off == NV9X_BAR1_DOS_OFF);
    assert(caps.bar1_flip_off == NV9X_BAR1_FLIP_OFF);
    assert(caps.bar1_lockable_off == NV9X_BAR1_LOCKABLE_OFF);
    assert(caps.bar1_uc_off == NV9X_BAR1_UC_OFF);

    /* RELOAD_CONFIG invokes config_load hook and bumps config_gen. */
    nv9x_config_init_defaults(&hw->next_cfg);
    hw->next_cfg.serial_log = 1u;
    hw->next_cfg.reported_vram_mb = 512u;
    hw->has_next_cfg = 1u;
    rc = nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_RELOAD_CONFIG,
                        NULL, 0u, &new_gen, (uint32_t)sizeof(new_gen), &bytes_ret);
    assert(rc == 0);
    assert(bytes_ret == sizeof(uint32_t));
    assert(new_gen == 2u);
    assert(dev.config_gen == 2u);
    assert(hw->config_load_calls == 1u);
    assert(dev.cfg.serial_log == 1u);
    assert(dev.cfg.reported_vram_mb == 512u);

    /* Wired BO_ALLOC / CHAN_CREATE / MODE_SET / DOS_STATE reject empty buffers with -EINVAL; later-task IOCTLs return -ENOSYS. */
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_BO_ALLOC,
                          NULL, 0u, NULL, 0u, &bytes_ret) == -EINVAL);
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_CHAN_CREATE,
                          NULL, 0u, NULL, 0u, &bytes_ret) == -EINVAL);
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_MODE_SET,
                          NULL, 0u, NULL, 0u, &bytes_ret) == -EINVAL);
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_DOS_STATE,
                          NULL, 0u, NULL, 0u, &bytes_ret) == -EINVAL);
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_GLIDE_DISPATCH,
                          NULL, 0u, NULL, 0u, &bytes_ret) == -ENOSYS);

    free(hw);
}

static void test_bar_sizing_disables_decode_and_restores_command(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    uint16_t cmd_after;
    int rc;

    /* Normal path: IO/MEM must be cleared during sizing writes and restored + BM set after. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    init_dev_default(&dev, hw);
    rc = nv9x_pci_claim_and_map(&dev);
    assert(rc == 0);
    assert(hw->bar_probe_writes == 4u);
    assert(hw->bar_probe_decode_active_writes == 0u);
    cmd_after = (uint16_t)(hw->ops.pci_read32(hw->ops.ctx, dev.pci_bus,
                                              dev.pci_dev, dev.pci_fn,
                                              NV9X_PCI_REG_COMMAND) & 0xFFFFu);
    assert((cmd_after & (NV9X_PCI_CMD_IO | NV9X_PCI_CMD_MEM |
                         NV9X_PCI_CMD_BUSMASTER)) ==
           (NV9X_PCI_CMD_IO | NV9X_PCI_CMD_MEM | NV9X_PCI_CMD_BUSMASTER));

    /* Error path (BAR1 >= 4 GB): IO/MEM cleared during probe and original command restored. */
    nv9x_mock_hw_init(hw, 0x2684u, 0xFC000000ULL, 0x200000000ULL,
                      0x10000000ULL, 0x600000000ULL);
    init_dev_default(&dev, hw);
    rc = nv9x_pci_claim_and_map(&dev);
    assert(rc == -ERANGE);
    assert(hw->bar_probe_writes == 4u);
    assert(hw->bar_probe_decode_active_writes == 0u);
    cmd_after = (uint16_t)(hw->ops.pci_read32(hw->ops.ctx, dev.pci_bus,
                                              dev.pci_dev, dev.pci_fn,
                                              NV9X_PCI_REG_COMMAND) & 0xFFFFu);
    assert(cmd_after == (NV9X_PCI_CMD_IO | NV9X_PCI_CMD_MEM));

    free(hw);
}

static void test_pat_pte_failure_disables_wc(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    uint64_t pat_before;

    /* Failure on 3rd call (BAR1 Flip WC partition) rolls back partitions 0..1 to UC BEFORE restoring PAT MSR. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    pat_before = hw->msr_pat;
    hw->pte_fail_on_call = 3u;
    hw->pte_fail_rc = -EIO;
    init_dev_default(&dev, hw);
    assert(nv9x_pci_claim_and_map(&dev) == 0);
    assert(nv9x_pat_enable_wc(&dev) == 0);
    assert(dev.pat_wc_active == 0u);
    assert(hw->pat_restore_calls == 1u);
    assert(hw->pte_last_uc_seq > 0u);
    assert(hw->pte_last_uc_seq < hw->pat_restore_seq);
    assert(hw->msr_pat == pat_before);
    assert(strstr(hw->log_buf, "WC disabled") != NULL);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x00000000ULL) == NV9X_MEM_TYPE_UC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x02000000ULL) == NV9X_MEM_TYPE_UC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x0FF00000ULL) == NV9X_MEM_TYPE_UC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar0_phys + 0x00000000ULL) == NV9X_MEM_TYPE_UC);

    /* Failure on 5th call (BAR1 UC tail) rolls back all 4 WC partitions individually BEFORE restoring PAT MSR. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    pat_before = hw->msr_pat;
    hw->pte_fail_on_call = 5u;
    hw->pte_fail_rc = -ENOMEM;
    init_dev_default(&dev, hw);
    assert(nv9x_pci_claim_and_map(&dev) == 0);
    assert(nv9x_pat_enable_wc(&dev) == 0);
    assert(dev.pat_wc_active == 0u);
    assert(hw->pat_restore_calls == 1u);
    assert(hw->pte_last_uc_seq > 0u);
    assert(hw->pte_last_uc_seq < hw->pat_restore_seq);
    assert(hw->msr_pat == pat_before);
    assert(strstr(hw->log_buf, "WC disabled") != NULL);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x00000000ULL) == NV9X_MEM_TYPE_UC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + 0x08000000ULL) == NV9X_MEM_TYPE_UC);

    /* Persistent rollback failure on a modified partition (call 5 = DOS UC rollback) must NOT restore orig_pat (WB). */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    hw->pte_fail_on_call = 3u;
    hw->pte_fail_on_call_2 = 5u;
    hw->pte_fail_rc = -EIO;
    init_dev_default(&dev, hw);
    assert(nv9x_pci_claim_and_map(&dev) == 0);
    assert(nv9x_pat_enable_wc(&dev) == 0);
    assert(dev.pat_wc_active == 0u);
    assert(hw->pat_restore_calls == 0u);
    assert(((hw->msr_pat >> 32) & 0xFFULL) == NV9X_MEM_TYPE_WC);
    assert(strstr(hw->log_buf, "rollback failed") != NULL);
    assert(strstr(hw->log_buf, "keeping IA32_PAT slot 4 as WC") != NULL);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + NV9X_BAR1_SCANOUT_OFF) == NV9X_MEM_TYPE_UC);
    assert(nv9x_mock_hw_query_mem_type(hw, dev.bar1_phys + NV9X_BAR1_DOS_OFF) == NV9X_MEM_TYPE_WC);

    /* Missing pte_set_mem_type callback must not falsely set pat_wc_active = 1. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    pat_before = hw->msr_pat;
    hw->ops.pte_set_mem_type = NULL;
    hw->has_mtrr = 0u;
    init_dev_default(&dev, hw);
    assert(nv9x_pci_claim_and_map(&dev) == 0);
    assert(nv9x_pat_enable_wc(&dev) == 0);
    assert(dev.pat_wc_active == 0u);
    assert(hw->msr_pat == pat_before);
    assert(strstr(hw->log_buf, "WC disabled") != NULL);

    free(hw);
}

static void test_vga_pal_snoop_fallback_logs_warning(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;

    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    hw->ops.pci_is_vga_enabled = NULL;
    init_dev_default(&dev, hw);
    assert(nv9x_pci_claim_and_map(&dev) == 0);
    assert(strstr(hw->log_buf, "VGA_PAL_SNOOP") != NULL);

    free(hw);
}

int main(void)
{
    test_bar_above_4gb_fails_closed();
    test_primary_vga_selection_ignores_secondary_gpu();
    test_bar_sizing_disables_decode_and_restores_command();
    test_pat_sets_slot4_wc_and_preserves_slots_0_to_3();
    test_pat_pte_failure_disables_wc();
    test_vga_pal_snoop_fallback_logs_warning();
    test_log_caps_at_256kb_and_mirrors_com1();
    test_bringup_stage_1_and_2_halt_cleanly();
    test_ioctl_get_caps_and_reload_config();
    printf("PASS: test_m1_pci_pat_bootstage\n");
    return 0;
}
