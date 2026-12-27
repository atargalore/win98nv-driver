/* SPDX-License-Identifier: MIT */
/*
 * FWSEC-FRTS WPR2 carveout, GSP-RM r570 boot handshake, chunked cmdq/msgq RPC,
 * GPFIFO/3D channel lifecycle, and 1500 ms watchdog-bounded WarmDosUnload.
 *
 * Strictly integer-only (zero FP), zero malloc, stack frames <= 512 bytes.
 */

#include "vxd_platform.h"
#include "nv9x_pushbuf.h"

#include <string.h>

#define NV9X_GSP_POOL_SLOTS         4u
#define NV9X_GSP_MAX_POLL_NO_CLOCK  2000u
#define NV9X_GSP_STUCK_CLOCK_LIMIT  10000000u
#define NV9X_GSP_HANDLE_MASK        0x00FFu
#define NV9X_GSP_HANDLE_SHIFT       8u
#define NV9X_GSP_MAX_CHAN_GEN       0x00FFFFFFu
#define NV9X_RM_CLIENT_HANDLE       0xC1000001u
#define NV9X_RM_DEVICE_HANDLE       0xD1000001u
#define NV9X_PCIE_FLR_WAIT_MS       100u

#if defined(__GNUC__) || defined(__clang__)
#define NV9X_COMPILER_BARRIER() __asm__ __volatile__("" ::: "memory")
#elif defined(__WATCOMC__)
static void nv9x_watcom_barrier(void);
#pragma aux nv9x_watcom_barrier = "nop" modify [];
#define NV9X_COMPILER_BARRIER() nv9x_watcom_barrier()
#else
#define NV9X_COMPILER_BARRIER() do { } while (0)
#endif

/* Static pool keeps ~136 KB/device off the Ring-0 stack (<< 8 MB budget). */
static nv9x_gsp_state_t g_gsp_pool[NV9X_GSP_POOL_SLOTS];

static uint64_t gsp_now_ms(const nv9x_device_t *dev)
{
    if (dev != NULL && dev->ops != NULL && dev->ops->now_ms != NULL) {
        return dev->ops->now_ms(dev->ops->ctx);
    }
    return 0ULL;
}

static int gsp_poll_timed_out(const nv9x_device_t *dev, uint32_t iters,
                              uint64_t deadline_ms, uint64_t *out_now)
{
    uint64_t now;

    if (dev == NULL || dev->ops == NULL || dev->ops->now_ms == NULL) {
        return (iters >= NV9X_GSP_MAX_POLL_NO_CLOCK);
    }
    if (iters >= NV9X_GSP_STUCK_CLOCK_LIMIT) {
        return 1;
    }
    now = dev->ops->now_ms(dev->ops->ctx);
    if (out_now != NULL) {
        *out_now = now;
    }
    return (now >= deadline_ms);
}

static uint64_t gsp_virt_to_phys(const nv9x_device_t *dev, const void *lin)
{
    if (dev != NULL && dev->ops != NULL && dev->ops->virt_to_phys != NULL) {
        return dev->ops->virt_to_phys(dev->ops->ctx, lin);
    }
    return (uint64_t)(uintptr_t)lin;
}

static uint32_t gsp_rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint32_t gsp_checksum(const uint8_t *buf, uint32_t bytes)
{
    uint32_t sum = 0u;
    uint32_t dwords = bytes / 4u;
    uint32_t i;

    for (i = 0u; i < dwords; ++i) {
        sum += gsp_rd_le32(buf + (i * 4u));
    }
    return 0u - sum;
}

static uint32_t gsp_mmio_rd(const nv9x_device_t *dev, uint32_t offset)
{
    return dev->ops->mmio_read32(dev->ops->ctx, dev->bar0_lin, offset);
}

static void gsp_mmio_wr(const nv9x_device_t *dev, uint32_t offset, uint32_t val)
{
    dev->ops->mmio_write32(dev->ops->ctx, dev->bar0_lin, offset, val);
}

static nv9x_gsp_state_t *gsp_acquire(nv9x_device_t *dev)
{
    uint32_t i;

    if (dev->gsp != NULL) {
        return dev->gsp;
    }
    for (i = 0u; i < NV9X_GSP_POOL_SLOTS; ++i) {
        if (g_gsp_pool[i].owner == dev) {
            dev->gsp = &g_gsp_pool[i];
            return dev->gsp;
        }
    }
    for (i = 0u; i < NV9X_GSP_POOL_SLOTS; ++i) {
        if (g_gsp_pool[i].owner == NULL) {
            nv9x_gsp_state_t *g = &g_gsp_pool[i];
            memset(g, 0, sizeof(*g));
            g->owner = dev;
            g->tx_seq = 1u;
            g->rpc_seq = 1u;
            g->next_chan_gen = 1u;
            dev->gsp = g;
            return g;
        }
    }
    return NULL;
}

static uint32_t gsp_rom_rd32(const nv9x_device_t *dev, uint32_t rom_off)
{
    return gsp_mmio_rd(dev, NV9X_VBIOS_ROM_OFF + rom_off);
}

