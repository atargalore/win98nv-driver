/* SPDX-License-Identifier: MIT */
#include "nv9x_mock_hw.h"

#include <stdlib.h>
#include <string.h>

static uint32_t mock_read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void mock_write_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static nv9x_mock_pci_dev_t *mock_find_pci(nv9x_mock_hw_t *hw,
                                          uint8_t bus, uint8_t dev, uint8_t fn)
{
    uint32_t i;
    for (i = 0u; i < hw->pci_count; ++i) {
        nv9x_mock_pci_dev_t *d = &hw->pci_devs[i];
        if (d->present != 0u && d->bus == bus && d->dev == dev && d->fn == fn) {
            return d;
        }
    }
    return NULL;
}

static int mock_pci_enum(void *ctx, uint32_t index,
                         uint8_t *out_bus, uint8_t *out_dev, uint8_t *out_fn)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    if (index >= hw->pci_count || hw->pci_devs[index].present == 0u) {
        return -ENOENT;
    }
    *out_bus = hw->pci_devs[index].bus;
    *out_dev = hw->pci_devs[index].dev;
    *out_fn = hw->pci_devs[index].fn;
    return 0;
}

static uint32_t mock_pci_read32(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn,
                                uint16_t offset)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    nv9x_mock_pci_dev_t *d;
    uint32_t b;

    if (offset > 252u || (offset & 3u) != 0u) {
        return 0xFFFFFFFFu;
    }
    d = mock_find_pci(hw, bus, dev, fn);
    if (d == NULL) {
        return 0xFFFFFFFFu;
    }

    for (b = 0u; b < 2u; ++b) {
        uint32_t reg = d->bar_reg_off[b];
        uint32_t type_bits = d->bar_is_64[b] ? 0x04u : 0x00u;
        if (d->bar_prefetch[b]) {
            type_bits |= 0x08u;
        }
        if (offset == reg && d->bar_sizing_lo[b] != 0u) {
            uint64_t mask = (d->bar_size[b] > 0ULL)
                                ? ~(d->bar_size[b] - 1ULL)
                                : 0ULL;
            return ((uint32_t)mask & ~0x0Fu) | type_bits;
        }
        if (d->bar_is_64[b] && offset == reg + 4u && d->bar_sizing_hi[b] != 0u) {
            uint64_t mask = (d->bar_size[b] > 0ULL)
                                ? ~(d->bar_size[b] - 1ULL)
                                : 0ULL;
            return (uint32_t)(mask >> 32);
        }
    }

    return mock_read_le32(&d->cfg[offset]);
}

static void mock_pci_write32(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn,
                             uint16_t offset, uint32_t val)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    nv9x_mock_pci_dev_t *d;
    uint32_t b;

    if (offset > 252u || (offset & 3u) != 0u) {
        return;
    }
    d = mock_find_pci(hw, bus, dev, fn);
    if (d == NULL) {
        return;
    }

    if (offset == NV9X_PCI_REG_COMMAND) {
        /* Preserve read-only Status upper 16 bits. */
        uint32_t cur = mock_read_le32(&d->cfg[offset]);
        mock_write_le32(&d->cfg[offset], (cur & 0xFFFF0000u) | (val & 0xFFFFu));
        return;
    }

    for (b = 0u; b < 2u; ++b) {
        uint32_t reg = d->bar_reg_off[b];
        if (offset == reg) {
            if (val == 0xFFFFFFFFu) {
                uint16_t cmd = (uint16_t)(mock_read_le32(&d->cfg[NV9X_PCI_REG_COMMAND]) & 0xFFFFu);
                hw->bar_probe_writes += 1u;
                if ((cmd & (NV9X_PCI_CMD_IO | NV9X_PCI_CMD_MEM)) != 0u) {
                    hw->bar_probe_decode_active_writes += 1u;
                }
                d->bar_sizing_lo[b] = 1u;
            } else {
                uint32_t type_bits = d->bar_is_64[b] ? 0x04u : 0x00u;
                if (d->bar_prefetch[b]) {
                    type_bits |= 0x08u;
                }
                d->bar_sizing_lo[b] = 0u;
                mock_write_le32(&d->cfg[offset], (val & ~0x0Fu) | type_bits);
                d->bar_base[b] = (d->bar_base[b] & 0xFFFFFFFF00000000ULL) |
                                 (uint64_t)(val & ~0x0Fu);
            }
            return;
        }
        if (d->bar_is_64[b] && offset == reg + 4u) {
            if (val == 0xFFFFFFFFu) {
                uint16_t cmd = (uint16_t)(mock_read_le32(&d->cfg[NV9X_PCI_REG_COMMAND]) & 0xFFFFu);
                hw->bar_probe_writes += 1u;
                if ((cmd & (NV9X_PCI_CMD_IO | NV9X_PCI_CMD_MEM)) != 0u) {
                    hw->bar_probe_decode_active_writes += 1u;
                }
                d->bar_sizing_hi[b] = 1u;
            } else {
                d->bar_sizing_hi[b] = 0u;
                mock_write_le32(&d->cfg[offset], val);
                d->bar_base[b] = (d->bar_base[b] & 0x00000000FFFFFFFFULL) |
                                 ((uint64_t)val << 32);
            }
            return;
        }
    }

    mock_write_le32(&d->cfg[offset], val);
}

