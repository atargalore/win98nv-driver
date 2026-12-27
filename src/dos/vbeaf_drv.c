/* SPDX-License-Identifier: MIT */
/*
 * DOS VBE/AF 2.0 hardware-accelerated 2D driver (VBEAF.DRV).
 *
 * Dual-target single source:
 *   - Host CMake test harness (-DNV9X_VBEAF_HOST): dispatches directly through
 *     nv9x_blit_2d and nv9x_vxd_ioctl against a live nv9x_device_t.
 *   - Open Watcom 32-bit flat raw binary (dist/nv9x/VBEAF.DRV): freestanding
 *     zero-CRT image emitting FERMI_TWOD_A (0x902D) and AMPERE_DMA_COPY_B
 *     (0xC7B5) pushbuffer streams and virtual VBE I/O port writes (0x01CE/CF).
 *
 * Strictly integer-only (zero FP) and zero 64-bit mul/div helpers.
 */

#include "vbeaf_drv.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"

#define NV9X_VBEAF_ROP3_PATCOPY         0x00F00021u
#define NV9X_VBEAF_MODE_NUM_MASK        0x01FFu

#if defined(__WATCOMC__) && !defined(NV9X_VBEAF_HOST)
#define NV9X_VBEAF_STANDALONE 1
extern void nv9x_vbeaf_out8(uint16_t port, uint8_t val);
#else
#define NV9X_VBEAF_STANDALONE 0
#endif

typedef struct nv9x_vbeaf_mode_def {
    uint16_t mode_id;
    uint16_t width;
    uint16_t height;
    uint8_t  bpp;
    uint8_t  bytes_pp;
} nv9x_vbeaf_mode_def_t;

static const nv9x_vbeaf_mode_def_t g_vbeaf_modes[NV9X_VBEAF_MODE_COUNT] = {
    /* 320x200 */
    { 0x0120u,  320u,  200u,  8u, 1u },
    { 0x010Du,  320u,  200u, 15u, 2u },
    { 0x010Eu,  320u,  200u, 16u, 2u },
    { 0x010Fu,  320u,  200u, 24u, 3u },
    { 0x0121u,  320u,  200u, 32u, 4u },
    /* 320x240 */
    { 0x0122u,  320u,  240u,  8u, 1u },
    { 0x0123u,  320u,  240u, 15u, 2u },
    { 0x0124u,  320u,  240u, 16u, 2u },
    { 0x0125u,  320u,  240u, 24u, 3u },
    { 0x0126u,  320u,  240u, 32u, 4u },
    /* 320x400 */
    { 0x0127u,  320u,  400u,  8u, 1u },
    { 0x0128u,  320u,  400u, 15u, 2u },
    { 0x0129u,  320u,  400u, 16u, 2u },
    { 0x012Au,  320u,  400u, 24u, 3u },
    { 0x012Bu,  320u,  400u, 32u, 4u },
    /* 512x384 */
    { 0x012Cu,  512u,  384u,  8u, 1u },
    { 0x012Du,  512u,  384u, 15u, 2u },
    { 0x012Eu,  512u,  384u, 16u, 2u },
    { 0x012Fu,  512u,  384u, 24u, 3u },
    { 0x0134u,  512u,  384u, 32u, 4u },
    /* 640x400 */
    { 0x0100u,  640u,  400u,  8u, 1u },
    { 0x0130u,  640u,  400u, 15u, 2u },
    { 0x0131u,  640u,  400u, 16u, 2u },
    { 0x0132u,  640u,  400u, 24u, 3u },
    { 0x0133u,  640u,  400u, 32u, 4u },
    /* 640x480 */
    { 0x0101u,  640u,  480u,  8u, 1u },
    { 0x0110u,  640u,  480u, 15u, 2u },
    { 0x0111u,  640u,  480u, 16u, 2u },
    { 0x0112u,  640u,  480u, 24u, 3u },
    { 0x0140u,  640u,  480u, 32u, 4u },
    /* 800x600 */
    { 0x0103u,  800u,  600u,  8u, 1u },
    { 0x0113u,  800u,  600u, 15u, 2u },
    { 0x0114u,  800u,  600u, 16u, 2u },
    { 0x0115u,  800u,  600u, 24u, 3u },
    { 0x0141u,  800u,  600u, 32u, 4u },
    /* 1024x768 */
    { 0x0105u, 1024u,  768u,  8u, 1u },
    { 0x0116u, 1024u,  768u, 15u, 2u },
    { 0x0117u, 1024u,  768u, 16u, 2u },
    { 0x0118u, 1024u,  768u, 24u, 3u },
    { 0x0142u, 1024u,  768u, 32u, 4u },
    /* 1280x960 */
    { 0x0135u, 1280u,  960u,  8u, 1u },
    { 0x0136u, 1280u,  960u, 15u, 2u },
    { 0x0137u, 1280u,  960u, 16u, 2u },
    { 0x0138u, 1280u,  960u, 24u, 3u },
    { 0x0139u, 1280u,  960u, 32u, 4u },
    /* 1280x1024 */
    { 0x0107u, 1280u, 1024u,  8u, 1u },
    { 0x0119u, 1280u, 1024u, 15u, 2u },
    { 0x011Au, 1280u, 1024u, 16u, 2u },
    { 0x011Bu, 1280u, 1024u, 24u, 3u },
    { 0x0143u, 1280u, 1024u, 32u, 4u },
    /* 1600x1200 */
    { 0x013Au, 1600u, 1200u,  8u, 1u },
    { 0x013Bu, 1600u, 1200u, 15u, 2u },
    { 0x013Cu, 1600u, 1200u, 16u, 2u },
    { 0x013Du, 1600u, 1200u, 24u, 3u },
    { 0x013Eu, 1600u, 1200u, 32u, 4u }
};

/* Freestanding byte helpers so wlink links VBEAF.DRV with nodefaultlibs. */
static void vbeaf_zero(void *dst, uint32_t bytes)
{
    uint8_t *p = (uint8_t *)dst;
    uint32_t i;

    for (i = 0u; i < bytes; ++i) {
        p[i] = 0u;
    }
}

static void vbeaf_copy_str(char *dst, const char *src, uint32_t cap)
{
    uint32_t i = 0u;

    if (cap == 0u) {
        return;
    }
    while (src[i] != '\0' && (i + 1u) < cap) {
        dst[i] = src[i];
        i += 1u;
    }
    while (i < cap) {
        dst[i] = '\0';
        i += 1u;
    }
}

static const nv9x_vbeaf_mode_def_t *vbeaf_find_mode(uint16_t mode_id)
{
    uint32_t i;

    for (i = 0u; i < NV9X_VBEAF_MODE_COUNT; ++i) {
        if (g_vbeaf_modes[i].mode_id == mode_id) {
            return &g_vbeaf_modes[i];
        }
    }
    return NULL;
}

#if !NV9X_VBEAF_STANDALONE
static uint32_t vbeaf_clamp_vram_kb(uint32_t vbe_vram_mb)
{
    if (vbe_vram_mb < (NV9X_VBEAF_MIN_VRAM_KB / 1024u)) {
        vbe_vram_mb = NV9X_VBEAF_MIN_VRAM_KB / 1024u;
    }
    if (vbe_vram_mb > (NV9X_VBEAF_MAX_VRAM_KB / 1024u)) {
        vbe_vram_mb = NV9X_VBEAF_MAX_VRAM_KB / 1024u;
    }
    return vbe_vram_mb * 1024u;
}
#endif

static int vbeaf_is_enabled(const nv9x_vbeaf_ctx_t *ctx)
{
    if (ctx == NULL || ctx->initialized == 0u || ctx->enabled == 0u) {
        return 0;
    }
    if (ctx->dev != NULL && ctx->dev->cfg.enable_vbe_af == 0u) {
        return 0;
    }
    return 1;
}

static int vbeaf_sw_fallback(nv9x_vbeaf_ctx_t *ctx)
{
    if (ctx != NULL) {
        ctx->sw_fallback_count += 1u;
    }
    return NV9X_VBEAF_SW_FALLBACK;
}

