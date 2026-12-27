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

static uint32_t mock_gsp_checksum(const uint8_t *buf, uint32_t bytes)
{
    uint32_t sum = 0u;
    uint32_t i;
    uint32_t dwords = bytes / 4u;

    for (i = 0u; i < dwords; ++i) {
        sum += mock_read_le32(buf + (i * 4u));
    }
    return 0u - sum;
}

static void mock_gsp_push_msgq_frame(nv9x_mock_hw_t *hw, uint32_t fn,
                                     uint32_t seq, uint32_t result,
                                     uint32_t spare,
                                     const uint8_t *data, uint32_t data_len)
{
    const nv9x_gsp_boot_args_t *args;
    uint8_t *msgq_base;
    uint8_t *elem_buf = hw->gsp_msgq_work;
    nv9x_gsp_msgq_elem_t *elem;
    uint32_t slot;
    uint32_t total_len;
    uint32_t padded_len;

    if (hw->gsp_boot_args_addr == 0ULL) {
        return;
    }
    args = (const nv9x_gsp_boot_args_t *)(uintptr_t)hw->gsp_boot_args_addr;
    if (args->magic != NV9X_GSP_BOOT_ARGS_MAGIC || args->msgq_addr == 0ULL ||
        args->msgq_num_pages == 0u) {
        return;
    }
    if (data_len > NV9X_GSP_RPC_MAX_CHUNK_DATA) {
        data_len = NV9X_GSP_RPC_MAX_CHUNK_DATA;
    }

    memset(elem_buf, 0, NV9X_GSP_MSGQ_PAGE_SIZE);
    elem = (nv9x_gsp_msgq_elem_t *)elem_buf;
    elem->seq_num = hw->gsp_tx_seq++;
    elem->elem_count = 1u;
    elem->rpc.header_version = NV9X_GSP_RPC_HDR_VERSION;
    elem->rpc.signature = NV9X_GSP_RPC_SIGNATURE;
    elem->rpc.length = NV9X_GSP_RPC_MSG_HDR_SIZE + data_len;
    elem->rpc.function = fn;
    elem->rpc.rpc_result = result;
    elem->rpc.rpc_result_private = 0u;
    elem->rpc.sequence = seq;
    elem->rpc.spare = spare;
    if (data != NULL && data_len > 0u) {
        memcpy(elem_buf + sizeof(nv9x_gsp_msgq_elem_t), data, data_len);
    }

    total_len = (uint32_t)sizeof(nv9x_gsp_msgq_elem_t) + data_len;
    padded_len = (total_len + 3u) & ~3u;
    elem->checksum = 0u;
    elem->checksum = mock_gsp_checksum(elem_buf, padded_len);

    slot = hw->gsp_msgq_tx_head % args->msgq_num_pages;
    msgq_base = (uint8_t *)(uintptr_t)args->msgq_addr;
    memcpy(msgq_base + (slot * NV9X_GSP_MSGQ_PAGE_SIZE),
           elem_buf, NV9X_GSP_MSGQ_PAGE_SIZE);
    hw->gsp_msgq_tx_head = (slot + 1u) % args->msgq_num_pages;
    hw->gsp_queue_head[1] = hw->gsp_msgq_tx_head;
}

static void mock_gsp_send_reply(nv9x_mock_hw_t *hw, uint32_t fn, uint32_t seq,
                                uint32_t result, const uint8_t *rsp,
                                uint32_t rsp_len)
{
    uint32_t off = 0u;
    uint32_t chunk;

    if (rsp_len <= NV9X_GSP_RPC_MAX_CHUNK_DATA) {
        mock_gsp_push_msgq_frame(hw, fn, seq, result, 0u, rsp, rsp_len);
        return;
    }

    /* Initial frame carries total unchunked response length in rpc.spare. */
    chunk = NV9X_GSP_RPC_MAX_CHUNK_DATA;
    mock_gsp_push_msgq_frame(hw, fn, seq, result, rsp_len, rsp, chunk);
    off = chunk;
    while (off < rsp_len) {
        uint32_t rem = rsp_len - off;
        chunk = (rem > NV9X_GSP_RPC_MAX_CHUNK_DATA)
                    ? NV9X_GSP_RPC_MAX_CHUNK_DATA
                    : rem;
        mock_gsp_push_msgq_frame(hw, NV9X_RPC_FN_CONTINUATION_RECORD,
                                 seq, 0u, off, rsp + off, chunk);
        off += chunk;
    }
}

