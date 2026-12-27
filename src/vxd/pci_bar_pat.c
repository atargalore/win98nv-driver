/* SPDX-License-Identifier: MIT */
/*
 * Ring-0 PCI primary VGA selection, < 4 GB BAR0/BAR1 guard, PAT/MTRR WC setup,
 * and bounded 256 KB boot logger (+ COM1 0x3F8 mirror).
 *
 * Strictly integer-only (zero floating-point ops) and small stack frames
 * (<= 512 bytes) for Win98 SE Ring-0 safety.
 */

#include "vxd_platform.h"

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

typedef struct nv9x_fmt_buf {
    char    *data;
    uint32_t cap;
    uint32_t len;
} nv9x_fmt_buf_t;

static void nv9x_fmt_putc(nv9x_fmt_buf_t *b, char ch)
{
    if (b->len < b->cap) {
        b->data[b->len++] = ch;
    }
}

static void nv9x_fmt_puts(nv9x_fmt_buf_t *b, const char *s)
{
    if (s == NULL) {
        s = "(null)";
    }
    while (*s != '\0' && b->len < b->cap) {
        b->data[b->len++] = *s++;
    }
}

static void nv9x_fmt_u64(nv9x_fmt_buf_t *b, uint64_t val, uint32_t base,
                         int upper, uint32_t width, char pad)
{
    static const char hex_lo[] = "0123456789abcdef";
    static const char hex_hi[] = "0123456789ABCDEF";
    const char *digits = upper ? hex_hi : hex_lo;
    char tmp[24];
    uint32_t n = 0u;
    uint32_t i;

    if (val == 0u) {
        tmp[n++] = '0';
    } else {
        while (val != 0u && n < (uint32_t)sizeof(tmp)) {
            tmp[n++] = digits[(uint32_t)(val % (uint64_t)base)];
            val /= (uint64_t)base;
        }
    }
    while (n < width && n < (uint32_t)sizeof(tmp)) {
        tmp[n++] = pad;
    }
    for (i = n; i > 0u; --i) {
        nv9x_fmt_putc(b, tmp[i - 1u]);
    }
}

static void nv9x_fmt_vprintf(nv9x_fmt_buf_t *b, const char *fmt, va_list ap)
{
    const char *p = fmt;

    while (*p != '\0' && b->len < b->cap) {
        char pad = ' ';
        uint32_t width = 0u;
        int len_mod = 0; /* 0 = int, 1 = long, 2 = long long */

        if (*p != '%') {
            nv9x_fmt_putc(b, *p++);
            continue;
        }
        ++p;
        if (*p == '\0') {
            break;
        }
        if (*p == '%') {
            nv9x_fmt_putc(b, '%');
            ++p;
            continue;
        }
        if (*p == '0') {
            pad = '0';
            ++p;
        }
        while (*p >= '0' && *p <= '9') {
            width = width * 10u + (uint32_t)(*p - '0');
            ++p;
        }
        if (*p == 'l') {
            len_mod = 1;
            ++p;
            if (*p == 'l') {
                len_mod = 2;
                ++p;
            }
        }
        if (*p == '\0') {
            break;
        }

        switch (*p) {
        case 'c':
            nv9x_fmt_putc(b, (char)va_arg(ap, int));
            break;
        case 's':
            nv9x_fmt_puts(b, va_arg(ap, const char *));
            break;
        case 'd':
        case 'i': {
            int64_t sv;
            uint64_t mag;
            if (len_mod == 2) {
                sv = (int64_t)va_arg(ap, long long);
            } else if (len_mod == 1) {
                sv = (int64_t)va_arg(ap, long);
            } else {
                sv = (int64_t)va_arg(ap, int);
            }
            if (sv < 0) {
                nv9x_fmt_putc(b, '-');
                mag = (uint64_t)(-(sv + 1)) + 1ULL;
                if (width > 0u) {
                    --width;
                }
            } else {
                mag = (uint64_t)sv;
            }
            nv9x_fmt_u64(b, mag, 10u, 0, width, pad);
            break;
        }
        case 'u': {
            uint64_t uv;
            if (len_mod == 2) {
                uv = (uint64_t)va_arg(ap, unsigned long long);
            } else if (len_mod == 1) {
                uv = (uint64_t)va_arg(ap, unsigned long);
            } else {
                uv = (uint64_t)va_arg(ap, unsigned int);
            }
            nv9x_fmt_u64(b, uv, 10u, 0, width, pad);
            break;
        }
        case 'x':
        case 'X': {
            uint64_t xv;
            if (len_mod == 2) {
                xv = (uint64_t)va_arg(ap, unsigned long long);
            } else if (len_mod == 1) {
                xv = (uint64_t)va_arg(ap, unsigned long);
            } else {
                xv = (uint64_t)va_arg(ap, unsigned int);
            }
            nv9x_fmt_u64(b, xv, 16u, (*p == 'X'), width, pad);
            break;
        }
        case 'p': {
            uintptr_t pv = (uintptr_t)va_arg(ap, void *);
            nv9x_fmt_puts(b, "0x");
            nv9x_fmt_u64(b, (uint64_t)pv, 16u, 1,
                         (uint32_t)(sizeof(uintptr_t) * 2u), '0');
            break;
        }
        default:
            nv9x_fmt_putc(b, '%');
            nv9x_fmt_putc(b, *p);
            break;
        }
        ++p;
    }
}