static void vbeaf_record_pb(nv9x_vbeaf_ctx_t *ctx, const uint32_t *words,
                            uint32_t count)
{
    uint32_t i;

    if (ctx == NULL || words == NULL || count == 0u) {
        return;
    }
    if (count > NV9X_VBEAF_PB_RING_DWORDS) {
        count = NV9X_VBEAF_PB_RING_DWORDS;
    }
    ctx->pb_last_off = ctx->pb_write_pos;
    ctx->pb_last_dwords = count;
    for (i = 0u; i < count; ++i) {
        ctx->pb_ring[ctx->pb_write_pos] = words[i];
        ctx->pb_write_pos += 1u;
        if (ctx->pb_write_pos >= NV9X_VBEAF_PB_RING_DWORDS) {
            ctx->pb_write_pos = 0u;
        }
    }
    ctx->pb_total_dwords += count;
}

static int vbeaf_emit_pb_2d_rect(nv9x_vbeaf_ctx_t *ctx, uint32_t color,
                                 uint32_t x, uint32_t y,
                                 uint32_t w, uint32_t h)
{
    uint32_t pb_buf[32];
    uint32_t dst_fmt[2];
    uint32_t dst_geom[5];
    uint32_t color_words[2];
    uint32_t rect_pts[4];
    uint32_t x1;
    uint32_t y1;
    uint32_t dst_pitch;
    nv9x_pb_t pb;

    if (w > (0xFFFFFFFFu - x) || h > (0xFFFFFFFFu - y)) {
        return NV9X_VBEAF_ERR_RANGE;
    }
    x1 = x + w;
    y1 = y + h;
    if (ctx->pitch >= 4u) {
        dst_pitch = ctx->pitch;
    } else {
        if (x1 > (0xFFFFFFFFu / 4u)) {
            return NV9X_VBEAF_ERR_RANGE;
        }
        dst_pitch = x1 * 4u;
    }

    dst_fmt[0] = NV902D_FMT_A8R8G8B8;
    dst_fmt[1] = NV902D_LAYOUT_PITCH;
    dst_geom[0] = dst_pitch;
    dst_geom[1] = x1;
    dst_geom[2] = y1;
    dst_geom[3] = 0u;
    dst_geom[4] = ctx->hdr.LinearBasePtr;
    color_words[0] = NV902D_FMT_A8R8G8B8;
    color_words[1] = color;
    rect_pts[0] = x;
    rect_pts[1] = y;
    rect_pts[2] = x1;
    rect_pts[3] = y1;

    nv9x_pb_init(&pb, pb_buf, 32u);
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV9X_METH_SET_OBJECT, NV9X_CLS_2D) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_DST_FORMAT, 2u, dst_fmt) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_DST_PITCH, 5u, dst_geom) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_ROP, NV9X_VBEAF_ROP3_PATCOPY) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_OPERATION, NV902D_OP_SRCCOPY) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_MODE, NV902D_PRIM_MODE_RECTS) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_SOLID_PRIM_COLOR_FMT, 2u, color_words) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_X0, 4u, rect_pts) != 0) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    vbeaf_record_pb(ctx, pb_buf, pb.count_dwords);
    ctx->hw_2d_cmds += 1u;
    return NV9X_VBEAF_OK;
}

static int vbeaf_emit_pb_2d_blit(nv9x_vbeaf_ctx_t *ctx,
                                 uint32_t src_base, uint32_t src_pitch,
                                 uint32_t sx, uint32_t sy,
                                 uint32_t dst_base, uint32_t dst_pitch,
                                 uint32_t dx, uint32_t dy,
                                 uint32_t w, uint32_t h,
                                 uint32_t use_ckey, uint32_t ckey_color)
{
    uint32_t pb_buf[48];
    uint32_t fmt[2];
    uint32_t dst_geom[5];
    uint32_t src_geom[5];
    uint32_t ckey[3];
    uint32_t pfm[12];
    uint32_t sx1;
    uint32_t sy1;
    uint32_t dx1;
    uint32_t dy1;
    uint32_t eff_src_pitch;
    uint32_t eff_dst_pitch;
    nv9x_pb_t pb;

    if (w > (0xFFFFFFFFu - sx) || h > (0xFFFFFFFFu - sy) ||
        w > (0xFFFFFFFFu - dx) || h > (0xFFFFFFFFu - dy)) {
        return NV9X_VBEAF_ERR_RANGE;
    }
    sx1 = sx + w;
    sy1 = sy + h;
    dx1 = dx + w;
    dy1 = dy + h;

    if (dst_pitch >= 4u) {
        eff_dst_pitch = dst_pitch;
    } else {
        if (dx1 > (0xFFFFFFFFu / 4u)) {
            return NV9X_VBEAF_ERR_RANGE;
        }
        eff_dst_pitch = dx1 * 4u;
    }
    if (src_pitch >= 4u) {
        eff_src_pitch = src_pitch;
    } else {
        if (sx1 > (0xFFFFFFFFu / 4u)) {
            return NV9X_VBEAF_ERR_RANGE;
        }
        eff_src_pitch = sx1 * 4u;
    }

    fmt[0] = NV902D_FMT_A8R8G8B8;
    fmt[1] = NV902D_LAYOUT_PITCH;
    dst_geom[0] = eff_dst_pitch;
    dst_geom[1] = dx1;
    dst_geom[2] = dy1;
    dst_geom[3] = 0u;
    dst_geom[4] = dst_base;
    src_geom[0] = eff_src_pitch;
    src_geom[1] = sx1;
    src_geom[2] = sy1;
    src_geom[3] = 0u;
    src_geom[4] = src_base;

    pfm[0] = dx;
    pfm[1] = dy;
    pfm[2] = w;
    pfm[3] = h;
    pfm[4] = 0u;
    pfm[5] = 1u;
    pfm[6] = 0u;
    pfm[7] = 1u;
    pfm[8] = 0u;
    pfm[9] = sx;
    pfm[10] = 0u;
    pfm[11] = sy;

    nv9x_pb_init(&pb, pb_buf, 48u);
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV9X_METH_SET_OBJECT, NV9X_CLS_2D) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_DST_FORMAT, 2u, fmt) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_DST_PITCH, 5u, dst_geom) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_SRC_FORMAT, 2u, fmt) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_SRC_PITCH, 5u, src_geom) != 0) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    if (use_ckey != 0u) {
        ckey[0] = NV902D_COLOR_KEY_FMT_A8R8G8B8;
        ckey[1] = ckey_color;
        ckey[2] = 1u;
        if (nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_COLOR_KEY_FORMAT, 3u, ckey) != 0) {
            return NV9X_VBEAF_ERR_INVALID;
        }
    } else if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_COLOR_KEY_ENABLE, 0u) != 0) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_OPERATION, NV902D_OP_SRCCOPY) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_PIXELS_SAFE_OVERLAP, 1u) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_PIXELS_SAMPLE_MODE, NV902D_SAMPLE_CORNER_POINT) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_PIXELS_DST_X0, 12u, pfm) != 0) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    vbeaf_record_pb(ctx, pb_buf, pb.count_dwords);
    ctx->hw_2d_cmds += 1u;
    return NV9X_VBEAF_OK;
}

static int vbeaf_emit_pb_ce_copy(nv9x_vbeaf_ctx_t *ctx, uint32_t src_addr,
                                 uint32_t dst_addr, uint32_t size)
{
    uint32_t pb_buf[16];
    uint32_t offs[4];
    uint32_t dims[2];
    uint32_t launch;
    nv9x_pb_t pb;

    if (size == 0u) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    offs[0] = 0u;
    offs[1] = src_addr;
    offs[2] = 0u;
    offs[3] = dst_addr;
    dims[0] = size;
    dims[1] = 1u;
    launch = NVC7B5_LAUNCH_XFER_NON_PIPELINED |
             NVC7B5_LAUNCH_FLUSH_ENABLE |
             NVC7B5_LAUNCH_SRC_LAYOUT_PITCH |
             NVC7B5_LAUNCH_DST_LAYOUT_PITCH |
             NVC7B5_LAUNCH_SRC_TYPE_VIRTUAL |
             NVC7B5_LAUNCH_DST_TYPE_VIRTUAL;

    /* Always bind AMPERE_DMA_COPY_B (0xC7B5), never Hopper 0xC8B5. */
    nv9x_pb_init(&pb, pb_buf, 16u);
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_METH_SET_OBJECT, NV9X_CLS_CE) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_CE, NVC7B5_METH_OFFSET_IN_UPPER, 4u, offs) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_CE, NVC7B5_METH_LINE_LENGTH_IN, 2u, dims) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NVC7B5_METH_LAUNCH_DMA, launch) != 0) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    vbeaf_record_pb(ctx, pb_buf, pb.count_dwords);
    ctx->hw_ce_cmds += 1u;
    return NV9X_VBEAF_OK;
}

