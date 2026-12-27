/* SPDX-License-Identifier: MIT */
/*
 * Native Direct3D 3-8.1 Execute & DrawPrimitives2 HAL with full Hardware T&L
 * targeting AMPERE_B (0xC797, SM86) and ADA_A (0xC997, SM89).
 *
 * - Zero WineD3D / d3d8.dll dependencies.
 * - Zero __uint128_t, zero <math.h> / -lm.
 * - Full bounds/overflow validation on untrusted DP2 and DX3 command streams.
 * - 4096-entry TIC and 256-entry TSC descriptor pools honoring config
 *   overrides (d3d_anisotropy, d3d_trilinear, d3d_lod_bias_quarter_steps).
 * - Compiles fixed-function T&L, TSS combiners, and DX8 vs.1.x / ps.1.x
 *   shaders through sm8x_ir.h with an 8 MB LRU nv9x_shader_cache_t.
 */

#include "dd32_shared.h"
#include "sm8x_ir.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Stateblock snapshot definition                                     */
/* ------------------------------------------------------------------ */

struct nv9x_d3d_stateblock {
    uint8_t                   in_use;
    uint8_t                   pad[3];
    uint32_t                  handle;
    uint32_t                  sb_type;

    uint8_t                   rs_dirty[NV9X_D3D_MAX_RS_INDEX];
    uint32_t                  rs_vals[NV9X_D3D_MAX_RS_INDEX];

    uint8_t                   tss_dirty[NV9X_D3D_MAX_TSS_STAGES][NV9X_D3D_MAX_TSS_INDEX];
    uint32_t                  tss_vals[NV9X_D3D_MAX_TSS_STAGES][NV9X_D3D_MAX_TSS_INDEX];

    uint8_t                   world_dirty[NV9X_D3D_MAX_BLEND_MATRICES];
    nv9x_d3d_matrix_t         world[NV9X_D3D_MAX_BLEND_MATRICES];
    uint8_t                   view_dirty;
    uint8_t                   proj_dirty;
    uint8_t                   tex_dirty[NV9X_D3D_MAX_TSS_STAGES];
    uint8_t                   mat_dirty;
    uint8_t                   vs_dirty;
    uint8_t                   ps_dirty;
    uint8_t                   idx_dirty;
    uint8_t                   pad2;
    nv9x_d3d_matrix_t         view;
    nv9x_d3d_matrix_t         projection;
    nv9x_d3d_matrix_t         tex_xfrm[NV9X_D3D_MAX_TSS_STAGES];
    nv9x_dp2_setmaterial_t    material;

    uint8_t                   light_data_dirty[NV9X_D3D_MAX_ACTIVE_LIGHTS];
    uint8_t                   light_en_dirty[NV9X_D3D_MAX_ACTIVE_LIGHTS];
    uint8_t                   light_en[NV9X_D3D_MAX_ACTIVE_LIGHTS];
    nv9x_d3d_light7_t         lights[NV9X_D3D_MAX_ACTIVE_LIGHTS];

    uint8_t                   clip_dirty[NV9X_D3D_MAX_CLIP_PLANES];
    float                     clip_planes[NV9X_D3D_MAX_CLIP_PLANES][4];

    uint8_t                   stream_dirty[NV9X_D3D_MAX_STREAMS];
    nv9x_d3d_stream_binding_t streams[NV9X_D3D_MAX_STREAMS];

    uint32_t                  index_buf_handle;
    uint32_t                  index_stride;

    uint32_t                  active_vs_handle;
    uint8_t                   vs_is_programmable;
    uint8_t                   ps_is_programmable;
    uint8_t                   pad3[2];
    uint32_t                  active_ps_handle;

    uint8_t                   vs_const_dirty[NV9X_D3D_MAX_VS_CONSTS];
    float                     vs_consts[NV9X_D3D_MAX_VS_CONSTS][4];
    uint8_t                   ps_const_dirty[NV9X_D3D_MAX_PS_CONSTS];
    float                     ps_consts[NV9X_D3D_MAX_PS_CONSTS][4];
};

/* ------------------------------------------------------------------ */
/* Helpers: matrix, pushbuffer, surface lookup, class validation      */
/* ------------------------------------------------------------------ */

static void d3d_matrix_identity(nv9x_d3d_matrix_t *m)
{
    memset(m, 0, sizeof(*m));
    m->m[0][0] = 1.0f;
    m->m[1][1] = 1.0f;
    m->m[2][2] = 1.0f;
    m->m[3][3] = 1.0f;
}

static void d3d_matrix_mul(nv9x_d3d_matrix_t *out,
                           const nv9x_d3d_matrix_t *a,
                           const nv9x_d3d_matrix_t *b)
{
    nv9x_d3d_matrix_t tmp;
    uint32_t r, c, k;

    for (r = 0u; r < 4u; ++r) {
        for (c = 0u; c < 4u; ++c) {
            float acc = 0.0f;
            for (k = 0u; k < 4u; ++k) {
                acc += a->m[r][k] * b->m[k][c];
            }
            tmp.m[r][c] = acc;
        }
    }
    *out = tmp;
}

static uint32_t d3d_f32_bits(float v)
{
    uint32_t u = 0u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static int d3d_is_valid_3d_class(uint32_t cls)
{
    return (cls == NV9X_CLS_3D_AMPERE_B || cls == NV9X_CLS_3D_ADA_A);
}

static nv9x_dd_surface_t *d3d_find_surface(nv9x_dd_ctx_t *ctx, uint32_t id)
{
    uint32_t i;

    if (ctx == NULL || id == 0u) {
        return NULL;
    }
    for (i = 0u; i < NV9X_DD32_MAX_SURFACES; ++i) {
        if (ctx->surfaces[i].in_use != 0u && ctx->surfaces[i].id == id) {
            return &ctx->surfaces[i];
        }
    }
    return NULL;
}

static int d3d_pb_emit_non_inc(nv9x_pb_t *pb, uint32_t subc, uint32_t method,
                               uint32_t count, const uint32_t *words)
{
    uint32_t i;

    if (pb == NULL || pb->base == NULL || pb->cur == NULL) {
        return -1;
    }
    if (subc > 7u || (method & 3u) != 0u || (method >> 2) > 0x1FFFu) {
        return -1;
    }
    if (count > NV9X_PB_MAX_COUNT || (count > 0u && words == NULL)) {
        return -1;
    }
    if (nv9x_pb_remaining(pb) < (1u + count)) {
        return -2;
    }

    pb->cur[0] = nv9x_pb_hdr_non_inc(subc, method, count);
    for (i = 0u; i < count; ++i) {
        pb->cur[1u + i] = words[i];
    }
    pb->cur += (1u + count);
    pb->count_dwords += (1u + count);
    return 0;
}

static uint32_t d3d_submit_pb(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                              const nv9x_pb_t *pb)
{
    nv9x_chan_submit_req_t req;
    uint32_t ret_bytes = 0u;
    uint32_t copy_n;
    int rc;

    if (pb == NULL || pb->count_dwords == 0u) {
        return NV9X_DD_OK;
    }
    if (ctx == NULL || ctx->chan_handle == 0u) {
        return NV9X_DDERR_INVALIDOBJECT;
    }

    memset(&req, 0, sizeof(req));
    req.cmd_user_ptr = (uint64_t)(uintptr_t)pb->base;
    req.chan_handle = ctx->chan_handle;
    req.num_dwords = pb->count_dwords;

    rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_CHAN_SUBMIT,
                         &req, (uint32_t)sizeof(req),
                         &req, (uint32_t)sizeof(req), &ret_bytes);
    if (rc != 0) {
        return NV9X_DDERR_GENERIC;
    }

    copy_n = pb->count_dwords;
    if (copy_n > NV9X_DD32_PB_CAP_DWORDS) {
        copy_n = NV9X_DD32_PB_CAP_DWORDS;
    }
    memcpy(ctx->last_pb, pb->base, (size_t)copy_n * sizeof(uint32_t));
    ctx->last_pb_dwords = copy_n;
    ctx->last_fence = req.fence_out;

    d3d->last_pb_dwords = pb->count_dwords;
    d3d->last_fence = req.fence_out;
    if (d3d->render_target != NULL && d3d->render_target->in_use != 0u) {
        d3d->render_target->last_fence = req.fence_out;
    }
    if (d3d->depth_buffer != NULL && d3d->depth_buffer->in_use != 0u) {
        d3d->depth_buffer->last_fence = req.fence_out;
    }
    return NV9X_DD_OK;
}

static int d3d_emit_preamble(nv9x_d3d_ctx_t *d3d, nv9x_pb_t *pb);

static uint32_t d3d_flush_if_needed(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                                    nv9x_pb_t *pb, uint32_t need_dwords)
{
    if (nv9x_pb_remaining(pb) >= need_dwords) {
        return NV9X_DD_OK;
    }
    {
        uint32_t rc = d3d_submit_pb(ctx, d3d, pb);
        if (rc != NV9X_DD_OK) {
            return rc;
        }
    }
    nv9x_pb_init(pb, d3d->last_pb, NV9X_D3D_PB_CAP_DWORDS);
    if (d3d_emit_preamble(d3d, pb) != 0) {
        return NV9X_DDERR_GENERIC;
    }
    return NV9X_DD_OK;
}

static int d3d_emit_ct(nv9x_pb_t *pb, const nv9x_dd_surface_t *rt)
{
    uint32_t w[6];
    if (rt == NULL) {
        return 0;
    }
    w[0] = (uint32_t)(rt->gpu_va >> 32);
    w[1] = (uint32_t)(rt->gpu_va & 0xFFFFFFFFu);
    w[2] = rt->width;
    w[3] = rt->height;
    w[4] = (rt->bpp == 16u) ? NV9X_TIC_FMT_R5G6B5 : NV9X_TIC_FMT_A8R8G8B8;
    w[5] = rt->pitch;
    return nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_CT_A, 6u, w);
}

static int d3d_emit_zt(nv9x_pb_t *pb, const nv9x_dd_surface_t *zb)
{
    uint32_t w[4];
    if (zb == NULL) {
        return 0;
    }
    w[0] = (uint32_t)(zb->gpu_va >> 32);
    w[1] = (uint32_t)(zb->gpu_va & 0xFFFFFFFFu);
    w[2] = zb->bpp;
    w[3] = zb->pitch;
    return nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_ZT_A, 4u, w);
}

static int d3d_emit_preamble(nv9x_d3d_ctx_t *d3d, nv9x_pb_t *pb)
{
    uint32_t tic_words[3];
    uint32_t tsc_words[3];
    uint64_t tic_va = (uint64_t)(uintptr_t)d3d->tic_pool;
    uint64_t tsc_va = (uint64_t)(uintptr_t)d3d->tsc_pool;

    tic_words[0] = (uint32_t)(tic_va >> 32);
    tic_words[1] = (uint32_t)(tic_va & 0xFFFFFFFFu);
    tic_words[2] = NV9X_TIC_POOL_ENTRIES - 1u;

    tsc_words[0] = (uint32_t)(tsc_va >> 32);
    tsc_words[1] = (uint32_t)(tsc_va & 0xFFFFFFFFu);
    tsc_words[2] = NV9X_TSC_POOL_ENTRIES - 1u;

    if (nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NV9X_METH_SET_OBJECT, d3d->cls_3d) != 0 ||
        nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_TIC_POOL_A, 3u, tic_words) != 0 ||
        nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_TSC_POOL_A, 3u, tsc_words) != 0 ||
        d3d_emit_ct(pb, d3d->render_target) != 0 ||
        d3d_emit_zt(pb, d3d->depth_buffer) != 0) {
        return -1;
    }
    return 0;
}

static int d3d_emit_viewport(const nv9x_d3d_ctx_t *d3d, nv9x_pb_t *pb)
{
    float sx = (float)d3d->viewport.dwWidth * 0.5f;
    float sy = -((float)d3d->viewport.dwHeight * 0.5f);
    float sz = d3d->zrange.dvMaxZ - d3d->zrange.dvMinZ;
    float ox = (float)d3d->viewport.dwX + sx;
    float oy = (float)d3d->viewport.dwY + ((float)d3d->viewport.dwHeight * 0.5f);
    float oz = d3d->zrange.dvMinZ;
    uint32_t xf[6];
    uint32_t ch[2];
    uint32_t cv[2];
    uint32_t cz[2];

    xf[0] = d3d_f32_bits(sx);
    xf[1] = d3d_f32_bits(sy);
    xf[2] = d3d_f32_bits(sz);
    xf[3] = d3d_f32_bits(ox);
    xf[4] = d3d_f32_bits(oy);
    xf[5] = d3d_f32_bits(oz);
    ch[0] = d3d->viewport.dwX;
    ch[1] = d3d->viewport.dwWidth;
    cv[0] = d3d->viewport.dwY;
    cv[1] = d3d->viewport.dwHeight;
    cz[0] = d3d_f32_bits(d3d->zrange.dvMinZ);
    cz[1] = d3d_f32_bits(d3d->zrange.dvMaxZ);

    if (nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_VP_TRANSFORM, 6u, xf) != 0 ||
        nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_VP_CLIP_HORIZ, 2u, ch) != 0 ||
        nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_VP_CLIP_VERT, 2u, cv) != 0 ||
        nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_VP_CLIP_MIN_Z, 2u, cz) != 0) {
        return -1;
    }
    return 0;
}

static int d3d_emit_render_state(nv9x_pb_t *pb, uint32_t rs, uint32_t val)
{
    switch (rs) {
    case NV9X_D3DRS_ZENABLE:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_DEPTH_TEST_ENABLE, val ? 1u : 0u);
    case NV9X_D3DRS_ZWRITEENABLE:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_DEPTH_WRITE_ENABLE, val ? 1u : 0u);
    case NV9X_D3DRS_ZFUNC:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_DEPTH_FUNC, val);
    case NV9X_D3DRS_ALPHATESTENABLE:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_ALPHA_TEST_ENABLE, val ? 1u : 0u);
    case NV9X_D3DRS_ALPHAFUNC:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_ALPHA_FUNC, val);
    case NV9X_D3DRS_ALPHAREF:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_ALPHA_REF, val & 0xFFu);
    case NV9X_D3DRS_ALPHABLENDENABLE:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_BLEND_ENABLE, val ? 1u : 0u);
    case NV9X_D3DRS_CULLMODE:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_CULL_MODE, val);
    case NV9X_D3DRS_FOGENABLE:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_FOG_ENABLE, val ? 1u : 0u);
    case NV9X_D3DRS_FOGTABLEMODE:
    case NV9X_D3DRS_FOGVERTEXMODE:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_FOG_MODE, val);
    case NV9X_D3DRS_FOGCOLOR:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_FOG_COLOR, val);
    case NV9X_D3DRS_CLIPPLANEENABLE:
        return nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_CLIP_PLANE_ENABLE, val & 0x3Fu);
    default:
        return 0;
    }
}