int nv9x_log_write(nv9x_device_t *dev, const char *stage, const char *fmt, ...)
{
    nv9x_fmt_buf_t b;
    va_list ap;
    uint64_t ts_ms = 0ULL;
    uint32_t remaining;
    uint32_t emit_len;
    uint32_t i;

    if (dev == NULL || fmt == NULL) {
        return -EINVAL;
    }
    if (dev->log_bytes_written >= NV9X_BOOT_LOG_MAX_BYTES) {
        dev->log_truncated = 1u;
        return 0;
    }
    if (dev->ops != NULL && dev->ops->now_ms != NULL) {
        ts_ms = dev->ops->now_ms(dev->ops->ctx);
    }

    b.data = dev->log_scratch;
    /* Reserve 2 bytes for trailing CRLF so every line terminates cleanly. */
    b.cap = (uint32_t)(sizeof(dev->log_scratch) - 2u);
    b.len = 0u;

    nv9x_fmt_putc(&b, '[');
    nv9x_fmt_u64(&b, ts_ms, 10u, 0, 8u, '0');
    nv9x_fmt_puts(&b, "] [");
    nv9x_fmt_puts(&b, (stage != NULL) ? stage : "NV9X");
    nv9x_fmt_puts(&b, "] ");

    va_start(ap, fmt);
    nv9x_fmt_vprintf(&b, fmt, ap);
    va_end(ap);

    b.data[b.len++] = '\r';
    b.data[b.len++] = '\n';

    remaining = NV9X_BOOT_LOG_MAX_BYTES - dev->log_bytes_written;
    emit_len = b.len;
    if (emit_len > remaining) {
        emit_len = remaining;
        dev->log_truncated = 1u;
    }

    if (emit_len > 0u) {
        if (dev->ops != NULL && dev->ops->log_emit != NULL) {
            dev->ops->log_emit(dev->ops->ctx, b.data, emit_len);
        }
        if (dev->cfg.serial_log != 0u &&
            dev->ops != NULL && dev->ops->serial_putc != NULL) {
            for (i = 0u; i < emit_len; ++i) {
                dev->ops->serial_putc(dev->ops->ctx, NV9X_COM1_PORT,
                                      (uint8_t)b.data[i]);
            }
        }
        dev->log_bytes_written += emit_len;
        if (dev->log_bytes_written >= NV9X_BOOT_LOG_MAX_BYTES) {
            dev->log_truncated = 1u;
        }
    }

    return (int)emit_len;
}

typedef struct nv9x_pci_candidate {
    uint8_t                bus;
    uint8_t                dev;
    uint8_t                fn;
    uint8_t                priority;
    uint16_t               vendor;
    uint16_t               device;
    uint16_t               command;
    const nv9x_gpu_desc_t *desc;
} nv9x_pci_candidate_t;