static int vbeaf_bitblt_sys_standalone(nv9x_vbeaf_ctx_t *ctx,
                                       const void *src_addr, uint32_t src_off,
                                       uint32_t eff_src_pitch,
                                       uint32_t dma_bytes,
                                       uint32_t scratch_bytes,
                                       uint32_t dst_left, uint32_t dst_top,
                                       uint32_t width, uint32_t height)
{
    uint32_t total_kb;
    uint32_t total_vram_bytes;
    uint32_t active_bytes = 0u;
    uint32_t scratch_off;
    uint32_t scratch_addr;
    uint32_t src_dma_addr;
    uint32_t prev_pos;
    uint32_t prev_last_off;
    uint32_t prev_last_dw;
    uint32_t prev_total_dw;
    uint32_t prev_ce_cmds;
    int rc;

    total_kb = (ctx->total_vram_kb > 0u) ? ctx->total_vram_kb : ctx->hdr.TotalMemory;
    if (total_kb == 0u || total_kb > (0xFFFFFFFFu / 1024u)) {
        return vbeaf_sw_fallback(ctx);
    }
    total_vram_bytes = total_kb * 1024u;

    if (ctx->pitch > 0u && ctx->height > 0u) {
        uint32_t bufs = (ctx->num_buffers > 0u) ? ctx->num_buffers : 1u;
        uint32_t frame_bytes;
        if (ctx->height > (0xFFFFFFFFu / ctx->pitch)) {
            return vbeaf_sw_fallback(ctx);
        }
        frame_bytes = ctx->pitch * ctx->height;
        if (bufs > (0xFFFFFFFFu / frame_bytes)) {
            return vbeaf_sw_fallback(ctx);
        }
        active_bytes = frame_bytes * bufs;
    }

    /* Stage into offscreen scratch at the end of BAR1_DOS; never clobber offset 0. */
    if (scratch_bytes == 0u || scratch_bytes >= total_vram_bytes) {
        return vbeaf_sw_fallback(ctx);
    }
    scratch_off = total_vram_bytes - scratch_bytes;
    if (scratch_off == 0u || scratch_off < active_bytes ||
        ctx->hdr.LinearBasePtr > (0xFFFFFFFFu - scratch_off)) {
        return vbeaf_sw_fallback(ctx);
    }
    scratch_addr = ctx->hdr.LinearBasePtr + scratch_off;
    src_dma_addr = (uint32_t)(uintptr_t)src_addr;
    if (src_dma_addr > (0xFFFFFFFFu - src_off)) {
        return NV9X_VBEAF_ERR_RANGE;
    }
    src_dma_addr += src_off;

    prev_pos = ctx->pb_write_pos;
    prev_last_off = ctx->pb_last_off;
    prev_last_dw = ctx->pb_last_dwords;
    prev_total_dw = ctx->pb_total_dwords;
    prev_ce_cmds = ctx->hw_ce_cmds;

    rc = vbeaf_emit_pb_ce_copy(ctx, src_dma_addr, scratch_addr, dma_bytes);
    if (rc != NV9X_VBEAF_OK) {
        return rc;
    }
    rc = vbeaf_emit_pb_2d_blit(ctx, scratch_addr, eff_src_pitch, 0u, 0u,
                               ctx->hdr.LinearBasePtr, ctx->pitch,
                               dst_left, dst_top, width, height, 0u, 0u);
    if (rc != NV9X_VBEAF_OK) {
        ctx->pb_write_pos = prev_pos;
        ctx->pb_last_off = prev_last_off;
        ctx->pb_last_dwords = prev_last_dw;
        ctx->pb_total_dwords = prev_total_dw;
        ctx->hw_ce_cmds = prev_ce_cmds;
        return rc;
    }
    return NV9X_VBEAF_OK;
}

#if !NV9X_VBEAF_STANDALONE
static int vbeaf_alloc_bo_ioctl(nv9x_vbeaf_ctx_t *ctx, uint32_t heap,
                                uint64_t size, uint32_t *out_handle,
                                uint64_t *out_va)
{
    nv9x_bo_alloc_req_t req;
    nv9x_bo_alloc_req_t rsp;
    uint32_t bytes_ret = 0u;
    int rc;

    vbeaf_zero(&req, (uint32_t)sizeof(req));
    vbeaf_zero(&rsp, (uint32_t)sizeof(rsp));
    req.heap = heap;
    req.size = size;
    req.align = 4096u;
    rc = nv9x_vxd_ioctl(ctx->dev, ctx->pid, NV9X_IOCTL_BO_ALLOC,
                        &req, (uint32_t)sizeof(req),
                        &rsp, (uint32_t)sizeof(rsp), &bytes_ret);
    if (rc != 0) {
        return rc;
    }
    *out_handle = rsp.handle;
    if (out_va != NULL) {
        *out_va = rsp.gpu_va;
    }
    return 0;
}

static void vbeaf_free_bo_ioctl(nv9x_vbeaf_ctx_t *ctx, uint32_t *handle)
{
    nv9x_bo_free_req_t req;

    if (ctx == NULL || ctx->dev == NULL || handle == NULL || *handle == 0u) {
        return;
    }
    vbeaf_zero(&req, (uint32_t)sizeof(req));
    req.handle = *handle;
    (void)nv9x_vxd_ioctl(ctx->dev, ctx->pid, NV9X_IOCTL_BO_FREE,
                         &req, (uint32_t)sizeof(req), NULL, 0u, NULL);
    *handle = 0u;
}

static int vbeaf_ensure_sys_bos(nv9x_vbeaf_ctx_t *ctx,
                                uint64_t staging_needed,
                                uint64_t scratch_needed)
{
    uint32_t new_stage = 0u;
    uint32_t new_scratch = 0u;
    uint64_t stage_va = 0ULL;
    uint64_t scratch_va = 0ULL;
    uint64_t stage_sz = staging_needed;
    uint64_t scratch_sz = scratch_needed;
    int rc;

    if (ctx->staging_bo_handle != 0u && ctx->scratch_bo_handle != 0u &&
        ctx->staging_bo_size >= staging_needed &&
        ctx->scratch_bo_size >= scratch_needed) {
        return 0;
    }
    if (stage_sz < 65536ULL) {
        stage_sz = 65536ULL;
    }
    if (scratch_sz < 65536ULL) {
        scratch_sz = 65536ULL;
    }
    rc = vbeaf_alloc_bo_ioctl(ctx, NV9X_HEAP_SYS_COHERENT_GART, stage_sz,
                              &new_stage, &stage_va);
    if (rc != 0) {
        return rc;
    }
    rc = vbeaf_alloc_bo_ioctl(ctx, NV9X_HEAP_BAR1_LOCKABLE, scratch_sz,
                              &new_scratch, &scratch_va);
    if (rc != 0) {
        vbeaf_free_bo_ioctl(ctx, &new_stage);
        return rc;
    }
    vbeaf_free_bo_ioctl(ctx, &ctx->staging_bo_handle);
    vbeaf_free_bo_ioctl(ctx, &ctx->scratch_bo_handle);
    ctx->staging_bo_handle = new_stage;
    ctx->staging_gpu_va = stage_va;
    ctx->staging_bo_size = stage_sz;
    ctx->scratch_bo_handle = new_scratch;
    ctx->scratch_gpu_va = scratch_va;
    ctx->scratch_bo_size = scratch_sz;
    return 0;
}

static int vbeaf_emit_solid_rect(nv9x_vbeaf_ctx_t *ctx, uint32_t color,
                                 uint32_t x, uint32_t y,
                                 uint32_t w, uint32_t h)
{
    nv9x_blit2d_req_t req;
    int rc;

    if (w == 0u || h == 0u) {
        return NV9X_VBEAF_OK;
    }
    if (ctx->dev == NULL) {
        return vbeaf_emit_pb_2d_rect(ctx, color, x, y, w, h);
    }
    if (ctx->fb_bo_handle == 0u || ctx->pitch < 4u) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    vbeaf_zero(&req, (uint32_t)sizeof(req));
    req.dst_handle = ctx->fb_bo_handle;
    req.dst_x = x;
    req.dst_y = y;
    req.width = w;
    req.height = h;
    req.dst_pitch = ctx->pitch;
    req.rop_or_color = color;
    req.op_flags = NV9X_BLIT_OP_PATCOPY;
    rc = nv9x_blit_2d(ctx->dev, ctx->pid, &req);
    if (rc == 0) {
        ctx->hw_2d_cmds += 1u;
        if (ctx->dev->mm != NULL) {
            ctx->pending_fence = ctx->dev->mm->last_fence;
        }
    }
    return rc;
}
#else
static int vbeaf_emit_solid_rect(nv9x_vbeaf_ctx_t *ctx, uint32_t color,
                                 uint32_t x, uint32_t y,
                                 uint32_t w, uint32_t h)
{
    if (w == 0u || h == 0u) {
        return NV9X_VBEAF_OK;
    }
    return vbeaf_emit_pb_2d_rect(ctx, color, x, y, w, h);
}
#endif