static int d3d_emit_cbuf_upload(nv9x_pb_t *pb, uint32_t bank, uint32_t reg_start,
                                uint32_t reg_count, const float (*regs)[4])
{
    uint32_t sel[3];
    uint32_t i;

    if (reg_count == 0u) {
        return 0;
    }
    sel[0] = bank;
    sel[1] = (reg_start + reg_count) * 16u;
    sel[2] = 0u;
    if (nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_CBUF_SELECTOR_A, 3u, sel) != 0 ||
        nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_LOAD_CBUF_OFFSET, reg_start * 16u) != 0) {
        return -1;
    }
    for (i = 0u; i < reg_count; ++i) {
        uint32_t words[4];
        words[0] = d3d_f32_bits(regs[reg_start + i][0]);
        words[1] = d3d_f32_bits(regs[reg_start + i][1]);
        words[2] = d3d_f32_bits(regs[reg_start + i][2]);
        words[3] = d3d_f32_bits(regs[reg_start + i][3]);
        if (d3d_pb_emit_non_inc(pb, NV9X_SUBC_3D, NVC797_METH_LOAD_CBUF_DATA, 4u, words) != 0) {
            return -1;
        }
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* TIC (4096-entry) & TSC (256-entry) descriptor pools                */
/* ------------------------------------------------------------------ */

static uint32_t d3d_tic_fmt_for_surface(const nv9x_dd_surface_t *s)
{
    switch (s->fourcc) {
    case NV9X_FOURCC_DXT1: return NV9X_TIC_FMT_DXT1;
    case NV9X_FOURCC_DXT2: return NV9X_TIC_FMT_DXT2;
    case NV9X_FOURCC_DXT3: return NV9X_TIC_FMT_DXT3;
    case NV9X_FOURCC_DXT4: return NV9X_TIC_FMT_DXT4;
    case NV9X_FOURCC_DXT5: return NV9X_TIC_FMT_DXT5;
    case NV9X_FOURCC_YUY2: return NV9X_TIC_FMT_YUY2;
    case NV9X_FOURCC_UYVY: return NV9X_TIC_FMT_UYVY;
    default: break;
    }
    if (s->bpp == 16u) {
        return NV9X_TIC_FMT_R5G6B5;
    }
    if (s->bpp == 8u) {
        return NV9X_TIC_FMT_Y8;
    }
    return NV9X_TIC_FMT_A8R8G8B8;
}

static uint32_t d3d_tic_alloc_or_update(nv9x_tic_pool_t *pool,
                                        const nv9x_dd_surface_t *surf,
                                        uint32_t max_mip)
{
    uint32_t i;
    uint32_t slot = NV9X_TIC_POOL_ENTRIES;
    nv9x_tic_desc_t *tic;

    for (i = 0u; i < NV9X_TIC_POOL_ENTRIES; ++i) {
        if (pool->valid[i] != 0u && pool->surface_id[i] == surf->id) {
            slot = i;
            break;
        }
    }
    if (slot == NV9X_TIC_POOL_ENTRIES) {
        slot = pool->next_slot % NV9X_TIC_POOL_ENTRIES;
        pool->next_slot = (slot + 1u) % NV9X_TIC_POOL_ENTRIES;
        if (pool->valid[slot] == 0u) {
            pool->valid[slot] = 1u;
            pool->valid_count += 1u;
        }
        pool->surface_id[slot] = surf->id;
    }

    tic = &pool->entries[slot];
    memset(tic, 0, sizeof(*tic));
    tic->word[0] = d3d_tic_fmt_for_surface(surf) | (0x0E8Au << 8); /* RGBA swz */
    tic->word[1] = (uint32_t)(surf->gpu_va & 0xFFFFFFFFu);
    tic->word[2] = (uint32_t)((surf->gpu_va >> 32) & 0xFFFFu) | (2u << 21) | (1u << 24);
    tic->word[3] = (surf->pitch & 0xFFFFu);
    tic->word[4] = ((surf->width > 0u ? surf->width - 1u : 0u) & 0xFFFFu) | (2u << 23);
    tic->word[5] = ((surf->height > 0u ? surf->height - 1u : 0u) & 0xFFFFu);
    tic->word[6] = (1u << 31); /* normalized coords */
    tic->word[7] = (max_mip & 0xFu);
    return slot;
}

static uint32_t d3d_encode_addr_mode(uint32_t d3d_addr)
{
    switch (d3d_addr) {
    case 2u: return NV9X_TSC_ADDR_MIRROR;
    case 3u: return NV9X_TSC_ADDR_CLAMP;
    case 4u: return NV9X_TSC_ADDR_BORDER;
    default: return NV9X_TSC_ADDR_WRAP;
    }
}

static uint32_t d3d_encode_aniso_log2(uint32_t aniso)
{
    if (aniso >= 16u) {
        return 4u;
    }
    if (aniso >= 8u) {
        return 3u;
    }
    if (aniso >= 4u) {
        return 2u;
    }
    if (aniso >= 2u) {
        return 1u;
    }
    return 0u;
}

static uint32_t d3d_tsc_alloc_or_update(const nv9x_dd_ctx_t *ctx,
                                        nv9x_tsc_pool_t *pool,
                                        const uint32_t tss[NV9X_D3D_MAX_TSS_INDEX])
{
    nv9x_tsc_desc_t desc;
    uint32_t addr_u = d3d_encode_addr_mode(tss[NV9X_D3DTSS_ADDRESSU]);
    uint32_t addr_v = d3d_encode_addr_mode(tss[NV9X_D3DTSS_ADDRESSV]);
    uint32_t mag = NV9X_TSC_FILTER_POINT;
    uint32_t min = NV9X_TSC_FILTER_POINT;
    uint32_t mip = NV9X_TSC_MIP_NONE;
    uint32_t app_aniso = tss[NV9X_D3DTSS_MAXANISOTROPY];
    uint32_t eff_aniso;
    int32_t bias_q = 0;
    int32_t bias_fixed;
    uint32_t i;
    uint32_t slot;

    if (tss[NV9X_D3DTSS_MAGFILTER] == NV9X_D3DTEXF_LINEAR) {
        mag = NV9X_TSC_FILTER_LINEAR;
    } else if (tss[NV9X_D3DTSS_MAGFILTER] == NV9X_D3DTEXF_ANISOTROPIC) {
        mag = NV9X_TSC_FILTER_ANISO;
    }

    if (tss[NV9X_D3DTSS_MINFILTER] == NV9X_D3DTEXF_LINEAR) {
        min = NV9X_TSC_FILTER_LINEAR;
    } else if (tss[NV9X_D3DTSS_MINFILTER] == NV9X_D3DTEXF_ANISOTROPIC) {
        min = NV9X_TSC_FILTER_ANISO;
    }

    if (tss[NV9X_D3DTSS_MIPFILTER] == NV9X_D3DTEXF_POINT) {
        mip = NV9X_TSC_MIP_POINT;
    } else if (tss[NV9X_D3DTSS_MIPFILTER] == NV9X_D3DTEXF_LINEAR) {
        mip = (ctx->cfg.d3d_trilinear != 0u) ? NV9X_TSC_MIP_LINEAR : NV9X_TSC_MIP_POINT;
    }

    /* Config override: ForcedAnisotropy (cfg.d3d_anisotropy 1..16). */
    eff_aniso = (ctx->cfg.d3d_anisotropy > 0u) ? ctx->cfg.d3d_anisotropy : app_aniso;
    if (eff_aniso == 0u) {
        eff_aniso = 1u;
    }
    if (eff_aniso > 16u) {
        eff_aniso = 16u;
    }
    if (eff_aniso > 1u && ctx->cfg.d3d_anisotropy > 0u) {
        mag = NV9X_TSC_FILTER_ANISO;
        min = NV9X_TSC_FILTER_ANISO;
    }

    /* Config override: LodBiasQuarterSteps (cfg.d3d_lod_bias_quarter_steps -12..+12). */
    if (tss[NV9X_D3DTSS_MIPMAPLODBIAS] != 0u) {
        float app_bias = 0.0f;
        uint32_t raw = tss[NV9X_D3DTSS_MIPMAPLODBIAS];
        memcpy(&app_bias, &raw, sizeof(app_bias));
        if (!(app_bias >= -4.0f && app_bias <= 4.0f)) {
            app_bias = 0.0f;
        }
        bias_q = (int32_t)(app_bias * 4.0f);
    }
    bias_q += ctx->cfg.d3d_lod_bias_quarter_steps;
    if (bias_q < -12) {
        bias_q = -12;
    } else if (bias_q > 12) {
        bias_q = 12;
    }
    /* Signed 13-bit 5.8 fixed-point: 1 quarter-step (0.25) == 64. */
    bias_fixed = bias_q * 64;

    memset(&desc, 0, sizeof(desc));
    desc.word[0] = (addr_u << NV9X_TSC0_ADDR_U_SHIFT) |
                   (addr_v << NV9X_TSC0_ADDR_V_SHIFT) |
                   (NV9X_TSC_ADDR_WRAP << NV9X_TSC0_ADDR_P_SHIFT) |
                   (d3d_encode_aniso_log2(eff_aniso) << NV9X_TSC0_MAX_ANISO_SHIFT);
    desc.word[1] = ((mag & 0x3u) << NV9X_TSC1_MAG_SHIFT) |
                   ((min & 0x3u) << NV9X_TSC1_MIN_SHIFT) |
                   ((mip & 0x3u) << NV9X_TSC1_MIP_SHIFT) |
                   ((((uint32_t)bias_fixed) & 0x1FFFu) << NV9X_TSC1_LOD_BIAS_SHIFT);
    desc.word[2] = (0x0F00u << 12); /* max_lod_clamp = 15.0 */

    for (i = 0u; i < NV9X_TSC_POOL_ENTRIES; ++i) {
        if (pool->valid[i] != 0u &&
            memcmp(&pool->entries[i], &desc, sizeof(desc)) == 0) {
            return i;
        }
    }
    slot = pool->next_slot % NV9X_TSC_POOL_ENTRIES;
    pool->next_slot = (slot + 1u) % NV9X_TSC_POOL_ENTRIES;
    if (pool->valid[slot] == 0u) {
        pool->valid[slot] = 1u;
        pool->valid_count += 1u;
    }
    pool->entries[slot] = desc;
    return slot;
}

static uint32_t d3d_bind_active_textures(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                                         nv9x_pb_t *pb)
{
    uint32_t s;

    for (s = 0u; s < NV9X_D3D_MAX_TSS_STAGES; ++s) {
        uint32_t tex_id = d3d->tss_states[s][NV9X_D3DTSS_TEXTUREMAP];
        nv9x_dd_surface_t *surf;
        uint32_t pair[2];

        if (tex_id == 0u) {
            continue;
        }
        surf = d3d_find_surface(ctx, tex_id);
        if (surf == NULL) {
            continue;
        }
        d3d->last_bound_tic[s] = d3d_tic_alloc_or_update(
            d3d->tic_pool, surf, d3d->tss_states[s][NV9X_D3DTSS_MAXMIPLEVEL]);
        d3d->last_bound_tsc[s] = d3d_tsc_alloc_or_update(
            ctx, d3d->tsc_pool, d3d->tss_states[s]);

        pair[0] = d3d->last_bound_tic[s];
        pair[1] = d3d->last_bound_tsc[s];
        if (nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_BIND_TEX_STAGE(s), 2u, pair) != 0) {
            return NV9X_DDERR_GENERIC;
        }
    }
    return NV9X_DD_OK;
}

/* ------------------------------------------------------------------ */
/* Shader management & SM8x LRU cache bridge                          */
/* ------------------------------------------------------------------ */

static nv9x_d3d_shader_slot_t *d3d_find_shader(nv9x_d3d_ctx_t *d3d,
                                               uint32_t handle, uint8_t is_vs)
{
    uint32_t i;

    if (handle == 0u) {
        return NULL;
    }
    for (i = 0u; i < NV9X_D3D_MAX_SHADERS; ++i) {
        if (d3d->shaders[i].in_use != 0u &&
            d3d->shaders[i].is_vs == is_vs &&
            d3d->shaders[i].handle == handle) {
            return &d3d->shaders[i];
        }
    }
    return NULL;
}

static void d3d_free_shader_slot(nv9x_d3d_shader_slot_t *slot)
{
    if (slot->code_tokens != NULL) {
        free(slot->code_tokens);
    }
    memset(slot, 0, sizeof(*slot));
}