static int mock_pci_is_vga_enabled(void *ctx, uint8_t bus, uint8_t dev, uint8_t fn)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    nv9x_mock_pci_dev_t *d = mock_find_pci(hw, bus, dev, fn);
    if (d == NULL) {
        return 0;
    }
    return (d->vga_enable != 0u) ? 1 : 0;
}

static void *mock_map_phys(void *ctx, uint64_t phys, uint32_t size,
                           uint32_t mem_type)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    uint32_t i;

    for (i = 0u; i < NV9X_MOCK_MAX_MAPS; ++i) {
        if (hw->maps[i].valid == 0u) {
            uint64_t lin = hw->next_lin_base;
            hw->next_lin_base += 0x10000000ULL;
            hw->maps[i].valid = 1u;
            hw->maps[i].phys = phys;
            hw->maps[i].lin = lin;
            hw->maps[i].size = size;
            hw->maps[i].mem_type = mem_type;
            return (void *)(uintptr_t)lin;
        }
    }
    return NULL;
}

static void mock_unmap_phys(void *ctx, void *lin, uint32_t size)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    uint64_t lin_addr = (uint64_t)(uintptr_t)lin;
    uint32_t i;

    (void)size;
    for (i = 0u; i < NV9X_MOCK_MAX_MAPS; ++i) {
        if (hw->maps[i].valid != 0u && hw->maps[i].lin == lin_addr) {
            hw->maps[i].valid = 0u;
            return;
        }
    }
}

static void mock_cpuid(void *ctx, uint32_t leaf, uint32_t subleaf,
                       uint32_t *eax, uint32_t *ebx,
                       uint32_t *ecx, uint32_t *edx)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    (void)subleaf;

    *eax = 0u;
    *ebx = 0u;
    *ecx = 0u;
    *edx = 0u;

    if (leaf == 1u) {
        *eax = 0x00000686u; /* Generic Pentium-class signature */
        if (hw->has_mtrr != 0u) {
            *edx |= NV9X_CPUID_FEAT_EDX_MTRR;
        }
        if (hw->has_pat != 0u) {
            *edx |= NV9X_CPUID_FEAT_EDX_PAT;
        }
    } else if (leaf == 0x80000000u) {
        *eax = 0x80000008u;
    } else if (leaf == 0x80000008u) {
        *eax = (uint32_t)hw->phys_addr_bits;
    }
}