static uint32_t vbeaf_compute_hdr_checksum(const nv9x_vbeaf_hdr_t *hdr)
{
    const uint8_t *p = (const uint8_t *)hdr;
    uint32_t sum = 0u;
    uint32_t i;

    for (i = 0u; i < (uint32_t)sizeof(*hdr); i += 4u) {
        uint32_t w;
        if (i == (uint32_t)offsetof(nv9x_vbeaf_hdr_t, Checksum)) {
            continue;
        }
        w = (uint32_t)p[i] |
            ((uint32_t)p[i + 1u] << 8) |
            ((uint32_t)p[i + 2u] << 16) |
            ((uint32_t)p[i + 3u] << 24);
        sum += w;
    }
    return 0u - sum;
}

static void vbeaf_init_hdr_defaults(nv9x_vbeaf_hdr_t *hdr, uint32_t vram_kb,
                                    uint32_t lfb_base, uint16_t pci_vendor,
                                    uint16_t pci_device)
{
    vbeaf_zero(hdr, (uint32_t)sizeof(*hdr));
    vbeaf_copy_str(hdr->Signature, NV9X_VBEAF_SIG_STR, NV9X_VBEAF_SIG_LEN);
    hdr->Version = NV9X_VBEAF_VERSION_20;
    hdr->DriverRev = NV9X_VBEAF_DRIVER_REV;
    vbeaf_copy_str(hdr->OemVendorName, NV9X_VBEAF_VENDOR_STR,
                   (uint32_t)sizeof(hdr->OemVendorName));
    vbeaf_copy_str(hdr->OemCopyright, NV9X_VBEAF_COPYRIGHT_STR,
                   (uint32_t)sizeof(hdr->OemCopyright));
    hdr->AvailableModes = (uint32_t)sizeof(*hdr);
    hdr->TotalMemory = vram_kb;
    hdr->Attributes = NV9X_VBEAF_ATTR_MULTI_BUFFER |
                      NV9X_VBEAF_ATTR_VIRTUAL_SCROLL |
                      NV9X_VBEAF_ATTR_BANKED_BUFFER |
                      NV9X_VBEAF_ATTR_LINEAR_BUFFER |
                      NV9X_VBEAF_ATTR_ACCEL_2D |
                      NV9X_VBEAF_ATTR_HW_CURSOR;
    hdr->BankSize = NV9X_VBEAF_BANK_SIZE_KB;
    hdr->BankedBasePtr = NV9X_VBEAF_BANKED_BASE;
    hdr->LinearSize = vram_kb;
    hdr->LinearBasePtr = lfb_base;
    hdr->LinearGranularity = 64u;
    hdr->LinearStridePad = 64u;
    hdr->PCIVendorID = pci_vendor;
    hdr->PCIDeviceID = pci_device;
    hdr->Checksum = vbeaf_compute_hdr_checksum(hdr);
}

int nv9x_vbeaf_init_driver(nv9x_vbeaf_ctx_t *ctx, nv9x_device_t *dev, uint32_t pid)
{
    uint32_t vram_kb = NV9X_VBEAF_MAX_VRAM_KB;
    uint32_t lfb_base = NV9X_VBEAF_DEFAULT_LFB_BASE;
    uint16_t pci_vendor = NV9X_PCI_VENDOR_NVIDIA;
    uint16_t pci_device = 0x2206u;

    if (ctx == NULL) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    nv9x_vbeaf_shutdown(ctx);
    vbeaf_zero(ctx, (uint32_t)sizeof(*ctx));
    ctx->dev = dev;
    ctx->pid = pid;

#if !NV9X_VBEAF_STANDALONE
    if (dev != NULL) {
        nv9x_caps_t caps;
        uint32_t bytes_ret = 0u;

        if (dev->cfg.enable_vbe_af == 0u) {
            ctx->unloaded = 1u;
            ctx->enabled = 0u;
            return NV9X_VBEAF_ERR_DISABLED;
        }
        vram_kb = vbeaf_clamp_vram_kb(dev->cfg.vbe_vram_mb);
        vbeaf_zero(&caps, (uint32_t)sizeof(caps));
        if (nv9x_vxd_ioctl(dev, pid, NV9X_IOCTL_GET_CAPS, NULL, 0u,
                           &caps, (uint32_t)sizeof(caps), &bytes_ret) == 0 &&
            bytes_ret >= (uint32_t)sizeof(caps)) {
            if (caps.cls_ce == 0xC8B5u) {
                ctx->unloaded = 1u;
                return NV9X_VBEAF_ERR_UNSUPPORTED;
            }
            if (caps.bar1_phys != 0ULL) {
                lfb_base = (uint32_t)caps.bar1_phys + caps.bar1_dos_off;
            }
            if (caps.pci_vendor != 0u) {
                pci_vendor = caps.pci_vendor;
            }
            if (caps.pci_device != 0u) {
                pci_device = caps.pci_device;
            }
        }
    }
#endif

    ctx->total_vram_kb = vram_kb;
    ctx->enabled = 1u;
    ctx->initialized = 1u;
    vbeaf_init_hdr_defaults(&ctx->hdr, vram_kb, lfb_base, pci_vendor, pci_device);
    return NV9X_VBEAF_OK;
}

void nv9x_vbeaf_shutdown(nv9x_vbeaf_ctx_t *ctx)
{
    if (ctx == NULL) {
        return;
    }
#if !NV9X_VBEAF_STANDALONE
    if (ctx->fb_bo_owned != 0u) {
        vbeaf_free_bo_ioctl(ctx, &ctx->fb_bo_handle);
    } else {
        ctx->fb_bo_handle = 0u;
    }
    vbeaf_free_bo_ioctl(ctx, &ctx->staging_bo_handle);
    vbeaf_free_bo_ioctl(ctx, &ctx->scratch_bo_handle);
#endif
    ctx->fb_bo_owned = 0u;
    ctx->fb_gpu_va = 0ULL;
    ctx->fb_bo_size = 0ULL;
    ctx->staging_gpu_va = 0ULL;
    ctx->staging_bo_size = 0ULL;
    ctx->scratch_gpu_va = 0ULL;
    ctx->scratch_bo_size = 0ULL;
    ctx->enabled = 0u;
    ctx->initialized = 0u;
    ctx->direct_access_active = 0u;
    ctx->pending_fence = 0ULL;
}