static void mock_gsp_dispatch_rpc(nv9x_mock_hw_t *hw)
{
    uint32_t fn = hw->gsp_rpc_rx_fn;
    uint32_t seq = hw->gsp_rpc_rx_seq;

    hw->gsp_rpc_rx_count += 1u;
    if (fn == hw->gsp_rpc_echo_fn && fn != 0u) {
        mock_gsp_send_reply(hw, fn, seq, 0u,
                            hw->gsp_rpc_rsp_buf, hw->gsp_rpc_rsp_len);
        return;
    }
    if (fn == NV9X_RPC_FN_GET_GSP_STATIC_INFO) {
        nv9x_gsp_static_info_t info;
        memset(&info, 0, sizeof(info));
        info.fb_length = hw->vram_bytes;
        info.wpr2_lo = NV9X_WPR2_DECODE_ADDR(hw->wpr2_lo_reg);
        info.wpr2_hi = NV9X_WPR2_DECODE_ADDR(hw->wpr2_hi_reg);
        info.pmc_boot_0 = hw->pmc_boot_0;
        info.branch_major = NV9X_GSP_BRANCH_MAJOR;
        info.gpc_count = 7u;
        info.tpc_count = 34u;
        info.active_head_mask = 1u;
        mock_gsp_send_reply(hw, fn, seq, 0u,
                            (const uint8_t *)&info, (uint32_t)sizeof(info));
        return;
    }
    if (fn == NV9X_RPC_FN_GSP_RM_CONTROL &&
        hw->gsp_rpc_rx_len >= (uint32_t)sizeof(nv9x_disp_rm_ctrl_hdr_t)) {
        nv9x_disp_rm_ctrl_hdr_t hdr;
        memcpy(&hdr, hw->gsp_rpc_rx_buf, sizeof(hdr));
        hw->last_rm_ctrl_hclass = hdr.hclass;
        hw->last_rm_ctrl_cmd = hdr.cmd;
    }
    if (fn == NV9X_RPC_FN_GSP_SET_SYSTEM_INFO ||
        fn == NV9X_RPC_FN_GSP_RM_ALLOC ||
        fn == NV9X_RPC_FN_GSP_RM_CONTROL ||
        fn == NV9X_RPC_FN_FREE ||
        fn == NV9X_RPC_FN_UNLOADING_GUEST_DRIVER) {
        mock_gsp_send_reply(hw, fn, seq, 0u, NULL, 0u);
        return;
    }
    mock_gsp_send_reply(hw, fn, seq, 0x0000001Fu, NULL, 0u);
}