int nv9x_fwsec_carve_wpr2(nv9x_device_t *dev, uint64_t *out_wpr2_lo,
                          uint64_t *out_wpr2_hi)
{
    nv9x_gsp_state_t *gsp;
    nv9x_fwsec_frts_hdr_t hdr;
    uint32_t word0;
    uint32_t pcir_word;
    uint32_t pcir_off;
    uint32_t pcir_sig;
    uint32_t pcir_vid;
    uint32_t pcir_len_word;
    uint32_t img_bytes;
    uint32_t scan_limit;
    uint32_t off;
    uint32_t found = 0u;
    uint64_t start_ms;
    uint64_t deadline_ms;
    uint64_t wpr2_lo = 0ULL;
    uint64_t wpr2_hi = 0ULL;
    uint32_t iters = 0u;

    if (dev == NULL || dev->ops == NULL || dev->ops->mmio_read32 == NULL ||
        dev->ops->mmio_write32 == NULL || dev->bar0_lin == NULL) {
        return -EINVAL;
    }

    /* Validate PCI Expansion ROM header (0x55AA) and PCIR structure BEFORE any HW write. */
    word0 = gsp_rom_rd32(dev, 0x00u);
    if ((word0 & 0xFFFFu) != 0xAA55u) {
        (void)nv9x_log_write(dev, "FWSEC",
                             "FWSEC-FRTS header missing: invalid VBIOS ROM sig 0x%04X",
                             word0 & 0xFFFFu);
        return -ENOENT;
    }

    pcir_word = gsp_rom_rd32(dev, 0x18u);
    pcir_off = pcir_word & 0xFFFFu;
    if (pcir_off < 0x1Cu || (pcir_off & 3u) != 0u || pcir_off > 0x0F00u) {
        (void)nv9x_log_write(dev, "FWSEC",
                             "FWSEC-FRTS header missing: invalid PCIR offset 0x%X",
                             pcir_off);
        return -EBADMSG;
    }

    pcir_sig = gsp_rom_rd32(dev, pcir_off);
    pcir_vid = gsp_rom_rd32(dev, pcir_off + 4u) & 0xFFFFu;
    pcir_len_word = gsp_rom_rd32(dev, pcir_off + 0x10u);
    img_bytes = (pcir_len_word & 0xFFFFu) * 512u;
    if (pcir_sig != NV9X_PCIR_SIGNATURE || pcir_vid != NV9X_PCI_VENDOR_NVIDIA ||
        img_bytes < 512u || img_bytes > NV9X_VBIOS_ROM_MAX_SIZE) {
        (void)nv9x_log_write(dev, "FWSEC",
                             "FWSEC-FRTS header invalid PCIR sig=0x%08X vid=0x%04X len=%u",
                             pcir_sig, pcir_vid, img_bytes);
        return -EBADMSG;
    }

    memset(&hdr, 0, sizeof(hdr));
    scan_limit = (img_bytes < 4096u) ? img_bytes : 4096u;
    for (off = 0x80u; off + (uint32_t)sizeof(hdr) <= scan_limit; off += 4u) {
        uint32_t magic = gsp_rom_rd32(dev, off);
        if (magic == NV9X_FWSEC_FRTS_MAGIC) {
            uint32_t k;
            uint32_t dw[sizeof(hdr) / 4u];
            for (k = 0u; k < (uint32_t)(sizeof(hdr) / 4u); ++k) {
                dw[k] = gsp_rom_rd32(dev, off + (k * 4u));
            }
            memcpy(&hdr, dw, sizeof(hdr));
            if (gsp_checksum((const uint8_t *)&hdr, (uint32_t)sizeof(hdr)) == 0u &&
                hdr.version >= 1u && hdr.imem_size > 0u && hdr.dmem_size > 0u &&
                hdr.frts_size_4k > 0u &&
                hdr.imem_off <= img_bytes && hdr.imem_size <= (img_bytes - hdr.imem_off) &&
                hdr.dmem_off <= img_bytes && hdr.dmem_size <= (img_bytes - hdr.dmem_off)) {
                found = 1u;
                break;
            }
        }
    }
    if (found == 0u) {
        (void)nv9x_log_write(dev, "FWSEC",
                             "FWSEC-FRTS descriptor missing or corrupt in VBIOS ROM");
        return -ENOENT;
    }

    gsp = gsp_acquire(dev);
    if (gsp == NULL) {
        return -ENOSPC;
    }

    /* Validation succeeded; now program FRTS size and launch SEC2 FWSEC-FRTS. */
    gsp_mmio_wr(dev, NV9X_PGC6_AON_FRTS_WPR_SIZE, hdr.frts_size_4k);
    gsp_mmio_wr(dev, NV9X_PSEC_FALCON_MAILBOX0, hdr.imem_off);
    gsp_mmio_wr(dev, NV9X_PSEC_FALCON_MAILBOX1, hdr.dmem_off);
    gsp_mmio_wr(dev, NV9X_PSEC_FALCON_OS, NV9X_GSP_BRANCH_MAJOR);
    gsp_mmio_wr(dev, NV9X_PSEC_FALCON_CPUCTL, NV9X_PFALCON_CPUCTL_STARTCPU);

    start_ms = gsp_now_ms(dev);
    deadline_ms = start_ms + (uint64_t)NV9X_WARM_UNLOAD_TIMEOUT_MS;
    for (;;) {
        uint32_t lo_reg = gsp_mmio_rd(dev, NV9X_PFB_PRI_MMU_WPR2_ADDR_LO);
        uint32_t hi_reg = gsp_mmio_rd(dev, NV9X_PFB_PRI_MMU_WPR2_ADDR_HI);
        wpr2_lo = NV9X_WPR2_DECODE_ADDR(lo_reg);
        wpr2_hi = NV9X_WPR2_DECODE_ADDR(hi_reg);
        if (hi_reg != 0u && wpr2_hi > wpr2_lo && wpr2_lo >= NV9X_HIGH_VRAM_OFF) {
            break;
        }
        if (gsp_poll_timed_out(dev, iters, deadline_ms, NULL)) {
            (void)nv9x_log_write(dev, "FWSEC", "FWSEC-FRTS WPR2 carve timeout");
            return -ETIMEDOUT;
        }
        iters += 1u;
    }

    gsp->wpr2_lo = wpr2_lo;
    gsp->wpr2_hi = wpr2_hi;
    gsp->wpr2_unlocked = 0u;
    dev->wpr2_lo = wpr2_lo;
    if (out_wpr2_lo != NULL) {
        *out_wpr2_lo = wpr2_lo;
    }
    if (out_wpr2_hi != NULL) {
        *out_wpr2_hi = wpr2_hi;
    }

    (void)nv9x_log_write(dev, "FWSEC",
                         "WPR2 carved lo=0x%llx hi=0x%llx frts_4k=%u",
                         (unsigned long long)wpr2_lo,
                         (unsigned long long)wpr2_hi,
                         hdr.frts_size_4k);
    return 0;
}

static int gsp_cmdq_push_frame(nv9x_device_t *dev, nv9x_gsp_state_t *gsp,
                               uint32_t fn, uint32_t seq, uint32_t spare,
                               const uint8_t *data, uint32_t data_len,
                               uint64_t deadline_ms)
{
    uint8_t *elem_buf = gsp->rpc_work_elem;
    nv9x_gsp_msgq_elem_t *elem;
    uint32_t next_head;
    uint32_t total_len;
    uint32_t padded_len;
    uint32_t iters = 0u;

    if (data_len > NV9X_GSP_RPC_MAX_CHUNK_DATA) {
        return -EINVAL;
    }

    next_head = (gsp->cmdq_head + 1u) % NV9X_GSP_MSGQ_NUM_PAGES;
    while (gsp_mmio_rd(dev, NV9X_PGSP_QUEUE_TAIL(0)) == next_head) {
        if (gsp_poll_timed_out(dev, iters, deadline_ms, NULL)) {
            return -ETIMEDOUT;
        }
        iters += 1u;
    }

    memset(elem_buf, 0, NV9X_GSP_MSGQ_PAGE_SIZE);
    elem = (nv9x_gsp_msgq_elem_t *)elem_buf;
    elem->seq_num = gsp->tx_seq++;
    elem->elem_count = 1u;
    elem->rpc.header_version = NV9X_GSP_RPC_HDR_VERSION;
    elem->rpc.signature = NV9X_GSP_RPC_SIGNATURE;
    elem->rpc.length = NV9X_GSP_RPC_MSG_HDR_SIZE + data_len;
    elem->rpc.function = fn;
    elem->rpc.rpc_result = 0u;
    elem->rpc.rpc_result_private = 0u;
    elem->rpc.sequence = seq;
    elem->rpc.spare = spare;
    if (data != NULL && data_len > 0u) {
        memcpy(elem_buf + sizeof(nv9x_gsp_msgq_elem_t), data, data_len);
    }

    total_len = (uint32_t)sizeof(nv9x_gsp_msgq_elem_t) + data_len;
    padded_len = (total_len + 3u) & ~3u;
    elem->checksum = 0u;
    elem->checksum = gsp_checksum(elem_buf, padded_len);

    memcpy(gsp->cmdq[gsp->cmdq_head], elem_buf, NV9X_GSP_MSGQ_PAGE_SIZE);
    /* Ensure payload writes complete before publishing the updated queue head doorbell. */
    NV9X_COMPILER_BARRIER();
    gsp->cmdq_head = next_head;
    gsp_mmio_wr(dev, NV9X_PGSP_QUEUE_HEAD(0), gsp->cmdq_head);
    return 0;
}

