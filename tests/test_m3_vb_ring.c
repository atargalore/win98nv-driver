/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_mock_hw.h"
#include "nv9x_pushbuf.h"
#include "vxd_platform.h"
#include "dd32_shared.h"

/* ------------------------------------------------------------------ */
/* Helpers (synthetic GSP FW + mock VxD transport + pushbuf parser)   */
/* ------------------------------------------------------------------ */

#define VB_EV_DMA_COPY 1u
#define VB_EV_DMA_WAIT 2u
#define VB_EV_BO_UNMAP 3u
#define VB_EV_BO_FREE  4u

typedef struct vb_mock_transport {
    nv9x_device_t *dev;
    uintptr_t      next_handle;
    uint32_t       dma_copy_ioctls;
    uint32_t       wait_dma_calls;
    uint32_t       dma_wait_busy_once;
    uint32_t       dma_wait_err_once;
    uint32_t       last_dma_src_handle;
    uint32_t       last_dma_dst_handle;
    uint64_t       last_dma_src_off;
    uint64_t       last_dma_dst_off;
    uint64_t       last_dma_size;
    uint64_t       last_waited_dma_fence;
    uint32_t       ev_count;
    uint8_t        ev_log[64];
    struct {
        uintptr_t handle;
        uint32_t  pid;
        uint8_t   open;
    } slots[64];
} vb_mock_transport_t;

typedef struct vb_mock_ring_fence {
    nv9x_vb_ring_t *ring;
    uint32_t        calls;
    uint32_t        last_donotwait;
    uint32_t        last_timeout_ms;
    uint64_t        waited_fences[16];
    int             force_busy;
    int             force_err;
} vb_mock_ring_fence_t;

typedef struct parsed_method {
    uint32_t subc;
    uint32_t method;
    uint32_t value;
} parsed_method_t;

static void mock_log_ev(vb_mock_transport_t *t, uint8_t ev)
{
    if (t->ev_count < 64u) {
        t->ev_log[t->ev_count++] = ev;
    }
}

static uintptr_t mock_open(void *user_ctx, uint32_t pid)
{
    vb_mock_transport_t *t = (vb_mock_transport_t *)user_ctx;
    uintptr_t h = t->next_handle++;
    uint32_t i;

    for (i = 0u; i < 64u; ++i) {
        if (t->slots[i].open == 0u && t->slots[i].handle == 0u) {
            t->slots[i].handle = h;
            t->slots[i].pid = pid;
            t->slots[i].open = 1u;
            return h;
        }
    }
    assert(0 && "mock slot table exhausted");
    return 0u;
}

static void mock_close(void *user_ctx, uint32_t pid, uintptr_t handle)
{
    vb_mock_transport_t *t = (vb_mock_transport_t *)user_ctx;
    uint32_t i;

    for (i = 0u; i < 64u; ++i) {
        if (t->slots[i].handle == handle && t->slots[i].pid == pid) {
            t->slots[i].open = 0u;
            return;
        }
    }
    assert(0 && "closing unknown handle");
}

static int mock_wait_dma_fence(void *user_ctx, uint32_t pid,
                               uint64_t fence, uint32_t timeout_ms,
                               uint32_t donotwait)
{
    vb_mock_transport_t *t = (vb_mock_transport_t *)user_ctx;
    (void)pid;
    (void)timeout_ms;

    t->wait_dma_calls += 1u;
    t->last_waited_dma_fence = fence;
    mock_log_ev(t, VB_EV_DMA_WAIT);
    if (t->dma_wait_err_once != 0u) {
        t->dma_wait_err_once = 0u;
        return -1;
    }
    if (donotwait != 0u && t->dma_wait_busy_once != 0u) {
        t->dma_wait_busy_once = 0u;
        return 1;
    }
    return 0;
}

static int mock_ioctl(void *user_ctx, uint32_t pid, uintptr_t handle,
                      uint32_t code,
                      const void *in_buf, uint32_t in_len,
                      void *out_buf, uint32_t out_len,
                      uint32_t *bytes_ret)
{
    vb_mock_transport_t *t = (vb_mock_transport_t *)user_ctx;
    (void)handle;

    if (code == NV9X_IOCTL_BO_DMA_COPY) {
        t->dma_copy_ioctls += 1u;
        mock_log_ev(t, VB_EV_DMA_COPY);
        if (in_buf != NULL && in_len >= (uint32_t)sizeof(nv9x_dma_copy_req_t)) {
            nv9x_dma_copy_req_t req;
            memcpy(&req, in_buf, sizeof(req));
            t->last_dma_src_handle = req.src_handle;
            t->last_dma_dst_handle = req.dst_handle;
            t->last_dma_src_off = req.src_off;
            t->last_dma_dst_off = req.dst_off;
            t->last_dma_size = req.size;
        }
    } else if (code == NV9X_IOCTL_BO_UNMAP) {
        mock_log_ev(t, VB_EV_BO_UNMAP);
    } else if (code == NV9X_IOCTL_BO_FREE) {
        mock_log_ev(t, VB_EV_BO_FREE);
    }

    return nv9x_vxd_ioctl(t->dev, pid, code, in_buf, in_len,
                          out_buf, out_len, bytes_ret);
}