static uint32_t d3d_create_shader_slot(nv9x_d3d_ctx_t *d3d, uint8_t is_vs,
                                       uint32_t handle, uint32_t decl_size,
                                       const uint8_t *code_ptr, uint32_t code_bytes)
{
    nv9x_d3d_shader_slot_t *slot;
    uint32_t *tokens = NULL;
    uint32_t token_count = 0u;
    nv9x_shader_bin_t bin;
    const nv9x_shader_bin_t *cached;
    uint64_t hash;
    uint32_t i;
    int rc;

    if (handle == 0u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }
    if ((code_bytes & 3u) != 0u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    slot = d3d_find_shader(d3d, handle, is_vs);
    if (slot == NULL) {
        for (i = 0u; i < NV9X_D3D_MAX_SHADERS; ++i) {
            if (d3d->shaders[i].in_use == 0u) {
                slot = &d3d->shaders[i];
                break;
            }
        }
    }
    if (slot == NULL) {
        return NV9X_DDERR_OUTOFMEMORY;
    }

    if (code_bytes > 0u) {
        token_count = code_bytes / 4u;
        tokens = (uint32_t *)malloc(code_bytes);
        if (tokens == NULL) {
            return NV9X_DDERR_OUTOFMEMORY;
        }
        memcpy(tokens, code_ptr, code_bytes);

        memset(&bin, 0, sizeof(bin));
        if (is_vs) {
            rc = sm8x_compile_d3d_vs_bytecode(tokens, token_count, d3d->sm_arch, &bin);
        } else {
            rc = sm8x_compile_d3d_ps_bytecode(tokens, token_count, d3d->sm_arch, &bin);
        }
        if (rc != 0) {
            free(tokens);
            return NV9X_DDERR_INVALIDPARAMS;
        }

        {
            uint8_t tag[2] = { is_vs ? 0x11u : 0x22u, d3d->sm_arch };
            hash = sm8x_hash_bytes(tag, sizeof(tag)) ^
                   (sm8x_hash_bytes(tokens, code_bytes) * 0x9E3779B97F4A7C15ULL);
        }
        cached = sm8x_cache_lookup_or_insert(d3d->shader_cache, hash, NULL);
        if (cached != NULL) {
            d3d->shader_cache_hits += 1u;
        } else {
            cached = sm8x_cache_lookup_or_insert(d3d->shader_cache, hash, &bin);
            d3d->shader_compiles += 1u;
        }
        sm8x_bin_free(&bin);
        if (cached == NULL) {
            free(tokens);
            return NV9X_DDERR_OUTOFMEMORY;
        }

        d3d_free_shader_slot(slot);
        slot->in_use = 1u;
        slot->is_vs = is_vs;
        slot->sm_arch = cached->sm_arch;
        slot->num_gprs = cached->num_gprs;
        slot->kills_pixels = cached->kills_pixels;
        slot->uses_rel_addr = cached->uses_rel_addr;
        slot->handle = handle;
        slot->insn_count = cached->insn_count;
        slot->size_bytes = cached->size_bytes;
        slot->decl_size = decl_size;
        slot->code_count = token_count;
        slot->code_tokens = tokens;
        slot->cache_hash = hash;
    } else {
        /* Declaration-only VS handle (fixed-function decl without bytecode). */
        d3d_free_shader_slot(slot);
        slot->in_use = 1u;
        slot->is_vs = is_vs;
        slot->sm_arch = d3d->sm_arch;
        slot->handle = handle;
        slot->decl_size = decl_size;
    }
    return NV9X_DD_OK;
}

static int d3d_is_supported_tss_op(uint32_t op)
{
    switch (op) {
    case NV9X_FF_TOP_DISABLE:
    case NV9X_FF_TOP_SELECTARG1:
    case NV9X_FF_TOP_SELECTARG2:
    case NV9X_FF_TOP_MODULATE:
    case NV9X_FF_TOP_MODULATE2X:
    case NV9X_FF_TOP_MODULATE4X:
    case NV9X_FF_TOP_ADD:
    case NV9X_FF_TOP_ADDSIGNED:
    case NV9X_FF_TOP_SUBTRACT:
    case NV9X_FF_TOP_LERP:
        return 1;
    default:
        return 0;
    }
}

static void d3d_build_ff_key(const nv9x_d3d_ctx_t *d3d, uint8_t stage,
                             int is_xyzrhw, nv9x_d3d_ff_key_t *key)
{
    uint32_t i;
    uint32_t active_lights = 0u;
    uint32_t active_tss = 0u;

    memset(key, 0, sizeof(*key));
    key->stage = stage;
    key->fvf = d3d->vs_is_programmable ? (NV9X_D3DFVF_XYZ | NV9X_D3DFVF_DIFFUSE)
                                       : d3d->active_vs_handle;
    if (is_xyzrhw) {
        key->fvf = (key->fvf & ~NV9X_D3DFVF_POSITION_MASK) | NV9X_D3DFVF_XYZ;
    }

    if (stage == NV9X_SHADER_STAGE_VS && !is_xyzrhw) {
        uint32_t blend_mode = d3d->render_states[NV9X_D3DRS_VERTEXBLEND];
        if (blend_mode > NV9X_FF_MAX_BONES) {
            blend_mode = NV9X_FF_MAX_BONES;
        }
        key->num_bones = (uint8_t)blend_mode;
        key->indexed_skinning = (uint8_t)(d3d->render_states[NV9X_D3DRS_INDEXEDVERTEXBLENDENABLE] ? 1u : 0u);
        key->lighting_enable = (uint8_t)(d3d->render_states[NV9X_D3DRS_LIGHTING] ? 1u : 0u);
        key->specular_enable = (uint8_t)(d3d->render_states[NV9X_D3DRS_SPECULARENABLE] ? 1u : 0u);
        key->local_viewer = (uint8_t)(d3d->render_states[NV9X_D3DRS_LOCALVIEWER] ? 1u : 0u);
        key->normalize_normals = (uint8_t)(d3d->render_states[NV9X_D3DRS_NORMALIZENORMALS] ? 1u : 0u);
        key->clip_plane_mask = (uint8_t)(d3d->render_states[NV9X_D3DRS_CLIPPLANEENABLE] & 0x3Fu);

        if (key->lighting_enable != 0u) {
            for (i = 0u; i < NV9X_D3D_MAX_ACTIVE_LIGHTS; ++i) {
                if (d3d->light_enabled[i] != 0u) {
                    key->light_types[active_lights] = (uint8_t)d3d->lights[i].dltType;
                    active_lights += 1u;
                }
            }
        }
        key->num_active_lights = (uint8_t)active_lights;
    }

    if (d3d->render_states[NV9X_D3DRS_FOGENABLE] != 0u) {
        uint32_t fmode = d3d->render_states[NV9X_D3DRS_FOGTABLEMODE];
        if (fmode == 0u) {
            fmode = d3d->render_states[NV9X_D3DRS_FOGVERTEXMODE];
        }
        if (fmode > NV9X_FF_FOG_EXP2) {
            fmode = NV9X_FF_FOG_LINEAR;
        }
        key->fog_mode = (uint8_t)fmode;
    }
    key->alpha_test_enable = (uint8_t)(d3d->render_states[NV9X_D3DRS_ALPHATESTENABLE] ? 1u : 0u);

    for (i = 0u; i < NV9X_D3D_MAX_TSS_STAGES; ++i) {
        uint32_t cop = d3d->tss_states[i][NV9X_D3DTSS_COLOROP];
        if (cop == 0u || cop == NV9X_FF_TOP_DISABLE) {
            break;
        }
        key->tss[i].color_op = (uint8_t)cop;
        key->tss[i].color_arg1 = (uint8_t)d3d->tss_states[i][NV9X_D3DTSS_COLORARG1];
        key->tss[i].color_arg2 = (uint8_t)d3d->tss_states[i][NV9X_D3DTSS_COLORARG2];
        key->tss[i].alpha_op = (uint8_t)d3d->tss_states[i][NV9X_D3DTSS_ALPHAOP];
        key->tss[i].alpha_arg1 = (uint8_t)d3d->tss_states[i][NV9X_D3DTSS_ALPHAARG1];
        key->tss[i].alpha_arg2 = (uint8_t)d3d->tss_states[i][NV9X_D3DTSS_ALPHAARG2];
        key->tss[i].texcoord_idx = (uint8_t)(d3d->tss_states[i][NV9X_D3DTSS_TEXCOORDINDEX] & 0x7u);
        key->tss[i].texgen_mode = (uint8_t)((d3d->tss_states[i][NV9X_D3DTSS_TEXCOORDINDEX] >> 16) & 0xFu);
        active_tss += 1u;
    }
    key->num_tss_stages = (uint8_t)active_tss;
}

static uint32_t d3d_bind_shaders(nv9x_d3d_ctx_t *d3d, int is_xyzrhw, nv9x_pb_t *pb)
{
    uint32_t vs_words[4];
    uint32_t ps_words[4];
    uint64_t vs_va = 0ULL, ps_va = 0ULL;
    uint32_t vs_gprs = 0u, vs_insns = 0u;
    uint32_t ps_gprs = 0u, ps_insns = 0u;

    /* Vertex shader resolution (programmable DX8 vs.1.x or fixed-function). */
    if (d3d->vs_is_programmable != 0u && !is_xyzrhw) {
        nv9x_d3d_shader_slot_t *slot = d3d_find_shader(d3d, d3d->active_vs_handle, 1u);
        if (slot != NULL && slot->code_tokens != NULL) {
            const nv9x_shader_bin_t *cached =
                sm8x_cache_lookup_or_insert(d3d->shader_cache, slot->cache_hash, NULL);
            if (cached != NULL) {
                d3d->shader_cache_hits += 1u;
            } else {
                nv9x_shader_bin_t bin;
                memset(&bin, 0, sizeof(bin));
                if (sm8x_compile_d3d_vs_bytecode(slot->code_tokens, slot->code_count,
                                                 d3d->sm_arch, &bin) != 0) {
                    return NV9X_DDERR_GENERIC;
                }
                cached = sm8x_cache_lookup_or_insert(d3d->shader_cache, slot->cache_hash, &bin);
                sm8x_bin_free(&bin);
                d3d->shader_compiles += 1u;
                if (cached == NULL) {
                    return NV9X_DDERR_OUTOFMEMORY;
                }
            }
            vs_va = 0x30000000ULL | (slot->cache_hash & 0x0FFFFFF0ULL);
            vs_gprs = cached->num_gprs;
            vs_insns = cached->insn_count;
        }
    }
    if (vs_insns == 0u) {
        nv9x_d3d_ff_key_t key;
        uint8_t tag[3];
        uint64_t hash;
        const nv9x_shader_bin_t *cached;

        d3d_build_ff_key(d3d, NV9X_SHADER_STAGE_VS, is_xyzrhw, &key);
        tag[0] = 0x01u;
        tag[1] = d3d->sm_arch;
        tag[2] = is_xyzrhw ? 1u : 0u;
        hash = sm8x_hash_bytes(tag, sizeof(tag)) ^
               (sm8x_hash_bytes(&key, sizeof(key)) * 0x9E3779B97F4A7C15ULL);
        cached = sm8x_cache_lookup_or_insert(d3d->shader_cache, hash, NULL);
        if (cached != NULL) {
            d3d->shader_cache_hits += 1u;
        } else {
            nv9x_shader_bin_t bin;
            memset(&bin, 0, sizeof(bin));
            if (sm8x_compile_d3d_ff(&key, d3d->sm_arch, &bin) != 0) {
                return NV9X_DDERR_GENERIC;
            }
            cached = sm8x_cache_lookup_or_insert(d3d->shader_cache, hash, &bin);
            sm8x_bin_free(&bin);
            d3d->shader_compiles += 1u;
            if (cached == NULL) {
                return NV9X_DDERR_OUTOFMEMORY;
            }
        }
        vs_va = 0x30000000ULL | (hash & 0x0FFFFFF0ULL);
        vs_gprs = cached->num_gprs;
        vs_insns = cached->insn_count;
    }

    /* Pixel shader resolution (programmable DX8 ps.1.x or fixed-function TSS). */
    if (d3d->ps_is_programmable != 0u) {
        nv9x_d3d_shader_slot_t *slot = d3d_find_shader(d3d, d3d->active_ps_handle, 0u);
        if (slot != NULL && slot->code_tokens != NULL) {
            const nv9x_shader_bin_t *cached =
                sm8x_cache_lookup_or_insert(d3d->shader_cache, slot->cache_hash, NULL);
            if (cached != NULL) {
                d3d->shader_cache_hits += 1u;
            } else {
                nv9x_shader_bin_t bin;
                memset(&bin, 0, sizeof(bin));
                if (sm8x_compile_d3d_ps_bytecode(slot->code_tokens, slot->code_count,
                                                 d3d->sm_arch, &bin) != 0) {
                    return NV9X_DDERR_GENERIC;
                }
                cached = sm8x_cache_lookup_or_insert(d3d->shader_cache, slot->cache_hash, &bin);
                sm8x_bin_free(&bin);
                d3d->shader_compiles += 1u;
                if (cached == NULL) {
                    return NV9X_DDERR_OUTOFMEMORY;
                }
            }
            ps_va = 0x38000000ULL | (slot->cache_hash & 0x07FFFFF0ULL);
            ps_gprs = cached->num_gprs;
            ps_insns = cached->insn_count;
        }
    }
    if (ps_insns == 0u) {
        nv9x_d3d_ff_key_t key;
        uint8_t tag[2];
        uint64_t hash;
        const nv9x_shader_bin_t *cached;

        d3d_build_ff_key(d3d, NV9X_SHADER_STAGE_PS, is_xyzrhw, &key);
        tag[0] = 0x02u;
        tag[1] = d3d->sm_arch;
        hash = sm8x_hash_bytes(tag, sizeof(tag)) ^
               (sm8x_hash_bytes(&key, sizeof(key)) * 0x9E3779B97F4A7C15ULL);
        cached = sm8x_cache_lookup_or_insert(d3d->shader_cache, hash, NULL);
        if (cached != NULL) {
            d3d->shader_cache_hits += 1u;
        } else {
            nv9x_shader_bin_t bin;
            memset(&bin, 0, sizeof(bin));
            if (sm8x_compile_d3d_ff(&key, d3d->sm_arch, &bin) != 0) {
                return NV9X_DDERR_GENERIC;
            }
            cached = sm8x_cache_lookup_or_insert(d3d->shader_cache, hash, &bin);
            sm8x_bin_free(&bin);
            d3d->shader_compiles += 1u;
            if (cached == NULL) {
                return NV9X_DDERR_OUTOFMEMORY;
            }
        }
        ps_va = 0x38000000ULL | (hash & 0x07FFFFF0ULL);
        ps_gprs = cached->num_gprs;
        ps_insns = cached->insn_count;
    }

    d3d->active_vs_num_gprs = vs_gprs;
    d3d->active_vs_insns = vs_insns;
    d3d->active_ps_num_gprs = ps_gprs;
    d3d->active_ps_insns = ps_insns;

    vs_words[0] = (uint32_t)(vs_va >> 32);
    vs_words[1] = (uint32_t)(vs_va & 0xFFFFFFFFu);
    vs_words[2] = vs_gprs;
    vs_words[3] = vs_insns;

    ps_words[0] = (uint32_t)(ps_va >> 32);
    ps_words[1] = (uint32_t)(ps_va & 0xFFFFFFFFu);
    ps_words[2] = ps_gprs;
    ps_words[3] = ps_insns;

    if (nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_XYZRHW_PASSTHROUGH,
                       is_xyzrhw ? 1u : 0u) != 0 ||
        nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_VS_PROG_A, 4u, vs_words) != 0 ||
        nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_SET_PS_PROG_A, 4u, ps_words) != 0) {
        return NV9X_DDERR_GENERIC;
    }
    return NV9X_DD_OK;
}

static int d3d_current_is_xyzrhw(const nv9x_d3d_ctx_t *d3d)
{
    if (d3d->vs_is_programmable != 0u) {
        return 0;
    }
    return ((d3d->active_vs_handle & NV9X_D3DFVF_POSITION_MASK) == NV9X_D3DFVF_XYZRHW) ? 1 : 0;
}

static uint32_t d3d_prepare_draw(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                                 nv9x_pb_t *pb, uint32_t is_indexed,
                                 uint32_t prim_mode, uint32_t prim_count,
                                 uint32_t base_vertex, uint32_t vert_count,
                                 uint64_t idx_va, uint32_t idx_stride,
                                 uint32_t idx_count)
{
    int is_xyzrhw = d3d_current_is_xyzrhw(d3d);
    uint32_t rc;

    if (is_indexed != 0u && idx_stride != 2u && idx_stride != 4u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    rc = d3d_flush_if_needed(ctx, d3d, pb, 64u);
    if (rc != NV9X_DD_OK) {
        return rc;
    }
    rc = d3d_bind_active_textures(ctx, d3d, pb);
    if (rc != NV9X_DD_OK) {
        return rc;
    }
    rc = d3d_bind_shaders(d3d, is_xyzrhw, pb);
    if (rc != NV9X_DD_OK) {
        return rc;
    }

    if (nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_SET_PRIMITIVE_MODE, prim_mode) != 0 ||
        nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_DRAW_BASE_VERTEX, base_vertex) != 0) {
        return NV9X_DDERR_GENERIC;
    }

    if (is_indexed != 0u) {
        uint32_t idx_words[4];
        idx_words[0] = (uint32_t)(idx_va >> 32);
        idx_words[1] = (uint32_t)(idx_va & 0xFFFFFFFFu);
        idx_words[2] = idx_stride;
        idx_words[3] = idx_count;
        if (nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_DRAW_VERTEX_BEGIN, prim_mode) != 0 ||
            nv9x_pb_emit(pb, NV9X_SUBC_3D, NVC797_METH_DRAW_INDEX_A, 4u, idx_words) != 0 ||
            nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_DRAW_END, prim_count) != 0) {
            return NV9X_DDERR_GENERIC;
        }
    } else {
        if (nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_DRAW_VERTEX_BEGIN, prim_mode) != 0 ||
            nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_DRAW_VERTEX_COUNT, vert_count) != 0 ||
            nv9x_pb_emit_1(pb, NV9X_SUBC_3D, NVC797_METH_DRAW_END, prim_count) != 0) {
            return NV9X_DDERR_GENERIC;
        }
    }

    d3d->draw_count += 1u;
    if (is_xyzrhw) {
        d3d->xyzrhw_draw_count += 1u;
    }
    return NV9X_DD_OK;
}

/* ------------------------------------------------------------------ */
/* Stateblock helpers                                                 */
/* ------------------------------------------------------------------ */

static nv9x_d3d_stateblock_t *d3d_find_sb(nv9x_d3d_ctx_t *d3d, uint32_t handle)
{
    uint32_t i;
    if (handle == 0u) {
        return NULL;
    }
    for (i = 0u; i < NV9X_D3D_MAX_STATEBLOCKS; ++i) {
        if (d3d->stateblocks[i] != NULL &&
            d3d->stateblocks[i]->in_use != 0u &&
            d3d->stateblocks[i]->handle == handle) {
            return d3d->stateblocks[i];
        }
    }
    return NULL;
}

static nv9x_d3d_stateblock_t *d3d_alloc_sb(nv9x_d3d_ctx_t *d3d, uint32_t handle, uint32_t sb_type)
{
    nv9x_d3d_stateblock_t *sb = d3d_find_sb(d3d, handle);
    uint32_t i;

    if (handle == 0u) {
        return NULL;
    }
    if (sb != NULL) {
        memset(sb, 0, sizeof(*sb));
        sb->in_use = 1u;
        sb->handle = handle;
        sb->sb_type = sb_type;
        return sb;
    }
    for (i = 0u; i < NV9X_D3D_MAX_STATEBLOCKS; ++i) {
        if (d3d->stateblocks[i] == NULL) {
            sb = (nv9x_d3d_stateblock_t *)calloc(1u, sizeof(*sb));
            if (sb == NULL) {
                return NULL;
            }
            sb->in_use = 1u;
            sb->handle = handle;
            sb->sb_type = sb_type;
            d3d->stateblocks[i] = sb;
            return sb;
        }
    }
    return NULL;
}

static uint32_t d3d_sb_apply(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                             const nv9x_d3d_stateblock_t *sb, nv9x_pb_t *pb)
{
    uint32_t i, s, rc;

    for (i = 0u; i < NV9X_D3D_MAX_RS_INDEX; ++i) {
        if (sb->rs_dirty[i] != 0u) {
            d3d->render_states[i] = sb->rs_vals[i];
            rc = d3d_flush_if_needed(ctx, d3d, pb, 8u);
            if (rc != NV9X_DD_OK) {
                return rc;
            }
            if (d3d_emit_render_state(pb, i, sb->rs_vals[i]) != 0) {
                return NV9X_DDERR_GENERIC;
            }
        }
    }
    for (s = 0u; s < NV9X_D3D_MAX_TSS_STAGES; ++s) {
        for (i = 0u; i < NV9X_D3D_MAX_TSS_INDEX; ++i) {
            if (sb->tss_dirty[s][i] != 0u) {
                d3d->tss_states[s][i] = sb->tss_vals[s][i];
            }
        }
        if (sb->tex_dirty[s] != 0u) {
            d3d->tex_xfrm[s] = sb->tex_xfrm[s];
        }
    }
    for (i = 0u; i < NV9X_D3D_MAX_BLEND_MATRICES; ++i) {
        if (sb->world_dirty[i] != 0u) {
            d3d->world[i] = sb->world[i];
        }
    }
    if (sb->view_dirty != 0u) {
        d3d->view = sb->view;
    }
    if (sb->proj_dirty != 0u) {
        d3d->projection = sb->projection;
    }
    if (sb->mat_dirty != 0u) {
        d3d->material = sb->material;
    }
    for (i = 0u; i < NV9X_D3D_MAX_ACTIVE_LIGHTS; ++i) {
        if (sb->light_data_dirty[i] != 0u) {
            d3d->lights[i] = sb->lights[i];
            d3d->light_created[i] = 1u;
        }
        if (sb->light_en_dirty[i] != 0u) {
            d3d->light_enabled[i] = sb->light_en[i];
        }
    }
    for (i = 0u; i < NV9X_D3D_MAX_CLIP_PLANES; ++i) {
        if (sb->clip_dirty[i] != 0u) {
            uint32_t pw[4];
            memcpy(d3d->clip_planes[i], sb->clip_planes[i], sizeof(d3d->clip_planes[i]));
            pw[0] = d3d_f32_bits(d3d->clip_planes[i][0]);
            pw[1] = d3d_f32_bits(d3d->clip_planes[i][1]);
            pw[2] = d3d_f32_bits(d3d->clip_planes[i][2]);
            pw[3] = d3d_f32_bits(d3d->clip_planes[i][3]);
            rc = d3d_flush_if_needed(ctx, d3d, pb, 8u);
            if (rc != NV9X_DD_OK) {
                return rc;
            }
            if (nv9x_pb_emit(pb, NV9X_SUBC_3D,
                             NVC797_METH_SET_CLIP_PLANE_DATA + (i * 16u),
                             4u, pw) != 0) {
                return NV9X_DDERR_GENERIC;
            }
        }
    }
    for (i = 0u; i < NV9X_D3D_MAX_STREAMS; ++i) {
        if (sb->stream_dirty[i] != 0u) {
            uint32_t sw[4];
            d3d->streams[i] = sb->streams[i];
            sw[0] = 0u;
            sw[1] = d3d->streams[i].vb_handle;
            sw[2] = d3d->streams[i].stride;
            sw[3] = d3d->streams[i].vb_handle;
            rc = d3d_flush_if_needed(ctx, d3d, pb, 8u);
            if (rc != NV9X_DD_OK) {
                return rc;
            }
            if (nv9x_pb_emit(pb, NV9X_SUBC_3D,
                             NVC797_METH_SET_VERTEX_STREAM_A(i),
                             4u, sw) != 0) {
                return NV9X_DDERR_GENERIC;
            }
        }
    }
    if (sb->idx_dirty != 0u) {
        d3d->index_buf_handle = sb->index_buf_handle;
        d3d->index_stride = sb->index_stride;
    }
    if (sb->vs_dirty != 0u) {
        d3d->active_vs_handle = sb->active_vs_handle;
        d3d->vs_is_programmable = sb->vs_is_programmable;
    }
    if (sb->ps_dirty != 0u) {
        d3d->active_ps_handle = sb->active_ps_handle;
        d3d->ps_is_programmable = sb->ps_is_programmable;
    }
    for (i = 0u; i < NV9X_D3D_MAX_VS_CONSTS; ++i) {
        if (sb->vs_const_dirty[i] != 0u) {
            memcpy(d3d->vs_consts[i], sb->vs_consts[i], sizeof(d3d->vs_consts[i]));
            rc = d3d_flush_if_needed(ctx, d3d, pb, 16u);
            if (rc != NV9X_DD_OK) {
                return rc;
            }
            if (d3d_emit_cbuf_upload(pb, 0u, i, 1u, d3d->vs_consts) != 0) {
                return NV9X_DDERR_GENERIC;
            }
        }
    }
    for (i = 0u; i < NV9X_D3D_MAX_PS_CONSTS; ++i) {
        if (sb->ps_const_dirty[i] != 0u) {
            memcpy(d3d->ps_consts[i], sb->ps_consts[i], sizeof(d3d->ps_consts[i]));
            rc = d3d_flush_if_needed(ctx, d3d, pb, 16u);
            if (rc != NV9X_DD_OK) {
                return rc;
            }
            if (d3d_emit_cbuf_upload(pb, 2u, i, 1u, d3d->ps_consts) != 0) {
                return NV9X_DDERR_GENERIC;
            }
        }
    }
    return NV9X_DD_OK;
}