static void gsp_msgq_consume_frame(nv9x_device_t *dev, nv9x_gsp_state_t *gsp)
{
    /* Ensure all validation and payload reads finish before releasing the slot to GSP. */
    NV9X_COMPILER_BARRIER();
    gsp->msgq_tail = (gsp->msgq_tail + 1u) % NV9X_GSP_MSGQ_NUM_PAGES;
    gsp_mmio_wr(dev, NV9X_PGSP_QUEUE_TAIL(1), gsp->msgq_tail);
}

static int gsp_msgq_peek_frame(nv9x_device_t *dev, nv9x_gsp_state_t *gsp,
                               nv9x_rpc_msg_hdr_t *out_hdr,
                               const uint8_t **out_payload,
                               uint32_t *out_len, uint64_t deadline_ms)
{
    uint32_t iters = 0u;
    const uint8_t *page;
    const nv9x_gsp_msgq_elem_t *elem;
    uint32_t payload_len;
    uint32_t total_len;
    uint32_t padded_len;

    while (gsp_mmio_rd(dev, NV9X_PGSP_QUEUE_HEAD(1)) == gsp->msgq_tail) {
        if (gsp_poll_timed_out(dev, iters, deadline_ms, NULL)) {
            return -ETIMEDOUT;
        }
        iters += 1u;
    }

    page = gsp->msgq[gsp->msgq_tail];
    elem = (const nv9x_gsp_msgq_elem_t *)page;

    if (elem->rpc.header_version != NV9X_GSP_RPC_HDR_VERSION ||
        elem->rpc.signature != NV9X_GSP_RPC_SIGNATURE ||
        elem->rpc.length < NV9X_GSP_RPC_MSG_HDR_SIZE) {
        gsp->fault_count += 1u;
        gsp_msgq_consume_frame(dev, gsp);
        return -EBADMSG;
    }
    payload_len = elem->rpc.length - NV9X_GSP_RPC_MSG_HDR_SIZE;
    if (payload_len > NV9X_GSP_RPC_MAX_CHUNK_DATA) {
        gsp->fault_count += 1u;
        gsp_msgq_consume_frame(dev, gsp);
        return -EBADMSG;
    }

    total_len = (uint32_t)sizeof(nv9x_gsp_msgq_elem_t) + payload_len;
    padded_len = (total_len + 3u) & ~3u;
    if (gsp_checksum(page, padded_len) != 0u) {
        gsp->fault_count += 1u;
        gsp_msgq_consume_frame(dev, gsp);
        return -EBADMSG;
    }

    *out_hdr = elem->rpc;
    *out_len = payload_len;
    if (out_payload != NULL) {
        *out_payload = page + sizeof(nv9x_gsp_msgq_elem_t);
    }
    return 0;
}

static int gsp_rpc_call_deadline(nv9x_device_t *dev, uint32_t fn,
                                 const void *req, uint32_t req_len,
                                 void *rsp, uint32_t *rsp_len,
                                 uint64_t deadline_ms)
{
    nv9x_gsp_state_t *gsp = dev->gsp;
    uint32_t seq;
    uint32_t off = 0u;
    uint32_t chunk;
    uint32_t cap = (rsp_len != NULL) ? *rsp_len : 0u;
    uint32_t got_total = 0u;
    uint32_t expected_total = 0u;
    uint32_t rpc_result = 0u;
    int overflow = 0;
    int got_first = 0;
    int rc;

    if (req_len > 0u && req == NULL) {
        return -EINVAL;
    }
    if (cap > 0u && rsp == NULL) {
        return -EINVAL;
    }

    seq = gsp->rpc_seq++;
    if (gsp->rpc_seq == 0u) {
        gsp->rpc_seq = 1u;
    }

    if (req_len <= NV9X_GSP_RPC_MAX_CHUNK_DATA) {
        rc = gsp_cmdq_push_frame(dev, gsp, fn, seq, 0u,
                                 (const uint8_t *)req, req_len, deadline_ms);
        if (rc != 0) {
            return rc;
        }
    } else {
        chunk = NV9X_GSP_RPC_MAX_CHUNK_DATA;
        rc = gsp_cmdq_push_frame(dev, gsp, fn, seq, req_len,
                                 (const uint8_t *)req, chunk, deadline_ms);
        if (rc != 0) {
            return rc;
        }
        off = chunk;
        while (off < req_len) {
            uint32_t rem = req_len - off;
            chunk = (rem > NV9X_GSP_RPC_MAX_CHUNK_DATA)
                        ? NV9X_GSP_RPC_MAX_CHUNK_DATA
                        : rem;
            rc = gsp_cmdq_push_frame(dev, gsp, NV9X_RPC_FN_CONTINUATION_RECORD,
                                     seq, off, ((const uint8_t *)req) + off,
                                     chunk, deadline_ms);
            if (rc != 0) {
                return rc;
            }
            off += chunk;
        }
    }

    for (;;) {
        nv9x_rpc_msg_hdr_t hdr;
        const uint8_t *payload = NULL;
        uint32_t flen = 0u;

        rc = gsp_msgq_peek_frame(dev, gsp, &hdr, &payload, &flen, deadline_ms);
        if (rc != 0) {
            return rc;
        }

        if (hdr.function == NV9X_RPC_EV_GSP_POST_NOCAT_RECORD) {
            gsp->fault_count += 1u;
            gsp->last_xid = hdr.rpc_result;
            gsp_msgq_consume_frame(dev, gsp);
            (void)nv9x_log_write(dev, "GSP", "async Xid/NOCAT event 0x%X",
                                 hdr.rpc_result);
            continue;
        }
        if (hdr.sequence != seq) {
            gsp_msgq_consume_frame(dev, gsp);
            continue;
        }

        if (!got_first) {
            got_first = 1;
            rpc_result = hdr.rpc_result;
            got_total = flen;
            expected_total = (hdr.spare > flen) ? hdr.spare : flen;
            if (expected_total > cap) {
                overflow = 1;
            } else if (flen > 0u && rsp != NULL) {
                memcpy(rsp, payload, flen);
            }
            gsp_msgq_consume_frame(dev, gsp);
            if (got_total >= expected_total) {
                break;
            }
        } else {
            uint32_t cont_off;
            if (hdr.function != NV9X_RPC_FN_CONTINUATION_RECORD) {
                gsp_msgq_consume_frame(dev, gsp);
                continue;
            }
            cont_off = hdr.spare;
            if (!overflow && rsp != NULL &&
                cont_off <= cap && flen <= (cap - cont_off)) {
                if (flen > 0u) {
                    memcpy(((uint8_t *)rsp) + cont_off, payload, flen);
                }
            } else {
                overflow = 1;
            }
            gsp_msgq_consume_frame(dev, gsp);
            if (flen > (0xFFFFFFFFu - cont_off)) {
                overflow = 1;
                break;
            }
            if (cont_off + flen > got_total) {
                got_total = cont_off + flen;
            }
            if (got_total >= expected_total) {
                break;
            }
        }
    }

    if (rsp_len != NULL) {
        *rsp_len = got_total;
    }
    if (overflow) {
        return -ENOSPC;
    }
    if (rpc_result != 0u) {
        gsp->fault_count += 1u;
        gsp->last_xid = rpc_result;
        (void)nv9x_log_write(dev, "GSP", "RPC fn=%u failed status=0x%X",
                             fn, rpc_result);
        return -EIO;
    }
    return 0;
}