static int mock_ring_wait_fence(void *user_ctx, uint64_t fence,
                                uint32_t timeout_ms, uint32_t donotwait)
{
    vb_mock_ring_fence_t *f = (vb_mock_ring_fence_t *)user_ctx;

    if (f->calls < 16u) {
        f->waited_fences[f->calls] = fence;
    }
    f->calls += 1u;
    f->last_timeout_ms = timeout_ms;
    f->last_donotwait = donotwait;

    if (f->force_err != 0) {
        return -EIO;
    }
    if (f->force_busy != 0) {
        return 1;
    }
    if (f->ring != NULL && fence > f->ring->completed_fence) {
        f->ring->completed_fence = fence;
    }
    return 0;
}

static void wr_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr_le64(uint8_t *p, uint64_t v)
{
    wr_le32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr_le32(p + 4, (uint32_t)(v >> 32));
}

static void wr_shdr64(uint8_t *sh, uint32_t name_off, uint32_t type,
                      uint64_t offset, uint64_t size)
{
    memset(sh, 0, 64u);
    wr_le32(sh + 0x00, name_off);
    wr_le32(sh + 0x04, type);
    wr_le64(sh + 0x18, offset);
    wr_le64(sh + 0x20, size);
}

static uint8_t *build_synthetic_gsp_fw(size_t *out_size)
{
    static const char shstrtab[] =
        "\0.shstrtab\0.fwversion\0.fwsignature_ga10x\0.fwimage\0";
    const char *ver_str = "570.144.00";
    const size_t shstr_off = 64u;
    const size_t shstr_sz = sizeof(shstrtab);
    const size_t ver_off = (shstr_off + shstr_sz + 15u) & ~15u;
    const size_t ver_sz = strlen(ver_str) + 1u;
    const size_t sig_off = (ver_off + ver_sz + 15u) & ~15u;
    const size_t sig_sz = 384u;
    const size_t img_off = (sig_off + sig_sz + 4095u) & ~4095u;
    const size_t img_sz = 16384u;
    const size_t shoff = (img_off + img_sz + 15u) & ~15u;
    const uint16_t shnum = 5u;
    const size_t total = shoff + ((size_t)shnum * 64u);
    uint8_t *buf = (uint8_t *)calloc(1u, total);

    assert(buf != NULL);
    buf[0] = 0x7Fu; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
    buf[4] = 2u; buf[5] = 1u; buf[6] = 1u;
    wr_le16(buf + 16, 2u);
    wr_le16(buf + 18, 62u);
    wr_le32(buf + 20, 1u);
    wr_le64(buf + 40, (uint64_t)shoff);
    wr_le16(buf + 52, 64u);
    wr_le16(buf + 58, 64u);
    wr_le16(buf + 60, shnum);
    wr_le16(buf + 62, 1u);

    memcpy(buf + shstr_off, shstrtab, shstr_sz);
    memcpy(buf + ver_off, ver_str, ver_sz);
    memset(buf + sig_off, 0x5Au, sig_sz);
    memset(buf + img_off, 0xA5u, img_sz);

    wr_shdr64(buf + shoff + (1u * 64u), 1u,  3u, (uint64_t)shstr_off, (uint64_t)shstr_sz);
    wr_shdr64(buf + shoff + (2u * 64u), 11u, 1u, (uint64_t)ver_off,   (uint64_t)ver_sz);
    wr_shdr64(buf + shoff + (3u * 64u), 22u, 1u, (uint64_t)sig_off,   (uint64_t)sig_sz);
    wr_shdr64(buf + shoff + (4u * 64u), 41u, 1u, (uint64_t)img_off,   (uint64_t)img_sz);

    *out_size = total;
    return buf;
}

static void setup_ctx(nv9x_device_t *dev, nv9x_mock_hw_t **out_hw,
                      uint8_t **out_fw, vb_mock_transport_t *tr,
                      nv9x_dd_ctx_t *ctx)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)calloc(1u, sizeof(*hw));
    size_t fw_sz = 0u;
    uint8_t *fw = build_synthetic_gsp_fw(&fw_sz);
    nv9x_dd32_vxd_transport_t vxd_tr;

    assert(hw != NULL);
    nv9x_mock_hw_init(hw, 0x2684u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 24ULL * 1024ULL * 1024ULL * 1024ULL);
    hw->clock_ms = 1000ULL;
    hw->clock_step_ms = 1ULL;
    hw->disp_vtotal = 813u;
    hw->disp_scanline = 100u;
    nv9x_mock_hw_install_vbios_fwsec(hw, 0x100u);
    assert(nv9x_mock_hw_register_file(hw, NV9X_GSP_DEFAULT_FW_PATH, fw,
                                      (uint64_t)fw_sz) == 0);
    nv9x_vxd_init_device(dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(dev, NV9X_STAGE_FULL) == 0);

    memset(tr, 0, sizeof(*tr));
    tr->dev = dev;
    tr->next_handle = 0x2001u;

    memset(&vxd_tr, 0, sizeof(vxd_tr));
    vxd_tr.user_ctx = tr;
    vxd_tr.open_fn = mock_open;
    vxd_tr.close_fn = mock_close;
    vxd_tr.ioctl_fn = mock_ioctl;
    vxd_tr.wait_dma_fence_fn = mock_wait_dma_fence;

    nv9x_dd32_reset_handle_table();
    nv9x_dd32_set_vxd_transport(&vxd_tr);

    memset(ctx, 0, sizeof(*ctx));
    assert(nv9x_ddraw_init(ctx, 300u) == 0);

    *out_hw = hw;
    *out_fw = fw;
}