static uint64_t mock_msr_read(void *ctx, uint32_t msr)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;

    if (msr == NV9X_MSR_IA32_PAT) {
        return hw->msr_pat;
    }
    if (msr == NV9X_MSR_IA32_MTRRCAP) {
        uint64_t cap = (uint64_t)(hw->mtrr_var_count & 0xFFu);
        if (hw->has_mtrr_wc != 0u) {
            cap |= NV9X_MTRRCAP_WC;
        }
        return cap;
    }
    if (msr == NV9X_MSR_IA32_MTRR_DEF_TYPE) {
        return hw->msr_mtrr_def_type;
    }
    if (msr >= NV9X_MSR_IA32_MTRR_PHYSBASE0 &&
        msr < NV9X_MSR_IA32_MTRR_PHYSBASE0 + (NV9X_MOCK_MAX_MTRRS * 2u)) {
        uint32_t off = msr - NV9X_MSR_IA32_MTRR_PHYSBASE0;
        if ((off & 1u) == 0u) {
            return hw->msr_mtrr_physbase[off / 2u];
        }
        return hw->msr_mtrr_physmask[off / 2u];
    }
    return 0ULL;
}

static void mock_msr_write(void *ctx, uint32_t msr, uint64_t val)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    hw->msr_write_count += 1u;

    if (msr == NV9X_MSR_IA32_PAT) {
        if (((val >> 32) & 0xFFULL) != NV9X_MEM_TYPE_WC) {
            hw->pat_restore_calls += 1u;
            hw->mock_seq += 1u;
            hw->pat_restore_seq = hw->mock_seq;
        }
        hw->msr_pat = val;
        return;
    }
    if (msr == NV9X_MSR_IA32_MTRR_DEF_TYPE) {
        hw->msr_mtrr_def_type = val;
        return;
    }
    if (msr >= NV9X_MSR_IA32_MTRR_PHYSBASE0 &&
        msr < NV9X_MSR_IA32_MTRR_PHYSBASE0 + (NV9X_MOCK_MAX_MTRRS * 2u)) {
        uint32_t off = msr - NV9X_MSR_IA32_MTRR_PHYSBASE0;
        if ((off & 1u) == 0u) {
            hw->msr_mtrr_physbase[off / 2u] = val;
        } else {
            hw->msr_mtrr_physmask[off / 2u] = val;
        }
    }
}

static int mock_pte_set_mem_type(void *ctx, void *lin_base, uint32_t size,
                                 uint32_t mem_type)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    uint64_t lin = (uint64_t)(uintptr_t)lin_base;
    uint64_t phys = 0ULL;
    uint32_t i;

    hw->pte_call_count += 1u;
    if ((hw->pte_fail_on_call != 0u && hw->pte_call_count == hw->pte_fail_on_call) ||
        (hw->pte_fail_on_call_2 != 0u && hw->pte_call_count == hw->pte_fail_on_call_2)) {
        return (hw->pte_fail_rc != 0) ? hw->pte_fail_rc : -EIO;
    }

    for (i = 0u; i < NV9X_MOCK_MAX_MAPS; ++i) {
        if (hw->maps[i].valid != 0u &&
            lin >= hw->maps[i].lin &&
            lin < hw->maps[i].lin + (uint64_t)hw->maps[i].size) {
            phys = hw->maps[i].phys + (lin - hw->maps[i].lin);
            break;
        }
    }

    if (hw->pte_range_count >= NV9X_MOCK_MAX_PTE_RANGES) {
        return -ENOMEM;
    }
    hw->pte_ranges[hw->pte_range_count].valid = 1u;
    hw->pte_ranges[hw->pte_range_count].lin = lin;
    hw->pte_ranges[hw->pte_range_count].phys = phys;
    hw->pte_ranges[hw->pte_range_count].size = size;
    hw->pte_ranges[hw->pte_range_count].mem_type = mem_type;
    hw->pte_range_count += 1u;
    if (mem_type == NV9X_MEM_TYPE_UC) {
        hw->mock_seq += 1u;
        hw->pte_last_uc_seq = hw->mock_seq;
    }
    return 0;
}