static void d3d_sb_capture(const nv9x_d3d_ctx_t *d3d, nv9x_d3d_stateblock_t *sb)
{
    uint32_t i, s;

    for (i = 0u; i < NV9X_D3D_MAX_RS_INDEX; ++i) {
        if (sb->rs_dirty[i] != 0u) {
            sb->rs_vals[i] = d3d->render_states[i];
        }
    }
    for (s = 0u; s < NV9X_D3D_MAX_TSS_STAGES; ++s) {
        for (i = 0u; i < NV9X_D3D_MAX_TSS_INDEX; ++i) {
            if (sb->tss_dirty[s][i] != 0u) {
                sb->tss_vals[s][i] = d3d->tss_states[s][i];
            }
        }
        if (sb->tex_dirty[s] != 0u) {
            sb->tex_xfrm[s] = d3d->tex_xfrm[s];
        }
    }
    for (i = 0u; i < NV9X_D3D_MAX_BLEND_MATRICES; ++i) {
        if (sb->world_dirty[i] != 0u) {
            sb->world[i] = d3d->world[i];
        }
    }
    if (sb->view_dirty != 0u) {
        sb->view = d3d->view;
    }
    if (sb->proj_dirty != 0u) {
        sb->projection = d3d->projection;
    }
    if (sb->mat_dirty != 0u) {
        sb->material = d3d->material;
    }
    for (i = 0u; i < NV9X_D3D_MAX_ACTIVE_LIGHTS; ++i) {
        if (sb->light_data_dirty[i] != 0u) {
            sb->lights[i] = d3d->lights[i];
        }
        if (sb->light_en_dirty[i] != 0u) {
            sb->light_en[i] = d3d->light_enabled[i];
        }
    }
    for (i = 0u; i < NV9X_D3D_MAX_CLIP_PLANES; ++i) {
        if (sb->clip_dirty[i] != 0u) {
            memcpy(sb->clip_planes[i], d3d->clip_planes[i], sizeof(sb->clip_planes[i]));
        }
    }
    for (i = 0u; i < NV9X_D3D_MAX_STREAMS; ++i) {
        if (sb->stream_dirty[i] != 0u) {
            sb->streams[i] = d3d->streams[i];
        }
    }
    if (sb->idx_dirty != 0u) {
        sb->index_buf_handle = d3d->index_buf_handle;
        sb->index_stride = d3d->index_stride;
    }
    if (sb->vs_dirty != 0u) {
        sb->active_vs_handle = d3d->active_vs_handle;
        sb->vs_is_programmable = d3d->vs_is_programmable;
    }
    if (sb->ps_dirty != 0u) {
        sb->active_ps_handle = d3d->active_ps_handle;
        sb->ps_is_programmable = d3d->ps_is_programmable;
    }
    for (i = 0u; i < NV9X_D3D_MAX_VS_CONSTS; ++i) {
        if (sb->vs_const_dirty[i] != 0u) {
            memcpy(sb->vs_consts[i], d3d->vs_consts[i], sizeof(sb->vs_consts[i]));
        }
    }
    for (i = 0u; i < NV9X_D3D_MAX_PS_CONSTS; ++i) {
        if (sb->ps_const_dirty[i] != 0u) {
            memcpy(sb->ps_consts[i], d3d->ps_consts[i], sizeof(sb->ps_consts[i]));
        }
    }
}

static void d3d_apply_transform(nv9x_d3d_ctx_t *d3d, nv9x_d3d_stateblock_t *rec,
                                uint32_t xfrm_type, const nv9x_d3d_matrix_t *mat,
                                int multiply)
{
    nv9x_d3d_matrix_t *dst = NULL;

    if (xfrm_type == NV9X_D3DTS_WORLD_DX7 || xfrm_type == NV9X_D3DTS_WORLD) {
        if (rec != NULL) {
            rec->world_dirty[0] = 1u;
            dst = &rec->world[0];
        } else {
            dst = &d3d->world[0];
        }
    } else if (xfrm_type >= NV9X_D3DTS_WORLD1 && xfrm_type <= NV9X_D3DTS_WORLD3) {
        uint32_t idx = xfrm_type - NV9X_D3DTS_WORLD;
        if (rec != NULL) {
            rec->world_dirty[idx] = 1u;
            dst = &rec->world[idx];
        } else {
            dst = &d3d->world[idx];
        }
    } else if (xfrm_type == NV9X_D3DTS_VIEW) {
        if (rec != NULL) {
            rec->view_dirty = 1u;
            dst = &rec->view;
        } else {
            dst = &d3d->view;
        }
    } else if (xfrm_type == NV9X_D3DTS_PROJECTION) {
        if (rec != NULL) {
            rec->proj_dirty = 1u;
            dst = &rec->projection;
        } else {
            dst = &d3d->projection;
        }
    } else if (xfrm_type >= NV9X_D3DTS_TEXTURE0 && xfrm_type <= NV9X_D3DTS_TEXTURE7) {
        uint32_t st = xfrm_type - NV9X_D3DTS_TEXTURE0;
        if (rec != NULL) {
            rec->tex_dirty[st] = 1u;
            dst = &rec->tex_xfrm[st];
        } else {
            dst = &d3d->tex_xfrm[st];
        }
    }

    if (dst != NULL) {
        if (multiply && rec == NULL) {
            d3d_matrix_mul(dst, dst, mat);
        } else {
            *dst = *mat;
        }
    }
}

/* ------------------------------------------------------------------ */
/* Public Direct3D 3-8.1 HAL API                                      */
/* ------------------------------------------------------------------ */

void nv9x_d3d_fill_caps(const nv9x_dd_ctx_t *ctx, nv9x_d3d_caps_t *out)
{
    uint32_t hw_tnl = 1u;
    uint32_t enable_wbuf = 1u;
    uint32_t enable_dxt = 1u;

    if (out == NULL) {
        return;
    }
    if (ctx != NULL) {
        hw_tnl = (ctx->cfg.enable_hw_tnl != 0u) ? 1u : 0u;
        enable_wbuf = (ctx->cfg.d3d_enable_wbuffer != 0u) ? 1u : 0u;
        enable_dxt = (ctx->cfg.d3d_enable_dxt != 0u) ? 1u : 0u;
    }

    memset(out, 0, sizeof(*out));
    out->dwSize = (uint32_t)sizeof(*out);
    out->dwDevCaps = NV9X_D3DDEVCAPS_EXECUTESYSTEMMEMORY |
                     NV9X_D3DDEVCAPS_EXECUTEVIDEOMEMORY |
                     NV9X_D3DDEVCAPS_TLVERTEXSYSTEMMEMORY |
                     NV9X_D3DDEVCAPS_TLVERTEXVIDEOMEMORY |
                     NV9X_D3DDEVCAPS_TEXTURESYSTEMMEMORY |
                     NV9X_D3DDEVCAPS_TEXTUREVIDEOMEMORY |
                     NV9X_D3DDEVCAPS_DRAWPRIMTLVERTEX |
                     NV9X_D3DDEVCAPS_CANRENDERAFTERFLIP |
                     NV9X_D3DDEVCAPS_TEXTURENONLOCALVIDMEM |
                     NV9X_D3DDEVCAPS_DRAWPRIMITIVES2 |
                     NV9X_D3DDEVCAPS_DRAWPRIMITIVES2EX |
                     NV9X_D3DDEVCAPS_CANBLTSYSONNONLOCAL |
                     NV9X_D3DDEVCAPS_HWRASTERIZATION |
                     NV9X_D3DDEVCAPS_HWVERTEXBUFFER |
                     NV9X_D3DDEVCAPS_HWINDEXBUFFER;
    if (hw_tnl != 0u) {
        out->dwDevCaps |= NV9X_D3DDEVCAPS_HWTRANSFORMANDLIGHT |
                          NV9X_D3DDEVCAPS_PUREDEVICE;
    }

    out->dwPrimitiveMiscCaps = 0x000000F2u;
    out->dwRasterCaps = NV9X_D3DPRASTERCAPS_ZTEST |
                        NV9X_D3DPRASTERCAPS_FOGVERTEX |
                        NV9X_D3DPRASTERCAPS_FOGTABLE |
                        NV9X_D3DPRASTERCAPS_WFOG |
                        NV9X_D3DPRASTERCAPS_MIPMAPLODBIAS |
                        NV9X_D3DPRASTERCAPS_ANISOTROPY |
                        (enable_wbuf ? NV9X_D3DPRASTERCAPS_WBUFFER : 0u);
    out->dwZCmpCaps = 0xFFu;
    out->dwSrcBlendCaps = 0x1FFFu;
    out->dwDestBlendCaps = 0x1FFFu;
    out->dwAlphaCmpCaps = 0xFFu;
    out->dwShadeCaps = 0x00084208u;
    out->dwTextureCaps = NV9X_D3DPTEXTURECAPS_PERSPECTIVE |
                         NV9X_D3DPTEXTURECAPS_ALPHA |
                         NV9X_D3DPTEXTURECAPS_MIPMAP |
                         (enable_dxt ? 0x00002000u : 0u);
    out->dwTextureFilterCaps = NV9X_D3DPTFILTERCAPS_MINFPOINT |
                               NV9X_D3DPTFILTERCAPS_MINFLINEAR |
                               NV9X_D3DPTFILTERCAPS_MINFANISOTROPIC |
                               NV9X_D3DPTFILTERCAPS_MIPFPOINT |
                               NV9X_D3DPTFILTERCAPS_MIPFLINEAR |
                               NV9X_D3DPTFILTERCAPS_MAGFPOINT |
                               NV9X_D3DPTFILTERCAPS_MAGFLINEAR |
                               NV9X_D3DPTFILTERCAPS_MAGFANISOTROPIC;
    out->dwTextureAddressCaps = 0x3Fu;
    out->dwFVFCaps = 8u;
    out->dwTextureOpCaps = 0x03FFFFFFu;

    out->dwMaxTextureWidth = 16384u;
    out->dwMaxTextureHeight = 16384u;
    out->dwMaxAnisotropy = 16u;
    out->dwMaxTextureBlendStages = NV9X_D3D_MAX_TSS_STAGES;
    out->dwMaxSimultaneousTextures = NV9X_D3D_MAX_TSS_STAGES;
    out->dwMaxStreams = NV9X_D3D_MAX_STREAMS;
    out->dwMaxStreamStride = NV9X_D3D_MAX_STREAM_STRIDE;

    if (hw_tnl != 0u) {
        out->dwVertexProcessingCaps = NV9X_D3DVTXPCAPS_TEXGEN |
                                      NV9X_D3DVTXPCAPS_MATERIALSOURCE7 |
                                      NV9X_D3DVTXPCAPS_DIRECTIONALLIGHTS |
                                      NV9X_D3DVTXPCAPS_POSITIONALLIGHTS |
                                      NV9X_D3DVTXPCAPS_LOCALVIEWER |
                                      NV9X_D3DVTXPCAPS_TWEENING;
        out->dwMaxActiveLights = NV9X_D3D_MAX_ACTIVE_LIGHTS;
        out->wMaxUserClipPlanes = NV9X_D3D_MAX_CLIP_PLANES;
        out->wMaxVertexBlendMatrices = NV9X_D3D_MAX_BLEND_MATRICES;
        out->dwMaxVertexBlendMatrixIndex = NV9X_D3D_MAX_BLEND_MATRIX_INDEX;
        out->dwVertexShaderVersion = NV9X_D3DVS_VERSION_1_1;
        out->dwMaxVertexShaderConst = NV9X_D3D_MAX_VS_CONSTS;
    } else {
        out->dwVertexProcessingCaps = 0u;
        out->dwMaxActiveLights = 0u;
        out->wMaxUserClipPlanes = 0u;
        out->wMaxVertexBlendMatrices = 0u;
        out->dwMaxVertexBlendMatrixIndex = 0u;
        out->dwVertexShaderVersion = 0u;
        out->dwMaxVertexShaderConst = 0u;
    }
    out->dwPixelShaderVersion = NV9X_D3DPS_VERSION_1_4;
    out->dvGuardBandLeft = -1e8f;
    out->dvGuardBandTop = -1e8f;
    out->dvGuardBandRight = 1e8f;
    out->dvGuardBandBottom = 1e8f;
    out->dvMaxPointSize = 64.0f;
    out->dwMaxPrimitiveCount = 0x00FFFFFFu;
    out->dwMaxVertexIndex = 0x00FFFFFFu;
}

uint32_t nv9x_d3d_get_driver_info(nv9x_dd_ctx_t *ctx,
                                  nv9x_ddhal_getdriverinfodata_t *req)
{
    static const nv9x_guid_t k_guid_d3d_ext_caps = NV9X_GUID_D3DEXTENDEDCAPS_INIT;
    static const nv9x_guid_t k_guid_misc_cb = NV9X_GUID_MISCELLANEOUSCALLBACKS_INIT;
    uint32_t min_size;

    if (req == NULL) {
        return NV9X_DDHAL_DRIVER_NOTHANDLED;
    }
    min_size = (uint32_t)(offsetof(nv9x_ddhal_getdriverinfodata_t, ddRVal) +
                          sizeof(req->ddRVal));
    if (req->dwSize < min_size) {
        return NV9X_DDHAL_DRIVER_NOTHANDLED;
    }

    if (memcmp(&req->guidInfo, &k_guid_d3d_ext_caps, sizeof(nv9x_guid_t)) == 0) {
        nv9x_d3d_caps_t caps;
        if (req->lpvData == NULL || req->dwExpectedSize < (uint32_t)sizeof(caps)) {
            req->dwActualSize = (uint32_t)sizeof(caps);
            req->ddRVal = NV9X_DDERR_INVALIDPARAMS;
            return NV9X_DDHAL_DRIVER_HANDLED;
        }
        nv9x_d3d_fill_caps(ctx, &caps);
        memcpy(req->lpvData, &caps, sizeof(caps));
        req->dwActualSize = (uint32_t)sizeof(caps);
        req->ddRVal = NV9X_DD_OK;
        return NV9X_DDHAL_DRIVER_HANDLED;
    }

    if (memcmp(&req->guidInfo, &k_guid_misc_cb, sizeof(nv9x_guid_t)) == 0) {
        req->dwActualSize = 0u;
        req->ddRVal = NV9X_DDERR_UNSUPPORTED;
        return NV9X_DDHAL_DRIVER_NOTHANDLED;
    }

    req->dwActualSize = 0u;
    req->ddRVal = NV9X_DDERR_UNSUPPORTED;
    return NV9X_DDHAL_DRIVER_NOTHANDLED;
}