static void teardown_ctx(nv9x_device_t *dev, nv9x_mock_hw_t *hw, uint8_t *fw,
                         nv9x_dd_ctx_t *ctx)
{
    nv9x_ddraw_shutdown(ctx);
    nv9x_dd32_reset_handle_table();
    assert(nv9x_vxd_system_exit(dev) == 0);
    nv9x_gsp_destroy(dev);
    nv9x_mm_destroy(dev);
    free(fw);
    free(hw);
}

static uint32_t parse_inc_stream(const uint32_t *words, uint32_t dword_count,
                                 parsed_method_t *out, uint32_t max_out)
{
    uint32_t idx = 0u;
    uint32_t produced = 0u;

    while (idx < dword_count) {
        uint32_t hdr = words[idx++];
        uint32_t op = (hdr >> 29) & 0x7u;
        uint32_t count = (hdr >> 16) & 0x1FFFu;
        uint32_t subc = (hdr >> 13) & 0x7u;
        uint32_t method = (hdr & 0x1FFFu) << 2;
        uint32_t j;

        assert(op == NV9X_PB_OP_INC_METHOD);
        assert(count <= dword_count - idx);
        for (j = 0u; j < count; ++j) {
            if (produced < max_out) {
                out[produced].subc = subc;
                out[produced].method = method + (j * 4u);
                out[produced].value = words[idx + j];
                produced += 1u;
            }
        }
        idx += count;
    }
    return produced;
}

static int find_method(const parsed_method_t *m, uint32_t n,
                       uint32_t method, uint32_t *out_val)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        if (m[i].method == method) {
            if (out_val != NULL) {
                *out_val = m[i].value;
            }
            return 1;
        }
    }
    return 0;
}

static void assert_no_c8b5(const uint32_t *words, uint32_t n)
{
    uint32_t i;
    for (i = 0u; i < n; ++i) {
        assert(words[i] != 0xC8B5u);
    }
}

/* ------------------------------------------------------------------ */
/* Tests                                                              */
/* ------------------------------------------------------------------ */