int nv9x_gsp_rpc_call(nv9x_device_t *dev, uint32_t fn,
                      const void *req, uint32_t req_len,
                      void *rsp, uint32_t *rsp_len)
{
    uint64_t deadline_ms;

    if (dev == NULL || dev->gsp == NULL || dev->gsp_ready == 0u ||
        dev->ops == NULL || dev->bar0_lin == NULL) {
        return -ENODEV;
    }
    deadline_ms = gsp_now_ms(dev) + (uint64_t)NV9X_GSP_RPC_DEFAULT_TIMEOUT_MS;
    return gsp_rpc_call_deadline(dev, fn, req, req_len, rsp, rsp_len, deadline_ms);
}

int nv9x_gsp_stage_fw(nv9x_device_t *dev, const char *fw_path)
{
    nv9x_gsp_state_t *gsp;
    const char *path = (fw_path != NULL) ? fw_path : NV9X_GSP_DEFAULT_FW_PATH;
    int rc;

    if (dev == NULL || dev->ops == NULL) {
        return -EINVAL;
    }
    gsp = gsp_acquire(dev);
    if (gsp == NULL) {
        return -ENOSPC;
    }
    if (gsp->radix3.valid != 0u) {
        nv9x_radix3_free(dev, &gsp->radix3);
    }
    rc = nv9x_radix3_build_from_file(dev, path, NV9X_GSP_BRANCH_MAJOR, &gsp->radix3);
    if (rc != 0) {
        return rc;
    }
    gsp->staging_freed_on_init = 0u;
    return 0;
}

void nv9x_gsp_release_staging(nv9x_device_t *dev)
{
    if (dev != NULL && dev->gsp != NULL) {
        nv9x_radix3_free(dev, &dev->gsp->radix3);
    }
}

int nv9x_gsp_start_and_handshake(nv9x_device_t *dev)
{
    nv9x_gsp_state_t *gsp;
    uint64_t args_addr;
    uint64_t deadline_ms;
    nv9x_rpc_msg_hdr_t hdr;
    uint32_t flen = 0u;
    nv9x_gsp_sys_info_t sys_info;
    uint32_t static_len;
    uint32_t iters = 0u;
    int got_init = 0;
    int rc;

    if (dev == NULL || dev->gsp == NULL || dev->ops == NULL || dev->bar0_lin == NULL) {
        return -ENODEV;
    }
    gsp = dev->gsp;
    if (gsp->radix3.valid == 0u || gsp->wpr2_hi <= gsp->wpr2_lo) {
        return -EINVAL;
    }

    memset(gsp->cmdq, 0, sizeof(gsp->cmdq));
    memset(gsp->msgq, 0, sizeof(gsp->msgq));
    gsp->cmdq_head = 0u;
    gsp->msgq_tail = 0u;
    gsp->tx_seq = 1u;
    gsp->rpc_seq = 1u;

    memset(&gsp->boot_args, 0, sizeof(gsp->boot_args));
    gsp->boot_args.magic = NV9X_GSP_BOOT_ARGS_MAGIC;
    gsp->boot_args.branch_major = NV9X_GSP_BRANCH_MAJOR;
    gsp->boot_args.radix3_lvl0_phys = gsp->radix3.lvl0_phys;
    gsp->boot_args.fw_size = gsp->radix3.fw_size;
    gsp->boot_args.wpr2_lo = gsp->wpr2_lo;
    gsp->boot_args.wpr2_hi = gsp->wpr2_hi;
    gsp->boot_args.cmdq_addr = gsp_virt_to_phys(dev, gsp->cmdq);
    gsp->boot_args.msgq_addr = gsp_virt_to_phys(dev, gsp->msgq);
    gsp->boot_args.cmdq_num_pages = NV9X_GSP_MSGQ_NUM_PAGES;
    gsp->boot_args.msgq_num_pages = NV9X_GSP_MSGQ_NUM_PAGES;

    args_addr = gsp_virt_to_phys(dev, &gsp->boot_args);
    NV9X_COMPILER_BARRIER();
    gsp_mmio_wr(dev, NV9X_PGSP_FALCON_MAILBOX0, (uint32_t)(args_addr & 0xFFFFFFFFULL));
    gsp_mmio_wr(dev, NV9X_PGSP_FALCON_MAILBOX1, (uint32_t)(args_addr >> 32));
    gsp_mmio_wr(dev, NV9X_PGSP_FALCON_OS, NV9X_GSP_BRANCH_MAJOR);
    gsp_mmio_wr(dev, NV9X_PGSP_FALCON_CPUCTL, NV9X_PFALCON_CPUCTL_STARTCPU);

    deadline_ms = gsp_now_ms(dev) + (uint64_t)NV9X_GSP_RPC_DEFAULT_TIMEOUT_MS;
    rc = -ETIMEDOUT;
    for (;;) {
        rc = gsp_msgq_peek_frame(dev, gsp, &hdr, NULL, &flen, deadline_ms);
        if (rc != 0) {
            break;
        }
        gsp_msgq_consume_frame(dev, gsp);
        if (hdr.function == NV9X_RPC_EV_GSP_INIT_DONE) {
            got_init = 1;
            rc = 0;
            break;
        }
        if (gsp_poll_timed_out(dev, iters, deadline_ms, NULL)) {
            rc = -ETIMEDOUT;
            break;
        }
        iters += 1u;
    }
    if (!got_init && rc == 0) {
        rc = -ETIMEDOUT;
    }

    /* Immediately free 100% of 4 KB PAGEFIXED staging pages on GSP_INIT_DONE or error. */
    nv9x_radix3_free(dev, &gsp->radix3);
    gsp->staging_freed_on_init = 1u;

    if (!got_init || rc != 0) {
        dev->gsp_ready = 0u;
        (void)nv9x_log_write(dev, "GSP_BOOT", "GSP_INIT_DONE wait failed rc=%d", rc);
        return (rc != 0) ? rc : -ETIMEDOUT;
    }

    dev->gsp_ready = 1u;

    memset(&sys_info, 0, sizeof(sys_info));
    sys_info.bar0_phys = dev->bar0_phys;
    sys_info.bar1_phys = dev->bar1_phys;
    sys_info.bar1_size = (uint32_t)dev->bar1_size;
    sys_info.pci_dev_id = (uint32_t)dev->pci_device;
    sys_info.branch_major = NV9X_GSP_BRANCH_MAJOR;
    sys_info.warm_unload_enabled = dev->cfg.warm_dos_unload;
    rc = nv9x_gsp_rpc_call(dev, NV9X_RPC_FN_GSP_SET_SYSTEM_INFO,
                           &sys_info, (uint32_t)sizeof(sys_info), NULL, NULL);
    if (rc != 0) {
        dev->gsp_ready = 0u;
        return rc;
    }

    static_len = (uint32_t)sizeof(gsp->static_info);
    rc = nv9x_gsp_rpc_call(dev, NV9X_RPC_FN_GET_GSP_STATIC_INFO,
                           NULL, 0u, &gsp->static_info, &static_len);
    if (rc != 0) {
        dev->gsp_ready = 0u;
        return rc;
    }
    if (gsp->static_info.fb_length >= (uint64_t)NV9X_BAR1_SIZE) {
        dev->vram_total_bytes = gsp->static_info.fb_length;
    }
    dev->wpr2_lo = gsp->wpr2_lo;

    if (dev->mm == NULL && dev->vram_total_bytes >= (uint64_t)NV9X_BAR1_SIZE) {
        rc = nv9x_mm_init(dev, dev->vram_total_bytes, dev->wpr2_lo);
        if (rc != 0) {
            dev->gsp_ready = 0u;
            return rc;
        }
    }

    (void)nv9x_log_write(dev, "GSP_BOOT",
                         "GSP_INIT_DONE r570 staging_freed=1 vram=%uMB wpr2_lo=0x%llx",
                         (uint32_t)(dev->vram_total_bytes >> 20),
                         (unsigned long long)dev->wpr2_lo);
    return 0;
}