static void *mock_alloc_page_4k(void *ctx, uint64_t *out_phys)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    void *page = calloc(1u, 4096u);
    if (page == NULL) {
        return NULL;
    }
    if (out_phys != NULL) {
        *out_phys = hw->next_page_phys;
    }
    hw->next_page_phys += 4096ULL;
    hw->live_staging_pages += 1u;
    hw->total_page_allocs += 1u;
    return page;
}

static void mock_free_page_4k(void *ctx, void *lin, uint64_t phys)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    (void)phys;
    if (lin != NULL) {
        free(lin);
        if (hw->live_staging_pages > 0u) {
            hw->live_staging_pages -= 1u;
        }
        hw->total_page_frees += 1u;
    }
}

static void *mock_alloc_contig(void *ctx, uint32_t bytes, uint64_t *out_phys)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    hw->contig_alloc_calls += 1u;
    (void)bytes;
    if (out_phys != NULL) {
        *out_phys = 0ULL;
    }
    return NULL;
}

static int mock_r0_open(void *ctx, const char *path, void **out_handle)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    uint32_t i;

    hw->r0_open_calls += 1u;
    if (hw->r0_open_hook != NULL) {
        return hw->r0_open_hook(hw, path, out_handle);
    }
    if (path == NULL || out_handle == NULL) {
        return -EINVAL;
    }
    for (i = 0u; i < NV9X_MOCK_MAX_FILES; ++i) {
        if (hw->files[i].in_use != 0u && hw->files[i].path != NULL &&
            strcmp(hw->files[i].path, path) == 0) {
            *out_handle = &hw->files[i];
            return 0;
        }
    }
    return -ENOENT;
}

static int mock_r0_read(void *ctx, void *handle, uint64_t offset,
                        void *buf, uint32_t len, uint32_t *out_read)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    nv9x_mock_file_t *f;
    uint64_t avail;
    uint32_t to_copy;

    hw->r0_read_calls += 1u;
    if (hw->r0_read_hook != NULL) {
        return hw->r0_read_hook(hw, handle, offset, buf, len, out_read);
    }
    f = (nv9x_mock_file_t *)handle;
    if (f == NULL || buf == NULL || out_read == NULL) {
        return -EINVAL;
    }
    if (offset >= f->size) {
        *out_read = 0u;
        return 0;
    }
    avail = f->size - offset;
    to_copy = (avail < (uint64_t)len) ? (uint32_t)avail : len;
    memcpy(buf, f->data + offset, to_copy);
    *out_read = to_copy;
    return 0;
}

static void mock_r0_close(void *ctx, void *handle)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    hw->r0_close_calls += 1u;
    if (hw->r0_close_hook != NULL) {
        hw->r0_close_hook(hw, handle);
    }
}

static void mock_record_mmio(nv9x_mock_hw_t *hw, uint32_t offset,
                             uint32_t value, uint8_t is_write)
{
    uint32_t idx = hw->mmio_log_count % NV9X_MOCK_MMIO_LOG_CAP;
    hw->mmio_log[idx].offset = offset;
    hw->mmio_log[idx].value = value;
    hw->mmio_log[idx].is_write = is_write;
    hw->mmio_log_count += 1u;
}

static uint32_t mock_mmio_read32(void *ctx, void *bar0_lin, uint32_t offset)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    uint32_t val = 0u;
    int handled = 0;

    (void)bar0_lin;
    hw->mmio_read_count += 1u;

    if (hw->mmio_read_hook != NULL) {
        val = hw->mmio_read_hook(hw, offset, &handled);
    }
    if (!handled) {
        if (offset == NV9X_PMC_BOOT_0) {
            val = hw->pmc_boot_0;
        } else if (offset == NV9X_PMC_BOOT_42) {
            val = hw->pmc_boot_42;
        }
    }
    mock_record_mmio(hw, offset, val, 0u);
    return val;
}

static void mock_mmio_write32(void *ctx, void *bar0_lin,
                              uint32_t offset, uint32_t val)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    (void)bar0_lin;
    hw->mmio_write_count += 1u;
    mock_record_mmio(hw, offset, val, 1u);
    if (hw->mmio_write_hook != NULL) {
        (void)hw->mmio_write_hook(hw, offset, val);
    }
}