static void nv9x_pci_consider(const nv9x_vxd_ops_t *ops,
                              uint8_t bus, uint8_t dev, uint8_t fn,
                              nv9x_pci_candidate_t *best)
{
    uint32_t id_reg;
    uint16_t vendor;
    uint16_t device;
    uint32_t class_reg;
    uint8_t base_class;
    uint8_t sub_class;
    uint16_t cmd;
    const nv9x_gpu_desc_t *desc;
    int io_mem_ok;
    int vga_ok;
    uint8_t prio = 0u;

    id_reg = ops->pci_read32(ops->ctx, bus, dev, fn, NV9X_PCI_REG_VENDOR_ID);
    vendor = (uint16_t)(id_reg & 0xFFFFu);
    if (vendor == 0xFFFFu || vendor != NV9X_PCI_VENDOR_NVIDIA) {
        return;
    }
    device = (uint16_t)((id_reg >> 16) & 0xFFFFu);
    desc = nv9x_lookup_pci_id(vendor, device);
    if (desc == NULL) {
        return;
    }

    class_reg = ops->pci_read32(ops->ctx, bus, dev, fn, NV9X_PCI_REG_CLASS_REV);
    base_class = (uint8_t)((class_reg >> 24) & 0xFFu);
    sub_class = (uint8_t)((class_reg >> 16) & 0xFFu);
    if (base_class != NV9X_PCI_CLASS_DISPLAY) {
        return;
    }

    cmd = (uint16_t)(ops->pci_read32(ops->ctx, bus, dev, fn,
                                     NV9X_PCI_REG_COMMAND) & 0xFFFFu);
    io_mem_ok = ((cmd & (NV9X_PCI_CMD_IO | NV9X_PCI_CMD_MEM)) ==
                 (NV9X_PCI_CMD_IO | NV9X_PCI_CMD_MEM));
    if (!io_mem_ok) {
        return;
    }

    if (ops->pci_is_vga_enabled != NULL) {
        vga_ok = (ops->pci_is_vga_enabled(ops->ctx, bus, dev, fn) != 0);
    } else {
        /*
         * Legacy fallback heuristic only: PCI Command bit 5 is VGA Palette
         * Snoop, NOT PCI-to-PCI bridge VGA Enable (Bridge Control 0x3E bit 3).
         * Production Win98 SE VxD must implement ops->pci_is_vga_enabled via
         * ConfigMg / bridge VGA Enable.
         */
        vga_ok = ((cmd & NV9X_PCI_CMD_VGA_PAL_SNOOP) != 0u);
    }

    if (sub_class == NV9X_PCI_SUBCLASS_VGA && vga_ok) {
        prio = 3u;
    } else if (sub_class == NV9X_PCI_SUBCLASS_VGA) {
        prio = 2u;
    } else {
        prio = 1u;
    }

    if (prio > best->priority) {
        best->bus = bus;
        best->dev = dev;
        best->fn = fn;
        best->priority = prio;
        best->vendor = vendor;
        best->device = device;
        best->command = cmd;
        best->desc = desc;
    }
}

static int nv9x_pci_find_primary(const nv9x_vxd_ops_t *ops,
                                 nv9x_pci_candidate_t *out)
{
    uint32_t idx;
    uint8_t bus;
    uint8_t dev;
    uint8_t fn;

    out->bus = 0u;
    out->dev = 0u;
    out->fn = 0u;
    out->priority = 0u;
    out->vendor = 0u;
    out->device = 0u;
    out->command = 0u;
    out->desc = NULL;

    if (ops->pci_enum != NULL) {
        for (idx = 0u; idx < 256u; ++idx) {
            if (ops->pci_enum(ops->ctx, idx, &bus, &dev, &fn) != 0) {
                break;
            }
            nv9x_pci_consider(ops, bus, dev, fn, out);
        }
    } else {
        for (bus = 0u; bus < 16u; ++bus) {
            for (dev = 0u; dev < 32u; ++dev) {
                uint32_t id0 = ops->pci_read32(ops->ctx, bus, dev, 0u,
                                               NV9X_PCI_REG_VENDOR_ID);
                uint32_t hdr;
                uint8_t max_fn;
                if ((id0 & 0xFFFFu) == 0xFFFFu) {
                    continue;
                }
                hdr = ops->pci_read32(ops->ctx, bus, dev, 0u,
                                      NV9X_PCI_REG_HEADER_TYPE);
                max_fn = (((hdr >> 16) & 0x80u) != 0u) ? 8u : 1u;
                for (fn = 0u; fn < max_fn; ++fn) {
                    nv9x_pci_consider(ops, bus, dev, fn, out);
                }
            }
        }
    }

    return (out->priority > 0u) ? 0 : -ENODEV;
}