static void mock_gsp_drain_cmdq(nv9x_mock_hw_t *hw, uint32_t new_head)
{
    const nv9x_gsp_boot_args_t *args;
    const uint8_t *cmdq_base;
    uint32_t guard = 0u;

    if (hw->gsp_boot_args_addr == 0ULL) {
        return;
    }
    args = (const nv9x_gsp_boot_args_t *)(uintptr_t)hw->gsp_boot_args_addr;
    if (args->magic != NV9X_GSP_BOOT_ARGS_MAGIC || args->cmdq_addr == 0ULL ||
        args->cmdq_num_pages == 0u) {
        return;
    }
    cmdq_base = (const uint8_t *)(uintptr_t)args->cmdq_addr;

    while (hw->gsp_cmdq_rx_tail != (new_head % args->cmdq_num_pages) &&
           guard < args->cmdq_num_pages) {
        uint32_t slot = hw->gsp_cmdq_rx_tail;
        const uint8_t *page = cmdq_base + (slot * NV9X_GSP_MSGQ_PAGE_SIZE);
        const nv9x_gsp_msgq_elem_t *elem = (const nv9x_gsp_msgq_elem_t *)page;
        uint32_t payload_len;
        uint32_t total_len;
        uint32_t padded_len;

        hw->gsp_cmdq_rx_tail = (slot + 1u) % args->cmdq_num_pages;
        hw->gsp_queue_tail[0] = hw->gsp_cmdq_rx_tail;
        guard += 1u;

        if (elem->rpc.header_version != NV9X_GSP_RPC_HDR_VERSION ||
            elem->rpc.signature != NV9X_GSP_RPC_SIGNATURE ||
            elem->rpc.length < NV9X_GSP_RPC_MSG_HDR_SIZE) {
            continue;
        }
        payload_len = elem->rpc.length - NV9X_GSP_RPC_MSG_HDR_SIZE;
        if (payload_len > NV9X_GSP_RPC_MAX_CHUNK_DATA) {
            continue;
        }
        total_len = (uint32_t)sizeof(nv9x_gsp_msgq_elem_t) + payload_len;
        padded_len = (total_len + 3u) & ~3u;
        if (mock_gsp_checksum(page, padded_len) != 0u) {
            /* Invalid checksum: sum of all dwords including checksum must be 0. */
            uint32_t sum = 0u;
            uint32_t i;
            for (i = 0u; i < padded_len / 4u; ++i) {
                sum += mock_read_le32(page + (i * 4u));
            }
            if (sum != 0u) {
                continue;
            }
        }

        if (elem->rpc.function == NV9X_RPC_FN_CONTINUATION_RECORD) {
            uint32_t off = elem->rpc.spare;
            if (elem->rpc.sequence == hw->gsp_rpc_rx_seq &&
                off <= (uint32_t)sizeof(hw->gsp_rpc_rx_buf) &&
                payload_len <= ((uint32_t)sizeof(hw->gsp_rpc_rx_buf) - off)) {
                memcpy(hw->gsp_rpc_rx_buf + off,
                       page + sizeof(nv9x_gsp_msgq_elem_t), payload_len);
                hw->gsp_rpc_rx_len = off + payload_len;
                hw->gsp_rpc_rx_frames += 1u;
                if (hw->gsp_rpc_rx_len >= hw->gsp_rpc_rx_expected) {
                    mock_gsp_dispatch_rpc(hw);
                }
            }
        } else {
            hw->gsp_rpc_rx_fn = elem->rpc.function;
            hw->gsp_rpc_rx_seq = elem->rpc.sequence;
            hw->gsp_rpc_rx_frames = 1u;
            hw->gsp_rpc_rx_expected = (elem->rpc.spare > payload_len)
                                          ? elem->rpc.spare
                                          : payload_len;
            hw->gsp_rpc_rx_len = 0u;
            if (payload_len <= (uint32_t)sizeof(hw->gsp_rpc_rx_buf)) {
                if (payload_len > 0u) {
                    memcpy(hw->gsp_rpc_rx_buf,
                           page + sizeof(nv9x_gsp_msgq_elem_t), payload_len);
                }
                hw->gsp_rpc_rx_len = payload_len;
            }
            if (hw->gsp_rpc_rx_len >= hw->gsp_rpc_rx_expected) {
                mock_gsp_dispatch_rpc(hw);
            }
        }
    }
}