int nv9x_gsp_boot_r570(nv9x_device_t *dev, const char *fw_path)
{
    uint64_t wpr2_lo = 0ULL;
    uint64_t wpr2_hi = 0ULL;
    int rc;

    rc = nv9x_gsp_stage_fw(dev, fw_path);
    if (rc != 0) {
        return rc;
    }

    rc = nv9x_fwsec_carve_wpr2(dev, &wpr2_lo, &wpr2_hi);
    if (rc != 0) {
        nv9x_gsp_release_staging(dev);
        return rc;
    }

    rc = nv9x_gsp_start_and_handshake(dev);
    if (rc != 0) {
        nv9x_gsp_release_staging(dev);
        return rc;
    }
    return 0;
}

static int chan_find(const nv9x_gsp_state_t *gsp, uint32_t pid,
                     uint32_t handle, uint32_t *out_slot)
{
    uint32_t slot_1b = handle & NV9X_GSP_HANDLE_MASK;
    uint32_t slot;
    const nv9x_channel_t *ch;

    if (handle == 0u || slot_1b == 0u || slot_1b > NV9X_MAX_CHANNELS) {
        return -ENOENT;
    }
    slot = slot_1b - 1u;
    ch = &gsp->channels[slot];
    if (ch->in_use == 0u || ch->handle != handle) {
        return -ENOENT;
    }
    if (ch->pid != pid) {
        return -EPERM;
    }
    if (out_slot != NULL) {
        *out_slot = slot;
    }
    return 0;
}

int nv9x_chan_create(nv9x_device_t *dev, uint32_t pid, uint32_t cls_3d,
                     uint32_t *out_chan_handle)
{
    nv9x_gsp_state_t *gsp;
    uint32_t want_cls;
    uint32_t slot = NV9X_MAX_CHANNELS;
    uint32_t i;
    uint32_t handle;
    uint32_t notifier_bo = 0u;
    uint64_t notifier_va = 0ULL;
    int rc;

    if (dev == NULL || out_chan_handle == NULL) {
        return -EINVAL;
    }
    if (dev->gsp == NULL || dev->gsp_ready == 0u) {
        return -ENODEV;
    }
    gsp = dev->gsp;

    if (dev->gpu_desc != NULL) {
        want_cls = (cls_3d == 0u) ? dev->gpu_desc->cls_3d : cls_3d;
        if (want_cls != dev->gpu_desc->cls_3d) {
            return -EINVAL;
        }
    } else {
        if (cls_3d != NV9X_CLS_3D_AMPERE_B && cls_3d != NV9X_CLS_3D_ADA_A) {
            return -EINVAL;
        }
        want_cls = cls_3d;
    }

    for (i = 0u; i < NV9X_MAX_CHANNELS; ++i) {
        if (gsp->channels[i].in_use == 0u) {
            slot = i;
            break;
        }
    }
    if (slot == NV9X_MAX_CHANNELS) {
        return -ENOMEM;
    }

    if (dev->mm != NULL) {
        rc = nv9x_bo_alloc(dev, pid, NV9X_HEAP_BAR1_UC, 4096ULL, 4096u,
                           &notifier_bo, &notifier_va, NULL);
        if (rc != 0) {
            return rc;
        }
    }

    handle = (gsp->next_chan_gen << NV9X_GSP_HANDLE_SHIFT) | (slot + 1u);
    gsp->next_chan_gen += 1u;
    if (gsp->next_chan_gen == 0u || gsp->next_chan_gen > NV9X_GSP_MAX_CHAN_GEN) {
        gsp->next_chan_gen = 1u;
    }

    {
        nv9x_gsp_rm_alloc_req_t alloc_req;
        memset(&alloc_req, 0, sizeof(alloc_req));
        alloc_req.client_handle = NV9X_RM_CLIENT_HANDLE;
        alloc_req.parent_handle = NV9X_RM_DEVICE_HANDLE;
        alloc_req.object_handle = handle;
        alloc_req.hclass = NV9X_CLS_GPFIFO;
        alloc_req.cls_3d = want_cls;
        alloc_req.pid = pid;
        alloc_req.notifier_gpu_va = notifier_va;
        rc = nv9x_gsp_rpc_call(dev, NV9X_RPC_FN_GSP_RM_ALLOC,
                               &alloc_req, (uint32_t)sizeof(alloc_req),
                               NULL, NULL);
        if (rc != 0) {
            if (notifier_bo != 0u) {
                (void)nv9x_bo_free(dev, pid, notifier_bo);
            }
            return rc;
        }
    }

    memset(&gsp->channels[slot], 0, sizeof(gsp->channels[slot]));
    gsp->channels[slot].handle = handle;
    gsp->channels[slot].pid = pid;
    gsp->channels[slot].cls_3d = want_cls;
    gsp->channels[slot].notifier_bo_handle = notifier_bo;
    gsp->channels[slot].notifier_gpu_va = notifier_va;
    gsp->channels[slot].in_use = 1u;
    gsp->live_channel_count += 1u;

    *out_chan_handle = handle;
    return 0;
}