static int nv9x_pci_probe_bar(const nv9x_vxd_ops_t *ops,
                              uint8_t bus, uint8_t dev, uint8_t fn,
                              uint32_t bar_index, uint16_t reg_off,
                              uint16_t *next_reg_off,
                              uint64_t *out_base, uint64_t *out_size)
{
    uint32_t orig_lo;
    uint32_t orig_hi = 0u;
    uint32_t mask_lo;
    uint32_t mask_hi = 0xFFFFFFFFu;
    int is_64;
    uint64_t base;
    uint64_t size = 0ULL;

    orig_lo = ops->pci_read32(ops->ctx, bus, dev, fn, reg_off);
    if ((orig_lo & 0x01u) != 0u) {
        return -EINVAL; /* I/O BAR, not memory BAR */
    }
    is_64 = ((orig_lo & 0x06u) == 0x04u);
    if (is_64) {
        orig_hi = ops->pci_read32(ops->ctx, bus, dev, fn,
                                  (uint16_t)(reg_off + 4u));
        *next_reg_off = (uint16_t)(reg_off + 8u);
    } else {
        *next_reg_off = (uint16_t)(reg_off + 4u);
    }

    if (ops->pci_bar_base != NULL) {
        base = ops->pci_bar_base(ops->ctx, bus, dev, fn, bar_index);
    } else {
        base = (uint64_t)(orig_lo & ~0x0Fu);
        if (is_64) {
            base |= ((uint64_t)orig_hi << 32);
        }
    }

    if (ops->pci_bar_size != NULL) {
        size = ops->pci_bar_size(ops->ctx, bus, dev, fn, bar_index);
    } else {
        uint16_t saved_cmd = (uint16_t)(ops->pci_read32(ops->ctx, bus, dev, fn,
                                                        NV9X_PCI_REG_COMMAND) &
                                        0xFFFFu);
        uint16_t probe_cmd = (uint16_t)(saved_cmd &
                                        (uint16_t)~(NV9X_PCI_CMD_IO |
                                                    NV9X_PCI_CMD_MEM));
        if (probe_cmd != saved_cmd) {
            ops->pci_write32(ops->ctx, bus, dev, fn,
                             NV9X_PCI_REG_COMMAND, (uint32_t)probe_cmd);
        }

        ops->pci_write32(ops->ctx, bus, dev, fn, reg_off, 0xFFFFFFFFu);
        mask_lo = ops->pci_read32(ops->ctx, bus, dev, fn, reg_off);
        ops->pci_write32(ops->ctx, bus, dev, fn, reg_off, orig_lo);

        if (is_64) {
            ops->pci_write32(ops->ctx, bus, dev, fn,
                             (uint16_t)(reg_off + 4u), 0xFFFFFFFFu);
            mask_hi = ops->pci_read32(ops->ctx, bus, dev, fn,
                                      (uint16_t)(reg_off + 4u));
            ops->pci_write32(ops->ctx, bus, dev, fn,
                             (uint16_t)(reg_off + 4u), orig_hi);
            {
                uint64_t m64 = ((uint64_t)mask_hi << 32) |
                               (uint64_t)(mask_lo & ~0x0Fu);
                if (m64 != 0ULL) {
                    size = (~m64) + 1ULL;
                }
            }
        } else {
            uint32_t m32 = mask_lo & ~0x0Fu;
            if (m32 != 0u) {
                size = (uint64_t)((uint32_t)(~m32) + 1u);
            }
        }

        if (probe_cmd != saved_cmd) {
            ops->pci_write32(ops->ctx, bus, dev, fn,
                             NV9X_PCI_REG_COMMAND, (uint32_t)saved_cmd);
        }
    }

    *out_base = base;
    *out_size = size;
    return 0;
}

static int nv9x_bar_range_above_4gb(uint64_t base, uint64_t size)
{
    if ((base >> 32) != 0ULL) {
        return 1;
    }
    if (size > 0ULL) {
        if ((size - 1ULL) > 0xFFFFFFFFULL) {
            return 1;
        }
        if (base > (0xFFFFFFFFULL - (size - 1ULL))) {
            return 1;
        }
    }
    return 0;
}