static void mock_gsp_maybe_unlock_wpr2(nv9x_mock_hw_t *hw)
{
    if (hw->gsp_unload_pending != 0u && hw->gsp_unload_stall == 0u &&
        hw->clock_ms >= hw->gsp_unload_start_ms + hw->gsp_unload_delay_ms) {
        hw->wpr2_lo_reg = 0u;
        hw->wpr2_hi_reg = 0u;
        hw->gsp_unload_pending = 0u;
        hw->gsp_booted = 0u;
        hw->wpr2_unlocked_seen = 1u;
    }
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
        } else if (offset >= NV9X_VBIOS_ROM_OFF &&
                   offset < NV9X_VBIOS_ROM_OFF + (uint32_t)sizeof(hw->vbios_rom) &&
                   (offset & 3u) == 0u) {
            uint32_t rom_off = offset - NV9X_VBIOS_ROM_OFF;
            val = (hw->vbios_present != 0u)
                      ? mock_read_le32(&hw->vbios_rom[rom_off])
                      : 0xFFFFFFFFu;
        } else if (offset == NV9X_PGC6_USABLE_FB_SIZE_MB) {
            val = (uint32_t)(hw->vram_bytes >> 20);
        } else if (offset == NV9X_PGC6_AON_FRTS_WPR_SIZE) {
            val = hw->frts_wpr_size_reg;
        } else if (offset == NV9X_PGC6_AON_GFW_BOOT) {
            val = NV9X_PGC6_AON_GFW_BOOT_DONE;
        } else if (offset == NV9X_PFB_PRI_MMU_WPR2_ADDR_LO) {
            mock_gsp_maybe_unlock_wpr2(hw);
            val = hw->wpr2_lo_reg;
        } else if (offset == NV9X_PFB_PRI_MMU_WPR2_ADDR_HI) {
            mock_gsp_maybe_unlock_wpr2(hw);
            val = hw->wpr2_hi_reg;
        } else if (offset == NV9X_PGSP_QUEUE_HEAD(0)) {
            val = hw->gsp_queue_head[0];
        } else if (offset == NV9X_PGSP_QUEUE_TAIL(0)) {
            val = hw->gsp_queue_tail[0];
        } else if (offset == NV9X_PGSP_QUEUE_HEAD(1)) {
            val = hw->gsp_queue_head[1];
        } else if (offset == NV9X_PGSP_QUEUE_TAIL(1)) {
            val = hw->gsp_queue_tail[1];
        } else if (offset == NV9X_PGSP_FALCON_MAILBOX0) {
            val = hw->gsp_mailbox0;
        } else if (offset == NV9X_PGSP_FALCON_MAILBOX1) {
            val = hw->gsp_mailbox1;
        } else if (offset == NV9X_PSEC_FALCON_MAILBOX0) {
            val = hw->sec2_mailbox0;
        } else if (offset == NV9X_PSEC_FALCON_MAILBOX1) {
            val = hw->sec2_mailbox1;
        } else if (offset == NV9X_PDISP_RG_LINE_COUNTER(0u) ||
                   offset == NV9X_PDISP_RG_LINE_COUNTER(1u) ||
                   offset == NV9X_PDISP_RG_LINE_COUNTER(2u) ||
                   offset == NV9X_PDISP_RG_LINE_COUNTER(3u)) {
            uint32_t vtotal = (hw->disp_vtotal > 0u) ? hw->disp_vtotal : 1485u;
            hw->disp_scanline = (hw->disp_scanline + 512u) % vtotal;
            val = hw->disp_scanline;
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

    if (offset >= NV9X_PSEC_FALCON_BASE && offset < NV9X_PSEC_FALCON_BASE + 0x10000u) {
        hw->sec2_write_count += 1u;
    }
    if (offset >= NV9X_PGSP_FALCON_BASE && offset < NV9X_PGSP_FALCON_BASE + 0x1000u) {
        hw->gsp_write_count += 1u;
    }
    if (offset == NV9X_PFB_PRI_MMU_WPR2_ADDR_LO ||
        offset == NV9X_PFB_PRI_MMU_WPR2_ADDR_HI) {
        hw->wpr2_write_count += 1u;
    }
    if (offset == NV9X_PGC6_AON_FRTS_WPR_SIZE) {
        hw->frts_write_count += 1u;
        hw->frts_wpr_size_reg = val;
    }

    mock_record_mmio(hw, offset, val, 1u);
    if (hw->mmio_write_hook != NULL) {
        if (hw->mmio_write_hook(hw, offset, val) != 0) {
            return;
        }
    }
    if (hw->gsp_mock_enabled == 0u) {
        return;
    }

    if (offset == NV9X_PFB_PRI_MMU_WPR2_ADDR_LO) {
        hw->wpr2_lo_reg = val;
    } else if (offset == NV9X_PFB_PRI_MMU_WPR2_ADDR_HI) {
        hw->wpr2_hi_reg = val;
    } else if (offset == NV9X_PSEC_FALCON_MAILBOX0) {
        hw->sec2_mailbox0 = val;
    } else if (offset == NV9X_PSEC_FALCON_MAILBOX1) {
        hw->sec2_mailbox1 = val;
    } else if (offset == NV9X_PSEC_FALCON_OS) {
        hw->sec2_os_reg = val;
    } else if (offset == NV9X_PSEC_FALCON_CPUCTL) {
        hw->sec2_cpuctl_reg = val;
        if ((val & NV9X_PFALCON_CPUCTL_STARTCPU) != 0u) {
            if (hw->sec2_mailbox0 == NV9X_BOOTER_UNLOAD_CMD) {
                hw->gsp_unload_pending = 1u;
                hw->gsp_unload_start_ms = hw->clock_ms;
            } else if (hw->vbios_present != 0u && hw->vram_bytes > 0x10000000ULL) {
                /* Carve 160 MB WPR2 at top of VRAM (e.g. RTX 3080 10 GB -> 0x276000000). */
                uint64_t wpr_size = 0x0A000000ULL;
                uint64_t wpr_hi = hw->vram_bytes;
                uint64_t wpr_lo = (wpr_hi > NV9X_HIGH_VRAM_OFF + wpr_size)
                                      ? (wpr_hi - wpr_size)
                                      : NV9X_HIGH_VRAM_OFF;
                hw->wpr2_lo_reg = NV9X_WPR2_ENCODE_ADDR(wpr_lo);
                hw->wpr2_hi_reg = NV9X_WPR2_ENCODE_ADDR(wpr_hi);
                hw->wpr2_unlocked_seen = 0u;
            }
        }
    } else if (offset == NV9X_PGSP_FALCON_MAILBOX0) {
        hw->gsp_mailbox0 = val;
    } else if (offset == NV9X_PGSP_FALCON_MAILBOX1) {
        hw->gsp_mailbox1 = val;
    } else if (offset == NV9X_PGSP_FALCON_OS) {
        hw->gsp_os_reg = val;
    } else if (offset == NV9X_PGSP_FALCON_CPUCTL) {
        hw->gsp_cpuctl_reg = val;
        if ((val & NV9X_PFALCON_CPUCTL_STARTCPU) != 0u) {
            const nv9x_gsp_boot_args_t *args;
            hw->gsp_boot_args_addr = ((uint64_t)hw->gsp_mailbox1 << 32) |
                                     (uint64_t)hw->gsp_mailbox0;
            args = (const nv9x_gsp_boot_args_t *)(uintptr_t)hw->gsp_boot_args_addr;
            if (args != NULL && args->magic == NV9X_GSP_BOOT_ARGS_MAGIC &&
                args->radix3_lvl0_phys != 0ULL) {
                hw->gsp_cmdq_rx_tail = 0u;
                hw->gsp_msgq_tx_head = 0u;
                hw->gsp_queue_head[0] = 0u;
                hw->gsp_queue_tail[0] = 0u;
                hw->gsp_queue_head[1] = 0u;
                hw->gsp_queue_tail[1] = 0u;
                hw->gsp_booted = 1u;
                hw->gsp_init_done_sent = 1u;
                mock_gsp_push_msgq_frame(hw, NV9X_RPC_EV_GSP_INIT_DONE,
                                         0u, 0u, 0u, NULL, 0u);
            }
        }
    } else if (offset == NV9X_PGSP_QUEUE_HEAD(0)) {
        hw->gsp_queue_head[0] = val;
        mock_gsp_drain_cmdq(hw, val);
    } else if (offset == NV9X_PGSP_QUEUE_TAIL(1)) {
        hw->gsp_queue_tail[1] = val;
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

static uint64_t mock_virt_to_phys(void *ctx, const void *lin)
{
    (void)ctx;
    return (uint64_t)(uintptr_t)lin;
}

static void mock_io_out8(void *ctx, uint16_t port, uint8_t val)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    hw->vga_io_writes += 1u;
    if (port == 0x03C2u) {
        hw->vga_misc_reg = val;
        if (val == 0x67u) {
            hw->vga_mode_03_restored = 1u;
        }
    } else if (port == 0x03D4u) {
        hw->vga_crtc_idx = val;
    } else if (port == 0x03C4u) {
        hw->vga_seq_idx = val;
    } else if (port == 0x03CEu) {
        hw->vga_gc_idx = val;
    }
}

static void mock_bar1_write(void *ctx, void *bar1_lin, uint32_t offset,
                            const void *src, uint32_t len)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)ctx;
    uint32_t cur_base = NV9X_BAR1_SCANOUT_OFF + NV9X_DISP_CURSOR_OFF;
    uint32_t cur_bytes = (uint32_t)sizeof(hw->bar1_cursor_shadow);
    uint32_t dos_base = NV9X_BAR1_DOS_OFF;
    uint32_t dos_bytes = (uint32_t)sizeof(hw->bar1_dos_shadow);

    (void)bar1_lin;
    hw->bar1_write_count += 1u;
    hw->bar1_last_write_off = offset;
    hw->bar1_last_write_len = len;
    if (src != NULL && offset >= cur_base &&
        (offset - cur_base) < cur_bytes &&
        len <= (cur_bytes - (offset - cur_base))) {
        memcpy(hw->bar1_cursor_shadow + (offset - cur_base), src, len);
    }
    if (offset >= dos_base && offset < dos_base + NV9X_BAR1_DOS_SIZE) {
        hw->bar1_dos_write_count += 1u;
        hw->bar1_dos_last_off = offset;
        hw->bar1_dos_last_len = len;
        if (src != NULL && (offset - dos_base) < dos_bytes &&
            len <= (dos_bytes - (offset - dos_base))) {
            memcpy(hw->bar1_dos_shadow + (offset - dos_base), src, len);
        }
    }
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
    hw->ops.virt_to_phys = mock_virt_to_phys;
    hw->ops.io_out8 = mock_io_out8;
    hw->ops.bar1_write = mock_bar1_write;

    hw->vram_bytes = vram_bytes;
    hw->gsp_mock_enabled = 1u;
    hw->gsp_tx_seq = 1u;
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