static void chan_release_slot(nv9x_device_t *dev, nv9x_gsp_state_t *gsp,
                              uint32_t slot)
{
    nv9x_channel_t *ch = &gsp->channels[slot];

    if (ch->in_use == 0u) {
        return;
    }
    if (dev->gsp_ready != 0u) {
        nv9x_gsp_rm_free_req_t free_req;
        memset(&free_req, 0, sizeof(free_req));
        free_req.client_handle = NV9X_RM_CLIENT_HANDLE;
        free_req.object_handle = ch->handle;
        (void)nv9x_gsp_rpc_call(dev, NV9X_RPC_FN_FREE,
                                &free_req, (uint32_t)sizeof(free_req),
                                NULL, NULL);
    }
    if (ch->notifier_bo_handle != 0u && dev->mm != NULL) {
        (void)nv9x_bo_free(dev, ch->pid, ch->notifier_bo_handle);
    }
    memset(ch, 0, sizeof(*ch));
    if (gsp->live_channel_count > 0u) {
        gsp->live_channel_count -= 1u;
    }
}

int nv9x_chan_destroy(nv9x_device_t *dev, uint32_t pid, uint32_t chan_handle)
{
    uint32_t slot = 0u;
    int rc;

    if (dev == NULL || dev->gsp == NULL) {
        return -ENODEV;
    }
    rc = chan_find(dev->gsp, pid, chan_handle, &slot);
    if (rc != 0) {
        return rc;
    }
    chan_release_slot(dev, dev->gsp, slot);
    return 0;
}

static int chan_validate_pushbuf(const uint32_t *words, uint32_t num_dwords)
{
    uint32_t pos = 0u;

    while (pos < num_dwords) {
        uint32_t hdr = words[pos++];
        uint32_t op = (hdr >> 29) & 0x7u;
        uint32_t cnt = (hdr >> 16) & 0x1FFFu;

        if (op == NV9X_PB_OP_INLINE) {
            continue;
        }
        if (op != NV9X_PB_OP_INC_METHOD &&
            op != NV9X_PB_OP_NON_INC &&
            op != NV9X_PB_OP_ONE_INC) {
            return -EINVAL;
        }
        if (cnt > (num_dwords - pos)) {
            return -EINVAL;
        }
        pos += cnt;
    }
    return 0;
}

int nv9x_chan_submit(nv9x_device_t *dev, uint32_t pid,
                     const nv9x_chan_submit_req_t *req, uint64_t *out_fence)
{
    nv9x_gsp_state_t *gsp;
    nv9x_channel_t *ch;
    uint32_t slot = 0u;
    int rc;

    if (dev == NULL || req == NULL || req->num_dwords == 0u) {
        return -EINVAL;
    }
    if (dev->gsp == NULL || dev->gsp_ready == 0u) {
        return -ENODEV;
    }
    gsp = dev->gsp;
    rc = chan_find(gsp, pid, req->chan_handle, &slot);
    if (rc != 0) {
        return rc;
    }
    ch = &gsp->channels[slot];

    if (req->bo_handle != 0u) {
        uint64_t bo_size = 0ULL;
        uint64_t byte_len = (uint64_t)req->num_dwords * 4ULL;
        rc = nv9x_bo_lookup(dev, pid, req->bo_handle, NULL, NULL, &bo_size, NULL);
        if (rc != 0) {
            return rc;
        }
        if ((uint64_t)req->cmd_offset > bo_size ||
            byte_len > (bo_size - (uint64_t)req->cmd_offset)) {
            return -EINVAL;
        }
    }
    if (req->cmd_user_ptr != 0ULL) {
        const uint32_t *words = (const uint32_t *)(uintptr_t)req->cmd_user_ptr;
        rc = chan_validate_pushbuf(words, req->num_dwords);
        if (rc != 0) {
            return rc;
        }
    } else if (req->bo_handle == 0u) {
        return -EINVAL;
    }

    ch->last_fence += 1ULL;
    ch->completed_fence = ch->last_fence;
    ch->submitted_dwords += req->num_dwords;
    ch->last_cmd_dwords = req->num_dwords;

    if (out_fence != NULL) {
        *out_fence = ch->last_fence;
    }
    return 0;
}

int nv9x_chan_query_fence(const nv9x_device_t *dev, uint32_t pid,
                          nv9x_fence_req_t *req)
{
    uint32_t slot = 0u;
    int rc;

    if (dev == NULL || req == NULL) {
        return -EINVAL;
    }
    if (dev->gsp == NULL) {
        return -ENODEV;
    }
    rc = chan_find(dev->gsp, pid, req->chan_handle, &slot);
    if (rc != 0) {
        return rc;
    }
    req->signaled = (dev->gsp->channels[slot].completed_fence >= req->fence) ? 1u : 0u;
    return 0;
}

int nv9x_chan_wait_fence(nv9x_device_t *dev, uint32_t pid, nv9x_fence_req_t *req)
{
    uint32_t slot = 0u;
    uint64_t deadline_ms;
    uint32_t iters = 0u;
    int rc;

    if (dev == NULL || req == NULL) {
        return -EINVAL;
    }
    if (dev->gsp == NULL) {
        return -ENODEV;
    }
    rc = chan_find(dev->gsp, pid, req->chan_handle, &slot);
    if (rc != 0) {
        return rc;
    }

    deadline_ms = gsp_now_ms(dev) + (uint64_t)req->timeout_ms;
    for (;;) {
        if (dev->gsp->channels[slot].completed_fence >= req->fence) {
            req->signaled = 1u;
            return 0;
        }
        if (req->timeout_ms == 0u ||
            gsp_poll_timed_out(dev, iters, deadline_ms, NULL)) {
            req->signaled = 0u;
            return -ETIMEDOUT;
        }
        iters += 1u;
    }
}

uint32_t nv9x_chan_pid_cleanup(nv9x_device_t *dev, uint32_t pid)
{
    nv9x_gsp_state_t *gsp;
    uint32_t slot;
    uint32_t reclaimed = 0u;

    if (dev == NULL || dev->gsp == NULL) {
        return 0u;
    }
    gsp = dev->gsp;
    for (slot = 0u; slot < NV9X_MAX_CHANNELS; ++slot) {
        if (gsp->channels[slot].in_use != 0u && gsp->channels[slot].pid == pid) {
            chan_release_slot(dev, gsp, slot);
            reclaimed += 1u;
        }
    }
    return reclaimed;
}