int nv9x_vbeaf_set_video_mode(nv9x_vbeaf_ctx_t *ctx, uint16_t mode,
                              uint32_t virtual_x, uint32_t virtual_y,
                              uint32_t bytes_per_line, uint32_t num_buffers,
                              uint32_t crtc_flags)
{
    uint16_t mode_id = (uint16_t)(mode & NV9X_VBEAF_MODE_NUM_MASK);
    const nv9x_vbeaf_mode_def_t *m = vbeaf_find_mode(mode_id);
    uint32_t eff_w;
    uint32_t eff_h;
    uint32_t eff_pitch;
    uint32_t eff_bufs;
    uint32_t total_kb;
    uint32_t vram_bytes;
    uint32_t buf_bytes;

    (void)crtc_flags;
    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    if (m == NULL) {
        return NV9X_VBEAF_ERR_NOENT;
    }

    eff_w = (virtual_x > 0u) ? virtual_x : (uint32_t)m->width;
    eff_h = (virtual_y > 0u) ? virtual_y : (uint32_t)m->height;
    if (eff_w < (uint32_t)m->width || eff_h < (uint32_t)m->height ||
        eff_w > (0xFFFFFFFFu / (uint32_t)m->bytes_pp)) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    eff_pitch = (bytes_per_line > 0u) ? bytes_per_line : (eff_w * (uint32_t)m->bytes_pp);
    if (eff_pitch < (eff_w * (uint32_t)m->bytes_pp)) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    eff_bufs = (num_buffers > 0u) ? num_buffers : 1u;

    total_kb = (ctx->total_vram_kb > 0u) ? ctx->total_vram_kb : NV9X_VBEAF_MAX_VRAM_KB;
    vram_bytes = total_kb * 1024u;
    if (eff_h > (vram_bytes / eff_pitch)) {
        return NV9X_VBEAF_ERR_NOSPC;
    }
    buf_bytes = eff_pitch * eff_h;
    if (eff_bufs > (vram_bytes / buf_bytes)) {
        return NV9X_VBEAF_ERR_NOSPC;
    }

#if !NV9X_VBEAF_STANDALONE
    if (ctx->dev != NULL) {
        nv9x_dos_state_req_t dreq;
        uint32_t new_fb = 0u;
        uint32_t new_owned = 0u;
        uint64_t new_va = 0ULL;
        uint32_t alloc_bytes = buf_bytes * eff_bufs;
        int rc;

        if (ctx->dev->mm != NULL) {
            const nv9x_dos_state_t *dos = (const nv9x_dos_state_t *)ctx->dev->dos;
            if (dos != NULL && dos->fb_bo_handle != 0u &&
                ctx->pid == NV9X_DOS_KERNEL_PID) {
                new_fb = dos->fb_bo_handle;
                new_va = dos->fb_gpu_va;
                new_owned = 0u;
            } else {
                rc = vbeaf_alloc_bo_ioctl(ctx, NV9X_HEAP_BAR1_DOS,
                                          (uint64_t)alloc_bytes, &new_fb, &new_va);
                if (rc == -ENOMEM && dos != NULL && dos->fb_bo_handle != 0u) {
                    /* BAR1_DOS is reserved wholly by dos3d kernel PID; isolate client BO in BAR1_LOCKABLE. */
                    rc = vbeaf_alloc_bo_ioctl(ctx, NV9X_HEAP_BAR1_LOCKABLE,
                                              (uint64_t)alloc_bytes, &new_fb, &new_va);
                }
                if (rc != 0) {
                    return rc;
                }
                new_owned = 1u;
            }
        }

        vbeaf_zero(&dreq, (uint32_t)sizeof(dreq));
        dreq.op = NV9X_DOS_OP_SET_MODE;
        dreq.mode = (uint32_t)mode_id;
        if (ctx->dev->cfg.enable_vbe_lfb != 0u) {
            dreq.mode |= NV9X_VBE_MODE_FLAG_LFB;
        }
        dreq.width = eff_w;
        dreq.height = eff_h;
        dreq.bpp = (uint32_t)m->bpp;
        rc = nv9x_vxd_ioctl(ctx->dev, ctx->pid, NV9X_IOCTL_DOS_STATE,
                            &dreq, (uint32_t)sizeof(dreq), NULL, 0u, NULL);
        if (rc != 0 && rc != -EPERM) {
            if (new_owned != 0u) {
                vbeaf_free_bo_ioctl(ctx, &new_fb);
            }
            return rc;
        }

        if (ctx->fb_bo_owned != 0u) {
            vbeaf_free_bo_ioctl(ctx, &ctx->fb_bo_handle);
        }
        ctx->fb_bo_handle = new_fb;
        ctx->fb_bo_owned = new_owned;
        ctx->fb_gpu_va = new_va;
        ctx->fb_bo_size = (new_fb != 0u) ? (uint64_t)alloc_bytes : 0ULL;
    }
#endif

    ctx->cur_mode = mode_id;
    ctx->cur_bank = 0u;
    ctx->width = eff_w;
    ctx->height = eff_h;
    ctx->bpp = (uint32_t)m->bpp;
    ctx->bytes_per_pixel = (uint32_t)m->bytes_pp;
    ctx->pitch = eff_pitch;
    ctx->num_buffers = eff_bufs;
    ctx->display_start_x = 0u;
    ctx->display_start_y = 0u;
    ctx->display_start_off = 0u;
    ctx->direct_access_active = 0u;
    return NV9X_VBEAF_OK;
}

int nv9x_vbeaf_set_bank(nv9x_vbeaf_ctx_t *ctx, uint32_t bank)
{
    uint32_t max_banks;

    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    max_banks = ctx->total_vram_kb / NV9X_VBEAF_BANK_SIZE_KB;
    if (bank >= max_banks) {
        return NV9X_VBEAF_ERR_RANGE;
    }
    ctx->cur_bank = (uint16_t)bank;
#if NV9X_VBEAF_STANDALONE
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_BANK_LO);
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_DATA, (uint8_t)(bank & 0xFFu));
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_BANK_HI);
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_DATA, (uint8_t)((bank >> 8) & 0xFFu));
#else
    if (ctx->dev != NULL) {
        nv9x_vbe_io_out(ctx->dev, NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_BANK_LO);
        nv9x_vbe_io_out(ctx->dev, NV9X_VBE_IO_PORT_DATA, (uint8_t)(bank & 0xFFu));
        nv9x_vbe_io_out(ctx->dev, NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_BANK_HI);
        nv9x_vbe_io_out(ctx->dev, NV9X_VBE_IO_PORT_DATA, (uint8_t)((bank >> 8) & 0xFFu));
    }
#endif
    return NV9X_VBEAF_OK;
}

int nv9x_vbeaf_set_display_start(nv9x_vbeaf_ctx_t *ctx, uint32_t x, uint32_t y,
                                 uint32_t wait_vblank)
{
    uint32_t vram_bytes;
    uint32_t x_off;
    uint32_t byte_off;

    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    if (ctx->pitch == 0u || ctx->bytes_per_pixel == 0u) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    vram_bytes = ctx->total_vram_kb * 1024u;
    if (y >= (vram_bytes / ctx->pitch)) {
        return NV9X_VBEAF_ERR_RANGE;
    }
    if (x > (0xFFFFFFFFu / ctx->bytes_per_pixel)) {
        return NV9X_VBEAF_ERR_RANGE;
    }
    x_off = x * ctx->bytes_per_pixel;
    byte_off = y * ctx->pitch;
    if (x_off >= (vram_bytes - byte_off)) {
        return NV9X_VBEAF_ERR_RANGE;
    }
    byte_off += x_off;

#if NV9X_VBEAF_STANDALONE
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_START_B0);
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_DATA, (uint8_t)(byte_off & 0xFFu));
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_START_B1);
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_DATA, (uint8_t)((byte_off >> 8) & 0xFFu));
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_START_B2);
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_DATA, (uint8_t)((byte_off >> 16) & 0xFFu));
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_START_B3);
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_DATA, (uint8_t)((byte_off >> 24) & 0xFFu));
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_START_COMMIT);
    nv9x_vbeaf_out8(NV9X_VBE_IO_PORT_DATA, (wait_vblank != 0u) ? 0x80u : 0x00u);
#else
    if (ctx->dev != NULL && wait_vblank != 0u) {
        uint32_t timeout_ms = NV9X_DISP_WAIT_VBLANK_DEF_MS;
        (void)nv9x_vxd_ioctl(ctx->dev, ctx->pid, NV9X_IOCTL_WAIT_VBLANK,
                             &timeout_ms, (uint32_t)sizeof(timeout_ms),
                             NULL, 0u, NULL);
    }
#endif

    ctx->display_start_x = x;
    ctx->display_start_y = y;
    ctx->display_start_off = byte_off;
    return NV9X_VBEAF_OK;
}

int nv9x_vbeaf_wait_till_idle(nv9x_vbeaf_ctx_t *ctx)
{
    if (ctx == NULL || ctx->initialized == 0u) {
        return NV9X_VBEAF_ERR_INVALID;
    }
#if !NV9X_VBEAF_STANDALONE
    if (ctx->dev != NULL && ctx->chan_handle != 0u && ctx->pending_fence != 0ULL) {
        nv9x_fence_req_t req;
        vbeaf_zero(&req, (uint32_t)sizeof(req));
        req.chan_handle = ctx->chan_handle;
        req.fence = ctx->pending_fence;
        req.timeout_ms = 500u;
        (void)nv9x_vxd_ioctl(ctx->dev, ctx->pid, NV9X_IOCTL_CHAN_WAIT_FENCE,
                             &req, (uint32_t)sizeof(req),
                             &req, (uint32_t)sizeof(req), NULL);
    }
#endif
    ctx->pending_fence = 0ULL;
    ctx->wait_idle_calls += 1u;
    return NV9X_VBEAF_OK;
}