void nv9x_mock_hw_install_vbios_fwsec(nv9x_mock_hw_t *hw,
                                      uint32_t frts_size_4k)
{
    nv9x_fwsec_frts_hdr_t hdr;
    uint32_t rom_len_512 = (uint32_t)(sizeof(hw->vbios_rom) / 512u);

    if (hw == NULL) {
        return;
    }
    memset(hw->vbios_rom, 0, sizeof(hw->vbios_rom));
    /* Standard PCI Expansion ROM header (0x55, 0xAA) + PCIR offset at 0x18. */
    hw->vbios_rom[0] = 0x55u;
    hw->vbios_rom[1] = 0xAAu;
    hw->vbios_rom[2] = (uint8_t)rom_len_512;
    hw->vbios_rom[0x18] = 0x40u;
    hw->vbios_rom[0x19] = 0x00u;

    /* PCIR structure at offset 0x40. */
    mock_write_le32(&hw->vbios_rom[0x40], NV9X_PCIR_SIGNATURE);
    hw->vbios_rom[0x44] = 0xDEu; /* Vendor ID 0x10DE LE */
    hw->vbios_rom[0x45] = 0x10u;
    hw->vbios_rom[0x50] = (uint8_t)(rom_len_512 & 0xFFu);
    hw->vbios_rom[0x51] = (uint8_t)((rom_len_512 >> 8) & 0xFFu);
    hw->vbios_rom[0x55] = 0x80u; /* Last image indicator */

    /* FWSEC-FRTS descriptor at offset 0x100 with dummy IMEM/DMEM in ROM bounds. */
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = NV9X_FWSEC_FRTS_MAGIC;
    hdr.version = 1u;
    hdr.imem_off = 0x200u;
    hdr.imem_size = 0x400u;
    hdr.dmem_off = 0x600u;
    hdr.dmem_size = 0x200u;
    hdr.frts_size_4k = (frts_size_4k != 0u) ? frts_size_4k : NV9X_FRTS_DEFAULT_SIZE_4K;
    hdr.checksum = 0u;
    hdr.checksum = mock_gsp_checksum((const uint8_t *)&hdr, (uint32_t)sizeof(hdr));
    memcpy(&hw->vbios_rom[0x100], &hdr, sizeof(hdr));

    hw->vbios_present = 1u;
}

void nv9x_mock_hw_clear_vbios(nv9x_mock_hw_t *hw)
{
    if (hw == NULL) {
        return;
    }
    memset(hw->vbios_rom, 0, sizeof(hw->vbios_rom));
    hw->vbios_present = 0u;
}

void nv9x_mock_hw_set_unload_behavior(nv9x_mock_hw_t *hw,
                                      uint64_t delay_ms, uint8_t stall)
{
    if (hw == NULL) {
        return;
    }
    hw->gsp_unload_delay_ms = delay_ms;
    hw->gsp_unload_stall = stall;
}