static int gsp_try_pcie_flr(nv9x_device_t *dev, uint64_t deadline_ms)
{
    const nv9x_vxd_ops_t *ops;
    uint32_t status;
    uint8_t ptr;
    uint32_t guard;
    uint32_t saved_cmd;
    uint32_t saved_hdr;
    uint32_t saved_bar0_lo;
    uint32_t saved_bar0_hi;
    uint32_t saved_bar1_lo;
    uint32_t saved_bar1_hi;
    uint32_t saved_irq;
    uint32_t devctl;
    uint32_t iters = 0u;
    uint64_t flr_start_ms;
    uint64_t flr_wait_until;
    uint32_t id_rb;

    if (dev->ops == NULL || dev->ops->pci_read32 == NULL ||
        dev->ops->pci_write32 == NULL) {
        return 0;
    }
    ops = dev->ops;
    saved_cmd = ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                dev->pci_fn, NV9X_PCI_REG_COMMAND);
    status = saved_cmd >> 16;
    if ((status & 0x0010u) == 0u) {
        return 0; /* No capabilities list */
    }
    ptr = (uint8_t)(ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                    dev->pci_fn, 0x34u) & 0xFCu);
    for (guard = 0u; guard < 16u && ptr >= 0x40u; ++guard) {
        uint32_t cap = ops->pci_read32(ops->ctx, dev->pci_bus,
                                       dev->pci_dev, dev->pci_fn, ptr);
        if ((cap & 0xFFu) == 0x10u) { /* PCI Express capability */
            uint32_t devcap = ops->pci_read32(ops->ctx, dev->pci_bus,
                                              dev->pci_dev, dev->pci_fn,
                                              (uint16_t)(ptr + 0x04u));
            if ((devcap & (1u << 28)) == 0u) {
                return 0;
            }

            /* Save PCI config space before initiating FLR. */
            saved_hdr = ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                        dev->pci_fn, NV9X_PCI_REG_HEADER_TYPE);
            saved_bar0_lo = ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                            dev->pci_fn, NV9X_PCI_REG_BAR0);
            saved_bar0_hi = ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                            dev->pci_fn, NV9X_PCI_REG_BAR0 + 4u);
            saved_bar1_lo = ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                            dev->pci_fn, NV9X_PCI_REG_BAR0 + 8u);
            saved_bar1_hi = ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                            dev->pci_fn, NV9X_PCI_REG_BAR0 + 12u);
            saved_irq = ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                        dev->pci_fn, NV9X_PCI_REG_IRQ_LINE);
            devctl = ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                     dev->pci_fn, (uint16_t)(ptr + 0x08u));

            /* Never trigger FLR with a 0 ms settle wait after the deadline expired. */
            flr_start_ms = gsp_now_ms(dev);
            if (ops->now_ms != NULL && flr_start_ms >= deadline_ms) {
                (void)nv9x_log_write(dev, "EXIT",
                                     "skipping PCIe FLR: warm-unload deadline expired");
                return -ETIMEDOUT;
            }

            /* Trigger DEVCTL.FLR (bit 15). */
            ops->pci_write32(ops->ctx, dev->pci_bus, dev->pci_dev, dev->pci_fn,
                             (uint16_t)(ptr + 0x08u), devctl | (1u << 15));

            /* Bounded post-FLR settle wait (>= 100 ms, clamped by total watchdog). */
            flr_start_ms = gsp_now_ms(dev);
            flr_wait_until = flr_start_ms + (uint64_t)NV9X_PCIE_FLR_WAIT_MS;
            if (flr_wait_until > deadline_ms) {
                flr_wait_until = deadline_ms;
            }
            if (ops->now_ms != NULL) {
                while (iters < NV9X_GSP_STUCK_CLOCK_LIMIT) {
                    uint64_t now = ops->now_ms(ops->ctx);
                    if (now >= flr_wait_until) {
                        break;
                    }
                    iters += 1u;
                }
            } else {
                for (iters = 0u; iters < NV9X_PCIE_FLR_WAIT_MS; ++iters) {
                    NV9X_COMPILER_BARRIER();
                }
            }

            /* Wait until config space responds with something other than 0xFFFFFFFF. */
            iters = 0u;
            for (;;) {
                id_rb = ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                        dev->pci_fn, NV9X_PCI_REG_VENDOR_ID);
                if (id_rb != 0xFFFFFFFFu) {
                    break;
                }
                if (gsp_poll_timed_out(dev, iters, deadline_ms, NULL)) {
                    (void)nv9x_log_write(dev, "EXIT",
                                         "PCIe FLR timeout waiting for config space");
                    return -ETIMEDOUT;
                }
                iters += 1u;
            }

            /* Restore saved PCI config space (Command last). */
            ops->pci_write32(ops->ctx, dev->pci_bus, dev->pci_dev, dev->pci_fn,
                             NV9X_PCI_REG_HEADER_TYPE, saved_hdr);
            ops->pci_write32(ops->ctx, dev->pci_bus, dev->pci_dev, dev->pci_fn,
                             NV9X_PCI_REG_BAR0, saved_bar0_lo);
            ops->pci_write32(ops->ctx, dev->pci_bus, dev->pci_dev, dev->pci_fn,
                             NV9X_PCI_REG_BAR0 + 4u, saved_bar0_hi);
            ops->pci_write32(ops->ctx, dev->pci_bus, dev->pci_dev, dev->pci_fn,
                             NV9X_PCI_REG_BAR0 + 8u, saved_bar1_lo);
            ops->pci_write32(ops->ctx, dev->pci_bus, dev->pci_dev, dev->pci_fn,
                             NV9X_PCI_REG_BAR0 + 12u, saved_bar1_hi);
            ops->pci_write32(ops->ctx, dev->pci_bus, dev->pci_dev, dev->pci_fn,
                             NV9X_PCI_REG_IRQ_LINE, saved_irq);
            ops->pci_write32(ops->ctx, dev->pci_bus, dev->pci_dev, dev->pci_fn,
                             NV9X_PCI_REG_COMMAND, saved_cmd & 0xFFFFu);

            id_rb = ops->pci_read32(ops->ctx, dev->pci_bus, dev->pci_dev,
                                    dev->pci_fn, NV9X_PCI_REG_VENDOR_ID);
            if (id_rb == 0xFFFFFFFFu) {
                (void)nv9x_log_write(dev, "EXIT",
                                     "PCIe FLR config restore readback failed (0xFFFFFFFF)");
                return -EIO;
            }
            return 0;
        }
        ptr = (uint8_t)((cap >> 8) & 0xFCu);
    }
    return 0;
}