int nv9x_pci_claim_and_map(nv9x_device_t *dev)
{
    const nv9x_vxd_ops_t *ops;
    nv9x_pci_candidate_t cand;
    uint16_t next_bar = NV9X_PCI_REG_BAR0;
    uint64_t bar0_phys = 0ULL;
    uint64_t bar0_size = 0ULL;
    uint64_t bar1_phys = 0ULL;
    uint64_t bar1_size = 0ULL;
    uint16_t new_cmd;
    void *bar0_lin;
    void *bar1_lin;
    int rc;

    if (dev == NULL || dev->ops == NULL ||
        dev->ops->pci_read32 == NULL || dev->ops->pci_write32 == NULL ||
        dev->ops->map_phys == NULL) {
        return -EINVAL;
    }
    ops = dev->ops;

    if (ops->pci_is_vga_enabled == NULL) {
        (void)nv9x_log_write(dev, "PCI",
                             "WARNING: pci_is_vga_enabled unset; using legacy VGA_PAL_SNOOP heuristic");
    }

    rc = nv9x_pci_find_primary(ops, &cand);
    if (rc != 0) {
        (void)nv9x_log_write(dev, "PCI", "no primary NV9X GPU found (rc=%d)", rc);
        return rc;
    }

    dev->pci_bus = cand.bus;
    dev->pci_dev = cand.dev;
    dev->pci_fn = cand.fn;
    dev->pci_vendor = cand.vendor;
    dev->pci_device = cand.device;
    dev->pci_command = cand.command;
    dev->gpu_desc = cand.desc;
    dev->irq_line = (uint8_t)(ops->pci_read32(ops->ctx, cand.bus, cand.dev,
                                              cand.fn, NV9X_PCI_REG_IRQ_LINE) &
                              0xFFu);

    (void)nv9x_log_write(dev, "PCI",
                         "claimed %02X:%02X.%u %04X:%04X %s (cls_3d=0x%04X irq=%u)",
                         cand.bus, cand.dev, cand.fn,
                         cand.vendor, cand.device,
                         cand.desc->family, cand.desc->cls_3d, dev->irq_line);

    rc = nv9x_pci_probe_bar(ops, cand.bus, cand.dev, cand.fn,
                            0u, NV9X_PCI_REG_BAR0, &next_bar,
                            &bar0_phys, &bar0_size);
    if (rc != 0) {
        (void)nv9x_log_write(dev, "BAR", "BAR0 probe failed (rc=%d)", rc);
        return rc;
    }
    rc = nv9x_pci_probe_bar(ops, cand.bus, cand.dev, cand.fn,
                            1u, next_bar, &next_bar,
                            &bar1_phys, &bar1_size);
    if (rc != 0) {
        (void)nv9x_log_write(dev, "BAR", "BAR1 probe failed (rc=%d)", rc);
        return rc;
    }

    /* Fail closed before mapping or enabling Bus Master if any BAR violates 32-bit bounds. */
    if (bar0_phys == 0ULL) {
        (void)nv9x_log_write(dev, "BAR", "BAR0 unassigned");
        return -ERANGE;
    }
    if (nv9x_bar_range_above_4gb(bar0_phys, bar0_size)) {
        (void)nv9x_log_write(dev, "BAR",
                             "BAR0 >= 4GB (base=0x%016llX size=0x%llX)",
                             (unsigned long long)bar0_phys,
                             (unsigned long long)bar0_size);
        return -ERANGE;
    }
    if (bar0_size < (uint64_t)NV9X_BAR0_SIZE) {
        (void)nv9x_log_write(dev, "BAR",
                             "BAR0 < 16 MB (size=0x%llX)",
                             (unsigned long long)bar0_size);
        return -ERANGE;
    }

    if (bar1_phys == 0ULL) {
        (void)nv9x_log_write(dev, "BAR", "BAR1 unassigned");
        return -ERANGE;
    }
    if (nv9x_bar_range_above_4gb(bar1_phys, bar1_size)) {
        (void)nv9x_log_write(dev, "BAR",
                             "BAR1 >= 4GB (base=0x%016llX size=0x%llX)",
                             (unsigned long long)bar1_phys,
                             (unsigned long long)bar1_size);
        return -ERANGE;
    }
    if (bar1_size < (uint64_t)NV9X_BAR1_SIZE) {
        (void)nv9x_log_write(dev, "BAR",
                             "BAR1 < 256 MB (size=0x%llX)",
                             (unsigned long long)bar1_size);
        return -ERANGE;
    }

    /* Enable Memory Space + Bus Mastering (Command |= 0x06), preserving IO bit. */
    new_cmd = (uint16_t)(cand.command | NV9X_PCI_CMD_MEM | NV9X_PCI_CMD_BUSMASTER);
    ops->pci_write32(ops->ctx, cand.bus, cand.dev, cand.fn,
                     NV9X_PCI_REG_COMMAND, (uint32_t)new_cmd);
    dev->pci_command = new_cmd;

    bar0_lin = ops->map_phys(ops->ctx, bar0_phys, NV9X_BAR0_SIZE,
                             NV9X_MEM_TYPE_UC);
    if (bar0_lin == NULL) {
        (void)nv9x_log_write(dev, "BAR", "BAR0 map failed phys=0x%08llX",
                             (unsigned long long)bar0_phys);
        return -ENOMEM;
    }
    bar1_lin = ops->map_phys(ops->ctx, bar1_phys, NV9X_BAR1_SIZE,
                             NV9X_MEM_TYPE_UC);
    if (bar1_lin == NULL) {
        if (ops->unmap_phys != NULL) {
            ops->unmap_phys(ops->ctx, bar0_lin, NV9X_BAR0_SIZE);
        }
        (void)nv9x_log_write(dev, "BAR", "BAR1 map failed phys=0x%08llX",
                             (unsigned long long)bar1_phys);
        return -ENOMEM;
    }

    dev->bar0_phys = bar0_phys;
    dev->bar0_size = NV9X_BAR0_SIZE;
    dev->bar0_lin = bar0_lin;
    dev->bar1_phys = bar1_phys;
    dev->bar1_size = NV9X_BAR1_SIZE;
    dev->bar1_lin = bar1_lin;
    dev->pci_claimed = 1u;

    if (ops->mmio_read32 != NULL) {
        dev->pmc_boot_0 = ops->mmio_read32(ops->ctx, bar0_lin, NV9X_PMC_BOOT_0);
        dev->pmc_boot_42 = ops->mmio_read32(ops->ctx, bar0_lin, NV9X_PMC_BOOT_42);
    }

    (void)nv9x_log_write(dev, "BAR",
                         "BAR0=0x%08llX(16M) BAR1=0x%08llX(256M) BOOT0=0x%08X BOOT42=0x%08X",
                         (unsigned long long)bar0_phys,
                         (unsigned long long)bar1_phys,
                         dev->pmc_boot_0, dev->pmc_boot_42);
    return 0;
}