uint32_t nv9x_d3d_context_create(nv9x_dd_ctx_t *ctx,
                                 nv9x_dd_surface_t *rt,
                                 nv9x_dd_surface_t *zb,
                                 uint32_t flags,
                                 nv9x_d3d_ctx_t **out_ctx)
{
    nv9x_d3d_ctx_t *d3d;
    uint32_t cls_3d;
    uint32_t i;
    nv9x_pb_t pb;
    uint32_t rc;

    if (out_ctx != NULL) {
        *out_ctx = NULL;
    }
    if (ctx == NULL || ctx->initialized == 0u || out_ctx == NULL) {
        return NV9X_DDERR_INVALIDPARAMS;
    }
    cls_3d = (ctx->cls_3d != 0u) ? ctx->cls_3d : NV9X_CLS_3D_AMPERE_B;
    if (!d3d_is_valid_3d_class(cls_3d)) {
        return NV9X_DDERR_UNSUPPORTED;
    }

    d3d = (nv9x_d3d_ctx_t *)calloc(1u, sizeof(*d3d));
    if (d3d == NULL) {
        return NV9X_DDERR_OUTOFMEMORY;
    }

    d3d->shader_cache = (struct nv9x_shader_cache *)calloc(1u, sizeof(nv9x_shader_cache_t));
    d3d->tic_pool = (nv9x_tic_pool_t *)calloc(1u, sizeof(nv9x_tic_pool_t));
    d3d->tsc_pool = (nv9x_tsc_pool_t *)calloc(1u, sizeof(nv9x_tsc_pool_t));
    d3d->last_pb = (uint32_t *)calloc(NV9X_D3D_PB_CAP_DWORDS, sizeof(uint32_t));
    if (d3d->shader_cache == NULL || d3d->tic_pool == NULL ||
        d3d->tsc_pool == NULL || d3d->last_pb == NULL) {
        free(d3d->last_pb);
        free(d3d->tsc_pool);
        free(d3d->tic_pool);
        free(d3d->shader_cache);
        free(d3d);
        return NV9X_DDERR_OUTOFMEMORY;
    }
    if (sm8x_cache_init(d3d->shader_cache, NV9X_SHADER_CACHE_MAX_BYTES) != 0) {
        free(d3d->last_pb);
        free(d3d->tsc_pool);
        free(d3d->tic_pool);
        free(d3d->shader_cache);
        free(d3d);
        return NV9X_DDERR_GENERIC;
    }

    d3d->cls_3d = cls_3d;
    d3d->sm_arch = (cls_3d == NV9X_CLS_3D_ADA_A) ? NV9X_SM_ARCH_AD10X : NV9X_SM_ARCH_GA102;
    d3d->flags = flags;
    d3d->render_target = rt;
    d3d->depth_buffer = zb;

    if (rt != NULL) {
        d3d->viewport.dwWidth = rt->width;
        d3d->viewport.dwHeight = rt->height;
    } else {
        d3d->viewport.dwWidth = ctx->hw_caps.active_width ? ctx->hw_caps.active_width : 640u;
        d3d->viewport.dwHeight = ctx->hw_caps.active_height ? ctx->hw_caps.active_height : 480u;
    }
    d3d->zrange.dvMinZ = 0.0f;
    d3d->zrange.dvMaxZ = 1.0f;
    d3d->winfo.dvWNear = 0.0f;
    d3d->winfo.dvWFar = 1.0f;

    for (i = 0u; i < NV9X_D3D_MAX_BLEND_MATRICES; ++i) {
        d3d_matrix_identity(&d3d->world[i]);
    }
    d3d_matrix_identity(&d3d->view);
    d3d_matrix_identity(&d3d->projection);
    for (i = 0u; i < NV9X_D3D_MAX_TSS_STAGES; ++i) {
        d3d_matrix_identity(&d3d->tex_xfrm[i]);
        d3d->tss_states[i][NV9X_D3DTSS_COLOROP] = (i == 0u) ? NV9X_FF_TOP_SELECTARG1 : NV9X_FF_TOP_DISABLE;
        d3d->tss_states[i][NV9X_D3DTSS_COLORARG1] = NV9X_FF_TA_DIFFUSE;
        d3d->tss_states[i][NV9X_D3DTSS_COLORARG2] = NV9X_FF_TA_DIFFUSE;
        d3d->tss_states[i][NV9X_D3DTSS_ALPHAOP] = (i == 0u) ? NV9X_FF_TOP_SELECTARG1 : NV9X_FF_TOP_DISABLE;
        d3d->tss_states[i][NV9X_D3DTSS_ALPHAARG1] = NV9X_FF_TA_DIFFUSE;
        d3d->tss_states[i][NV9X_D3DTSS_ALPHAARG2] = NV9X_FF_TA_DIFFUSE;
        d3d->tss_states[i][NV9X_D3DTSS_MAXANISOTROPY] = 1u;
    }
    for (i = 0u; i < NV9X_D3D_MAX_DX3_MATRICES; ++i) {
        d3d_matrix_identity(&d3d->dx3_matrices[i]);
    }

    d3d->active_vs_handle = NV9X_D3DFVF_XYZ | NV9X_D3DFVF_DIFFUSE;
    d3d->render_states[NV9X_D3DRS_ZENABLE] = (zb != NULL) ? 1u : 0u;
    d3d->render_states[NV9X_D3DRS_ZWRITEENABLE] = 1u;
    d3d->render_states[NV9X_D3DRS_CULLMODE] = 3u;
    d3d->render_states[NV9X_D3DRS_LIGHTING] = 1u;

    nv9x_pb_init(&pb, d3d->last_pb, NV9X_D3D_PB_CAP_DWORDS);
    if (d3d_emit_preamble(d3d, &pb) != 0 || d3d_emit_viewport(d3d, &pb) != 0) {
        sm8x_cache_destroy(d3d->shader_cache);
        free(d3d->last_pb);
        free(d3d->tsc_pool);
        free(d3d->tic_pool);
        free(d3d->shader_cache);
        free(d3d);
        return NV9X_DDERR_GENERIC;
    }
    rc = d3d_submit_pb(ctx, d3d, &pb);
    if (rc != NV9X_DD_OK) {
        sm8x_cache_destroy(d3d->shader_cache);
        free(d3d->last_pb);
        free(d3d->tsc_pool);
        free(d3d->tic_pool);
        free(d3d->shader_cache);
        free(d3d);
        return rc;
    }

    d3d->initialized = 1u;
    if (ctx->d3d_ctx == NULL) {
        ctx->d3d_ctx = d3d;
    }
    if (ctx->tic_pool == NULL) {
        ctx->tic_pool = d3d->tic_pool;
    }
    if (ctx->tsc_pool == NULL) {
        ctx->tsc_pool = d3d->tsc_pool;
    }
    *out_ctx = d3d;
    return NV9X_DD_OK;
}

uint32_t nv9x_d3d_context_destroy(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d)
{
    uint32_t i;

    if (d3d == NULL) {
        return NV9X_DDERR_INVALIDOBJECT;
    }
    for (i = 0u; i < NV9X_D3D_MAX_SHADERS; ++i) {
        if (d3d->shaders[i].in_use != 0u) {
            d3d_free_shader_slot(&d3d->shaders[i]);
        }
    }
    for (i = 0u; i < NV9X_D3D_MAX_STATEBLOCKS; ++i) {
        if (d3d->stateblocks[i] != NULL) {
            free(d3d->stateblocks[i]);
            d3d->stateblocks[i] = NULL;
        }
    }
    if (ctx != NULL) {
        if (ctx->d3d_ctx == d3d) {
            ctx->d3d_ctx = NULL;
        }
        if (ctx->tic_pool == d3d->tic_pool) {
            ctx->tic_pool = NULL;
        }
        if (ctx->tsc_pool == d3d->tsc_pool) {
            ctx->tsc_pool = NULL;
        }
    }
    if (d3d->shader_cache != NULL) {
        sm8x_cache_destroy(d3d->shader_cache);
        free(d3d->shader_cache);
    }
    free(d3d->tic_pool);
    free(d3d->tsc_pool);
    free(d3d->last_pb);
    memset(d3d, 0, sizeof(*d3d));
    free(d3d);
    return NV9X_DD_OK;
}