static void mock_log_emit(void *ctx, const char *data, uint32_t len)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    uint32_t avail;
    uint32_t copy_len;

    hw->log_total_emitted += len;
    if (hw->log_len < NV9X_MOCK_LOG_BUF_CAP) {
        avail = NV9X_MOCK_LOG_BUF_CAP - hw->log_len;
        copy_len = (len < avail) ? len : avail;
        memcpy(hw->log_buf + hw->log_len, data, copy_len);
        hw->log_len += copy_len;
        hw->log_buf[hw->log_len] = '\0';
    }
}

static void mock_serial_putc(void *ctx, uint16_t port, uint8_t ch)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    if (port != NV9X_COM1_PORT) {
        hw->com1_port_mismatch += 1u;
    }
    hw->com1_total_emitted += 1u;
    if (hw->com1_len < NV9X_MOCK_COM1_BUF_CAP) {
        hw->com1_buf[hw->com1_len++] = (char)ch;
        hw->com1_buf[hw->com1_len] = '\0';
    }
}

static uint64_t mock_now_ms(void *ctx)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    uint64_t t = hw->clock_ms;
    hw->clock_ms += hw->clock_step_ms;
    return t;
}

static int mock_vdd_register(void *ctx, void *vdd_callbacks)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    (void)vdd_callbacks;
    hw->vdd_register_calls += 1u;
    return 0;
}

static int mock_irq_hook(void *ctx, uint8_t irq_line,
                         int (*handler)(void *dev), void *dev)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    (void)irq_line;
    (void)handler;
    (void)dev;
    hw->irq_hook_calls += 1u;
    return 0;
}

static void mock_irq_unhook(void *ctx, uint8_t irq_line)
{
    (void)ctx;
    (void)irq_line;
}

static int mock_real_vbios_int10(void *ctx, nv9x_x86_regs_t *regs)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    (void)regs;
    hw->real_vbios_calls += 1u;
    return 0;
}

static int mock_config_load(void *ctx, nv9x_config_t *cfg)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    hw->config_load_calls += 1u;
    if (hw->has_next_cfg != 0u && cfg != NULL) {
        *cfg = hw->next_cfg;
    }
    return 0;
}

int nv9x_mock_hw_add_pci_dev(nv9x_mock_hw_t *hw,
                             uint8_t bus, uint8_t dev, uint8_t fn,
                             uint16_t vendor, uint16_t device,
                             uint32_t class_rev, uint16_t command,
                             uint8_t vga_enable,
                             uint64_t bar0, uint64_t bar0_size,
                             uint64_t bar1, uint64_t bar1_size)
{
    nv9x_mock_pci_dev_t *d;
    uint32_t reg;

    if (hw == NULL || hw->pci_count >= NV9X_MOCK_MAX_PCI_DEVS) {
        return -ENOMEM;
    }
    d = &hw->pci_devs[hw->pci_count++];
    memset(d, 0, sizeof(*d));
    d->present = 1u;
    d->bus = bus;
    d->dev = dev;
    d->fn = fn;
    d->vga_enable = vga_enable;
    d->irq_line = 11u;

    mock_write_le32(&d->cfg[NV9X_PCI_REG_VENDOR_ID],
                    (uint32_t)vendor | ((uint32_t)device << 16));
    mock_write_le32(&d->cfg[NV9X_PCI_REG_COMMAND], (uint32_t)command);
    mock_write_le32(&d->cfg[NV9X_PCI_REG_CLASS_REV], class_rev);
    mock_write_le32(&d->cfg[NV9X_PCI_REG_HEADER_TYPE], 0u);
    mock_write_le32(&d->cfg[NV9X_PCI_REG_IRQ_LINE], (uint32_t)d->irq_line);

    /* Model 64-bit BAR0 (0x10..0x17) and 64-bit prefetchable BAR1 (0x18..0x1F). */
    reg = NV9X_PCI_REG_BAR0;
    d->bar_reg_off[0] = reg;
    d->bar_base[0] = bar0;
    d->bar_size[0] = bar0_size;
    d->bar_is_64[0] = 1u;
    d->bar_prefetch[0] = 0u;
    mock_write_le32(&d->cfg[reg], ((uint32_t)(bar0 & 0xFFFFFFFFULL) & ~0x0Fu) | 0x04u);
    mock_write_le32(&d->cfg[reg + 4u], (uint32_t)(bar0 >> 32));
    reg += 8u;

    d->bar_reg_off[1] = reg;
    d->bar_base[1] = bar1;
    d->bar_size[1] = bar1_size;
    d->bar_is_64[1] = 1u;
    d->bar_prefetch[1] = 1u;
    mock_write_le32(&d->cfg[reg], ((uint32_t)(bar1 & 0xFFFFFFFFULL) & ~0x0Fu) | 0x0Cu);
    mock_write_le32(&d->cfg[reg + 4u], (uint32_t)(bar1 >> 32));

    return 0;
}