static void test_static_vb_ib_high_vram_and_c7b5_bounce(void)
{
    nv9x_device_t dev;
    nv9x_mock_hw_t *hw = NULL;
    uint8_t *fw = NULL;
    vb_mock_transport_t tr;
    nv9x_dd_ctx_t *ctx = (nv9x_dd_ctx_t *)calloc(1u, sizeof(*ctx));
    nv9x_hw_buf_t *vb = NULL;
    nv9x_hw_buf_t *ib = NULL;
    void *ptr = NULL;
    parsed_method_t m[32];
    uint32_t nm;
    uint32_t val = 0u;
    uint32_t dma_before;
    uint32_t saved_bounce_bo;
    uint64_t saved_bounce_ptr;

    assert(ctx != NULL);
    setup_ctx(&dev, &hw, &fw, &tr, ctx);

    /* Static VB and IB allocate in High VRAM (>= 0x10000000). */
    assert(nv9x_vb_create(ctx, 4096u, 0u, 0, &vb) == 0);
    assert(vb != NULL && vb->heap == NV9X_HEAP_VRAM_ONLY);
    assert(vb->vram_off >= NV9X_HIGH_VRAM_OFF);
    assert(vb->is_dynamic == 0u && vb->is_index_buf == 0u);
    assert(nv9x_vb_bind_gpu_va(vb) == vb->gpu_va && vb->gpu_va != 0ULL);

    assert(nv9x_vb_create(ctx, 2048u, NV9X_BUF_USAGE_WRITEONLY, 1, &ib) == 0);
    assert(ib != NULL && ib->heap == NV9X_HEAP_VRAM_ONLY);
    assert(ib->vram_off >= NV9X_HIGH_VRAM_OFF);
    assert(ib->is_dynamic == 0u && ib->is_index_buf == 1u);

    /* WRITEONLY Lock skips readback; Unlock uploads via 0xC7B5 and waits before unmap/free. */
    dma_before = tr.dma_copy_ioctls;
    tr.ev_count = 0u;
    tr.wait_dma_calls = 0u;
    assert(nv9x_vb_lock(ctx, vb, 0u, 4096u, NV9X_BUF_LOCK_WRITEONLY, &ptr) == 0);
    assert(ptr != NULL);
    assert(vb->bounce_bo_handle != 0u);
    assert(vb->bounce_vram_off >= NV9X_BAR1_LOCKABLE_OFF &&
           vb->bounce_vram_off < NV9X_BAR1_UC_OFF);
    assert(tr.dma_copy_ioctls == dma_before);
    assert(tr.wait_dma_calls == 0u);
    assert((uintptr_t)ptr == (uintptr_t)vb->bounce_cpu_ptr);
    assert(nv9x_vb_unlock(ctx, vb, 0u) == 0);
    assert(tr.dma_copy_ioctls == dma_before + 1u);
    assert(tr.wait_dma_calls == 1u);
    assert(tr.last_dma_dst_handle == vb->bo_handle);
    assert(tr.last_dma_src_off == 0ULL && tr.last_dma_dst_off == 0ULL &&
           tr.last_dma_size == 4096ULL);
    assert(tr.ev_count == 4u &&
           tr.ev_log[0] == VB_EV_DMA_COPY &&
           tr.ev_log[1] == VB_EV_DMA_WAIT &&
           tr.ev_log[2] == VB_EV_BO_UNMAP &&
           tr.ev_log[3] == VB_EV_BO_FREE);
    assert(vb->bounce_bo_handle == 0u);
    assert_no_c8b5(ctx->last_pb, ctx->last_pb_dwords);
    nm = parse_inc_stream(ctx->last_pb, ctx->last_pb_dwords, m, 32u);
    assert(find_method(m, nm, NV9X_METH_SET_OBJECT, &val) && val == NV9X_CLS_CE);

    /* Partial WRITEONLY lock uploads only [off, off + len) and returns bounce_cpu_ptr + off. */
    dma_before = tr.dma_copy_ioctls;
    assert(nv9x_vb_lock(ctx, ib, 128u, 256u, NV9X_BUF_LOCK_WRITEONLY, &ptr) == 0);
    assert((uintptr_t)ptr == (uintptr_t)ib->bounce_cpu_ptr + 128u);
    assert(nv9x_vb_unlock(ctx, ib, 0u) == 0);
    assert(tr.dma_copy_ioctls == dma_before + 1u);
    assert(tr.last_dma_src_off == 128ULL && tr.last_dma_dst_off == 128ULL &&
           tr.last_dma_size == 256ULL);

    /* READONLY Lock reads back via 0xC7B5; Unlock skips upload. */
    dma_before = tr.dma_copy_ioctls;
    tr.ev_count = 0u;
    assert(nv9x_vb_lock(ctx, vb, 0u, 0u, NV9X_BUF_LOCK_READONLY, &ptr) == 0);
    assert(tr.dma_copy_ioctls == dma_before + 1u);
    assert(tr.last_dma_src_handle == vb->bo_handle);
    assert(tr.ev_count == 2u &&
           tr.ev_log[0] == VB_EV_DMA_COPY &&
           tr.ev_log[1] == VB_EV_DMA_WAIT);
    tr.ev_count = 0u;
    assert(nv9x_vb_unlock(ctx, vb, 0u) == 0);
    assert(tr.dma_copy_ioctls == dma_before + 1u);
    assert(tr.ev_count == 2u &&
           tr.ev_log[0] == VB_EV_BO_UNMAP &&
           tr.ev_log[1] == VB_EV_BO_FREE);

    /* DONOTWAIT Lock while readback DMA fence is busy keeps bounce BO attached (no UAF). */
    dma_before = tr.dma_copy_ioctls;
    tr.dma_wait_busy_once = 1u;
    tr.ev_count = 0u;
    ptr = (void *)0x1234u;
    assert(nv9x_vb_lock(ctx, vb, 0u, 1024u,
                        NV9X_BUF_LOCK_READONLY | NV9X_BUF_LOCK_DONOTWAIT,
                        &ptr) == -EBUSY);
    assert(ptr == NULL);
    assert(vb->locked == 0u && vb->bounce_bo_handle != 0u &&
           vb->bounce_readback_pending == 1u && vb->last_dma_fence != 0ULL);
    saved_bounce_bo = vb->bounce_bo_handle;
    saved_bounce_ptr = vb->bounce_cpu_ptr;
    assert(tr.ev_count == 2u &&
           tr.ev_log[0] == VB_EV_DMA_COPY &&
           tr.ev_log[1] == VB_EV_DMA_WAIT);

    /* Retry reuses cached readback bounce BO with zero second DMA copy. */
    tr.ev_count = 0u;
    assert(nv9x_vb_lock(ctx, vb, 0u, 1024u,
                        NV9X_BUF_LOCK_READONLY | NV9X_BUF_LOCK_DONOTWAIT,
                        &ptr) == 0);
    assert(tr.dma_copy_ioctls == dma_before + 1u);
    assert(vb->bounce_bo_handle == saved_bounce_bo);
    assert(vb->bounce_readback_pending == 0u);
    assert((uintptr_t)ptr == (uintptr_t)saved_bounce_ptr);
    assert(tr.ev_count == 1u && tr.ev_log[0] == VB_EV_DMA_WAIT);
    assert(nv9x_vb_unlock(ctx, vb, 0u) == 0);
    assert(vb->bounce_bo_handle == 0u);

    /* Fail-closed Unlock when upload DMA wait fails: keep bounce BO attached. */
    assert(nv9x_vb_lock(ctx, vb, 0u, 4096u, NV9X_BUF_LOCK_WRITEONLY, &ptr) == 0);
    saved_bounce_bo = vb->bounce_bo_handle;
    tr.dma_wait_err_once = 1u;
    tr.ev_count = 0u;
    assert(nv9x_vb_unlock(ctx, vb, 0u) < 0);
    assert(vb->bounce_bo_handle == saved_bounce_bo &&
           vb->bounce_upload_pending == 1u &&
           vb->last_dma_fence != 0ULL);
    assert(tr.ev_count == 2u &&
           tr.ev_log[0] == VB_EV_DMA_COPY &&
           tr.ev_log[1] == VB_EV_DMA_WAIT);

    /* Subsequent Lock waits on prior upload fence and releases old BO cleanly. */
    tr.ev_count = 0u;
    assert(nv9x_vb_lock(ctx, vb, 0u, 4096u, NV9X_BUF_LOCK_WRITEONLY, &ptr) == 0);
    assert(vb->bounce_upload_pending == 0u);
    assert(tr.ev_count >= 3u &&
           tr.ev_log[0] == VB_EV_DMA_WAIT &&
           tr.ev_log[1] == VB_EV_BO_UNMAP &&
           tr.ev_log[2] == VB_EV_BO_FREE);
    assert(nv9x_vb_unlock(ctx, vb, 0u) == 0);

    /* R/W non-DISCARD reads back + uploads; R/W DISCARD skips readback + uploads. */
    dma_before = tr.dma_copy_ioctls;
    assert(nv9x_vb_lock(ctx, vb, 0u, 4096u, 0u, &ptr) == 0);
    assert(tr.dma_copy_ioctls == dma_before + 1u);
    assert(nv9x_vb_unlock(ctx, vb, 0u) == 0);
    assert(tr.dma_copy_ioctls == dma_before + 2u);

    dma_before = tr.dma_copy_ioctls;
    assert(nv9x_vb_lock(ctx, vb, 0u, 4096u, NV9X_BUF_LOCK_DISCARD, &ptr) == 0);
    assert(tr.dma_copy_ioctls == dma_before);
    assert(nv9x_vb_unlock(ctx, vb, 1u) == 0);
    assert(tr.dma_copy_ioctls == dma_before + 1u);

    /* Unsignaled channel fence=1 fails closed on DONOTWAIT lock until CHAN_SUBMIT completes it. */
    assert(nv9x_vb_lock(ctx, vb, 0u, 256u,
                        NV9X_BUF_LOCK_WRITEONLY | NV9X_BUF_LOCK_DONOTWAIT,
                        &ptr) == -EBUSY);
    assert(ptr == NULL && vb->last_fence == 1u);
    {
        nv9x_pb_t pb;
        uint32_t pb_buf[4];
        nv9x_chan_submit_req_t sreq;
        uint32_t ret_bytes = 0u;
        nv9x_pb_init(&pb, pb_buf, 4u);
        assert(nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_METH_SET_OBJECT,
                              NV9X_CLS_CE) == 0);
        memset(&sreq, 0, sizeof(sreq));
        sreq.cmd_user_ptr = (uint64_t)(uintptr_t)pb_buf;
        sreq.chan_handle = ctx->chan_handle;
        sreq.num_dwords = pb.count_dwords;
        assert(nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_CHAN_SUBMIT,
                               &sreq, (uint32_t)sizeof(sreq),
                               &sreq, (uint32_t)sizeof(sreq), &ret_bytes) == 0);
        assert(sreq.fence_out >= 1u);
    }
    assert(nv9x_vb_lock(ctx, vb, 0u, 256u,
                        NV9X_BUF_LOCK_WRITEONLY | NV9X_BUF_LOCK_DONOTWAIT,
                        &ptr) == 0);
    assert(nv9x_vb_unlock(ctx, vb, 0u) == 0);

    assert(nv9x_vb_destroy(ctx, ib) == 0);
    assert(nv9x_vb_destroy(ctx, vb) == 0);
    teardown_ctx(&dev, hw, fw, ctx);
    free(ctx);
    printf("[PASS] test_static_vb_ib_high_vram_and_c7b5_bounce\n");
}