int nv9x_vbeaf_draw_scan(nv9x_vbeaf_ctx_t *ctx, uint32_t color, uint32_t y,
                         uint32_t x1, uint32_t x2)
{
    uint32_t left = (x1 <= x2) ? x1 : x2;
    uint32_t right = (x1 <= x2) ? x2 : x1;

    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    if (right == 0xFFFFFFFFu) {
        return NV9X_VBEAF_ERR_RANGE;
    }
    return vbeaf_emit_solid_rect(ctx, color, left, y, (right - left) + 1u, 1u);
}

int nv9x_vbeaf_draw_rect(nv9x_vbeaf_ctx_t *ctx, uint32_t color,
                         uint32_t left, uint32_t top,
                         uint32_t width, uint32_t height)
{
    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    return vbeaf_emit_solid_rect(ctx, color, left, top, width, height);
}

int nv9x_vbeaf_draw_line(nv9x_vbeaf_ctx_t *ctx, uint32_t color,
                         int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                         uint32_t draw_last_pixel)
{
    int32_t limit_w;
    int32_t limit_h;
    int32_t dx;
    int32_t dy;
    int32_t sx;
    int32_t sy;
    int32_t err;
    int32_t span_x;
    int32_t span_y;
    int32_t span_w;
    int rc;

    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    if (x1 < 0 || y1 < 0 || x2 < 0 || y2 < 0) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    /* Bound endpoints before Bresenham math to prevent signed 32-bit overflow and hangs. */
    limit_w = (ctx->width > 0u && ctx->width <= 16384u) ? (int32_t)ctx->width : 16384;
    limit_h = (ctx->height > 0u && ctx->height <= 16384u) ? (int32_t)ctx->height : 16384;
    if (x1 >= limit_w || y1 >= limit_h || x2 >= limit_w || y2 >= limit_h) {
        return NV9X_VBEAF_ERR_RANGE;
    }

    /* Fast path for axis-aligned horizontal and vertical lines. */
    if (y1 == y2) {
        int32_t left = (x1 <= x2) ? x1 : x2;
        int32_t right = (x1 <= x2) ? x2 : x1;
        uint32_t len = (uint32_t)(right - left);

        if (draw_last_pixel != 0u) {
            len += 1u;
        } else if (len == 0u) {
            return NV9X_VBEAF_OK;
        } else if (x1 > x2) {
            left += 1;
        }
        return vbeaf_emit_solid_rect(ctx, color, (uint32_t)left, (uint32_t)y1, len, 1u);
    }
    if (x1 == x2) {
        int32_t top = (y1 <= y2) ? y1 : y2;
        int32_t bot = (y1 <= y2) ? y2 : y1;
        uint32_t len = (uint32_t)(bot - top);

        if (draw_last_pixel != 0u) {
            len += 1u;
        } else if (len == 0u) {
            return NV9X_VBEAF_OK;
        } else if (y1 > y2) {
            top += 1;
        }
        return vbeaf_emit_solid_rect(ctx, color, (uint32_t)x1, (uint32_t)top, 1u, len);
    }

    /* Integer Bresenham with horizontal span coalescing (zero FP, strictly bounded). */
    dx = (x2 >= x1) ? (x2 - x1) : (x1 - x2);
    dy = (y2 >= y1) ? (y2 - y1) : (y1 - y2);
    sx = (x1 < x2) ? 1 : -1;
    sy = (y1 < y2) ? 1 : -1;
    err = dx - dy;

    span_x = x1;
    span_y = y1;
    span_w = 0;

    for (;;) {
        int32_t e2;
        int at_end = (x1 == x2 && y1 == y2) ? 1 : 0;

        if (!(at_end && draw_last_pixel == 0u)) {
            if (span_w == 0) {
                span_x = x1;
                span_y = y1;
                span_w = 1;
            } else if (y1 == span_y && x1 == span_x + span_w) {
                span_w += 1;
            } else if (y1 == span_y && x1 == span_x - 1) {
                span_x = x1;
                span_w += 1;
            } else {
                rc = vbeaf_emit_solid_rect(ctx, color, (uint32_t)span_x,
                                           (uint32_t)span_y, (uint32_t)span_w, 1u);
                if (rc != 0) {
                    return rc;
                }
                span_x = x1;
                span_y = y1;
                span_w = 1;
            }
        }
        if (at_end) {
            break;
        }
        e2 = err * 2;
        if (e2 > -dy) {
            err -= dy;
            x1 += sx;
        }
        if (e2 < dx) {
            err += dx;
            y1 += sy;
        }
    }
    if (span_w > 0) {
        return vbeaf_emit_solid_rect(ctx, color, (uint32_t)span_x,
                                     (uint32_t)span_y, (uint32_t)span_w, 1u);
    }
    return NV9X_VBEAF_OK;
}

int nv9x_vbeaf_bitblt(nv9x_vbeaf_ctx_t *ctx,
                      uint32_t left, uint32_t top,
                      uint32_t width, uint32_t height,
                      uint32_t dst_left, uint32_t dst_top,
                      uint32_t mix)
{
    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    if (mix != NV9X_VBEAF_MIX_REPLACE) {
        return vbeaf_sw_fallback(ctx);
    }
    if (width == 0u || height == 0u) {
        return NV9X_VBEAF_OK;
    }

#if NV9X_VBEAF_STANDALONE
    return vbeaf_emit_pb_2d_blit(ctx,
                                 ctx->hdr.LinearBasePtr, ctx->pitch, left, top,
                                 ctx->hdr.LinearBasePtr, ctx->pitch, dst_left, dst_top,
                                 width, height, 0u, 0u);
#else
    if (ctx->dev == NULL) {
        return vbeaf_emit_pb_2d_blit(ctx,
                                     ctx->hdr.LinearBasePtr, ctx->pitch, left, top,
                                     ctx->hdr.LinearBasePtr, ctx->pitch, dst_left, dst_top,
                                     width, height, 0u, 0u);
    }
    {
        nv9x_blit2d_req_t req;
        int rc;

        if (ctx->fb_bo_handle == 0u || ctx->pitch < 4u) {
            return NV9X_VBEAF_ERR_INVALID;
        }
        vbeaf_zero(&req, (uint32_t)sizeof(req));
        req.src_handle = ctx->fb_bo_handle;
        req.dst_handle = ctx->fb_bo_handle;
        req.src_x = left;
        req.src_y = top;
        req.dst_x = dst_left;
        req.dst_y = dst_top;
        req.width = width;
        req.height = height;
        req.src_pitch = ctx->pitch;
        req.dst_pitch = ctx->pitch;
        req.op_flags = NV9X_BLIT_OP_SRCCOPY;
        rc = nv9x_blit_2d(ctx->dev, ctx->pid, &req);
        if (rc == 0) {
            ctx->hw_2d_cmds += 1u;
            if (ctx->dev->mm != NULL) {
                ctx->pending_fence = ctx->dev->mm->last_fence;
            }
        }
        return rc;
    }
#endif
}