uint32_t nv9x_d3d_validate_tss(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                               uint32_t *out_num_passes)
{
    uint32_t s;

    if (out_num_passes != NULL) {
        *out_num_passes = 0u;
    }
    if (ctx == NULL || d3d == NULL || d3d->initialized == 0u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    for (s = 0u; s < NV9X_D3D_MAX_TSS_STAGES; ++s) {
        uint32_t cop = d3d->tss_states[s][NV9X_D3DTSS_COLOROP];
        uint32_t aop = d3d->tss_states[s][NV9X_D3DTSS_ALPHAOP];
        uint32_t tex_id = d3d->tss_states[s][NV9X_D3DTSS_TEXTUREMAP];

        if (cop == 0u || cop == NV9X_FF_TOP_DISABLE) {
            break;
        }
        if (!d3d_is_supported_tss_op(cop)) {
            return NV9X_DDERR_UNSUPPORTED;
        }
        if (aop != 0u && !d3d_is_supported_tss_op(aop)) {
            return NV9X_DDERR_UNSUPPORTED;
        }
        if (tex_id != 0u) {
            nv9x_dd_surface_t *surf = d3d_find_surface(ctx, tex_id);
            if (surf != NULL) {
                d3d->last_bound_tic[s] = d3d_tic_alloc_or_update(
                    d3d->tic_pool, surf, d3d->tss_states[s][NV9X_D3DTSS_MAXMIPLEVEL]);
                d3d->last_bound_tsc[s] = d3d_tsc_alloc_or_update(
                    ctx, d3d->tsc_pool, d3d->tss_states[s]);
            }
        }
    }

    d3d->active_tss_passes = 1u;
    if (out_num_passes != NULL) {
        *out_num_passes = 1u;
    }
    return NV9X_DD_OK;
}

uint32_t nv9x_d3d_wait_surface_fence(nv9x_dd_ctx_t *ctx,
                                     nv9x_dd_surface_t *surf,
                                     uint32_t timeout_ms,
                                     uint32_t donotwait)
{
    if (ctx == NULL || ctx->initialized == 0u || surf == NULL || surf->in_use == 0u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    if (surf->last_dma_fence != 0ULL) {
        int dma_rc = nv9x_dd32_wait_dma_fence(ctx->pid, surf->last_dma_fence,
                                              donotwait ? 0u : (timeout_ms ? timeout_ms : 1000u),
                                              donotwait);
        if (dma_rc > 0) {
            return NV9X_DDERR_WASSTILLDRAWING;
        }
        if (dma_rc < 0) {
            return NV9X_DDERR_GENERIC;
        }
        surf->last_dma_fence = 0ULL;
    }

    /* Strictly wait on surf->last_fence — never stall on ctx->last_fence or another surface. */
    if (surf->last_fence == 0ULL || ctx->chan_handle == 0u) {
        return NV9X_DD_OK;
    }

    {
        nv9x_fence_req_t req;
        uint32_t ret_bytes = 0u;
        uint32_t code = donotwait ? NV9X_IOCTL_CHAN_QUERY_FENCE : NV9X_IOCTL_CHAN_WAIT_FENCE;
        int rc;

        memset(&req, 0, sizeof(req));
        req.chan_handle = ctx->chan_handle;
        req.fence = surf->last_fence;
        req.timeout_ms = donotwait ? 0u : (timeout_ms ? timeout_ms : 1000u);

        rc = nv9x_dd32_ioctl(ctx->pid, code,
                             &req, (uint32_t)sizeof(req),
                             &req, (uint32_t)sizeof(req), &ret_bytes);
        if (rc != 0) {
            return NV9X_DDERR_GENERIC;
        }
        return (req.signaled != 0u) ? NV9X_DD_OK : NV9X_DDERR_WASSTILLDRAWING;
    }
}

/* ------------------------------------------------------------------ */
/* Direct3D 3 Execute Buffer HAL                                      */
/* ------------------------------------------------------------------ */

uint32_t nv9x_d3d_execute_dx3(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                              const void *exec_buf, uint32_t exec_bytes,
                              const void *vert_buf, uint32_t vert_bytes)
{
    const uint8_t *cur;
    uint32_t rem;
    nv9x_pb_t pb;
    uint32_t rc;
    int saw_exit = 0;

    if (ctx == NULL || ctx->initialized == 0u || d3d == NULL || d3d->initialized == 0u ||
        exec_buf == NULL || exec_bytes < (uint32_t)sizeof(nv9x_d3d_instruction_t)) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    nv9x_pb_init(&pb, d3d->last_pb, NV9X_D3D_PB_CAP_DWORDS);
    if (d3d_emit_preamble(d3d, &pb) != 0) {
        return NV9X_DDERR_GENERIC;
    }

    cur = (const uint8_t *)exec_buf;
    rem = exec_bytes;

    while (rem > 0u && !saw_exit) {
        nv9x_d3d_instruction_t inst;
        uint32_t payload_bytes;
        uint32_t i;

        if (rem < (uint32_t)sizeof(inst)) {
            return NV9X_DDERR_INVALIDPARAMS;
        }
        memcpy(&inst, cur, sizeof(inst));
        cur += sizeof(inst);
        rem -= (uint32_t)sizeof(inst);

        if (inst.bSize != 0u && (uint32_t)inst.wCount > (rem / (uint32_t)inst.bSize)) {
            return NV9X_DDERR_INVALIDPARAMS;
        }
        payload_bytes = (uint32_t)inst.bSize * (uint32_t)inst.wCount;

        switch (inst.bOpcode) {
        case NV9X_D3DOP_EXIT:
            saw_exit = 1;
            break;

        case NV9X_D3DOP_POINT:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_point_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < (uint32_t)inst.wCount; ++i) {
                nv9x_d3d_point_t pt;
                memcpy(&pt, cur + (i * inst.bSize), sizeof(pt));
                rc = d3d_prepare_draw(ctx, d3d, &pb, 0u, NVC797_PRIM_POINTS,
                                      pt.wCount, pt.wFirst, pt.wCount, 0ULL, 0u, 0u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
            }
            break;

        case NV9X_D3DOP_LINE:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_line_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            if (inst.wCount > 0u) {
                uint64_t idx_va = (uint64_t)(uintptr_t)cur;
                rc = d3d_prepare_draw(ctx, d3d, &pb, 1u, NVC797_PRIM_LINELIST,
                                      inst.wCount, 0u, 0u,
                                      idx_va, 2u, (uint32_t)inst.wCount * 2u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
            }
            break;

        case NV9X_D3DOP_TRIANGLE:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_triangle_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            if (inst.wCount > 0u) {
                uint64_t idx_va = (uint64_t)(uintptr_t)cur;
                rc = d3d_prepare_draw(ctx, d3d, &pb, 1u, NVC797_PRIM_TRIANGLIST,
                                      inst.wCount, 0u, 0u,
                                      idx_va, 2u, (uint32_t)inst.wCount * 3u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
            }
            break;

        case NV9X_D3DOP_MATRIXLOAD:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_matrix_load_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < (uint32_t)inst.wCount; ++i) {
                nv9x_d3d_matrix_load_t ml;
                memcpy(&ml, cur + (i * inst.bSize), sizeof(ml));
                if (ml.hDestMatrix < NV9X_D3D_MAX_DX3_MATRICES &&
                    ml.hSrcMatrix < NV9X_D3D_MAX_DX3_MATRICES) {
                    d3d->dx3_matrices[ml.hDestMatrix] = d3d->dx3_matrices[ml.hSrcMatrix];
                }
            }
            break;

        case NV9X_D3DOP_MATRIXMULTIPLY:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_matrix_multiply_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < (uint32_t)inst.wCount; ++i) {
                nv9x_d3d_matrix_multiply_t mm;
                memcpy(&mm, cur + (i * inst.bSize), sizeof(mm));
                if (mm.hDestMatrix < NV9X_D3D_MAX_DX3_MATRICES &&
                    mm.hSrcMatrix1 < NV9X_D3D_MAX_DX3_MATRICES &&
                    mm.hSrcMatrix2 < NV9X_D3D_MAX_DX3_MATRICES) {
                    d3d_matrix_mul(&d3d->dx3_matrices[mm.hDestMatrix],
                                   &d3d->dx3_matrices[mm.hSrcMatrix1],
                                   &d3d->dx3_matrices[mm.hSrcMatrix2]);
                }
            }
            break;

        case NV9X_D3DOP_STATETRANSFORM:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_state_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < (uint32_t)inst.wCount; ++i) {
                nv9x_d3d_state_t st;
                memcpy(&st, cur + (i * inst.bSize), sizeof(st));
                if (st.dwArg < NV9X_D3D_MAX_DX3_MATRICES) {
                    d3d_apply_transform(d3d, NULL, st.dwStateType,
                                        &d3d->dx3_matrices[st.dwArg], 0);
                }
            }
            break;

        case NV9X_D3DOP_STATELIGHT:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_state_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < (uint32_t)inst.wCount; ++i) {
                nv9x_d3d_state_t st;
                memcpy(&st, cur + (i * inst.bSize), sizeof(st));
                if (st.dwStateType == 1u) { /* D3DLIGHTSTATE_MATERIAL */
                    d3d->render_states[NV9X_D3DRS_LIGHTING] = 1u;
                } else if (st.dwStateType == 2u) { /* D3DLIGHTSTATE_AMBIENT */
                    d3d->render_states[NV9X_D3DRS_AMBIENT] = st.dwArg;
                }
            }
            break;

        case NV9X_D3DOP_STATERENDER:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_state_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < (uint32_t)inst.wCount; ++i) {
                nv9x_d3d_state_t st;
                memcpy(&st, cur + (i * inst.bSize), sizeof(st));
                if (st.dwStateType < NV9X_D3D_MAX_RS_INDEX) {
                    d3d->render_states[st.dwStateType] = st.dwArg;
                    rc = d3d_flush_if_needed(ctx, d3d, &pb, 8u);
                    if (rc != NV9X_DD_OK) {
                        return rc;
                    }
                    if (d3d_emit_render_state(&pb, st.dwStateType, st.dwArg) != 0) {
                        return NV9X_DDERR_GENERIC;
                    }
                }
            }
            break;

        case NV9X_D3DOP_PROCESSVERTICES:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_process_vertices_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            if (vert_buf != NULL && vert_bytes > 0u) {
                uint32_t stream_words[4];
                uint64_t vva = (uint64_t)(uintptr_t)vert_buf;
                stream_words[0] = (uint32_t)(vva >> 32);
                stream_words[1] = (uint32_t)(vva & 0xFFFFFFFFu);
                stream_words[2] = 32u;
                stream_words[3] = vert_bytes;
                rc = d3d_flush_if_needed(ctx, d3d, &pb, 8u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
                if (nv9x_pb_emit(&pb, NV9X_SUBC_3D, NVC797_METH_SET_VERTEX_STREAM_A(0u),
                                 4u, stream_words) != 0) {
                    return NV9X_DDERR_GENERIC;
                }
            }
            break;

        case NV9X_D3DOP_TEXTURELOAD:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_texture_load_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < (uint32_t)inst.wCount; ++i) {
                nv9x_d3d_texture_load_t tl;
                nv9x_dd_surface_t *src, *dst;
                memcpy(&tl, cur + (i * inst.bSize), sizeof(tl));
                src = d3d_find_surface(ctx, tl.hSrcTexture);
                dst = d3d_find_surface(ctx, tl.hDestTexture);
                if (src != NULL && dst != NULL) {
                    nv9x_dd_blt_params_t bp;
                    uint32_t dd_rc = 0u;
                    memset(&bp, 0, sizeof(bp));
                    bp.src = src;
                    bp.dst = dst;
                    bp.src_rect.w = src->width;
                    bp.src_rect.h = src->height;
                    bp.dst_rect.w = dst->width;
                    bp.dst_rect.h = dst->height;
                    (void)nv9x_dd_blt(ctx, &bp, &dd_rc);
                }
            }
            break;

        case NV9X_D3DOP_BRANCHFORWARD:
            if (inst.bSize < (uint8_t)sizeof(nv9x_d3d_branch_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            if (inst.wCount > 0u) {
                nv9x_d3d_branch_t br;
                memcpy(&br, cur, sizeof(br));
                /* Strict forward-only check to prevent infinite loops or over-reads. */
                if (br.dwOffset == 0u || br.dwOffset > rem) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                if (br.dwOffset > payload_bytes) {
                    cur += br.dwOffset;
                    rem -= br.dwOffset;
                    continue;
                }
            }
            break;

        case NV9X_D3DOP_SPAN:
        case NV9X_D3DOP_SETSTATUS:
            break;

        default:
            return NV9X_DDERR_UNSUPPORTED;
        }

        cur += payload_bytes;
        rem -= payload_bytes;
    }

    rc = d3d_submit_pb(ctx, d3d, &pb);
    if (rc != NV9X_DD_OK) {
        return rc;
    }
    d3d->dx3_execute_count += 1u;
    return NV9X_DD_OK;
}

/* ------------------------------------------------------------------ */
/* Direct3D 6-8.1 DrawPrimitives2 HAL                                 */
/* ------------------------------------------------------------------ */

static int d3d_dp2_prim_counts(uint32_t d3d_prim, uint32_t prim_count,
                               uint32_t *out_mode, uint32_t *out_elem_count)
{
    uint32_t mode;
    uint32_t elems;

    switch (d3d_prim) {
    case 1u: /* D3DPT_POINTLIST */
        mode = NVC797_PRIM_POINTS;
        elems = prim_count;
        break;
    case 2u: /* D3DPT_LINELIST */
        if (prim_count > UINT32_MAX / 2u) {
            return -1;
        }
        mode = NVC797_PRIM_LINELIST;
        elems = prim_count * 2u;
        break;
    case 3u: /* D3DPT_LINESTRIP */
        if (prim_count > UINT32_MAX - 1u) {
            return -1;
        }
        mode = NVC797_PRIM_LINESTRIP;
        elems = (prim_count == 0u) ? 0u : (prim_count + 1u);
        break;
    case 4u: /* D3DPT_TRIANGLELIST */
        if (prim_count > UINT32_MAX / 3u) {
            return -1;
        }
        mode = NVC797_PRIM_TRIANGLIST;
        elems = prim_count * 3u;
        break;
    case 5u: /* D3DPT_TRIANGLESTRIP */
        if (prim_count > UINT32_MAX - 2u) {
            return -1;
        }
        mode = NVC797_PRIM_TRIANGLESTRIP;
        elems = (prim_count == 0u) ? 0u : (prim_count + 2u);
        break;
    case 6u: /* D3DPT_TRIANGLEFAN */
        if (prim_count > UINT32_MAX - 2u) {
            return -1;
        }
        mode = NVC797_PRIM_TRIANGLEFAN;
        elems = (prim_count == 0u) ? 0u : (prim_count + 2u);
        break;
    default:
        return -1;
    }

    if (out_mode != NULL) {
        *out_mode = mode;
    }
    if (out_elem_count != NULL) {
        *out_elem_count = elems;
    }
    return 0;
}

static uint32_t d3d_dp2_exec_stream(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                                    const void *cmd_buf, uint32_t cmd_bytes,
                                    const void *vert_buf, uint32_t vert_bytes,
                                    uint32_t vertex_stride, uint32_t flags)
{
    const uint8_t *cur;
    uint32_t rem;
    nv9x_pb_t pb;
    uint32_t rc;
    uint32_t stride;

    (void)flags;
    if (ctx == NULL || ctx->initialized == 0u || d3d == NULL || d3d->initialized == 0u ||
        cmd_buf == NULL || cmd_bytes < (uint32_t)sizeof(nv9x_dp2_cmd_t)) {
        return NV9X_DDERR_INVALIDPARAMS;
    }
    stride = (vertex_stride != 0u) ? vertex_stride : d3d->streams[0].stride;
    if (stride > NV9X_D3D_MAX_STREAM_STRIDE) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    nv9x_pb_init(&pb, d3d->last_pb, NV9X_D3D_PB_CAP_DWORDS);
    if (d3d_emit_preamble(d3d, &pb) != 0) {
        return NV9X_DDERR_GENERIC;
    }

    if (vert_buf != NULL && vert_bytes > 0u) {
        uint32_t sw[4];
        uint64_t vva = (uint64_t)(uintptr_t)vert_buf;
        sw[0] = (uint32_t)(vva >> 32);
        sw[1] = (uint32_t)(vva & 0xFFFFFFFFu);
        sw[2] = stride;
        sw[3] = vert_bytes;
        if (nv9x_pb_emit(&pb, NV9X_SUBC_3D, NVC797_METH_SET_VERTEX_STREAM_A(0u), 4u, sw) != 0) {
            return NV9X_DDERR_GENERIC;
        }
    }

    cur = (const uint8_t *)cmd_buf;
    rem = cmd_bytes;

    while (rem > 0u) {
        nv9x_dp2_cmd_t cmd;
        nv9x_d3d_stateblock_t *rec = NULL;
        uint32_t count;
        uint32_t i;

        if (rem < (uint32_t)sizeof(cmd)) {
            return NV9X_DDERR_INVALIDPARAMS;
        }
        memcpy(&cmd, cur, sizeof(cmd));
        cur += sizeof(cmd);
        rem -= (uint32_t)sizeof(cmd);
        count = (uint32_t)cmd.wCount;

        if (d3d->recording_active != 0u && cmd.bCommand != NV9X_DDP2OP_STATESET) {
            rec = d3d_find_sb(d3d, d3d->recording_handle);
        }

        switch (cmd.bCommand) {
        case NV9X_DDP2OP_VIEWPORTINFO: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_viewportinfo_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_viewportinfo_t vp;
                memcpy(&vp, cur, sizeof(vp));
                cur += sizeof(vp);
                rem -= (uint32_t)sizeof(vp);
                d3d->viewport = vp;
                rc = d3d_flush_if_needed(ctx, d3d, &pb, 20u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
                if (d3d_emit_viewport(d3d, &pb) != 0) {
                    return NV9X_DDERR_GENERIC;
                }
            }
            break;
        }

        case NV9X_DDP2OP_ZRANGE: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_zrange_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_zrange_t zr;
                memcpy(&zr, cur, sizeof(zr));
                cur += sizeof(zr);
                rem -= (uint32_t)sizeof(zr);
                d3d->zrange = zr;
                rc = d3d_flush_if_needed(ctx, d3d, &pb, 20u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
                if (d3d_emit_viewport(d3d, &pb) != 0) {
                    return NV9X_DDERR_GENERIC;
                }
            }
            break;
        }

        case NV9X_DDP2OP_WINFO: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_winfo_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_winfo_t wi;
                memcpy(&wi, cur, sizeof(wi));
                cur += sizeof(wi);
                rem -= (uint32_t)sizeof(wi);
                d3d->winfo = wi;
            }
            break;
        }

        case NV9X_DDP2OP_SETTRANSFORM: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_settransform_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_settransform_t xf;
                memcpy(&xf, cur, sizeof(xf));
                cur += sizeof(xf);
                rem -= (uint32_t)sizeof(xf);
                d3d_apply_transform(d3d, rec, xf.xfrmType, &xf.matrix, 0);
            }
            break;
        }

        case NV9X_DDP2OP_MULTIPLYTRANSFORM: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_multiply_transform_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_multiply_transform_t xf;
                memcpy(&xf, cur, sizeof(xf));
                cur += sizeof(xf);
                rem -= (uint32_t)sizeof(xf);
                d3d_apply_transform(d3d, rec, xf.xfrmType, &xf.matrix, 1);
            }
            break;
        }

        case NV9X_DDP2OP_CREATELIGHT: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_createlight_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_createlight_t cl;
                memcpy(&cl, cur, sizeof(cl));
                cur += sizeof(cl);
                rem -= (uint32_t)sizeof(cl);
                if (cl.dwIndex >= NV9X_D3D_MAX_ACTIVE_LIGHTS) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                d3d->light_created[cl.dwIndex] = 1u;
            }
            break;
        }

        case NV9X_DDP2OP_SETLIGHT: {
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_setlight_t sl;
                if (rem < (uint32_t)sizeof(sl)) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                memcpy(&sl, cur, sizeof(sl));
                cur += sizeof(sl);
                rem -= (uint32_t)sizeof(sl);
                if (sl.dwIndex >= NV9X_D3D_MAX_ACTIVE_LIGHTS) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                if (sl.dwDataType == NV9X_D3DHAL_SETLIGHT_DATA) {
                    nv9x_d3d_light7_t ld;
                    if (rem < (uint32_t)sizeof(ld)) {
                        return NV9X_DDERR_INVALIDPARAMS;
                    }
                    memcpy(&ld, cur, sizeof(ld));
                    cur += sizeof(ld);
                    rem -= (uint32_t)sizeof(ld);
                    if (rec != NULL) {
                        rec->light_data_dirty[sl.dwIndex] = 1u;
                        rec->lights[sl.dwIndex] = ld;
                    } else {
                        d3d->lights[sl.dwIndex] = ld;
                        d3d->light_created[sl.dwIndex] = 1u;
                    }
                } else if (sl.dwDataType == NV9X_D3DHAL_SETLIGHT_ENABLE) {
                    if (rec != NULL) {
                        rec->light_en_dirty[sl.dwIndex] = 1u;
                        rec->light_en[sl.dwIndex] = 1u;
                    } else {
                        d3d->light_enabled[sl.dwIndex] = 1u;
                    }
                } else if (sl.dwDataType == NV9X_D3DHAL_SETLIGHT_DISABLE) {
                    if (rec != NULL) {
                        rec->light_en_dirty[sl.dwIndex] = 1u;
                        rec->light_en[sl.dwIndex] = 0u;
                    } else {
                        d3d->light_enabled[sl.dwIndex] = 0u;
                    }
                } else {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
            }
            break;
        }

        case NV9X_DDP2OP_SETMATERIAL: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_setmaterial_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_setmaterial_t mat;
                memcpy(&mat, cur, sizeof(mat));
                cur += sizeof(mat);
                rem -= (uint32_t)sizeof(mat);
                if (rec != NULL) {
                    rec->mat_dirty = 1u;
                    rec->material = mat;
                } else {
                    d3d->material = mat;
                }
            }
            break;
        }

        case NV9X_DDP2OP_SETCLIPPLANE: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_setclipplane_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_setclipplane_t cp;
                uint32_t pw[4];
                memcpy(&cp, cur, sizeof(cp));
                cur += sizeof(cp);
                rem -= (uint32_t)sizeof(cp);
                if (cp.dwIndex >= NV9X_D3D_MAX_CLIP_PLANES) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                if (rec != NULL) {
                    rec->clip_dirty[cp.dwIndex] = 1u;
                    memcpy(rec->clip_planes[cp.dwIndex], cp.plane, sizeof(cp.plane));
                } else {
                    memcpy(d3d->clip_planes[cp.dwIndex], cp.plane, sizeof(cp.plane));
                    pw[0] = d3d_f32_bits(cp.plane[0]);
                    pw[1] = d3d_f32_bits(cp.plane[1]);
                    pw[2] = d3d_f32_bits(cp.plane[2]);
                    pw[3] = d3d_f32_bits(cp.plane[3]);
                    rc = d3d_flush_if_needed(ctx, d3d, &pb, 8u);
                    if (rc != NV9X_DD_OK) {
                        return rc;
                    }
                    if (nv9x_pb_emit(&pb, NV9X_SUBC_3D,
                                     NVC797_METH_SET_CLIP_PLANE_DATA + (cp.dwIndex * 16u),
                                     4u, pw) != 0) {
                        return NV9X_DDERR_GENERIC;
                    }
                }
            }
            break;
        }

        case NV9X_DDP2OP_RENDERSTATE: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_renderstate_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_renderstate_t rs;
                memcpy(&rs, cur, sizeof(rs));
                cur += sizeof(rs);
                rem -= (uint32_t)sizeof(rs);
                if (rs.dwRenderState < NV9X_D3D_MAX_RS_INDEX) {
                    if (rec != NULL) {
                        rec->rs_dirty[rs.dwRenderState] = 1u;
                        rec->rs_vals[rs.dwRenderState] = rs.dwState;
                    } else {
                        d3d->render_states[rs.dwRenderState] = rs.dwState;
                        rc = d3d_flush_if_needed(ctx, d3d, &pb, 8u);
                        if (rc != NV9X_DD_OK) {
                            return rc;
                        }
                        if (d3d_emit_render_state(&pb, rs.dwRenderState, rs.dwState) != 0) {
                            return NV9X_DDERR_GENERIC;
                        }
                    }
                }
            }
            break;
        }

        case NV9X_DDP2OP_TEXTURESTAGESTATE: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_tss_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_tss_t tss;
                memcpy(&tss, cur, sizeof(tss));
                cur += sizeof(tss);
                rem -= (uint32_t)sizeof(tss);
                if (tss.wStage < NV9X_D3D_MAX_TSS_STAGES &&
                    tss.wTSState < NV9X_D3D_MAX_TSS_INDEX) {
                    if (rec != NULL) {
                        rec->tss_dirty[tss.wStage][tss.wTSState] = 1u;
                        rec->tss_vals[tss.wStage][tss.wTSState] = tss.dwValue;
                    } else {
                        d3d->tss_states[tss.wStage][tss.wTSState] = tss.dwValue;
                    }
                }
            }
            break;
        }

        case NV9X_DDP2OP_STATESET: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_stateset_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_stateset_t ss;
                memcpy(&ss, cur, sizeof(ss));
                cur += sizeof(ss);
                rem -= (uint32_t)sizeof(ss);

                switch (ss.dwOperation) {
                case NV9X_D3DHAL_STATESETBEGIN: {
                    if (d3d->recording_active != 0u ||
                        d3d_alloc_sb(d3d, ss.dwParam, ss.sbType) == NULL) {
                        return NV9X_DDERR_INVALIDPARAMS;
                    }
                    d3d->recording_active = 1u;
                    d3d->recording_handle = ss.dwParam;
                    break;
                }
                case NV9X_D3DHAL_STATESETEND:
                    if (d3d->recording_active == 0u) {
                        return NV9X_DDERR_INVALIDPARAMS;
                    }
                    d3d->recording_active = 0u;
                    d3d->recording_handle = 0u;
                    break;
                case NV9X_D3DHAL_STATESETEXECUTE: {
                    nv9x_d3d_stateblock_t *sb = d3d_find_sb(d3d, ss.dwParam);
                    if (sb == NULL) {
                        return NV9X_DDERR_INVALIDPARAMS;
                    }
                    rc = d3d_flush_if_needed(ctx, d3d, &pb, 64u);
                    if (rc != NV9X_DD_OK) {
                        return rc;
                    }
                    rc = d3d_sb_apply(ctx, d3d, sb, &pb);
                    if (rc != NV9X_DD_OK) {
                        return rc;
                    }
                    break;
                }
                case NV9X_D3DHAL_STATESETCAPTURE: {
                    nv9x_d3d_stateblock_t *sb = d3d_find_sb(d3d, ss.dwParam);
                    if (sb == NULL) {
                        return NV9X_DDERR_INVALIDPARAMS;
                    }
                    d3d_sb_capture(d3d, sb);
                    break;
                }
                case NV9X_D3DHAL_STATESETDELETE: {
                    uint32_t s;
                    for (s = 0u; s < NV9X_D3D_MAX_STATEBLOCKS; ++s) {
                        if (d3d->stateblocks[s] != NULL &&
                            d3d->stateblocks[s]->handle == ss.dwParam) {
                            free(d3d->stateblocks[s]);
                            d3d->stateblocks[s] = NULL;
                            if (d3d->recording_active != 0u &&
                                d3d->recording_handle == ss.dwParam) {
                                d3d->recording_active = 0u;
                                d3d->recording_handle = 0u;
                            }
                            break;
                        }
                    }
                    break;
                }
                default:
                    return NV9X_DDERR_INVALIDPARAMS;
                }
            }
            break;
        }

        case NV9X_DDP2OP_CREATEVERTEXSHADER: {
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_create_vs_t cvs;
                const uint8_t *code_ptr;
                if (rem < (uint32_t)sizeof(cvs)) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                memcpy(&cvs, cur, sizeof(cvs));
                cur += sizeof(cvs);
                rem -= (uint32_t)sizeof(cvs);

                if (cvs.dwDeclSize > rem || cvs.dwCodeSize > (rem - cvs.dwDeclSize)) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                code_ptr = cur + cvs.dwDeclSize;
                rc = d3d_create_shader_slot(d3d, 1u, cvs.dwHandle, cvs.dwDeclSize,
                                            code_ptr, cvs.dwCodeSize);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
                cur += cvs.dwDeclSize + cvs.dwCodeSize;
                rem -= cvs.dwDeclSize + cvs.dwCodeSize;
            }
            break;
        }

        case NV9X_DDP2OP_DELETEVERTEXSHADER: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_vs_handle_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_vs_handle_t h;
                nv9x_d3d_shader_slot_t *slot;
                memcpy(&h, cur, sizeof(h));
                cur += sizeof(h);
                rem -= (uint32_t)sizeof(h);
                slot = d3d_find_shader(d3d, h.dwHandle, 1u);
                if (slot != NULL) {
                    d3d_free_shader_slot(slot);
                }
                if (d3d->vs_is_programmable != 0u && d3d->active_vs_handle == h.dwHandle) {
                    d3d->active_vs_handle = NV9X_D3DFVF_XYZ | NV9X_D3DFVF_DIFFUSE;
                    d3d->vs_is_programmable = 0u;
                }
            }
            break;
        }

        case NV9X_DDP2OP_SETVERTEXSHADER: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_vs_handle_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_vs_handle_t h;
                uint8_t is_prog;
                memcpy(&h, cur, sizeof(h));
                cur += sizeof(h);
                rem -= (uint32_t)sizeof(h);
                is_prog = (d3d_find_shader(d3d, h.dwHandle, 1u) != NULL) ? 1u : 0u;
                if (rec != NULL) {
                    rec->vs_dirty = 1u;
                    rec->active_vs_handle = h.dwHandle;
                    rec->vs_is_programmable = is_prog;
                } else {
                    d3d->active_vs_handle = h.dwHandle;
                    d3d->vs_is_programmable = is_prog;
                }
            }
            break;
        }

        case NV9X_DDP2OP_SETVERTEXSHADERCONST: {
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_set_shader_const_t sc;
                uint32_t c;
                if (rem < (uint32_t)sizeof(sc)) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                memcpy(&sc, cur, sizeof(sc));
                cur += sizeof(sc);
                rem -= (uint32_t)sizeof(sc);
                if (sc.dwCount > rem / 16u ||
                    sc.dwRegister >= NV9X_D3D_MAX_VS_CONSTS ||
                    sc.dwCount > (NV9X_D3D_MAX_VS_CONSTS - sc.dwRegister)) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                for (c = 0u; c < sc.dwCount; ++c) {
                    if (rec != NULL) {
                        rec->vs_const_dirty[sc.dwRegister + c] = 1u;
                        memcpy(rec->vs_consts[sc.dwRegister + c], cur + (c * 16u), 16u);
                    } else {
                        memcpy(d3d->vs_consts[sc.dwRegister + c], cur + (c * 16u), 16u);
                    }
                }
                cur += sc.dwCount * 16u;
                rem -= sc.dwCount * 16u;
                if (rec == NULL && sc.dwCount > 0u) {
                    rc = d3d_flush_if_needed(ctx, d3d, &pb, 12u + (sc.dwCount * 5u));
                    if (rc != NV9X_DD_OK) {
                        return rc;
                    }
                    if (d3d_emit_cbuf_upload(&pb, 0u, sc.dwRegister, sc.dwCount,
                                             d3d->vs_consts) != 0) {
                        return NV9X_DDERR_GENERIC;
                    }
                }
            }
            break;
        }

        case NV9X_DDP2OP_CREATEPIXELSHADER: {
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_create_ps_t cps;
                if (rem < (uint32_t)sizeof(cps)) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                memcpy(&cps, cur, sizeof(cps));
                cur += sizeof(cps);
                rem -= (uint32_t)sizeof(cps);
                if (cps.dwCodeSize > rem) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                rc = d3d_create_shader_slot(d3d, 0u, cps.dwHandle, 0u, cur, cps.dwCodeSize);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
                cur += cps.dwCodeSize;
                rem -= cps.dwCodeSize;
            }
            break;
        }

        case NV9X_DDP2OP_DELETEPIXELSHADER: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_vs_handle_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_vs_handle_t h;
                nv9x_d3d_shader_slot_t *slot;
                memcpy(&h, cur, sizeof(h));
                cur += sizeof(h);
                rem -= (uint32_t)sizeof(h);
                slot = d3d_find_shader(d3d, h.dwHandle, 0u);
                if (slot != NULL) {
                    d3d_free_shader_slot(slot);
                }
                if (d3d->ps_is_programmable != 0u && d3d->active_ps_handle == h.dwHandle) {
                    d3d->active_ps_handle = 0u;
                    d3d->ps_is_programmable = 0u;
                }
            }
            break;
        }

        case NV9X_DDP2OP_SETPIXELSHADER: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_vs_handle_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_vs_handle_t h;
                uint8_t is_prog;
                memcpy(&h, cur, sizeof(h));
                cur += sizeof(h);
                rem -= (uint32_t)sizeof(h);
                is_prog = (h.dwHandle != 0u && d3d_find_shader(d3d, h.dwHandle, 0u) != NULL) ? 1u : 0u;
                if (rec != NULL) {
                    rec->ps_dirty = 1u;
                    rec->active_ps_handle = h.dwHandle;
                    rec->ps_is_programmable = is_prog;
                } else {
                    d3d->active_ps_handle = h.dwHandle;
                    d3d->ps_is_programmable = is_prog;
                }
            }
            break;
        }

        case NV9X_DDP2OP_SETPIXELSHADERCONST: {
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_set_shader_const_t sc;
                uint32_t c;
                if (rem < (uint32_t)sizeof(sc)) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                memcpy(&sc, cur, sizeof(sc));
                cur += sizeof(sc);
                rem -= (uint32_t)sizeof(sc);
                if (sc.dwCount > rem / 16u ||
                    sc.dwRegister >= NV9X_D3D_MAX_PS_CONSTS ||
                    sc.dwCount > (NV9X_D3D_MAX_PS_CONSTS - sc.dwRegister)) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                for (c = 0u; c < sc.dwCount; ++c) {
                    if (rec != NULL) {
                        rec->ps_const_dirty[sc.dwRegister + c] = 1u;
                        memcpy(rec->ps_consts[sc.dwRegister + c], cur + (c * 16u), 16u);
                    } else {
                        memcpy(d3d->ps_consts[sc.dwRegister + c], cur + (c * 16u), 16u);
                    }
                }
                cur += sc.dwCount * 16u;
                rem -= sc.dwCount * 16u;
                if (rec == NULL && sc.dwCount > 0u) {
                    rc = d3d_flush_if_needed(ctx, d3d, &pb, 12u + (sc.dwCount * 5u));
                    if (rc != NV9X_DD_OK) {
                        return rc;
                    }
                    if (d3d_emit_cbuf_upload(&pb, 2u, sc.dwRegister, sc.dwCount,
                                             d3d->ps_consts) != 0) {
                        return NV9X_DDERR_GENERIC;
                    }
                }
            }
            break;
        }

        case NV9X_DDP2OP_SETSTREAMSOURCE: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_set_stream_source_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_set_stream_source_t ss;
                memcpy(&ss, cur, sizeof(ss));
                cur += sizeof(ss);
                rem -= (uint32_t)sizeof(ss);
                if (ss.dwStream >= NV9X_D3D_MAX_STREAMS ||
                    ss.dwStride > NV9X_D3D_MAX_STREAM_STRIDE) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                if (rec != NULL) {
                    rec->stream_dirty[ss.dwStream] = 1u;
                    rec->streams[ss.dwStream].vb_handle = ss.dwVBHandle;
                    rec->streams[ss.dwStream].stride = ss.dwStride;
                } else {
                    uint32_t sw[4];
                    d3d->streams[ss.dwStream].vb_handle = ss.dwVBHandle;
                    d3d->streams[ss.dwStream].stride = ss.dwStride;
                    sw[0] = 0u;
                    sw[1] = ss.dwVBHandle;
                    sw[2] = ss.dwStride;
                    sw[3] = ss.dwVBHandle;
                    rc = d3d_flush_if_needed(ctx, d3d, &pb, 8u);
                    if (rc != NV9X_DD_OK) {
                        return rc;
                    }
                    if (nv9x_pb_emit(&pb, NV9X_SUBC_3D,
                                     NVC797_METH_SET_VERTEX_STREAM_A(ss.dwStream),
                                     4u, sw) != 0) {
                        return NV9X_DDERR_GENERIC;
                    }
                }
            }
            break;
        }

        case NV9X_DDP2OP_SETINDICES: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_set_indices_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_set_indices_t si;
                memcpy(&si, cur, sizeof(si));
                cur += sizeof(si);
                rem -= (uint32_t)sizeof(si);
                if (si.dwStride != 0u && si.dwStride != 2u && si.dwStride != 4u) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                if (rec != NULL) {
                    rec->idx_dirty = 1u;
                    rec->index_buf_handle = si.dwVBHandle;
                    rec->index_stride = si.dwStride;
                } else {
                    d3d->index_buf_handle = si.dwVBHandle;
                    d3d->index_stride = si.dwStride;
                }
            }
            break;
        }

        case NV9X_DDP2OP_INDEXEDTRIANGLELIST2: {
            nv9x_dp2_start_vertex_t sv;
            uint32_t bytes_needed;
            if (rem < (uint32_t)sizeof(sv)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            memcpy(&sv, cur, sizeof(sv));
            cur += sizeof(sv);
            rem -= (uint32_t)sizeof(sv);
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_idx_tri2_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            bytes_needed = count * (uint32_t)sizeof(nv9x_dp2_idx_tri2_t);
            if (count > 0u) {
                uint64_t idx_va = (uint64_t)(uintptr_t)cur;
                rc = d3d_prepare_draw(ctx, d3d, &pb, 1u, NVC797_PRIM_TRIANGLIST,
                                      count, sv.wVStart, 0u, idx_va, 2u, count * 3u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
            }
            cur += bytes_needed;
            rem -= bytes_needed;
            break;
        }

        case NV9X_DDP2OP_INDEXEDLINELIST2: {
            nv9x_dp2_start_vertex_t sv;
            uint32_t bytes_needed;
            if (rem < (uint32_t)sizeof(sv)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            memcpy(&sv, cur, sizeof(sv));
            cur += sizeof(sv);
            rem -= (uint32_t)sizeof(sv);
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_idx_line2_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            bytes_needed = count * (uint32_t)sizeof(nv9x_dp2_idx_line2_t);
            if (count > 0u) {
                uint64_t idx_va = (uint64_t)(uintptr_t)cur;
                rc = d3d_prepare_draw(ctx, d3d, &pb, 1u, NVC797_PRIM_LINELIST,
                                      count, sv.wVStart, 0u, idx_va, 2u, count * 2u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
            }
            cur += bytes_needed;
            rem -= bytes_needed;
            break;
        }

        case NV9X_DDP2OP_TRIANGLELIST:
        case NV9X_DDP2OP_TRIANGLESTRIP:
        case NV9X_DDP2OP_TRIANGLEFAN:
        case NV9X_DDP2OP_LINELIST:
        case NV9X_DDP2OP_LINESTRIP: {
            nv9x_dp2_start_vertex_t sv;
            uint32_t pmode = NVC797_PRIM_TRIANGLIST;
            uint32_t vcount = count;
            if (rem < (uint32_t)sizeof(sv)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            memcpy(&sv, cur, sizeof(sv));
            cur += sizeof(sv);
            rem -= (uint32_t)sizeof(sv);

            if (cmd.bCommand == NV9X_DDP2OP_TRIANGLELIST) {
                pmode = NVC797_PRIM_TRIANGLIST;
                vcount = count * 3u;
            } else if (cmd.bCommand == NV9X_DDP2OP_TRIANGLESTRIP) {
                pmode = NVC797_PRIM_TRIANGLESTRIP;
                vcount = (count == 0u) ? 0u : (count + 2u);
            } else if (cmd.bCommand == NV9X_DDP2OP_TRIANGLEFAN) {
                pmode = NVC797_PRIM_TRIANGLEFAN;
                vcount = (count == 0u) ? 0u : (count + 2u);
            } else if (cmd.bCommand == NV9X_DDP2OP_LINELIST) {
                pmode = NVC797_PRIM_LINELIST;
                vcount = count * 2u;
            } else {
                pmode = NVC797_PRIM_LINESTRIP;
                vcount = (count == 0u) ? 0u : (count + 1u);
            }
            if (count > 0u) {
                rc = d3d_prepare_draw(ctx, d3d, &pb, 0u, pmode, count,
                                      sv.wVStart, vcount, 0ULL, 0u, 0u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
            }
            break;
        }

        case NV9X_DDP2OP_POINTS: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_points_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_points_t pts;
                memcpy(&pts, cur, sizeof(pts));
                cur += sizeof(pts);
                rem -= (uint32_t)sizeof(pts);
                if (pts.wCount == 0u) {
                    continue;
                }
                rc = d3d_prepare_draw(ctx, d3d, &pb, 0u, NVC797_PRIM_POINTS,
                                      pts.wCount, pts.wVStart, pts.wCount, 0ULL, 0u, 0u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
            }
            break;
        }

        case NV9X_DDP2OP_DRAWPRIMITIVE:
        case NV9X_DDP2OP_DRAWPRIMITIVE2: {
            int is_v2 = (cmd.bCommand == NV9X_DDP2OP_DRAWPRIMITIVE2);
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_draw_prim_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_draw_prim_t dp;
                uint32_t pmode = 0u;
                uint32_t vcount = 0u;
                uint32_t base_v;
                memcpy(&dp, cur, sizeof(dp));
                cur += sizeof(dp);
                rem -= (uint32_t)sizeof(dp);

                if (d3d_dp2_prim_counts(dp.primType, dp.PrimitiveCount,
                                        &pmode, &vcount) != 0) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                if (dp.PrimitiveCount == 0u) {
                    continue;
                }
                if (is_v2) {
                    uint32_t s0 = (d3d->streams[0].stride != 0u) ? d3d->streams[0].stride : stride;
                    if (s0 == 0u || (dp.VStart % s0) != 0u) {
                        return NV9X_DDERR_INVALIDPARAMS;
                    }
                    base_v = dp.VStart / s0;
                } else {
                    base_v = dp.VStart;
                }
                rc = d3d_prepare_draw(ctx, d3d, &pb, 0u, pmode,
                                      dp.PrimitiveCount, base_v,
                                      vcount, 0ULL, 0u, 0u);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
            }
            break;
        }

        case NV9X_DDP2OP_DRAWINDEXEDPRIMITIVE:
        case NV9X_DDP2OP_DRAWINDEXEDPRIMITIVE2: {
            int is_v2 = (cmd.bCommand == NV9X_DDP2OP_DRAWINDEXEDPRIMITIVE2);
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_draw_indexed_prim_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_draw_indexed_prim_t dip;
                uint32_t pmode = 0u;
                uint32_t icount = 0u;
                uint32_t idx_stride = d3d->index_stride;
                uint64_t idx_off;
                uint64_t idx_va;
                uint32_t base_v;
                memcpy(&dip, cur, sizeof(dip));
                cur += sizeof(dip);
                rem -= (uint32_t)sizeof(dip);

                if (idx_stride != 2u && idx_stride != 4u) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                if (d3d_dp2_prim_counts(dip.primType, dip.PrimitiveCount,
                                        &pmode, &icount) != 0) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                if (dip.PrimitiveCount == 0u) {
                    continue;
                }
                if (is_v2) {
                    uint32_t s0 = (d3d->streams[0].stride != 0u) ? d3d->streams[0].stride : stride;
                    if (s0 == 0u || (dip.BaseVertexIndex % s0) != 0u ||
                        (dip.startIndex % idx_stride) != 0u) {
                        return NV9X_DDERR_INVALIDPARAMS;
                    }
                    base_v = dip.BaseVertexIndex / s0;
                    idx_off = (uint64_t)dip.startIndex;
                } else {
                    if ((uint64_t)dip.startIndex > (UINT64_MAX - (uint64_t)d3d->index_buf_handle) / (uint64_t)idx_stride) {
                        return NV9X_DDERR_INVALIDPARAMS;
                    }
                    base_v = dip.BaseVertexIndex;
                    idx_off = (uint64_t)dip.startIndex * (uint64_t)idx_stride;
                }
                if (idx_off > UINT64_MAX - (uint64_t)d3d->index_buf_handle) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                idx_va = (uint64_t)d3d->index_buf_handle + idx_off;
                rc = d3d_prepare_draw(ctx, d3d, &pb, 1u, pmode,
                                      dip.PrimitiveCount, base_v,
                                      dip.NumVertices, idx_va, idx_stride, icount);
                if (rc != NV9X_DD_OK) {
                    return rc;
                }
            }
            break;
        }

        case NV9X_DDP2OP_SETRENDERTARGET: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_setrendertarget_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_setrendertarget_t srt;
                nv9x_dd_surface_t *new_rt;
                nv9x_dd_surface_t *new_zb = NULL;
                memcpy(&srt, cur, sizeof(srt));
                cur += sizeof(srt);
                rem -= (uint32_t)sizeof(srt);

                new_rt = d3d_find_surface(ctx, srt.hRenderTarget);
                if (new_rt == NULL) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                if (srt.hZBuffer != 0u) {
                    new_zb = d3d_find_surface(ctx, srt.hZBuffer);
                    if (new_zb == NULL) {
                        return NV9X_DDERR_INVALIDPARAMS;
                    }
                }
                /* Flush work targeting old RT before switching render targets. */
                if (pb.count_dwords > 0u) {
                    rc = d3d_submit_pb(ctx, d3d, &pb);
                    if (rc != NV9X_DD_OK) {
                        return rc;
                    }
                    nv9x_pb_init(&pb, d3d->last_pb, NV9X_D3D_PB_CAP_DWORDS);
                }
                d3d->render_target = new_rt;
                d3d->depth_buffer = new_zb;
                if (d3d_emit_preamble(d3d, &pb) != 0) {
                    return NV9X_DDERR_GENERIC;
                }
            }
            break;
        }

        case NV9X_DDP2OP_CLEAR: {
            nv9x_dp2_clear_t cl;
            uint32_t rect_bytes;
            uint32_t col_rgba[4];
            if (rem < (uint32_t)sizeof(cl)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            memcpy(&cl, cur, sizeof(cl));
            cur += sizeof(cl);
            rem -= (uint32_t)sizeof(cl);

            if (count > rem / (uint32_t)sizeof(nv9x_dp2_rect_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            rect_bytes = count * (uint32_t)sizeof(nv9x_dp2_rect_t);
            cur += rect_bytes;
            rem -= rect_bytes;

            rc = d3d_flush_if_needed(ctx, d3d, &pb, 16u);
            if (rc != NV9X_DD_OK) {
                return rc;
            }
            col_rgba[0] = d3d_f32_bits((float)((cl.dwFillColor >> 16) & 0xFFu) / 255.0f);
            col_rgba[1] = d3d_f32_bits((float)((cl.dwFillColor >> 8) & 0xFFu) / 255.0f);
            col_rgba[2] = d3d_f32_bits((float)(cl.dwFillColor & 0xFFu) / 255.0f);
            col_rgba[3] = d3d_f32_bits((float)((cl.dwFillColor >> 24) & 0xFFu) / 255.0f);
            if (nv9x_pb_emit(&pb, NV9X_SUBC_3D, NVC797_METH_CLEAR_COLOR_R, 4u, col_rgba) != 0 ||
                nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NVC797_METH_CLEAR_DEPTH,
                               d3d_f32_bits(cl.dvFillDepth)) != 0 ||
                nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NVC797_METH_CLEAR_STENCIL,
                               cl.dwFillStencil) != 0 ||
                nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NVC797_METH_CLEAR_BUFFERS,
                               cl.dwFlags) != 0) {
                return NV9X_DDERR_GENERIC;
            }
            d3d->clear_count += 1u;
            break;
        }

        case NV9X_DDP2OP_TEXBLT: {
            if (count > rem / (uint32_t)sizeof(nv9x_dp2_texblt_t)) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            for (i = 0u; i < count; ++i) {
                nv9x_dp2_texblt_t tb;
                nv9x_dd_surface_t *src, *dst;
                nv9x_dd_blt_params_t bp;
                uint32_t dd_rc = 0u;
                memcpy(&tb, cur, sizeof(tb));
                cur += sizeof(tb);
                rem -= (uint32_t)sizeof(tb);

                src = d3d_find_surface(ctx, tb.dwDDSrcSurface);
                dst = d3d_find_surface(ctx, tb.dwDDDestSurface);
                if (src == NULL || dst == NULL) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                if (tb.rSrc.left < 0 || tb.rSrc.top < 0 ||
                    tb.dst_x < 0 || tb.dst_y < 0 ||
                    tb.rSrc.right <= tb.rSrc.left ||
                    tb.rSrc.bottom <= tb.rSrc.top) {
                    return NV9X_DDERR_INVALIDPARAMS;
                }
                memset(&bp, 0, sizeof(bp));
                bp.src = src;
                bp.dst = dst;
                bp.src_rect.x = (uint32_t)tb.rSrc.left;
                bp.src_rect.y = (uint32_t)tb.rSrc.top;
                bp.src_rect.w = (uint32_t)(tb.rSrc.right - tb.rSrc.left);
                bp.src_rect.h = (uint32_t)(tb.rSrc.bottom - tb.rSrc.top);
                bp.dst_rect.x = (uint32_t)tb.dst_x;
                bp.dst_rect.y = (uint32_t)tb.dst_y;
                bp.dst_rect.w = bp.src_rect.w;
                bp.dst_rect.h = bp.src_rect.h;
                bp.flags = 0u;
                {
                    uint32_t blt_rc = nv9x_dd_blt(ctx, &bp, &dd_rc);
                    if (blt_rc != NV9X_DD_OK) {
                        return blt_rc;
                    }
                }
            }
            break;
        }

        case NV9X_DDP2OP_SETPRIORITY:
        case NV9X_DDP2OP_SETTEXLOD: {
            if (count > rem / 8u) {
                return NV9X_DDERR_INVALIDPARAMS;
            }
            cur += count * 8u;
            rem -= count * 8u;
            break;
        }

        default:
            return NV9X_DDERR_UNSUPPORTED;
        }
    }

    return d3d_submit_pb(ctx, d3d, &pb);
}