static void test_dynamic_vb_nooverwrite_and_discard(void)
{
    uint8_t ring_mem[16384];
    nv9x_vb_ring_t ring;
    vb_mock_ring_fence_t fcb;
    nv9x_dd_ctx_t ctx;
    nv9x_hw_buf_t *vb = NULL;
    nv9x_hw_buf_t *ib = NULL;
    void *p1 = NULL;
    void *p2 = NULL;
    void *p3 = NULL;
    uint64_t va1;
    uint64_t va2;
    uint32_t off_after_first;

    memset(ring_mem, 0, sizeof(ring_mem));
    memset(&ctx, 0, sizeof(ctx));
    memset(&fcb, 0, sizeof(fcb));
    ctx.pid = 400u;
    ctx.initialized = 1u;

    assert(nv9x_vb_ring_init(&ring, 0x04000000ULL, (uint32_t)sizeof(ring_mem),
                             ring_mem) == 0);
    fcb.ring = &ring;
    nv9x_vb_ring_set_fence_cb(&ring, mock_ring_wait_fence, &fcb);
    ctx.vb_ib_ring = &ring;

    /* Non-256-aligned size rounds slice footprint up to 256 bytes. */
    assert(nv9x_vb_create(&ctx, 1000u, NV9X_BUF_USAGE_DYNAMIC, 0, &vb) == 0);
    assert(vb->is_dynamic == 1u && vb->alloc_size == 1024u);
    assert(nv9x_vb_bind_gpu_va(vb) == 0ULL); /* Not yet locked into ring. */

    /* First DISCARD allocates at 0x04000000 (256-byte aligned) with zero stall. */
    assert(nv9x_vb_lock(&ctx, vb, 0u, 256u, NV9X_BUF_LOCK_DISCARD, &p1) == 0);
    va1 = nv9x_vb_bind_gpu_va(vb);
    assert(va1 >= NV9X_BAR1_FLIP_OFF &&
           va1 < NV9X_BAR1_FLIP_OFF + NV9X_BAR1_FLIP_SIZE);
    assert((va1 & 255ULL) == 0ULL);
    assert(va1 == 0x04000000ULL);
    assert(p1 == (void *)ring_mem);
    assert(fcb.calls == 0u);
    off_after_first = ring.write_off;
    assert(off_after_first == 1024u);
    assert(nv9x_vb_unlock(&ctx, vb, 1ULL) == 0);

    /* NOOVERWRITE returns pointer at current slice + off without advancing or stalling. */
    assert(nv9x_vb_lock(&ctx, vb, 256u, 256u, NV9X_BUF_LOCK_NOOVERWRITE, &p2) == 0);
    assert(p2 == (void *)(ring_mem + 256u));
    assert(nv9x_vb_bind_gpu_va(vb) == va1);
    assert(ring.write_off == off_after_first);
    assert(fcb.calls == 0u);
    assert(nv9x_vb_unlock(&ctx, vb, 2ULL) == 0);

    /* Second DISCARD renames to fresh 256-byte-aligned GPU VA without stalling. */
    assert(nv9x_vb_lock(&ctx, vb, 0u, 512u, NV9X_BUF_LOCK_DISCARD, &p3) == 0);
    va2 = nv9x_vb_bind_gpu_va(vb);
    assert(va2 >= NV9X_BAR1_FLIP_OFF &&
           va2 < NV9X_BAR1_FLIP_OFF + NV9X_BAR1_FLIP_SIZE);
    assert((va2 & 255ULL) == 0ULL);
    assert(va2 == va1 + 1024ULL);
    assert(p3 == (void *)(ring_mem + 1024u));
    assert(ring.write_off == 2048u);
    assert(fcb.calls == 0u);
    assert(nv9x_vb_unlock(&ctx, vb, 3ULL) == 0);

    /* Dynamic index buffer allocates cleanly from the same BAR1 WC ring. */
    assert(nv9x_vb_create(&ctx, 300u, NV9X_BUF_USAGE_DYNAMIC, 1, &ib) == 0);
    assert(ib->is_index_buf == 1u && ib->alloc_size == 512u);
    assert(nv9x_vb_lock(&ctx, ib, 0u, 0u, NV9X_BUF_LOCK_DISCARD, &p1) == 0);
    assert(nv9x_vb_bind_gpu_va(ib) == 0x04000000ULL + 2048ULL);
    assert((nv9x_vb_bind_gpu_va(ib) & 255ULL) == 0ULL);
    assert(fcb.calls == 0u);
    assert(nv9x_vb_unlock(&ctx, ib, 4ULL) == 0);

    assert(nv9x_vb_destroy(&ctx, ib) == 0);
    assert(nv9x_vb_destroy(&ctx, vb) == 0);
    printf("[PASS] test_dynamic_vb_nooverwrite_and_discard\n");
}