int nv9x_vbeaf_bitblt_sys(nv9x_vbeaf_ctx_t *ctx,
                          const void *src_addr, uint32_t src_pitch,
                          uint32_t src_left, uint32_t src_top,
                          uint32_t width, uint32_t height,
                          uint32_t dst_left, uint32_t dst_top,
                          uint32_t mix)
{
    uint32_t bpp_bytes;
    uint32_t row_bytes;
    uint32_t src_x_bytes;
    uint32_t src_y_off;
    uint32_t src_off;
    uint32_t dma_bytes;
    uint32_t scratch_bytes;
    uint32_t staging_bytes;

    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    if (mix != NV9X_VBEAF_MIX_REPLACE) {
        return vbeaf_sw_fallback(ctx);
    }
    if (width == 0u || height == 0u) {
        return NV9X_VBEAF_OK;
    }
    bpp_bytes = (ctx->bytes_per_pixel > 0u) ? ctx->bytes_per_pixel : 4u;
    /* FERMI_TWOD_A (0x902D) blit path supports A8R8G8B8 only; fall back before allocating/DMA. */
    if (bpp_bytes != 4u) {
        return vbeaf_sw_fallback(ctx);
    }
    if (src_addr == NULL || src_pitch == 0u) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    if (width > (0xFFFFFFFFu / bpp_bytes) ||
        src_left > (0xFFFFFFFFu / bpp_bytes) ||
        src_top > (0xFFFFFFFFu - height)) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    row_bytes = width * bpp_bytes;
    src_x_bytes = src_left * bpp_bytes;
    if (src_x_bytes > src_pitch || row_bytes > (src_pitch - src_x_bytes)) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    if (src_top > (0xFFFFFFFFu / src_pitch) ||
        height > (0xFFFFFFFFu / src_pitch)) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    src_y_off = src_top * src_pitch;
    if (src_y_off > (0xFFFFFFFFu - src_x_bytes)) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    src_off = src_y_off + src_x_bytes;
    scratch_bytes = height * src_pitch;
    dma_bytes = ((height - 1u) * src_pitch) + row_bytes;
    if (src_off > (0xFFFFFFFFu - dma_bytes)) {
        return NV9X_VBEAF_ERR_INVALID;
    }
    staging_bytes = src_off + dma_bytes;

#if NV9X_VBEAF_STANDALONE
    return vbeaf_bitblt_sys_standalone(ctx, src_addr, src_off, src_pitch,
                                       dma_bytes, scratch_bytes,
                                       dst_left, dst_top, width, height);
#else
    if (ctx->dev == NULL) {
        return vbeaf_bitblt_sys_standalone(ctx, src_addr, src_off, src_pitch,
                                           dma_bytes, scratch_bytes,
                                           dst_left, dst_top, width, height);
    }
    {
        nv9x_dma_copy_req_t dreq;
        nv9x_dma_copy_req_t drsp;
        nv9x_blit2d_req_t breq;
        uint32_t bytes_ret = 0u;
        int rc;

        if (ctx->fb_bo_handle == 0u || ctx->pitch < 4u) {
            return NV9X_VBEAF_ERR_INVALID;
        }
        rc = vbeaf_ensure_sys_bos(ctx, (uint64_t)staging_bytes,
                                  (uint64_t)scratch_bytes);
        if (rc != 0) {
            return rc;
        }
        /* Stage system pixels into VRAM via AMPERE_DMA_COPY_B (0xC7B5). */
        vbeaf_zero(&dreq, (uint32_t)sizeof(dreq));
        vbeaf_zero(&drsp, (uint32_t)sizeof(drsp));
        dreq.src_handle = ctx->staging_bo_handle;
        dreq.dst_handle = ctx->scratch_bo_handle;
        dreq.src_off = (uint64_t)src_off;
        dreq.dst_off = 0ULL;
        dreq.size = (uint64_t)dma_bytes;
        rc = nv9x_vxd_ioctl(ctx->dev, ctx->pid, NV9X_IOCTL_BO_DMA_COPY,
                            &dreq, (uint32_t)sizeof(dreq),
                            &drsp, (uint32_t)sizeof(drsp), &bytes_ret);
        if (rc != 0) {
            return rc;
        }
        ctx->hw_ce_cmds += 1u;
        ctx->pending_fence = drsp.fence_out;

        /* Blit staged VRAM surface into framebuffer via FERMI_TWOD_A (0x902D). */
        vbeaf_zero(&breq, (uint32_t)sizeof(breq));
        breq.src_handle = ctx->scratch_bo_handle;
        breq.dst_handle = ctx->fb_bo_handle;
        breq.src_x = 0u;
        breq.src_y = 0u;
        breq.dst_x = dst_left;
        breq.dst_y = dst_top;
        breq.width = width;
        breq.height = height;
        breq.src_pitch = src_pitch;
        breq.dst_pitch = ctx->pitch;
        breq.op_flags = NV9X_BLIT_OP_SRCCOPY;
        rc = nv9x_blit_2d(ctx->dev, ctx->pid, &breq);
        if (rc == 0) {
            ctx->hw_2d_cmds += 1u;
            if (ctx->dev->mm != NULL) {
                ctx->pending_fence = ctx->dev->mm->last_fence;
            }
        }
        return rc;
    }
#endif
}

int nv9x_vbeaf_src_trans_blt(nv9x_vbeaf_ctx_t *ctx,
                             uint32_t left, uint32_t top,
                             uint32_t width, uint32_t height,
                             uint32_t dst_left, uint32_t dst_top,
                             uint32_t transparent_color, uint32_t mix)
{
    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    if (mix != NV9X_VBEAF_MIX_REPLACE) {
        return vbeaf_sw_fallback(ctx);
    }
    if (width == 0u || height == 0u) {
        return NV9X_VBEAF_OK;
    }

#if NV9X_VBEAF_STANDALONE
    return vbeaf_emit_pb_2d_blit(ctx,
                                 ctx->hdr.LinearBasePtr, ctx->pitch, left, top,
                                 ctx->hdr.LinearBasePtr, ctx->pitch, dst_left, dst_top,
                                 width, height, 1u, transparent_color);
#else
    if (ctx->dev == NULL) {
        return vbeaf_emit_pb_2d_blit(ctx,
                                     ctx->hdr.LinearBasePtr, ctx->pitch, left, top,
                                     ctx->hdr.LinearBasePtr, ctx->pitch, dst_left, dst_top,
                                     width, height, 1u, transparent_color);
    }
    {
        nv9x_blit2d_req_t req;
        int rc;

        if (ctx->fb_bo_handle == 0u || ctx->pitch < 4u) {
            return NV9X_VBEAF_ERR_INVALID;
        }
        vbeaf_zero(&req, (uint32_t)sizeof(req));
        req.src_handle = ctx->fb_bo_handle;
        req.dst_handle = ctx->fb_bo_handle;
        req.src_x = left;
        req.src_y = top;
        req.dst_x = dst_left;
        req.dst_y = dst_top;
        req.width = width;
        req.height = height;
        req.src_pitch = ctx->pitch;
        req.dst_pitch = ctx->pitch;
        req.rop_or_color = transparent_color;
        req.op_flags = NV9X_BLIT_OP_SRCCOLORKEY;
        rc = nv9x_blit_2d(ctx->dev, ctx->pid, &req);
        if (rc == 0) {
            ctx->hw_2d_cmds += 1u;
            if (ctx->dev->mm != NULL) {
                ctx->pending_fence = ctx->dev->mm->last_fence;
            }
        }
        return rc;
    }
#endif
}

int nv9x_vbeaf_set_cursor(nv9x_vbeaf_ctx_t *ctx,
                          const nv9x_vbeaf_mono_cursor_t *cursor,
                          int32_t hot_x, int32_t hot_y)
{
    uint32_t y;
    uint32_t x;

    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    if (cursor == NULL) {
        return NV9X_VBEAF_ERR_INVALID;
    }

    /* Expand 32x32 monochrome AND/XOR cursor into 64x64 ARGB cursor buffer. */
    vbeaf_zero(ctx->cursor_argb, (uint32_t)sizeof(ctx->cursor_argb));
    for (y = 0u; y < 32u; ++y) {
        uint32_t and_row = cursor->and_mask[y];
        uint32_t xor_row = cursor->xor_mask[y];
        for (x = 0u; x < 32u; ++x) {
            uint32_t shift = 31u - x;
            uint32_t and_bit = (and_row >> shift) & 1u;
            uint32_t xor_bit = (xor_row >> shift) & 1u;
            uint32_t argb = 0x00000000u;

            if (and_bit == 0u && xor_bit == 0u) {
                argb = 0xFF000000u; /* opaque black */
            } else if (and_bit == 0u && xor_bit != 0u) {
                argb = 0xFFFFFFFFu; /* opaque white */
            } else if (and_bit != 0u && xor_bit != 0u) {
                argb = 0xFFFFFFFFu; /* inverted highlight */
            }
            ctx->cursor_argb[(y * NV9X_CURSOR_DIM) + x] = argb;
        }
    }

    ctx->cursor_hot_x = hot_x;
    ctx->cursor_hot_y = hot_y;
    ctx->cursor_visible = 1u;
    ctx->cursor_uploaded = 1u;

#if !NV9X_VBEAF_STANDALONE
    if (ctx->dev != NULL) {
        nv9x_cursor_req_t req;
        int rc;

        vbeaf_zero(&req, (uint32_t)sizeof(req));
        req.x = ctx->cursor_x;
        req.y = ctx->cursor_y;
        req.visible = 1u;
        req.hotspot_xy = (((uint32_t)hot_y & 0xFFFFu) << 16) |
                         ((uint32_t)hot_x & 0xFFFFu);
        req.argb64_user_ptr = (uint64_t)(uintptr_t)ctx->cursor_argb;
        rc = nv9x_vxd_ioctl(ctx->dev, ctx->pid, NV9X_IOCTL_CURSOR_SET,
                            &req, (uint32_t)sizeof(req), NULL, 0u, NULL);
        if (rc != 0) {
            return rc;
        }
    }
#endif
    ctx->cursor_cmds += 1u;
    return NV9X_VBEAF_OK;
}