static void gsp_restore_vga_text03(const nv9x_device_t *dev)
{
    static const uint8_t seq_vals[5] = { 0x03u, 0x00u, 0x03u, 0x00u, 0x02u };
    static const uint8_t gc_vals[9] = {
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x10u, 0x0Eu, 0x00u, 0xFFu
    };
    uint8_t i;

    if (dev->ops == NULL || dev->ops->io_out8 == NULL) {
        return;
    }
    /* Standard VGA 80x25 text mode 03h registers (no card VBIOS INT 10h). */
    dev->ops->io_out8(dev->ops->ctx, 0x03C2u, 0x67u);
    for (i = 0u; i < 5u; ++i) {
        dev->ops->io_out8(dev->ops->ctx, 0x03C4u, i);
        dev->ops->io_out8(dev->ops->ctx, 0x03C5u, seq_vals[i]);
    }
    for (i = 0u; i < 9u; ++i) {
        dev->ops->io_out8(dev->ops->ctx, 0x03CEu, i);
        dev->ops->io_out8(dev->ops->ctx, 0x03CFu, gc_vals[i]);
    }
    dev->ops->io_out8(dev->ops->ctx, 0x03D4u, 0x0Au);
    dev->ops->io_out8(dev->ops->ctx, 0x03D5u, 0x0Du);
    dev->ops->io_out8(dev->ops->ctx, 0x03D4u, 0x0Bu);
    dev->ops->io_out8(dev->ops->ctx, 0x03D5u, 0x0Eu);
}

int nv9x_gsp_warm_unload(nv9x_device_t *dev, uint32_t timeout_ms)
{
    nv9x_gsp_state_t *gsp;
    uint64_t start_ms;
    uint64_t deadline_ms;
    uint64_t now_ms = 0ULL;
    uint64_t elapsed_ms;
    uint32_t iters = 0u;
    int unlocked = 0;
    int flr_rc;

    if (dev == NULL || dev->ops == NULL) {
        return -EINVAL;
    }
    if (timeout_ms == 0u) {
        timeout_ms = NV9X_WARM_UNLOAD_TIMEOUT_MS;
    }
    if (dev->cfg.warm_dos_unload == 0u) {
        (void)nv9x_log_write(dev, "EXIT", "WarmDosUnload=0; skipping GSP unload");
        return 0;
    }

    gsp = dev->gsp;
    if (gsp == NULL || dev->gsp_ready == 0u || dev->bar0_lin == NULL ||
        dev->ops->mmio_read32 == NULL || dev->ops->mmio_write32 == NULL) {
        if (gsp != NULL) {
            nv9x_radix3_free(dev, &gsp->radix3);
        }
        return 0;
    }

    start_ms = gsp_now_ms(dev);
    deadline_ms = start_ms + (uint64_t)timeout_ms;

    /* Step 1: Notify GSP-RM via UNLOADING_GUEST_DRIVER (47). */
    (void)gsp_rpc_call_deadline(dev, NV9X_RPC_FN_UNLOADING_GUEST_DRIVER,
                                NULL, 0u, NULL, NULL, deadline_ms);

    /* Step 2: Launch booter_unload on SEC2 to tear down GSP and unlock WPR2. */
    gsp_mmio_wr(dev, NV9X_PSEC_FALCON_MAILBOX0, NV9X_BOOTER_UNLOAD_CMD);
    gsp_mmio_wr(dev, NV9X_PSEC_FALCON_OS, NV9X_GSP_BRANCH_MAJOR);
    gsp_mmio_wr(dev, NV9X_PSEC_FALCON_CPUCTL, NV9X_PFALCON_CPUCTL_STARTCPU);

    /* Step 3: Poll WPR2 unlock strictly within watchdog deadline (no log calls inside loop). */
    for (;;) {
        uint32_t lo_reg = gsp_mmio_rd(dev, NV9X_PFB_PRI_MMU_WPR2_ADDR_LO);
        uint32_t hi_reg = gsp_mmio_rd(dev, NV9X_PFB_PRI_MMU_WPR2_ADDR_HI);
        uint64_t lo_addr = NV9X_WPR2_DECODE_ADDR(lo_reg);
        uint64_t hi_addr = NV9X_WPR2_DECODE_ADDR(hi_reg);

        if (hi_reg == 0u || hi_addr <= lo_addr) {
            unlocked = 1;
            break;
        }
        if (gsp_poll_timed_out(dev, iters, deadline_ms, &now_ms)) {
            elapsed_ms = (dev->ops->now_ms != NULL) ? (now_ms - start_ms) : 0ULL;
            dev->gsp_ready = 0u;
            nv9x_radix3_free(dev, &gsp->radix3);
            (void)nv9x_log_write(dev, "EXIT",
                                 "warm unload TIMEOUT after %llu ms (limit=%u ms); proceeding non-blocking",
                                 (unsigned long long)elapsed_ms, timeout_ms);
            return -ETIMEDOUT;
        }
        iters += 1u;
    }

    if (!unlocked) {
        elapsed_ms = (dev->ops->now_ms != NULL) ? (gsp_now_ms(dev) - start_ms) : 0ULL;
        dev->gsp_ready = 0u;
        nv9x_radix3_free(dev, &gsp->radix3);
        (void)nv9x_log_write(dev, "EXIT",
                             "warm unload TIMEOUT after %llu ms (limit=%u ms); proceeding non-blocking",
                             (unsigned long long)elapsed_ms, timeout_ms);
        return -ETIMEDOUT;
    }

    flr_rc = gsp_try_pcie_flr(dev, deadline_ms);
    if (flr_rc != 0) {
        dev->gsp_ready = 0u;
        dev->wpr2_lo = 0ULL;
        gsp->wpr2_lo = 0ULL;
        gsp->wpr2_hi = 0ULL;
        gsp->wpr2_unlocked = 1u;
        nv9x_radix3_free(dev, &gsp->radix3);
        return flr_rc;
    }
    gsp_restore_vga_text03(dev);

    dev->gsp_ready = 0u;
    dev->wpr2_lo = 0ULL;
    gsp->wpr2_lo = 0ULL;
    gsp->wpr2_hi = 0ULL;
    gsp->wpr2_unlocked = 1u;
    gsp->vga_text03_restored = 1u;
    nv9x_radix3_free(dev, &gsp->radix3);

    elapsed_ms = (dev->ops->now_ms != NULL) ? (gsp_now_ms(dev) - start_ms) : 0ULL;
    (void)nv9x_log_write(dev, "EXIT",
                         "warm unload complete in %llu ms (WPR2 unlocked, VGA 03h restored)",
                         (unsigned long long)elapsed_ms);
    return 0;
}

void nv9x_gsp_destroy(nv9x_device_t *dev)
{
    nv9x_gsp_state_t *gsp;

    if (dev == NULL || dev->gsp == NULL) {
        return;
    }
    gsp = dev->gsp;
    nv9x_radix3_free(dev, &gsp->radix3);
    memset(gsp, 0, sizeof(*gsp));
    dev->gsp = NULL;
    dev->gsp_ready = 0u;
}