uint32_t nv9x_d3d_draw_primitives2(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                                   const void *cmd_buf, uint32_t cmd_bytes,
                                   const void *vert_buf, uint32_t vert_bytes,
                                   uint32_t vertex_stride, uint32_t flags)
{
    uint32_t rc = d3d_dp2_exec_stream(ctx, d3d, cmd_buf, cmd_bytes,
                                      vert_buf, vert_bytes, vertex_stride, flags);
    if (rc != NV9X_DD_OK && d3d != NULL && d3d->recording_active != 0u) {
        d3d->recording_active = 0u;
        d3d->recording_handle = 0u;
    }
    return rc;
}

/* ------------------------------------------------------------------ */
/* Win98 PE32 DLL Entry Points (NVDD32.DLL linked at 0xB0000000)      */
/* ------------------------------------------------------------------ */

#ifdef _WIN32

#define NV9X_WIN_DLL_PROCESS_ATTACH 1u
#define NV9X_WIN_DLL_PROCESS_DETACH 0u
#define NV9X_WIN_GENERIC_RW         0xC0000000u
#define NV9X_WIN_OPEN_EXISTING      3u
#define NV9X_WIN_INVALID_HANDLE     ((void *)(uintptr_t)-1)

__declspec(dllimport) void *__stdcall CreateFileA(
    const char *name, uint32_t access, uint32_t share, void *sa,
    uint32_t creation, uint32_t flags, void *tmpl);