void nv9x_mock_hw_init(nv9x_mock_hw_t *hw, uint16_t pci_dev_id,
                       uint64_t bar0, uint64_t bar1,
                       uint64_t bar1_size, uint64_t vram_bytes)
{
    const nv9x_gpu_desc_t *desc;

    memset(hw, 0, sizeof(*hw));

    hw->ops.ctx = hw;
    hw->ops.pci_enum = mock_pci_enum;
    hw->ops.pci_read32 = mock_pci_read32;
    hw->ops.pci_write32 = mock_pci_write32;
    hw->ops.pci_bar_base = NULL; /* Exercise real 64-bit PCI BAR config decoding. */
    hw->ops.pci_bar_size = NULL; /* Exercise real 0xFFFFFFFF BAR sizing probes. */
    hw->ops.pci_is_vga_enabled = mock_pci_is_vga_enabled;
    hw->ops.map_phys = mock_map_phys;
    hw->ops.unmap_phys = mock_unmap_phys;
    hw->ops.cpuid = mock_cpuid;
    hw->ops.msr_read = mock_msr_read;
    hw->ops.msr_write = mock_msr_write;
    hw->ops.pte_set_mem_type = mock_pte_set_mem_type;
    hw->ops.alloc_page_4k = mock_alloc_page_4k;
    hw->ops.free_page_4k = mock_free_page_4k;
    hw->ops.alloc_contig = mock_alloc_contig;
    hw->ops.r0_open = mock_r0_open;
    hw->ops.r0_read = mock_r0_read;
    hw->ops.r0_close = mock_r0_close;
    hw->ops.mmio_read32 = mock_mmio_read32;
    hw->ops.mmio_write32 = mock_mmio_write32;
    hw->ops.log_emit = mock_log_emit;
    hw->ops.serial_putc = mock_serial_putc;
    hw->ops.now_ms = mock_now_ms;
    hw->ops.vdd_register = mock_vdd_register;
    hw->ops.irq_hook = mock_irq_hook;
    hw->ops.irq_unhook = mock_irq_unhook;
    hw->ops.real_vbios_int10 = mock_real_vbios_int10;
    hw->ops.config_load = mock_config_load;

    hw->vram_bytes = vram_bytes;
    desc = nv9x_lookup_pci_id(NV9X_PCI_VENDOR_NVIDIA, pci_dev_id);
    if (desc != NULL && desc->is_ada != 0u) {
        hw->pmc_boot_0 = 0x192000A1u;
        hw->pmc_boot_42 = 0x192000A1u;
    } else {
        hw->pmc_boot_0 = 0x172000A1u;
        hw->pmc_boot_42 = 0x172000A1u;
    }

    hw->has_pat = 1u;
    hw->has_mtrr = 1u;
    hw->has_mtrr_wc = 1u;
    hw->mtrr_var_count = 8u;
    hw->phys_addr_bits = 39u;
    /* Standard x86 reset IA32_CR_PAT: WB, WT, UC-, UC, WB, WT, UC-, UC. */
    hw->msr_pat = 0x0007040600070406ULL;
    hw->msr_mtrr_def_type = NV9X_MTRR_DEF_TYPE_ENABLE | NV9X_MEM_TYPE_WB;

    hw->next_lin_base = 0xD0000000ULL;
    hw->next_page_phys = 0x02000000ULL;

    (void)nv9x_mock_hw_add_pci_dev(hw, 1u, 0u, 0u,
                                   NV9X_PCI_VENDOR_NVIDIA, pci_dev_id,
                                   0x030000A1u,
                                   NV9X_PCI_CMD_IO | NV9X_PCI_CMD_MEM,
                                   1u,
                                   bar0, NV9X_BAR0_SIZE,
                                   bar1, bar1_size);
}