/* Review Focus #3: Wrap past offset 0 waits on exact in-flight fence before overwrite. */
static void test_vb_discard_ring_wrap_respects_inflight_fence(void)
{
    /* 10240 bytes = 40 * 256; 95% = 9728 bytes (38 * 256). */
    uint8_t ring_mem[10240];
    nv9x_vb_ring_t ring;
    vb_mock_ring_fence_t fcb;
    nv9x_dd_ctx_t ctx;
    nv9x_hw_buf_t *vb_fill = NULL;
    nv9x_hw_buf_t *vb_wrap = NULL;
    void *ptr = NULL;

    memset(ring_mem, 0, sizeof(ring_mem));
    memset(&ctx, 0, sizeof(ctx));
    memset(&fcb, 0, sizeof(fcb));
    ctx.pid = 500u;
    ctx.initialized = 1u;

    assert(nv9x_vb_ring_init(&ring, 0x04000000ULL, (uint32_t)sizeof(ring_mem),
                             ring_mem) == 0);
    fcb.ring = &ring;
    nv9x_vb_ring_set_fence_cb(&ring, mock_ring_wait_fence, &fcb);
    ctx.vb_ib_ring = &ring;

    /* Fill ring to 95% with fence=10 while GPU completed fence is 8. */
    assert(nv9x_vb_create(&ctx, 9728u, NV9X_BUF_USAGE_DYNAMIC, 0, &vb_fill) == 0);
    assert(nv9x_vb_lock(&ctx, vb_fill, 0u, 9728u, NV9X_BUF_LOCK_DISCARD, &ptr) == 0);
    assert(nv9x_vb_bind_gpu_va(vb_fill) == 0x04000000ULL);
    assert(ring.write_off == 9728u);
    assert(nv9x_vb_unlock(&ctx, vb_fill, 10ULL) == 0);
    ring.completed_fence = 8ULL;

    assert(nv9x_vb_create(&ctx, 1024u, NV9X_BUF_USAGE_DYNAMIC, 0, &vb_wrap) == 0);

    /* DONOTWAIT while fence 10 is busy must fail closed without advancing cursor. */
    fcb.force_busy = 1;
    ptr = (void *)0xDEADu;
    assert(nv9x_vb_lock(&ctx, vb_wrap, 0u, 1024u,
                        NV9X_BUF_LOCK_DISCARD | NV9X_BUF_LOCK_DONOTWAIT,
                        &ptr) == -EBUSY);
    assert(ptr == NULL);
    assert(fcb.calls == 1u && fcb.waited_fences[0] == 10ULL && fcb.last_donotwait == 1u);
    assert(ring.write_off == 9728u);
    assert(ring.completed_fence == 8ULL);
    assert(vb_wrap->has_ring_slice == 0u);
    assert(nv9x_vb_bind_gpu_va(vb_wrap) == 0ULL);

    /* Blocking wait failure must also fail closed without advancing cursor. */
    fcb.force_busy = 0;
    fcb.force_err = 1;
    ptr = (void *)0xBEEFu;
    assert(nv9x_vb_lock(&ctx, vb_wrap, 0u, 1024u, NV9X_BUF_LOCK_DISCARD, &ptr) < 0);
    assert(ptr == NULL);
    assert(fcb.calls == 2u && fcb.waited_fences[1] == 10ULL && fcb.last_donotwait == 0u);
    assert(ring.write_off == 9728u);
    assert(ring.completed_fence == 8ULL);
    assert(vb_wrap->has_ring_slice == 0u);

    /* Once wait succeeds, callback is invoked with exact fence 10 and offset 0 is handed out. */
    fcb.force_err = 0;
    assert(nv9x_vb_lock(&ctx, vb_wrap, 0u, 1024u, NV9X_BUF_LOCK_DISCARD, &ptr) == 0);
    assert(fcb.calls == 3u && fcb.waited_fences[2] == 10ULL);
    assert(ring.completed_fence >= 10ULL);
    assert(ptr == (void *)ring_mem);
    assert(nv9x_vb_bind_gpu_va(vb_wrap) == 0x04000000ULL);
    assert(ring.write_off == 1024u);
    assert(nv9x_vb_unlock(&ctx, vb_wrap, 11ULL) == 0);

    assert(nv9x_vb_destroy(&ctx, vb_wrap) == 0);
    assert(nv9x_vb_destroy(&ctx, vb_fill) == 0);
    printf("[PASS] test_vb_discard_ring_wrap_respects_inflight_fence\n");
}