static int nv9x_try_mtrr_wc_fallback(nv9x_device_t *dev,
                                     const nv9x_vxd_ops_t *ops)
{
    uint64_t cap;
    uint64_t def_type;
    uint32_t vcnt;
    uint32_t slot0 = 0xFFFFFFFFu;
    uint32_t slot1 = 0xFFFFFFFFu;
    uint32_t i;
    uint32_t phys_bits = 36u;
    uint64_t phys_mask;
    uint32_t eax = 0u, ebx = 0u, ecx = 0u, edx = 0u;
    uint64_t uc_base;

    cap = ops->msr_read(ops->ctx, NV9X_MSR_IA32_MTRRCAP);
    if ((cap & NV9X_MTRRCAP_WC) == 0ULL) {
        return -ENODEV;
    }
    def_type = ops->msr_read(ops->ctx, NV9X_MSR_IA32_MTRR_DEF_TYPE);
    if ((def_type & NV9X_MTRR_DEF_TYPE_ENABLE) == 0ULL) {
        return -ENODEV;
    }

    /* Require natural 256 MB alignment for BAR1 WC + 1 MB alignment for UC tail. */
    if ((dev->bar1_phys & ((uint64_t)NV9X_BAR1_SIZE - 1ULL)) != 0ULL) {
        return -EINVAL;
    }
    uc_base = dev->bar1_phys + (uint64_t)NV9X_BAR1_UC_OFF;
    if ((uc_base & ((uint64_t)NV9X_BAR1_UC_SIZE - 1ULL)) != 0ULL) {
        return -EINVAL;
    }

    vcnt = (uint32_t)(cap & NV9X_MTRRCAP_VCNT_MASK);
    if (vcnt > 16u) {
        vcnt = 16u;
    }
    for (i = 0u; i < vcnt; ++i) {
        uint64_t mask = ops->msr_read(ops->ctx,
                                      NV9X_MSR_IA32_MTRR_PHYSMASK0 + (i * 2u));
        if ((mask & NV9X_MTRR_PHYSMASK_VALID) == 0ULL) {
            if (slot0 == 0xFFFFFFFFu) {
                slot0 = i;
            } else if (slot1 == 0xFFFFFFFFu) {
                slot1 = i;
                break;
            }
        }
    }
    if (slot0 == 0xFFFFFFFFu || slot1 == 0xFFFFFFFFu) {
        return -ENOMEM;
    }

    ops->cpuid(ops->ctx, 0x80000000u, 0u, &eax, &ebx, &ecx, &edx);
    if (eax >= 0x80000008u) {
        ops->cpuid(ops->ctx, 0x80000008u, 0u, &eax, &ebx, &ecx, &edx);
        if ((eax & 0xFFu) >= 32u && (eax & 0xFFu) <= 52u) {
            phys_bits = eax & 0xFFu;
        }
    }
    phys_mask = (1ULL << phys_bits) - 1ULL;

    /* x86 MTRR precedence: UC overrides WC, so 256 MB WC + 1 MB UC covers 0..255 MB WC and 255..256 MB UC. */
    ops->msr_write(ops->ctx, NV9X_MSR_IA32_MTRR_PHYSBASE0 + (slot0 * 2u),
                   (dev->bar1_phys & phys_mask & ~0xFFFULL) | NV9X_MEM_TYPE_WC);
    ops->msr_write(ops->ctx, NV9X_MSR_IA32_MTRR_PHYSMASK0 + (slot0 * 2u),
                   ((~((uint64_t)NV9X_BAR1_SIZE - 1ULL)) & phys_mask & ~0xFFFULL) |
                   NV9X_MTRR_PHYSMASK_VALID);

    ops->msr_write(ops->ctx, NV9X_MSR_IA32_MTRR_PHYSBASE0 + (slot1 * 2u),
                   (uc_base & phys_mask & ~0xFFFULL) | NV9X_MEM_TYPE_UC);
    ops->msr_write(ops->ctx, NV9X_MSR_IA32_MTRR_PHYSMASK0 + (slot1 * 2u),
                   ((~((uint64_t)NV9X_BAR1_UC_SIZE - 1ULL)) & phys_mask & ~0xFFFULL) |
                   NV9X_MTRR_PHYSMASK_VALID);

    return 0;
}