uint32_t nv9x_mock_hw_query_mem_type(const nv9x_mock_hw_t *hw,
                                     uint64_t phys_addr)
{
    uint32_t i;
    uint32_t found = 0u;
    uint32_t mtrr_type = NV9X_MEM_TYPE_WB;
    uint64_t phys_mask = (1ULL << hw->phys_addr_bits) - 1ULL;

    /* Check explicit PTE overrides from most recent to oldest. */
    for (i = hw->pte_range_count; i > 0u; --i) {
        const nv9x_mock_pte_range_t *r = &hw->pte_ranges[i - 1u];
        if (r->valid != 0u &&
            phys_addr >= r->phys &&
            phys_addr < r->phys + (uint64_t)r->size) {
            return r->mem_type;
        }
    }

    /* Check active variable MTRRs (x86 precedence: UC overrides WC overrides WB). */
    if ((hw->msr_mtrr_def_type & NV9X_MTRR_DEF_TYPE_ENABLE) != 0ULL) {
        for (i = 0u; i < hw->mtrr_var_count && i < NV9X_MOCK_MAX_MTRRS; ++i) {
            uint64_t m = hw->msr_mtrr_physmask[i];
            uint64_t b = hw->msr_mtrr_physbase[i];
            uint64_t range_mask;
            uint64_t base_addr;
            uint32_t t;
            if ((m & NV9X_MTRR_PHYSMASK_VALID) == 0ULL) {
                continue;
            }
            range_mask = m & phys_mask & ~0xFFFULL;
            base_addr = b & phys_mask & ~0xFFFULL;
            if ((phys_addr & range_mask) == (base_addr & range_mask)) {
                t = (uint32_t)(b & 0xFFULL);
                if (!found) {
                    mtrr_type = t;
                    found = 1u;
                } else if (t == NV9X_MEM_TYPE_UC) {
                    mtrr_type = NV9X_MEM_TYPE_UC;
                } else if (t == NV9X_MEM_TYPE_WC && mtrr_type != NV9X_MEM_TYPE_UC) {
                    mtrr_type = NV9X_MEM_TYPE_WC;
                }
            }
        }
        if (found) {
            return mtrr_type;
        }
    }

    for (i = 0u; i < NV9X_MOCK_MAX_MAPS; ++i) {
        if (hw->maps[i].valid != 0u &&
            phys_addr >= hw->maps[i].phys &&
            phys_addr < hw->maps[i].phys + (uint64_t)hw->maps[i].size) {
            return hw->maps[i].mem_type;
        }
    }
    return NV9X_MEM_TYPE_UC;
}

int nv9x_mock_hw_register_file(nv9x_mock_hw_t *hw, const char *path,
                               const uint8_t *data, uint64_t size)
{
    uint32_t i;
    if (hw == NULL || path == NULL) {
        return -EINVAL;
    }
    for (i = 0u; i < NV9X_MOCK_MAX_FILES; ++i) {
        if (hw->files[i].in_use == 0u) {
            hw->files[i].in_use = 1u;
            hw->files[i].path = path;
            hw->files[i].data = data;
            hw->files[i].size = size;
            return 0;
        }
    }
    return -ENOMEM;
}