__declspec(dllimport) int __stdcall CloseHandle(void *handle);
__declspec(dllimport) int __stdcall DeviceIoControl(
    void *handle, uint32_t code, const void *in_buf, uint32_t in_len,
    void *out_buf, uint32_t out_len, uint32_t *bytes_ret, void *overlapped);
__declspec(dllimport) uint32_t __stdcall GetCurrentProcessId(void);

typedef struct nv9x_win_proc_slot {
    uint32_t       pid;
    uint32_t       in_use;
    nv9x_dd_ctx_t *ctx;
} nv9x_win_proc_slot_t;

/*
 * Only this explicit .nvshrd section is marked IMAGE_SCN_MEM_SHARED for
 * Win98SE arena residency at 0xB0000000 (keeping MinGW CRT .data/.bss
 * private per process). Store zero Win32 HANDLEs or CRITICAL_SECTIONs
 * here; use an atomic spinlock and key every context strictly by PID.
 */
static NV9X_DD32_SHARED_DATA volatile unsigned char g_nvdd32_proc_spin = 0u;
static NV9X_DD32_SHARED_DATA nv9x_win_proc_slot_t   g_nvdd32_procs[NV9X_DD32_MAX_PID_HANDLES] = { { 0 } };

static void win32_spin_lock(volatile unsigned char *lock)
{
    while (__atomic_test_and_set(lock, __ATOMIC_ACQUIRE)) {
        /* spin */
    }
}

static void win32_spin_unlock(volatile unsigned char *lock)
{
    __atomic_clear(lock, __ATOMIC_RELEASE);
}

static uintptr_t win32_vxd_open(void *user_ctx, uint32_t pid)
{
    void *h;
    (void)user_ctx;
    (void)pid;
    h = CreateFileA(NV9X_VXD_DEVICE_NAME, NV9X_WIN_GENERIC_RW, 0u, NULL,
                    NV9X_WIN_OPEN_EXISTING, 0u, NULL);
    if (h == NULL || h == NV9X_WIN_INVALID_HANDLE) {
        return 0u;
    }
    return (uintptr_t)h;
}

static void win32_vxd_close(void *user_ctx, uint32_t pid, uintptr_t handle)
{
    (void)user_ctx;
    (void)pid;
    if (handle != 0u && (void *)handle != NV9X_WIN_INVALID_HANDLE) {
        (void)CloseHandle((void *)handle);
    }
}

static int win32_vxd_ioctl(void *user_ctx, uint32_t pid, uintptr_t handle,
                           uint32_t code, const void *in_buf, uint32_t in_len,
                           void *out_buf, uint32_t out_len, uint32_t *bytes_ret)
{
    uint32_t ret = 0u;
    int ok;
    (void)user_ctx;
    (void)pid;
    ok = DeviceIoControl((void *)handle, code, in_buf, in_len,
                         out_buf, out_len, &ret, NULL);
    if (bytes_ret != NULL) {
        *bytes_ret = ret;
    }
    return ok ? 0 : -1;
}

static void win32_ensure_transport(void)
{
    nv9x_dd32_vxd_transport_t tr;

    /* Leave lock_fn/unlock_fn NULL so ddraw_hal.c uses its atomic spinlock. */
    memset(&tr, 0, sizeof(tr));
    tr.open_fn = win32_vxd_open;
    tr.close_fn = win32_vxd_close;
    tr.ioctl_fn = win32_vxd_ioctl;
    nv9x_dd32_set_vxd_transport(&tr);
}

static nv9x_dd_ctx_t *win32_find_proc_ctx(uint32_t pid)
{
    nv9x_dd_ctx_t *found = NULL;
    uint32_t i;

    if (pid == 0u) {
        return NULL;
    }
    win32_spin_lock(&g_nvdd32_proc_spin);
    for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
        if (g_nvdd32_procs[i].in_use != 0u && g_nvdd32_procs[i].pid == pid) {
            found = g_nvdd32_procs[i].ctx;
            break;
        }
    }
    win32_spin_unlock(&g_nvdd32_proc_spin);
    return found;
}

static nv9x_dd_ctx_t *win32_detach_proc_ctx(uint32_t pid)
{
    nv9x_dd_ctx_t *detached = NULL;
    uint32_t i;

    if (pid == 0u) {
        return NULL;
    }
    win32_spin_lock(&g_nvdd32_proc_spin);
    for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
        if (g_nvdd32_procs[i].in_use != 0u && g_nvdd32_procs[i].pid == pid) {
            detached = g_nvdd32_procs[i].ctx;
            g_nvdd32_procs[i].pid = 0u;
            g_nvdd32_procs[i].in_use = 0u;
            g_nvdd32_procs[i].ctx = NULL;
            break;
        }
    }
    win32_spin_unlock(&g_nvdd32_proc_spin);
    return detached;
}

int __stdcall DllMain(void *inst, uint32_t reason, void *reserved)
{
    uint32_t pid;
    (void)inst;
    (void)reserved;

    if (reason == NV9X_WIN_DLL_PROCESS_ATTACH) {
        win32_ensure_transport();
    } else if (reason == NV9X_WIN_DLL_PROCESS_DETACH) {
        nv9x_dd_ctx_t *ctx;
        pid = GetCurrentProcessId();
        ctx = win32_detach_proc_ctx(pid);
        if (ctx != NULL) {
            if (ctx->d3d_ctx != NULL) {
                (void)nv9x_d3d_context_destroy(ctx, (nv9x_d3d_ctx_t *)ctx->d3d_ctx);
            }
            nv9x_ddraw_shutdown(ctx);
            free(ctx);
        }
        (void)nv9x_dd32_close_vxd_handle(pid);
    }
    return 1;
}

uint32_t __stdcall HAL_Init(void *hal_info)
{
    nv9x_ddhalinfo_t *out = (nv9x_ddhalinfo_t *)hal_info;
    uint32_t pid = GetCurrentProcessId();
    nv9x_dd_ctx_t *ctx;

    if (pid == 0u) {
        return NV9X_DDERR_GENERIC;
    }
    win32_ensure_transport();

    ctx = win32_find_proc_ctx(pid);
    if (ctx == NULL) {
        nv9x_dd_ctx_t *fresh = (nv9x_dd_ctx_t *)calloc(1u, sizeof(*fresh));
        nv9x_dd_ctx_t *winner = NULL;
        uint32_t free_slot = NV9X_DD32_MAX_PID_HANDLES;
        uint32_t i;

        if (fresh == NULL) {
            return NV9X_DDERR_OUTOFMEMORY;
        }
        if (nv9x_ddraw_init(fresh, pid) != 0) {
            free(fresh);
            return NV9X_DDERR_GENERIC;
        }

        win32_spin_lock(&g_nvdd32_proc_spin);
        for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
            if (g_nvdd32_procs[i].in_use != 0u) {
                if (g_nvdd32_procs[i].pid == pid) {
                    winner = g_nvdd32_procs[i].ctx;
                    break;
                }
            } else if (free_slot == NV9X_DD32_MAX_PID_HANDLES) {
                free_slot = i;
            }
        }
        if (winner == NULL && free_slot < NV9X_DD32_MAX_PID_HANDLES) {
            g_nvdd32_procs[free_slot].pid = pid;
            g_nvdd32_procs[free_slot].in_use = 1u;
            g_nvdd32_procs[free_slot].ctx = fresh;
            winner = fresh;
        }
        win32_spin_unlock(&g_nvdd32_proc_spin);

        if (winner == NULL) {
            nv9x_ddraw_shutdown(fresh);
            free(fresh);
            return NV9X_DDERR_OUTOFMEMORY;
        }
        if (winner != fresh) {
            nv9x_ddraw_shutdown(fresh);
            free(fresh);
        }
        ctx = winner;
    }

    if (out != NULL) {
        nv9x_ddraw_build_halinfo(ctx, out);
    }
    return NV9X_DD_OK;
}

uint32_t __stdcall GetDriverInfo(void *drv_info)
{
    nv9x_dd_ctx_t *ctx = win32_find_proc_ctx(GetCurrentProcessId());
    return nv9x_d3d_get_driver_info(ctx, (nv9x_ddhal_getdriverinfodata_t *)drv_info);
}

#endif /* _WIN32 */