int nv9x_pat_enable_wc(nv9x_device_t *dev)
{
    const nv9x_vxd_ops_t *ops;
    uint32_t eax = 0u, ebx = 0u, ecx = 0u, edx = 0u;
    uint64_t orig_pat;
    uint64_t new_pat;
    uint8_t *bar1_bytes;

    if (dev == NULL || dev->ops == NULL) {
        return -EINVAL;
    }
    if (dev->bar0_lin == NULL || dev->bar1_lin == NULL) {
        return -ENODEV;
    }
    ops = dev->ops;
    dev->pat_wc_active = 0u;
    dev->mtrr_wc_active = 0u;

    if (ops->cpuid == NULL || ops->msr_read == NULL || ops->msr_write == NULL) {
        (void)nv9x_log_write(dev, "PAT", "WC disabled (no CPUID/MSR ops)");
        return 0;
    }

    ops->cpuid(ops->ctx, 1u, 0u, &eax, &ebx, &ecx, &edx);
    if ((edx & NV9X_CPUID_FEAT_EDX_PAT) != 0u) {
        if (ops->pte_set_mem_type == NULL) {
            if ((edx & NV9X_CPUID_FEAT_EDX_MTRR) != 0u &&
                nv9x_try_mtrr_wc_fallback(dev, ops) == 0) {
                dev->mtrr_wc_active = 1u;
                (void)nv9x_log_write(dev, "PAT",
                                     "no pte_set_mem_type op; MTRR WC fallback active");
                return 0;
            }
            (void)nv9x_log_write(dev, "PAT",
                                 "WC disabled (no pte_set_mem_type op)");
            return 0;
        } else {
            static const struct {
                uint32_t off;
                uint32_t size;
            } wc_parts[4] = {
                { NV9X_BAR1_SCANOUT_OFF,  NV9X_BAR1_SCANOUT_SIZE  },
                { NV9X_BAR1_DOS_OFF,      NV9X_BAR1_DOS_SIZE      },
                { NV9X_BAR1_FLIP_OFF,     NV9X_BAR1_FLIP_SIZE     },
                { NV9X_BAR1_LOCKABLE_OFF, NV9X_BAR1_LOCKABLE_SIZE }
            };
            int pte_rc = 0;
            uint32_t wc_done = 0u;
            uint32_t i;
            int rb_failed = 0;

            orig_pat = ops->msr_read(ops->ctx, NV9X_MSR_IA32_PAT);
            /* Preserve slots 0..3 (low 32 bits) and 5..7; program slot 4 (bits 39:32) to WC (0x01). */
            new_pat = (orig_pat & ~(0xFFULL << 32)) | ((uint64_t)NV9X_MEM_TYPE_WC << 32);
            ops->msr_write(ops->ctx, NV9X_MSR_IA32_PAT, new_pat);
            dev->pat_orig_msr = orig_pat;
            dev->pat_cur_msr = new_pat;

            bar1_bytes = (uint8_t *)dev->bar1_lin;
            for (i = 0u; i < 4u; ++i) {
                pte_rc = ops->pte_set_mem_type(ops->ctx,
                                               bar1_bytes + wc_parts[i].off,
                                               wc_parts[i].size,
                                               NV9X_MEM_TYPE_WC);
                if (pte_rc != 0) {
                    break;
                }
                wc_done |= (1u << i);
            }
            /* Keep semaphore/notifier tail (0x0FF00000..0x0FFFFFFF) and BAR0 strictly UC. */
            if (pte_rc == 0) {
                pte_rc = ops->pte_set_mem_type(ops->ctx,
                                               bar1_bytes + NV9X_BAR1_UC_OFF,
                                               NV9X_BAR1_UC_SIZE, NV9X_MEM_TYPE_UC);
            }
            if (pte_rc == 0) {
                pte_rc = ops->pte_set_mem_type(ops->ctx,
                                               dev->bar0_lin,
                                               NV9X_BAR0_SIZE, NV9X_MEM_TYPE_UC);
            }

            if (pte_rc == 0) {
                dev->pat_wc_active = 1u;
                (void)nv9x_log_write(dev, "PAT",
                                     "IA32_PAT 0x%016llX -> 0x%016llX (BAR1 0..255M WC, tail+BAR0 UC)",
                                     (unsigned long long)orig_pat,
                                     (unsigned long long)new_pat);
                return 0;
            }

            /*
             * Roll back each modified BAR1 WC partition individually to UC FIRST.
             * Only restore orig_pat afterward if every rollback succeeded, so live
             * BAR1 mappings can never alias to slot 4's default WB (0x06) type.
             */
            for (i = 0u; i < 4u; ++i) {
                if ((wc_done & (1u << i)) != 0u) {
                    int rb_rc = ops->pte_set_mem_type(ops->ctx,
                                                      bar1_bytes + wc_parts[i].off,
                                                      wc_parts[i].size,
                                                      NV9X_MEM_TYPE_UC);
                    if (rb_rc != 0) {
                        rb_failed = 1;
                        (void)nv9x_log_write(dev, "PAT",
                                             "ERROR: BAR1 partition %u UC rollback failed (rc=%d)",
                                             i, rb_rc);
                    }
                }
            }

            if (rb_failed == 0) {
                ops->msr_write(ops->ctx, NV9X_MSR_IA32_PAT, orig_pat);
                dev->pat_cur_msr = orig_pat;
                (void)nv9x_log_write(dev, "PAT",
                                     "WC disabled (pte_set_mem_type failed rc=%d)", pte_rc);
            } else {
                /* Leave slot 4 as WC rather than turning live mappings into WB. */
                (void)nv9x_log_write(dev, "PAT",
                                     "ERROR: WC disabled; keeping IA32_PAT slot 4 as WC after rollback failure (init_rc=%d)",
                                     pte_rc);
            }
            return 0;
        }
    }

    if ((edx & NV9X_CPUID_FEAT_EDX_MTRR) != 0u &&
        nv9x_try_mtrr_wc_fallback(dev, ops) == 0) {
        dev->mtrr_wc_active = 1u;
        (void)nv9x_log_write(dev, "PAT",
                             "PAT unavailable; MTRR WC fallback active (BAR1 0..255M WC, tail+BAR0 UC)");
        return 0;
    }

    /* Non-fatal fallback: keep BAR0/BAR1 strictly UC and continue boot. */
    if (ops->pte_set_mem_type != NULL) {
        (void)ops->pte_set_mem_type(ops->ctx, dev->bar1_lin,
                                    NV9X_BAR1_SIZE, NV9X_MEM_TYPE_UC);
        (void)ops->pte_set_mem_type(ops->ctx, dev->bar0_lin,
                                    NV9X_BAR0_SIZE, NV9X_MEM_TYPE_UC);
    }
    (void)nv9x_log_write(dev, "PAT", "WC disabled (CPU lacks PAT and usable WC MTRR)");
    return 0;
}