static void test_vb_ring_overlap_edges_and_overflow_checks(void)
{
    uint8_t ring_mem[10240];
    nv9x_vb_ring_t ring;
    vb_mock_ring_fence_t fcb;
    nv9x_dd_ctx_t ctx;
    nv9x_hw_buf_t *vb_a = NULL;
    nv9x_hw_buf_t *vb_b = NULL;
    nv9x_hw_buf_t *vb_c = NULL;
    nv9x_hw_buf_t *bad = NULL;
    void *ptr = NULL;
    uint32_t i;

    /* Ring init validation & overflow checks. */
    assert(nv9x_vb_ring_init(NULL, 0x04000000ULL, 1024u, ring_mem) < 0);
    assert(nv9x_vb_ring_init(&ring, 0ULL, 1024u, ring_mem) < 0);
    assert(nv9x_vb_ring_init(&ring, 0x04000001ULL, 1024u, ring_mem) < 0);
    assert(nv9x_vb_ring_init(&ring, 0x04000000ULL, 128u, ring_mem) < 0);
    assert(nv9x_vb_ring_init(&ring, 0x04000000ULL, 1024u, NULL) < 0);
    assert(nv9x_vb_ring_init(&ring, UINT64_MAX - 100ULL, 512u, ring_mem) < 0);

    memset(ring_mem, 0, sizeof(ring_mem));
    memset(&ctx, 0, sizeof(ctx));
    memset(&fcb, 0, sizeof(fcb));
    ctx.pid = 600u;
    ctx.initialized = 1u;

    assert(nv9x_vb_ring_init(&ring, 0x04000000ULL, (uint32_t)sizeof(ring_mem),
                             ring_mem) == 0);
    fcb.ring = &ring;
    nv9x_vb_ring_set_fence_cb(&ring, mock_ring_wait_fence, &fcb);
    ctx.vb_ib_ring = &ring;

    /* Create validation & overflow checks. */
    assert(nv9x_vb_create(&ctx, 0u, NV9X_BUF_USAGE_DYNAMIC, 0, &bad) < 0);
    assert(nv9x_vb_create(&ctx, UINT32_MAX, NV9X_BUF_USAGE_DYNAMIC, 0, &bad) < 0);
    assert(nv9x_vb_create(&ctx, sizeof(ring_mem) + 256u, NV9X_BUF_USAGE_DYNAMIC, 0, &bad) < 0);
    assert(nv9x_vb_create(&ctx, UINT32_MAX, 0u, 0, &bad) < 0);

    /* Multi-slice wrap: [0, 4096) fence=9, [4096, 9728) fence=10. */
    assert(nv9x_vb_create(&ctx, 4096u, NV9X_BUF_USAGE_DYNAMIC, 0, &vb_a) == 0);
    assert(nv9x_vb_create(&ctx, 5632u, NV9X_BUF_USAGE_DYNAMIC, 0, &vb_b) == 0);
    assert(nv9x_vb_create(&ctx, 2048u, NV9X_BUF_USAGE_DYNAMIC, 0, &vb_c) == 0);

    assert(nv9x_vb_lock(&ctx, vb_a, 0u, 4096u, NV9X_BUF_LOCK_DISCARD, &ptr) == 0);
    assert(nv9x_vb_unlock(&ctx, vb_a, 9ULL) == 0);
    assert(nv9x_vb_lock(&ctx, vb_b, 0u, 5632u, NV9X_BUF_LOCK_DISCARD, &ptr) == 0);
    assert(nv9x_vb_unlock(&ctx, vb_b, 10ULL) == 0);
    ring.completed_fence = 7ULL;

    /* Lock bounds / overflow / double-lock / unlock-not-locked checks. */
    assert(nv9x_vb_lock(&ctx, vb_c, 2049u, 0u, NV9X_BUF_LOCK_DISCARD, &ptr) < 0);
    assert(nv9x_vb_lock(&ctx, vb_c, 2040u, UINT32_MAX, NV9X_BUF_LOCK_DISCARD, &ptr) < 0);
    assert(nv9x_vb_unlock(&ctx, vb_c, 1ULL) < 0);

    /* Wrap of 2048 bytes overlaps only vb_a [0, 4096), so waits on exact fence 9 (not 10). */
    assert(nv9x_vb_lock(&ctx, vb_c, 0u, 2048u, NV9X_BUF_LOCK_DISCARD, &ptr) == 0);
    assert(fcb.calls == 1u && fcb.waited_fences[0] == 9ULL);
    assert(nv9x_vb_bind_gpu_va(vb_c) == 0x04000000ULL);

    /* Double-lock rejected; destroy while locked rejected. */
    assert(nv9x_vb_lock(&ctx, vb_c, 0u, 256u, NV9X_BUF_LOCK_NOOVERWRITE, &ptr) == -EBUSY);
    assert(nv9x_vb_destroy(&ctx, vb_c) == -EBUSY);
    assert(nv9x_vb_unlock(&ctx, vb_c, 11ULL) == 0);

    /* vb_a's slice was overwritten by vb_c; NOOVERWRITE on vb_a must fail closed. */
    assert(nv9x_vb_lock(&ctx, vb_a, 0u, 256u, NV9X_BUF_LOCK_NOOVERWRITE, &ptr) == -EBUSY);

    /* Filling slice table to NV9X_VB_RING_MAX_SLICES retires oldest cleanly on overflow. */
    assert(nv9x_vb_destroy(&ctx, vb_c) == 0);
    assert(nv9x_vb_destroy(&ctx, vb_b) == 0);
    assert(nv9x_vb_destroy(&ctx, vb_a) == 0);
    {
        uint8_t big_mem[32768];
        nv9x_vb_ring_t big_ring;
        vb_mock_ring_fence_t big_fcb;
        nv9x_hw_buf_t *small = NULL;

        memset(big_mem, 0, sizeof(big_mem));
        memset(&big_fcb, 0, sizeof(big_fcb));
        assert(nv9x_vb_ring_init(&big_ring, 0x04000000ULL,
                                 (uint32_t)sizeof(big_mem), big_mem) == 0);
        big_fcb.ring = &big_ring;
        nv9x_vb_ring_set_fence_cb(&big_ring, mock_ring_wait_fence, &big_fcb);
        ctx.vb_ib_ring = &big_ring;
        assert(nv9x_vb_create(&ctx, 256u, NV9X_BUF_USAGE_DYNAMIC, 0, &small) == 0);
        for (i = 0u; i < NV9X_VB_RING_MAX_SLICES; ++i) {
            assert(nv9x_vb_lock(&ctx, small, 0u, 256u,
                                NV9X_BUF_LOCK_DISCARD, &ptr) == 0);
            assert(nv9x_vb_unlock(&ctx, small, (uint64_t)(i + 1u)) == 0);
        }
        assert(big_ring.slice_count == NV9X_VB_RING_MAX_SLICES);
        assert(big_fcb.calls == 0u);
        assert(nv9x_vb_lock(&ctx, small, 0u, 256u,
                            NV9X_BUF_LOCK_DISCARD, &ptr) == 0);
        assert(big_fcb.calls == 1u && big_fcb.waited_fences[0] == 1ULL);
        assert(nv9x_vb_unlock(&ctx, small, 65ULL) == 0);
        assert(nv9x_vb_destroy(&ctx, small) == 0);
    }

    printf("[PASS] test_vb_ring_overlap_edges_and_overflow_checks\n");
}

int main(void)
{
    test_static_vb_ib_high_vram_and_c7b5_bounce();
    test_dynamic_vb_nooverwrite_and_discard();
    test_vb_discard_ring_wrap_respects_inflight_fence();
    test_vb_ring_overlap_edges_and_overflow_checks();
    printf("ALL test_m3_vb_ring checks passed.\n");
    return 0;
}