int nv9x_vbeaf_move_cursor(nv9x_vbeaf_ctx_t *ctx, int32_t x, int32_t y)
{
    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    ctx->cursor_x = x;
    ctx->cursor_y = y;

#if !NV9X_VBEAF_STANDALONE
    if (ctx->dev != NULL && ctx->cursor_uploaded != 0u) {
        nv9x_cursor_req_t req;
        int rc;

        vbeaf_zero(&req, (uint32_t)sizeof(req));
        req.x = x;
        req.y = y;
        req.visible = ctx->cursor_visible;
        req.hotspot_xy = (((uint32_t)ctx->cursor_hot_y & 0xFFFFu) << 16) |
                         ((uint32_t)ctx->cursor_hot_x & 0xFFFFu);
        req.argb64_user_ptr = 0ULL;
        rc = nv9x_vxd_ioctl(ctx->dev, ctx->pid, NV9X_IOCTL_CURSOR_SET,
                            &req, (uint32_t)sizeof(req), NULL, 0u, NULL);
        if (rc != 0) {
            return rc;
        }
    }
#endif
    return NV9X_VBEAF_OK;
}

int nv9x_vbeaf_set_palette_data(nv9x_vbeaf_ctx_t *ctx,
                                const nv9x_vbeaf_palette_entry_t *pal,
                                uint32_t num, uint32_t index,
                                uint32_t wait_vblank)
{
    uint32_t i;

    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    if (pal == NULL || num == 0u || index >= NV9X_GAMMA_ENTRIES ||
        num > (NV9X_GAMMA_ENTRIES - index)) {
        return NV9X_VBEAF_ERR_INVALID;
    }

    if (ctx->gamma_initialized == 0u) {
        for (i = 0u; i < NV9X_GAMMA_ENTRIES; ++i) {
            uint16_t v = (uint16_t)(i * 257u);
            ctx->gamma_lut.red[i] = v;
            ctx->gamma_lut.green[i] = v;
            ctx->gamma_lut.blue[i] = v;
        }
        ctx->gamma_initialized = 1u;
    }

    for (i = 0u; i < num; ++i) {
        uint32_t slot = index + i;
        ctx->gamma_lut.red[slot] = (uint16_t)((uint32_t)pal[i].red * 257u);
        ctx->gamma_lut.green[slot] = (uint16_t)((uint32_t)pal[i].green * 257u);
        ctx->gamma_lut.blue[slot] = (uint16_t)((uint32_t)pal[i].blue * 257u);
    }

#if !NV9X_VBEAF_STANDALONE
    if (ctx->dev != NULL) {
        int rc;
        if (wait_vblank != 0u) {
            uint32_t timeout_ms = NV9X_DISP_WAIT_VBLANK_DEF_MS;
            (void)nv9x_vxd_ioctl(ctx->dev, ctx->pid, NV9X_IOCTL_WAIT_VBLANK,
                                 &timeout_ms, (uint32_t)sizeof(timeout_ms),
                                 NULL, 0u, NULL);
        }
        rc = nv9x_vxd_ioctl(ctx->dev, ctx->pid, NV9X_IOCTL_SET_GAMMA_LUT,
                            &ctx->gamma_lut, (uint32_t)sizeof(ctx->gamma_lut),
                            NULL, 0u, NULL);
        if (rc != 0) {
            return rc;
        }
    }
#else
    (void)wait_vblank;
#endif
    ctx->palette_cmds += 1u;
    return NV9X_VBEAF_OK;
}

int nv9x_vbeaf_enable_direct_access(nv9x_vbeaf_ctx_t *ctx)
{
    int rc;

    if (!vbeaf_is_enabled(ctx)) {
        return vbeaf_sw_fallback(ctx);
    }
    rc = nv9x_vbeaf_wait_till_idle(ctx);
    if (rc != 0) {
        return rc;
    }
    ctx->direct_access_active = 1u;
    ctx->enable_direct_access_calls += 1u;
    return NV9X_VBEAF_OK;
}

#if NV9X_VBEAF_STANDALONE
/* ------------------------------------------------------------------ */
/* Standalone DOS VBE/AF 2.0 flat binary entry points (vbeaf_hdr.asm) */
/* ------------------------------------------------------------------ */
static nv9x_vbeaf_ctx_t g_vbeaf_ctx;

int nv9x_af_InitDriver(void)
{
    return nv9x_vbeaf_init_driver(&g_vbeaf_ctx, NULL, 0u);
}

int nv9x_af_SetVideoMode(uint16_t mode, uint32_t vx, uint32_t vy,
                         uint32_t bpl, uint32_t bufs, uint32_t crtc)
{
    return nv9x_vbeaf_set_video_mode(&g_vbeaf_ctx, mode, vx, vy, bpl, bufs, crtc);
}

int nv9x_af_SetBank(uint32_t bank)
{
    return nv9x_vbeaf_set_bank(&g_vbeaf_ctx, bank);
}

int nv9x_af_SetDisplayStart(uint32_t x, uint32_t y, uint32_t wait_vblank)
{
    return nv9x_vbeaf_set_display_start(&g_vbeaf_ctx, x, y, wait_vblank);
}

int nv9x_af_WaitTillIdle(void)
{
    return nv9x_vbeaf_wait_till_idle(&g_vbeaf_ctx);
}

int nv9x_af_DrawScan(uint32_t color, uint32_t y, uint32_t x1, uint32_t x2)
{
    return nv9x_vbeaf_draw_scan(&g_vbeaf_ctx, color, y, x1, x2);
}

int nv9x_af_DrawRect(uint32_t color, uint32_t left, uint32_t top,
                     uint32_t width, uint32_t height)
{
    return nv9x_vbeaf_draw_rect(&g_vbeaf_ctx, color, left, top, width, height);
}

int nv9x_af_DrawLine(uint32_t color, int32_t x1, int32_t y1,
                     int32_t x2, int32_t y2, uint32_t draw_last_pixel)
{
    return nv9x_vbeaf_draw_line(&g_vbeaf_ctx, color, x1, y1, x2, y2, draw_last_pixel);
}

int nv9x_af_BitBlt(uint32_t left, uint32_t top, uint32_t width, uint32_t height,
                   uint32_t dst_left, uint32_t dst_top, uint32_t mix)
{
    return nv9x_vbeaf_bitblt(&g_vbeaf_ctx, left, top, width, height,
                             dst_left, dst_top, mix);
}

int nv9x_af_BitBltSys(const void *src, uint32_t src_pitch,
                      uint32_t sl, uint32_t st, uint32_t w, uint32_t h,
                      uint32_t dl, uint32_t dt, uint32_t mix)
{
    return nv9x_vbeaf_bitblt_sys(&g_vbeaf_ctx, src, src_pitch, sl, st,
                                 w, h, dl, dt, mix);
}

int nv9x_af_SrcTransBlt(uint32_t left, uint32_t top, uint32_t width, uint32_t height,
                        uint32_t dst_left, uint32_t dst_top,
                        uint32_t trans_color, uint32_t mix)
{
    return nv9x_vbeaf_src_trans_blt(&g_vbeaf_ctx, left, top, width, height,
                                    dst_left, dst_top, trans_color, mix);
}

int nv9x_af_SetCursor(const nv9x_vbeaf_mono_cursor_t *cursor,
                      int32_t hot_x, int32_t hot_y)
{
    return nv9x_vbeaf_set_cursor(&g_vbeaf_ctx, cursor, hot_x, hot_y);
}

int nv9x_af_MoveCursor(int32_t x, int32_t y)
{
    return nv9x_vbeaf_move_cursor(&g_vbeaf_ctx, x, y);
}

int nv9x_af_SetPaletteData(const nv9x_vbeaf_palette_entry_t *pal,
                           uint32_t num, uint32_t index, uint32_t wait_vblank)
{
    return nv9x_vbeaf_set_palette_data(&g_vbeaf_ctx, pal, num, index, wait_vblank);
}

int nv9x_af_EnableDirectAccess(void)
{
    return nv9x_vbeaf_enable_direct_access(&g_vbeaf_ctx);
}
#endif
