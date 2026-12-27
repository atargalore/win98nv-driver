/* SPDX-License-Identifier: MIT */
/*
 * Shared Dual-TMU Voodoo2 (SST-2) / Voodoo1 (SST-1) Glide 2.x & Glide 3.0
 * core encoder targeting Ampere SM86 (0xC797) and Ada SM89 (0xC997).
 *
 * Strictly C89-compatible (zero // comments, declarations at block tops),
 * zero <math.h> / -lm, zero __uint128_t, and zero WineD3D dependencies so
 * the exact same source compiles cleanly under host GCC, i686-w64-mingw32-gcc,
 * and Open Watcom wcc386 (-3s -s -zl -wx -fpc).
 */

#include "glide_core.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ */
/* Portable IEEE-754 float32 helpers (zero <math.h> / -lm dependency) */
/* ------------------------------------------------------------------ */

static uint32_t glide_f32_to_u32(float f)
{
    uint32_t u = 0u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static float glide_u32_to_f32(uint32_t u)
{
    float f = 0.0f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static int glide_f32_is_finite(float f)
{
    return ((glide_f32_to_u32(f) & 0x7F800000u) != 0x7F800000u);
}

static float glide_fabsf(float f)
{
    return glide_u32_to_f32(glide_f32_to_u32(f) & 0x7FFFFFFFu);
}

/* Round-to-nearest-even S12.4 quantization (1/16 pixel) without lrintf. */
static float glide_snap_s12_4(float x)
{
    float scaled;
    float frac;
    float abs_frac;
    int32_t q;

    if (!glide_f32_is_finite(x)) {
        return x;
    }
    /* Above 2^19, float32 ULP is >= 1/16 so x is already quantized. */
    if (glide_fabsf(x) >= 524288.0f) {
        return x;
    }
    scaled = x * 16.0f;
    q = (int32_t)scaled;
    frac = scaled - (float)q;
    abs_frac = glide_fabsf(frac);
    if (abs_frac > 0.5f || (abs_frac == 0.5f && (q & 1) != 0)) {
        q += (scaled >= 0.0f) ? 1 : -1;
    }
    return (float)q * (1.0f / 16.0f);
}

/* Accurate log2(x) for x > 0 using range reduction + odd ln() series. */
static float glide_log2f_pos(float x)
{
    uint32_t bits = glide_f32_to_u32(x);
    int32_t exp_unbiased = (int32_t)((bits >> 23) & 0xFFu) - 127;
    float m = glide_u32_to_f32((bits & 0x007FFFFFu) | 0x3F800000u);
    float t;
    float t2;
    float term;
    float ln_m;

    if (m > 1.41421356f) {
        m *= 0.5f;
        exp_unbiased += 1;
    }
    t = (m - 1.0f) / (m + 1.0f);
    t2 = t * t;
    term = t;
    ln_m = term;
    term *= t2;
    ln_m += term * (1.0f / 3.0f);
    term *= t2;
    ln_m += term * (1.0f / 5.0f);
    term *= t2;
    ln_m += term * (1.0f / 7.0f);
    term *= t2;
    ln_m += term * (1.0f / 9.0f);
    ln_m *= 2.0f;
    return (float)exp_unbiased + ln_m * 1.44269504f;
}

/* Accurate 2^y for y <= 0 (used for gamma curves on [0, 1]). */
static float glide_exp2f_unit(float y)
{
    int32_t k;
    float f;
    float z;
    float p;
    float scale;

    if (y >= 0.0f) {
        return 1.0f;
    }
    if (y < -126.0f) {
        return 0.0f;
    }
    k = (int32_t)y;
    f = y - (float)k; /* in (-1, 0] */
    if (f < 0.0f) {
        f += 1.0f;
        k -= 1;
    }
    if (k < -126) {
        return 0.0f;
    }
    z = f * 0.69314718f; /* ln(2) */
    p = 1.0f + z * (1.0f + z * (0.5f + z * ((1.0f / 6.0f) +
        z * ((1.0f / 24.0f) + z * ((1.0f / 120.0f) + z * (1.0f / 720.0f))))));
    scale = glide_u32_to_f32((uint32_t)(k + 127) << 23);
    return p * scale;
}

static uint16_t glide_gamma_entry_u16(uint32_t idx, uint32_t gamma_milli)
{
    float x;
    float inv_g;
    float out;
    int32_t val;

    if (idx == 0u) {
        return 0u;
    }
    if (idx >= 255u) {
        return 0xFFFFu;
    }
    if (gamma_milli <= 1000u) {
        return (uint16_t)(idx * 257u);
    }
    x = (float)idx * (1.0f / 255.0f);
    inv_g = 1000.0f / (float)gamma_milli;
    out = glide_exp2f_unit(glide_log2f_pos(x) * inv_g);
    if (out < 0.0f) {
        out = 0.0f;
    } else if (out > 1.0f) {
        out = 1.0f;
    }
    val = (int32_t)(out * 65535.0f + 0.5f);
    if (val < 0) {
        val = 0;
    } else if (val > 65535) {
        val = 65535;
    }
    return (uint16_t)val;
}

static void glide_rebuild_gamma_lut(nv9x_glide_ctx_t *ctx)
{
    uint32_t i;
    uint32_t g = ctx->gamma_milli;

    if (g < 1000u) {
        g = 1000u;
    } else if (g > 2000u) {
        g = 2000u;
    }
    ctx->gamma_milli = g;
    for (i = 0u; i < NV9X_GLIDE_GAMMA_ENTRIES; ++i) {
        uint16_t v = glide_gamma_entry_u16(i, g);
        ctx->gamma_lut.red[i] = v;
        ctx->gamma_lut.green[i] = v;
        ctx->gamma_lut.blue[i] = v;
    }
}

static uint8_t glide_clamp_u8(int32_t v)
{
    if (v < 0) {
        return 0u;
    }
    if (v > 255) {
        return 255u;
    }
    return (uint8_t)v;
}

/* ------------------------------------------------------------------ */
/* Review Focus #4: Selective snap-bias stripping & pixel-center fix  */
/* ------------------------------------------------------------------ */

static float glide2x_transform_axis(float v, uint32_t strip_bias,
                                    uint32_t pixel_center_fix)
{
    if (!glide_f32_is_finite(v)) {
        return v;
    }
    /*
     * Positive-only range checks protect large negative guard-band coordinates
     * from being corrupted by subtracting a positive snap bias.
     * Supports both:
     *   - [2^23, 2^24] (8388608..16777216): bias 12582912.0f (3 << 22)
     *   - [2^19, 2^20] (524288..1048576):   bias   786432.0f (3 << 18, S12.4)
     */
    if (strip_bias != 0u) {
        if (v >= NV9X_GLIDE_BIAS_F32_INT_LO && v <= NV9X_GLIDE_BIAS_F32_INT_HI) {
            v -= NV9X_GLIDE_BIAS_F32_INT;
        } else if (v >= NV9X_GLIDE_BIAS_F32_S12_4_LO &&
                   v <= NV9X_GLIDE_BIAS_F32_S12_4_HI) {
            v -= NV9X_GLIDE_BIAS_F32_S12_4;
        }
    }
    v = glide_snap_s12_4(v);
    if (pixel_center_fix != 0u) {
        v += 0.5f;
    }
    return v;
}

void nv9x_glide2x_transform_xy(const nv9x_config_t *cfg,
                               float in_x, float in_y,
                               float *out_x, float *out_y)
{
    uint32_t strip_bias = 1u;
    uint32_t pixel_center_fix = 1u;

    if (cfg != NULL) {
        strip_bias = (cfg->strip_snap_bias != 0u) ? 1u : 0u;
        pixel_center_fix = (cfg->voodoo2_pixel_center_fix != 0u) ? 1u : 0u;
    }
    if (out_x != NULL) {
        *out_x = glide2x_transform_axis(in_x, strip_bias, pixel_center_fix);
    }
    if (out_y != NULL) {
        *out_y = glide2x_transform_axis(in_y, strip_bias, pixel_center_fix);
    }
}

/* ------------------------------------------------------------------ */
/* Combine enum mapping -> sm8x_compile_glide_combine keys            */
/* ------------------------------------------------------------------ */

static uint8_t glide_map_func(GrCombineFunction_t fn)
{
    switch (fn) {
    case GR_COMBINE_FUNCTION_ZERO:
        return NV9X_GLIDE_FUNC_ZERO;
    case GR_COMBINE_FUNCTION_LOCAL:
    case GR_COMBINE_FUNCTION_LOCAL_ALPHA:
        return NV9X_GLIDE_FUNC_LOCAL;
    case GR_COMBINE_FUNCTION_SCALE_OTHER:
        return NV9X_GLIDE_FUNC_SCALE_OTHER;
    case GR_COMBINE_FUNCTION_SCALE_OTHER_ADD_LOCAL:
    case GR_COMBINE_FUNCTION_SCALE_OTHER_ADD_LOCAL_ALPHA:
        return NV9X_GLIDE_FUNC_SCALE_OTHER_ADD_LOCAL;
    case GR_COMBINE_FUNCTION_SCALE_MINUS_LOCAL_ADD_LOCAL:
    case GR_COMBINE_FUNCTION_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA:
        return NV9X_GLIDE_FUNC_SCALE_MINUS_LOCAL_ADD_LOCAL;
    case GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL:
    case GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL:
    case GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA:
        return NV9X_GLIDE_FUNC_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL;
    default:
        return NV9X_GLIDE_FUNC_LOCAL;
    }
}

static uint8_t glide_map_factor(GrCombineFactor_t fact)
{
    switch (fact) {
    case GR_COMBINE_FACTOR_ZERO:
        return NV9X_GLIDE_FACT_ZERO;
    case GR_COMBINE_FACTOR_LOCAL:
        return NV9X_GLIDE_FACT_LOCAL;
    case GR_COMBINE_FACTOR_OTHER_ALPHA:
        return NV9X_GLIDE_FACT_OTHER_ALPHA;
    case GR_COMBINE_FACTOR_LOCAL_ALPHA:
    case GR_COMBINE_FACTOR_TEXTURE_ALPHA:
        return NV9X_GLIDE_FACT_LOCAL_ALPHA;
    case GR_COMBINE_FACTOR_ONE:
        return NV9X_GLIDE_FACT_ONE;
    case GR_COMBINE_FACTOR_ONE_MINUS_LOCAL:
        return NV9X_GLIDE_FACT_ONE_MINUS_LOCAL;
    case GR_COMBINE_FACTOR_ONE_MINUS_OTHER_ALPHA:
        return NV9X_GLIDE_FACT_ONE_MINUS_OTHER_ALPHA;
    case GR_COMBINE_FACTOR_ONE_MINUS_LOCAL_ALPHA:
    case GR_COMBINE_FACTOR_ONE_MINUS_TEXTURE_ALPHA:
        return NV9X_GLIDE_FACT_ONE_MINUS_LOCAL_ALPHA;
    default:
        return NV9X_GLIDE_FACT_ONE;
    }
}

static uint8_t glide_map_local(GrCombineLocal_t loc)
{
    if (loc == GR_COMBINE_LOCAL_CONSTANT) {
        return NV9X_GLIDE_SRC_CONSTANT;
    }
    return NV9X_GLIDE_SRC_ITERATED;
}

static uint8_t glide_map_other(GrCombineOther_t oth)
{
    if (oth == GR_COMBINE_OTHER_TEXTURE) {
        return NV9X_GLIDE_SRC_TEXTURE;
    }
    if (oth == GR_COMBINE_OTHER_CONSTANT) {
        return NV9X_GLIDE_SRC_CONSTANT;
    }
    return NV9X_GLIDE_SRC_ITERATED;
}

static void glide_res_to_wh(GrScreenResolution_t res, uint32_t *w, uint32_t *h)
{
    switch (res) {
    case GR_RESOLUTION_320x200:   *w = 320u;  *h = 200u;  break;
    case GR_RESOLUTION_320x240:   *w = 320u;  *h = 240u;  break;
    case GR_RESOLUTION_400x256:   *w = 400u;  *h = 256u;  break;
    case GR_RESOLUTION_512x384:   *w = 512u;  *h = 384u;  break;
    case GR_RESOLUTION_640x200:   *w = 640u;  *h = 200u;  break;
    case GR_RESOLUTION_640x350:   *w = 640u;  *h = 350u;  break;
    case GR_RESOLUTION_640x400:   *w = 640u;  *h = 400u;  break;
    case GR_RESOLUTION_640x480:   *w = 640u;  *h = 480u;  break;
    case GR_RESOLUTION_800x600:   *w = 800u;  *h = 600u;  break;
    case GR_RESOLUTION_960x720:   *w = 960u;  *h = 720u;  break;
    case GR_RESOLUTION_856x480:   *w = 856u;  *h = 480u;  break;
    case GR_RESOLUTION_512x256:   *w = 512u;  *h = 256u;  break;
    case GR_RESOLUTION_1024x768:  *w = 1024u; *h = 768u;  break;
    case GR_RESOLUTION_1280x1024: *w = 1280u; *h = 1024u; break;
    case GR_RESOLUTION_1600x1200: *w = 1600u; *h = 1200u; break;
    default:                      *w = 640u;  *h = 480u;  break;
    }
}

static void glide_pb_ensure(nv9x_glide_ctx_t *ctx, uint32_t need_dwords)
{
    if (nv9x_pb_remaining(&ctx->pb) < need_dwords) {
        nv9x_pb_init(&ctx->pb, ctx->pb_buf, NV9X_GLIDE_PB_CAP_DWORDS);
    }
}

static int glide_dispatch_ioctl(nv9x_glide_ctx_t *ctx, uint32_t opcode,
                                const void *data, uint32_t data_bytes)
{
    nv9x_glide_req_t req;
    nv9x_glide_req_t rsp;
    uint32_t bytes_ret = 0u;

    if (ctx == NULL || ctx->ioctl_fn == NULL) {
        return 0;
    }
    memset(&req, 0, sizeof(req));
    memset(&rsp, 0, sizeof(rsp));
    req.data_user_ptr = (uint64_t)(uintptr_t)data;
    req.version = ctx->glide_version;
    req.opcode = opcode;
    req.chan_handle = ctx->chan_handle;
    req.data_bytes = data_bytes;
    return ctx->ioctl_fn(ctx->ioctl_ctx, NV9X_IOCTL_GLIDE_DISPATCH,
                         &req, (uint32_t)sizeof(req),
                         &rsp, (uint32_t)sizeof(rsp), &bytes_ret);
}

static void glide_free_lfb_bufs(nv9x_glide_ctx_t *ctx)
{
    uint32_t i;

    if (ctx->lfb_owns_buf != 0u) {
        for (i = 0u; i < 3u; ++i) {
            if (ctx->lfb_buf[i] != NULL) {
                free(ctx->lfb_buf[i]);
            }
        }
    }
    for (i = 0u; i < 3u; ++i) {
        ctx->lfb_buf[i] = NULL;
    }
    ctx->lfb_owns_buf = 0u;
    ctx->lfb_buf_bytes = 0u;
}

static int glide_alloc_lfb_bufs(nv9x_glide_ctx_t *ctx, uint32_t w, uint32_t h)
{
    uint32_t pixels;
    uint32_t bytes_per_buf;
    uint32_t aligned_bytes;
    uint32_t i;

    if (w == 0u || h == 0u || w > 4096u || h > 4096u) {
        return -EINVAL;
    }
    pixels = w * h;
    if (pixels > (0x7FFFFFFFu / 2u)) {
        return -EINVAL;
    }
    bytes_per_buf = pixels * 2u; /* RGB565 / ARGB1555 / Z16 */
    aligned_bytes = (bytes_per_buf + 63u) & ~63u;

    glide_free_lfb_bufs(ctx);

    if (ctx->bar1_dos_ptr != NULL &&
        ctx->bar1_dos_size >= (aligned_bytes * 3u)) {
        ctx->lfb_buf[0] = ctx->bar1_dos_ptr;
        ctx->lfb_buf[1] = ctx->bar1_dos_ptr + aligned_bytes;
        ctx->lfb_buf[2] = ctx->bar1_dos_ptr + (aligned_bytes * 2u);
        ctx->lfb_owns_buf = 0u;
        ctx->lfb_buf_bytes = bytes_per_buf;
        return 0;
    }

    for (i = 0u; i < 3u; ++i) {
        ctx->lfb_buf[i] = (uint8_t *)calloc(1u, bytes_per_buf);
        if (ctx->lfb_buf[i] == NULL) {
            ctx->lfb_owns_buf = 1u;
            glide_free_lfb_bufs(ctx);
            return -ENOMEM;
        }
    }
    ctx->lfb_owns_buf = 1u;
    ctx->lfb_buf_bytes = bytes_per_buf;
    return 0;
}

static uint32_t glide_tex_bpp(GrTextureFormat_t fmt)
{
    switch (fmt) {
    case GR_TEXFMT_RGB_332:
    case GR_TEXFMT_YIQ_422:
    case GR_TEXFMT_ALPHA_8:
    case GR_TEXFMT_INTENSITY_8:
    case GR_TEXFMT_ALPHA_INTENSITY_44:
    case GR_TEXFMT_P_8:
        return 1u;
    case GR_TEXFMT_ARGB_8332:
    case GR_TEXFMT_AYIQ_8422:
    case GR_TEXFMT_RGB_565:
    case GR_TEXFMT_ARGB_1555:
    case GR_TEXFMT_ARGB_4444:
    case GR_TEXFMT_ALPHA_INTENSITY_88:
    case GR_TEXFMT_AP_88:
        return 2u;
    default:
        return 0u;
    }
}

static uint32_t glide_lod_dim(GrLOD_t lod)
{
    if (lod < GR_LOD_256 || lod > GR_LOD_1) {
        return 0u;
    }
    return (uint32_t)(256u >> (uint32_t)lod);
}

typedef int (*glide_fetch_vert_fn)(const void *user_ctx, uint32_t idx,
                                   GrVertex *out_vert);

static int glide_fetch_array_vert(const void *user_ctx, uint32_t idx,
                                  GrVertex *out_vert)
{
    const GrVertex *verts = (const GrVertex *)user_ctx;
    *out_vert = verts[idx];
    return 0;
}

static uint32_t glide_dwords_per_vert(const nv9x_glide_ctx_t *ctx)
{
    /* XY(3) + ZW(3) + RGBA(5) + UV0(3) = 14; + UV1(3) = 17 for Dual-TMU. */
    return 14u + ((ctx->tmu_count >= 2u) ? 3u : 0u);
}

static int glide_emit_one_vertex(nv9x_glide_ctx_t *ctx, const GrVertex *v)
{
    uint32_t xy[2];
    uint32_t zw[2];
    uint32_t rgba[4];
    uint32_t uv[2];

    xy[0] = glide_f32_to_u32(v->x);
    xy[1] = glide_f32_to_u32(v->y);
    zw[0] = glide_f32_to_u32(v->z);
    zw[1] = glide_f32_to_u32(v->oow);
    rgba[0] = glide_f32_to_u32(v->r);
    rgba[1] = glide_f32_to_u32(v->g);
    rgba[2] = glide_f32_to_u32(v->b);
    rgba[3] = glide_f32_to_u32(v->a);

    if (nv9x_pb_emit(&ctx->pb, NV9X_SUBC_3D,
                     NV9X_GLIDE_METH_VERTEX_XY, 2u, xy) != 0) {
        return -1;
    }
    if (nv9x_pb_emit(&ctx->pb, NV9X_SUBC_3D,
                     NV9X_GLIDE_METH_VERTEX_ZW, 2u, zw) != 0) {
        return -1;
    }
    if (nv9x_pb_emit(&ctx->pb, NV9X_SUBC_3D,
                     NV9X_GLIDE_METH_VERTEX_RGBA, 4u, rgba) != 0) {
        return -1;
    }
    uv[0] = glide_f32_to_u32(v->tmuvtx[0].sow);
    uv[1] = glide_f32_to_u32(v->tmuvtx[0].tow);
    if (nv9x_pb_emit(&ctx->pb, NV9X_SUBC_3D,
                     NV9X_GLIDE_METH_VERTEX_UV0, 2u, uv) != 0) {
        return -1;
    }
    if (ctx->tmu_count >= 2u) {
        uv[0] = glide_f32_to_u32(v->tmuvtx[1].sow);
        uv[1] = glide_f32_to_u32(v->tmuvtx[1].tow);
        if (nv9x_pb_emit(&ctx->pb, NV9X_SUBC_3D,
                         NV9X_GLIDE_METH_VERTEX_UV1, 2u, uv) != 0) {
            return -1;
        }
    }
    return 0;
}

static int glide_emit_draw_chunk(nv9x_glide_ctx_t *ctx,
                                 const nv9x_shader_bin_t *cached,
                                 uint64_t hash,
                                 uint32_t prim_mode,
                                 uint32_t anchor_idx,
                                 int has_anchor,
                                 uint32_t start_idx,
                                 uint32_t seq_count,
                                 glide_fetch_vert_fn fetch_fn,
                                 const void *fetch_ctx)
{
    uint32_t dpv = glide_dwords_per_vert(ctx);
    uint32_t total_verts;
    uint32_t max_verts;
    uint32_t need;
    uint32_t pb_start;
    uint32_t i;
    GrVertex v;

    if (dpv == 0u || NV9X_GLIDE_PB_CAP_DWORDS <= 16u) {
        return -1;
    }
    max_verts = (NV9X_GLIDE_PB_CAP_DWORDS - 16u) / dpv;
    total_verts = seq_count + (has_anchor ? 1u : 0u);
    if (total_verts == 0u || total_verts > max_verts) {
        return -1;
    }
    if (total_verts > ((0xFFFFFFFFu - 16u) / dpv)) {
        return -1;
    }

    need = 16u + total_verts * dpv;
    glide_pb_ensure(ctx, need);
    pb_start = ctx->pb.count_dwords;

    if (ctx->shader_bind_count == 0u || hash != ctx->last_shader_hash ||
        ctx->pb.count_dwords == 0u) {
        uint32_t bind_words[4];
        bind_words[0] = (uint32_t)(hash & 0xFFFFFFFFu);
        bind_words[1] = (uint32_t)((hash >> 32) & 0xFFFFFFFFu);
        bind_words[2] = cached->insn_count;
        bind_words[3] = ((uint32_t)cached->num_gprs << 8) |
                        (uint32_t)cached->num_textures;
        if (nv9x_pb_emit(&ctx->pb, NV9X_SUBC_3D,
                         NV9X_GLIDE_METH_BIND_SHADER, 4u, bind_words) != 0) {
            return -1;
        }
        ctx->last_shader_hash = hash;
        ctx->last_shader_insn_count = cached->insn_count;
        ctx->last_shader_num_textures = cached->num_textures;
        ctx->shader_bind_count += 1u;
    }

    if (nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D,
                       NV9X_GLIDE_METH_BEGIN_DRAW, prim_mode) != 0) {
        return -1;
    }

    if (has_anchor) {
        if (fetch_fn(fetch_ctx, anchor_idx, &v) != 0) {
            return -1;
        }
        if (glide_emit_one_vertex(ctx, &v) != 0) {
            return -1;
        }
    }

    for (i = 0u; i < seq_count; ++i) {
        if (fetch_fn(fetch_ctx, start_idx + i, &v) != 0) {
            return -1;
        }
        if (glide_emit_one_vertex(ctx, &v) != 0) {
            return -1;
        }
    }

    if (nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D,
                       NV9X_GLIDE_METH_END_DRAW, total_verts) != 0) {
        return -1;
    }
    ctx->draw_count += 1u;

    (void)glide_dispatch_ioctl(ctx, NV9X_GLIDE_OP_DRAW,
                               ctx->pb_buf + pb_start,
                               (ctx->pb.count_dwords - pb_start) * 4u);
    return 0;
}

static void glide_emit_indexed_draw(nv9x_glide_ctx_t *ctx,
                                    uint32_t prim_mode,
                                    uint32_t vert_count,
                                    glide_fetch_vert_fn fetch_fn,
                                    const void *fetch_ctx)
{
    nv9x_glide_comb_key_t eff_key;
    uint64_t hash;
    const nv9x_shader_bin_t *cached;
    nv9x_shader_bin_t compiled;
    uint32_t dpv;
    uint32_t max_verts;
    uint32_t store_n;
    uint32_t i;
    uint32_t pos;

    if (ctx == NULL || fetch_fn == NULL || vert_count == 0u) {
        return;
    }

    eff_key = ctx->combine_key;
    eff_key.tmu_count = ctx->tmu_count;
    if (ctx->tmu_count < 2u) {
        memset(&eff_key.tmu1, 0, sizeof(eff_key.tmu1));
    }
    eff_key.fog_enable = (ctx->fog_mode != GR_FOG_DISABLE) ? 1u : 0u;
    eff_key.chroma_key_enable = (ctx->chromakey_enable != FXFALSE) ? 1u : 0u;
    eff_key.alpha_test_enable = (ctx->alpha_test_func != GR_CMP_ALWAYS) ? 1u : 0u;

    hash = sm8x_hash_bytes(&eff_key, sizeof(eff_key));
    cached = sm8x_cache_lookup_or_insert(&ctx->shader_cache, hash, NULL);
    if (cached == NULL) {
        memset(&compiled, 0, sizeof(compiled));
        if (sm8x_compile_glide_combine(&eff_key, ctx->sm_arch, &compiled) != 0) {
            return;
        }
        cached = sm8x_cache_lookup_or_insert(&ctx->shader_cache, hash, &compiled);
        /* Cache owns a deep copy; always free compiler output buffer. */
        sm8x_bin_free(&compiled);
        if (cached == NULL) {
            return;
        }
    }

    /* Record up to NV9X_GLIDE_MAX_TRACKED_VERTS for inspection/diagnostics. */
    store_n = (vert_count < NV9X_GLIDE_MAX_TRACKED_VERTS)
                  ? vert_count
                  : NV9X_GLIDE_MAX_TRACKED_VERTS;
    ctx->last_vert_count = store_n;
    for (i = 0u; i < store_n; ++i) {
        if (fetch_fn(fetch_ctx, i, &ctx->last_verts[i]) != 0) {
            ctx->last_vert_count = i;
            return;
        }
    }

    dpv = glide_dwords_per_vert(ctx);
    max_verts = (NV9X_GLIDE_PB_CAP_DWORDS - 16u) / dpv;
    if (max_verts < 4u) {
        return;
    }

    if (vert_count <= max_verts) {
        (void)glide_emit_draw_chunk(ctx, cached, hash, prim_mode,
                                    0u, 0, 0u, vert_count,
                                    fetch_fn, fetch_ctx);
        return;
    }

    /* Chunk large vertex streams while preserving primitive connectivity. */
    pos = 0u;
    while (pos < vert_count) {
        uint32_t rem = vert_count - pos;
        uint32_t chunk;
        int has_anchor = 0;

        if (prim_mode == GR_TRIANGLES) {
            uint32_t limit = max_verts - (max_verts % 3u);
            chunk = (rem > limit) ? limit : rem;
            if (glide_emit_draw_chunk(ctx, cached, hash, prim_mode,
                                      0u, 0, pos, chunk,
                                      fetch_fn, fetch_ctx) != 0) {
                return;
            }
            pos += chunk;
        } else if (prim_mode == GR_LINES) {
            uint32_t limit = max_verts & ~1u;
            chunk = (rem > limit) ? limit : rem;
            if (glide_emit_draw_chunk(ctx, cached, hash, prim_mode,
                                      0u, 0, pos, chunk,
                                      fetch_fn, fetch_ctx) != 0) {
                return;
            }
            pos += chunk;
        } else if (prim_mode == GR_TRIANGLE_STRIP) {
            /* Keep chunk even so repeating [end-2, end-1] preserves winding. */
            uint32_t limit = max_verts & ~1u;
            chunk = (rem > limit) ? limit : rem;
            if (glide_emit_draw_chunk(ctx, cached, hash, prim_mode,
                                      0u, 0, pos, chunk,
                                      fetch_fn, fetch_ctx) != 0) {
                return;
            }
            if (pos + chunk >= vert_count || chunk < 2u) {
                break;
            }
            pos += (chunk - 2u);
        } else if (prim_mode == GR_LINE_STRIP) {
            chunk = (rem > max_verts) ? max_verts : rem;
            if (glide_emit_draw_chunk(ctx, cached, hash, prim_mode,
                                      0u, 0, pos, chunk,
                                      fetch_fn, fetch_ctx) != 0) {
                return;
            }
            if (pos + chunk >= vert_count || chunk < 1u) {
                break;
            }
            pos += (chunk - 1u);
        } else if (prim_mode == GR_TRIANGLE_FAN || prim_mode == GR_POLYGON) {
            uint32_t limit;
            if (pos > 0u) {
                has_anchor = 1;
                limit = max_verts - 1u;
            } else {
                limit = max_verts;
            }
            chunk = (rem > limit) ? limit : rem;
            if (glide_emit_draw_chunk(ctx, cached, hash, prim_mode,
                                      0u, has_anchor, pos, chunk,
                                      fetch_fn, fetch_ctx) != 0) {
                return;
            }
            if (pos + chunk >= vert_count || chunk < 1u) {
                break;
            }
            pos += (chunk - 1u);
        } else {
            /* GR_POINTS or standalone primitives. */
            chunk = (rem > max_verts) ? max_verts : rem;
            if (glide_emit_draw_chunk(ctx, cached, hash, prim_mode,
                                      0u, 0, pos, chunk,
                                      fetch_fn, fetch_ctx) != 0) {
                return;
            }
            pos += chunk;
        }
    }
}

static void glide_emit_shader_and_draw(nv9x_glide_ctx_t *ctx,
                                       uint32_t prim_mode,
                                       const GrVertex *verts,
                                       uint32_t vert_count)
{
    if (verts == NULL) {
        return;
    }
    glide_emit_indexed_draw(ctx, prim_mode, vert_count,
                            glide_fetch_array_vert, verts);
}

/* ------------------------------------------------------------------ */
/* Public lifecycle & configuration                                   */
/* ------------------------------------------------------------------ */

int nv9x_glide_ctx_init(nv9x_glide_ctx_t *ctx, const nv9x_config_t *cfg,
                        uint32_t glide_version, uint8_t sm_arch)
{
    uint32_t cls_3d;
    int rc;

    if (ctx == NULL) {
        return -EINVAL;
    }
    if (sm_arch != NV9X_SM_ARCH_GA102 && sm_arch != NV9X_SM_ARCH_AD10X) {
        return -EINVAL;
    }
    memset(ctx, 0, sizeof(*ctx));
    if (cfg != NULL) {
        ctx->cfg = *cfg;
    } else {
        nv9x_config_init_defaults(&ctx->cfg);
    }
    ctx->glide_version = (glide_version == 3u) ? 3u : 2u;
    ctx->sm_arch = sm_arch;
    ctx->tmu_count = (ctx->cfg.glide_board_type == NV9X_GLIDE_BOARD_VOODOO1)
                         ? 1u
                         : 2u;
    ctx->alpha_test_func = GR_CMP_ALWAYS;
    ctx->fog_mode = GR_FOG_DISABLE;
    ctx->front_idx = 0u;
    ctx->back_idx = 1u;
    ctx->num_col_bufs = 2u;
    ctx->num_aux_bufs = 1u;
    ctx->gamma_milli = ctx->cfg.glide_gamma_milli;
    glide_rebuild_gamma_lut(ctx);

    ctx->combine_key.tmu_count = ctx->tmu_count;
    ctx->combine_key.cc_func = NV9X_GLIDE_FUNC_LOCAL;
    ctx->combine_key.cc_local = NV9X_GLIDE_SRC_ITERATED;
    ctx->combine_key.cc_other = NV9X_GLIDE_SRC_TEXTURE;
    ctx->combine_key.ac_func = NV9X_GLIDE_FUNC_LOCAL;
    ctx->combine_key.ac_local = NV9X_GLIDE_SRC_ITERATED;
    ctx->combine_key.ac_other = NV9X_GLIDE_SRC_TEXTURE;

    rc = sm8x_cache_init(&ctx->shader_cache, NV9X_SHADER_CACHE_MAX_BYTES);
    if (rc != 0) {
        return rc;
    }

    nv9x_pb_init(&ctx->pb, ctx->pb_buf, NV9X_GLIDE_PB_CAP_DWORDS);
    cls_3d = (sm_arch == NV9X_SM_ARCH_AD10X)
                 ? NV9X_CLS_3D_ADA_A
                 : NV9X_CLS_3D_AMPERE_B;
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D,
                         NV9X_GLIDE_METH_SET_OBJECT, cls_3d);

    ctx->initialized = 1u;
    return 0;
}

void nv9x_glide_ctx_destroy(nv9x_glide_ctx_t *ctx)
{
    uint32_t i;

    if (ctx == NULL) {
        return;
    }
    glide_free_lfb_bufs(ctx);
    for (i = 0u; i < NV9X_GLIDE_NUM_TMU_MAX; ++i) {
        if (ctx->tmu_mem[i] != NULL) {
            free(ctx->tmu_mem[i]);
            ctx->tmu_mem[i] = NULL;
        }
    }
    sm8x_cache_destroy(&ctx->shader_cache);
    ctx->initialized = 0u;
    ctx->win_open = 0u;
}

void nv9x_glide_ctx_set_transport(nv9x_glide_ctx_t *ctx,
                                  nv9x_glide_ioctl_fn fn, void *user_ctx)
{
    if (ctx == NULL) {
        return;
    }
    ctx->ioctl_fn = fn;
    ctx->ioctl_ctx = user_ctx;
}

void nv9x_glide_ctx_set_bar1_dos(nv9x_glide_ctx_t *ctx,
                                 uint8_t *ptr, uint32_t size)
{
    if (ctx == NULL) {
        return;
    }
    ctx->bar1_dos_ptr = ptr;
    ctx->bar1_dos_size = size;
}

/* ------------------------------------------------------------------ */
/* Shared Glide 2.x / 3.0 operations                                  */
/* ------------------------------------------------------------------ */

FxBool nv9x_glide_sst_query_hardware(const nv9x_glide_ctx_t *ctx,
                                     GrHwConfiguration *hwconfig)
{
    if (ctx == NULL || hwconfig == NULL) {
        return FXFALSE;
    }
    memset(hwconfig, 0, sizeof(*hwconfig));
    hwconfig->num_sst = 1;
    if (ctx->tmu_count == 1u) {
        hwconfig->SSTs[0].type = GR_SSTTYPE_VOODOO;
        hwconfig->SSTs[0].sstBoard.VoodooConfig.fbRam = (int)NV9X_GLIDE_FB_RAM_MB;
        hwconfig->SSTs[0].sstBoard.VoodooConfig.fbiRev = 1;
        hwconfig->SSTs[0].sstBoard.VoodooConfig.nTexelfx = 1;
        hwconfig->SSTs[0].sstBoard.VoodooConfig.sliDetect = FXFALSE;
        hwconfig->SSTs[0].sstBoard.VoodooConfig.tmuConfig[0].tmuRev = 1;
        hwconfig->SSTs[0].sstBoard.VoodooConfig.tmuConfig[0].tmuRam =
            (int)NV9X_GLIDE_TMU_RAM_MB;
    } else {
        hwconfig->SSTs[0].type = GR_SSTTYPE_VOODOO2;
        hwconfig->SSTs[0].sstBoard.Voodoo2Config.fbRam = (int)NV9X_GLIDE_FB_RAM_MB;
        hwconfig->SSTs[0].sstBoard.Voodoo2Config.fbiRev = 2;
        hwconfig->SSTs[0].sstBoard.Voodoo2Config.nTexelfx = 2;
        hwconfig->SSTs[0].sstBoard.Voodoo2Config.sliDetect = FXFALSE;
        hwconfig->SSTs[0].sstBoard.Voodoo2Config.tmuConfig[0].tmuRev = 1;
        hwconfig->SSTs[0].sstBoard.Voodoo2Config.tmuConfig[0].tmuRam =
            (int)NV9X_GLIDE_TMU_RAM_MB;
        hwconfig->SSTs[0].sstBoard.Voodoo2Config.tmuConfig[1].tmuRev = 1;
        hwconfig->SSTs[0].sstBoard.Voodoo2Config.tmuConfig[1].tmuRam =
            (int)NV9X_GLIDE_TMU_RAM_MB;
    }
    return FXTRUE;
}

GrContext_t nv9x_glide_sst_win_open(nv9x_glide_ctx_t *ctx,
                                    GrScreenResolution_t screen_resolution,
                                    GrScreenRefresh_t refresh_rate,
                                    GrColorFormat_t color_format,
                                    GrOriginLocation_t origin_location,
                                    int nColBuffers, int nAuxBuffers)
{
    uint32_t w = 640u;
    uint32_t h = 480u;

    (void)refresh_rate;
    if (ctx == NULL || ctx->initialized == 0u) {
        return 0u;
    }
    glide_res_to_wh(screen_resolution, &w, &h);
    if (glide_alloc_lfb_bufs(ctx, w, h) != 0) {
        return 0u;
    }
    ctx->width = w;
    ctx->height = h;
    ctx->color_format = color_format;
    ctx->origin = origin_location;
    ctx->front_idx = 0u;
    ctx->back_idx = 1u;
    ctx->num_col_bufs = (nColBuffers > 0) ? (uint32_t)nColBuffers : 2u;
    ctx->num_aux_bufs = (nAuxBuffers >= 0) ? (uint32_t)nAuxBuffers : 1u;
    ctx->win_open = 1u;
    return 1u;
}

FxBool nv9x_glide_sst_win_close(nv9x_glide_ctx_t *ctx)
{
    if (ctx == NULL) {
        return FXFALSE;
    }
    glide_free_lfb_bufs(ctx);
    ctx->win_open = 0u;
    return FXTRUE;
}

void nv9x_glide_buffer_clear(nv9x_glide_ctx_t *ctx, GrColor_t color,
                             GrAlpha_t alpha, FxU16 depth)
{
    uint32_t words[2];
    uint32_t pb_start;

    if (ctx == NULL || ctx->win_open == 0u) {
        return;
    }
    glide_pb_ensure(ctx, 4u);
    pb_start = ctx->pb.count_dwords;
    words[0] = (color & 0x00FFFFFFu) | ((uint32_t)alpha << 24);
    words[1] = (uint32_t)depth;
    (void)nv9x_pb_emit(&ctx->pb, NV9X_SUBC_3D,
                       NV9X_GLIDE_METH_CLEAR, 2u, words);
    ctx->clear_count += 1u;
    (void)glide_dispatch_ioctl(ctx, NV9X_GLIDE_OP_CLEAR,
                               ctx->pb_buf + pb_start,
                               (ctx->pb.count_dwords - pb_start) * 4u);
}

void nv9x_glide_buffer_swap(nv9x_glide_ctx_t *ctx, int swap_interval)
{
    uint32_t tmp;
    uint32_t pb_start;
    uint32_t effective_interval;

    if (ctx == NULL || ctx->win_open == 0u) {
        return;
    }
    if (ctx->cfg.glide_vsync_mode == NV9X_VSYNC_ON) {
        effective_interval = 1u;
    } else if (ctx->cfg.glide_vsync_mode == NV9X_VSYNC_OFF) {
        effective_interval = 0u;
    } else {
        effective_interval = (swap_interval > 0) ? (uint32_t)swap_interval : 0u;
    }
    tmp = ctx->front_idx;
    ctx->front_idx = ctx->back_idx;
    ctx->back_idx = tmp;

    glide_pb_ensure(ctx, 4u);
    pb_start = ctx->pb.count_dwords;
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D,
                         NV9X_GLIDE_METH_SWAP, effective_interval);
    ctx->swap_count += 1u;
    (void)glide_dispatch_ioctl(ctx, NV9X_GLIDE_OP_SWAP,
                               ctx->pb_buf + pb_start,
                               (ctx->pb.count_dwords - pb_start) * 4u);
}

void nv9x_glide_color_combine(nv9x_glide_ctx_t *ctx,
                              GrCombineFunction_t function,
                              GrCombineFactor_t factor,
                              GrCombineLocal_t local,
                              GrCombineOther_t other,
                              FxBool invert)
{
    if (ctx == NULL) {
        return;
    }
    ctx->combine_key.cc_func = glide_map_func(function);
    ctx->combine_key.cc_factor = glide_map_factor(factor);
    ctx->combine_key.cc_local = glide_map_local(local);
    ctx->combine_key.cc_other = glide_map_other(other);
    ctx->combine_key.cc_invert = (invert != FXFALSE) ? 1u : 0u;
}

void nv9x_glide_alpha_combine(nv9x_glide_ctx_t *ctx,
                              GrCombineFunction_t function,
                              GrCombineFactor_t factor,
                              GrCombineLocal_t local,
                              GrCombineOther_t other,
                              FxBool invert)
{
    if (ctx == NULL) {
        return;
    }
    ctx->combine_key.ac_func = glide_map_func(function);
    ctx->combine_key.ac_factor = glide_map_factor(factor);
    ctx->combine_key.ac_local = glide_map_local(local);
    ctx->combine_key.ac_other = glide_map_other(other);
    ctx->combine_key.ac_invert = (invert != FXFALSE) ? 1u : 0u;
}

void nv9x_glide_tex_combine(nv9x_glide_ctx_t *ctx, GrChipID_t tmu,
                            GrCombineFunction_t rgb_function,
                            GrCombineFactor_t rgb_factor,
                            GrCombineFunction_t alpha_function,
                            GrCombineFactor_t alpha_factor,
                            FxBool rgb_invert,
                            FxBool alpha_invert,
                            FxBool alpha_local_is_other)
{
    nv9x_glide_tmu_key_t *tk;

    (void)alpha_local_is_other;
    if (ctx == NULL) {
        return;
    }
    if (tmu == GR_TMU1) {
        if (ctx->tmu_count < 2u) {
            return;
        }
        tk = &ctx->combine_key.tmu1;
    } else if (tmu == GR_TMU0) {
        tk = &ctx->combine_key.tmu0;
    } else {
        return;
    }

    tk->enabled = (rgb_function != GR_COMBINE_FUNCTION_ZERO ||
                   alpha_function != GR_COMBINE_FUNCTION_ZERO) ? 1u : 0u;
    tk->rgb_func = glide_map_func(rgb_function);
    tk->rgb_factor = glide_map_factor(rgb_factor);
    tk->alpha_func = glide_map_func(alpha_function);
    tk->alpha_factor = glide_map_factor(alpha_factor);
    tk->rgb_invert = (rgb_invert != FXFALSE) ? 1u : 0u;
    tk->alpha_invert = (alpha_invert != FXFALSE) ? 1u : 0u;
}

void nv9x_glide_fog_mode(nv9x_glide_ctx_t *ctx, GrFogMode_t mode)
{
    if (ctx == NULL) {
        return;
    }
    ctx->fog_mode = mode;
    ctx->combine_key.fog_enable = (mode != GR_FOG_DISABLE) ? 1u : 0u;
}

void nv9x_glide_fog_color_value(nv9x_glide_ctx_t *ctx, GrColor_t fogcolor)
{
    if (ctx == NULL) {
        return;
    }
    ctx->fog_color = fogcolor;
}

void nv9x_glide_fog_table(nv9x_glide_ctx_t *ctx, const GrFog_t *ft)
{
    uint32_t i;
    uint32_t pb_start;

    if (ctx == NULL || ft == NULL) {
        return;
    }
    memcpy(ctx->fog_table, ft, GR_FOG_TABLE_SIZE);
    glide_pb_ensure(ctx, 2u * (GR_FOG_TABLE_SIZE / 4u));
    pb_start = ctx->pb.count_dwords;
    for (i = 0u; i < GR_FOG_TABLE_SIZE; i += 4u) {
        uint32_t packed = (uint32_t)ft[i] |
                          ((uint32_t)ft[i + 1u] << 8) |
                          ((uint32_t)ft[i + 2u] << 16) |
                          ((uint32_t)ft[i + 3u] << 24);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D,
                             NV9X_GLIDE_METH_FOG_TABLE, packed);
    }
    (void)glide_dispatch_ioctl(ctx, NV9X_GLIDE_OP_FOG_TABLE,
                               ctx->pb_buf + pb_start,
                               (ctx->pb.count_dwords - pb_start) * 4u);
}

void nv9x_glide_chromakey_mode(nv9x_glide_ctx_t *ctx, FxBool mode)
{
    if (ctx == NULL) {
        return;
    }
    ctx->chromakey_enable = (mode != FXFALSE) ? FXTRUE : FXFALSE;
    ctx->combine_key.chroma_key_enable = (mode != FXFALSE) ? 1u : 0u;
}

void nv9x_glide_chromakey_value(nv9x_glide_ctx_t *ctx, GrColor_t value)
{
    if (ctx == NULL) {
        return;
    }
    ctx->chromakey_value = value;
}

void nv9x_glide_alpha_test_function(nv9x_glide_ctx_t *ctx, GrCmpFnc_t function)
{
    if (ctx == NULL) {
        return;
    }
    ctx->alpha_test_func = function;
    ctx->combine_key.alpha_test_enable = (function != GR_CMP_ALWAYS) ? 1u : 0u;
}

void nv9x_glide_alpha_test_reference_value(nv9x_glide_ctx_t *ctx, GrAlpha_t value)
{
    if (ctx == NULL) {
        return;
    }
    ctx->alpha_test_ref = value;
}

void nv9x_glide_gamma_correction_value(nv9x_glide_ctx_t *ctx, float value)
{
    uint32_t milli;

    if (ctx == NULL || !glide_f32_is_finite(value)) {
        return;
    }
    if (value < 1.0f) {
        value = 1.0f;
    } else if (value > 2.0f) {
        value = 2.0f;
    }
    milli = (uint32_t)(value * 1000.0f + 0.5f);
    ctx->gamma_milli = milli;
    ctx->cfg.glide_gamma_milli = milli;
    glide_rebuild_gamma_lut(ctx);
}

/* ------------------------------------------------------------------ */
/* Texture memory, P_8 palette, and NCC YIQ/AYIQ decode               */
/* ------------------------------------------------------------------ */

FxU32 nv9x_glide_tex_calc_mem_required(GrLOD_t small_lod, GrLOD_t large_lod,
                                       GrAspectRatio_t aspect,
                                       GrTextureFormat_t fmt)
{
    uint32_t bpp = glide_tex_bpp(fmt);
    uint32_t total = 0u;
    GrLOD_t lod;

    if (bpp == 0u || large_lod < GR_LOD_256 || small_lod > GR_LOD_1 ||
        small_lod < large_lod || aspect < GR_ASPECT_8x1 || aspect > GR_ASPECT_1x8) {
        return 0u;
    }
    for (lod = large_lod; lod <= small_lod; ++lod) {
        uint32_t d = glide_lod_dim(lod);
        uint32_t w = d;
        uint32_t h = d;
        if (aspect < GR_ASPECT_1x1) {
            uint32_t sh = (uint32_t)(GR_ASPECT_1x1 - aspect);
            h = (d >> sh);
            if (h == 0u) {
                h = 1u;
            }
        } else if (aspect > GR_ASPECT_1x1) {
            uint32_t sh = (uint32_t)(aspect - GR_ASPECT_1x1);
            w = (d >> sh);
            if (w == 0u) {
                w = 1u;
            }
        }
        total += w * h * bpp;
    }
    return total;
}

void nv9x_glide_tex_download_mipmap(nv9x_glide_ctx_t *ctx, GrChipID_t tmu,
                                    FxU32 start_address,
                                    FxU32 even_odd, GrTexInfo *info)
{
    uint32_t bytes;

    (void)even_odd;
    if (ctx == NULL || info == NULL || info->data == NULL) {
        return;
    }
    if (tmu < 0 || (uint32_t)tmu >= ctx->tmu_count) {
        return;
    }
    bytes = nv9x_glide_tex_calc_mem_required(info->smallLod, info->largeLod,
                                             info->aspectRatio, info->format);
    if (bytes == 0u || start_address >= NV9X_GLIDE_TMU_RAM_BYTES ||
        bytes > (NV9X_GLIDE_TMU_RAM_BYTES - start_address)) {
        return;
    }
    if (ctx->tmu_mem[tmu] == NULL) {
        ctx->tmu_mem[tmu] = (uint8_t *)calloc(1u, NV9X_GLIDE_TMU_RAM_BYTES);
        if (ctx->tmu_mem[tmu] == NULL) {
            return;
        }
    }
    memcpy(ctx->tmu_mem[tmu] + start_address, info->data, bytes);
}

void nv9x_glide_tex_download_table(nv9x_glide_ctx_t *ctx, GrChipID_t tmu,
                                   GrTexTable_t type, const void *data)
{
    uint32_t pb_start;

    if (ctx == NULL || data == NULL) {
        return;
    }
    if (tmu < 0 || (uint32_t)tmu >= ctx->tmu_count) {
        return;
    }
    glide_pb_ensure(ctx, 4u);
    pb_start = ctx->pb.count_dwords;

    if (type == GR_TEXTABLE_PALETTE) {
        memcpy(&ctx->palette, data, sizeof(ctx->palette));
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D,
                             NV9X_GLIDE_METH_PALETTE,
                             ((uint32_t)tmu << 16) | 256u);
    } else if (type == GR_TEXTABLE_NCC0) {
        memcpy(&ctx->ncc[0], data, sizeof(ctx->ncc[0]));
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D,
                             NV9X_GLIDE_METH_PALETTE,
                             ((uint32_t)tmu << 16) | 0x1000u);
    } else if (type == GR_TEXTABLE_NCC1) {
        memcpy(&ctx->ncc[1], data, sizeof(ctx->ncc[1]));
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D,
                             NV9X_GLIDE_METH_PALETTE,
                             ((uint32_t)tmu << 16) | 0x1001u);
    } else {
        return;
    }
    (void)glide_dispatch_ioctl(ctx, NV9X_GLIDE_OP_TEX_TABLE,
                               ctx->pb_buf + pb_start,
                               (ctx->pb.count_dwords - pb_start) * 4u);
}

void nv9x_glide_tex_source(nv9x_glide_ctx_t *ctx, GrChipID_t tmu,
                           FxU32 start_address, FxU32 even_odd,
                           GrTexInfo *info)
{
    (void)even_odd;
    if (ctx == NULL || info == NULL) {
        return;
    }
    if (tmu < 0 || (uint32_t)tmu >= ctx->tmu_count) {
        return;
    }
    if (start_address >= NV9X_GLIDE_TMU_RAM_BYTES) {
        return;
    }
    ctx->tmu_bound_addr[tmu] = start_address;
    ctx->tmu_bound_info[tmu] = *info;
}

int nv9x_glide_decode_p8_to_argb8888(const nv9x_glide_ctx_t *ctx,
                                      const uint8_t *src, uint32_t count,
                                      uint32_t *dst_argb)
{
    uint32_t i;

    if (ctx == NULL || src == NULL || dst_argb == NULL) {
        return -EINVAL;
    }
    for (i = 0u; i < count; ++i) {
        dst_argb[i] = ctx->palette.data[src[i]];
    }
    return 0;
}

static uint32_t glide_ncc_decode_pixel(const GuNccTable *ncc,
                                       uint8_t alpha, uint8_t yiq8)
{
    uint32_t y_idx = (uint32_t)(yiq8 >> 4) & 0x0Fu;
    uint32_t i_idx = (uint32_t)(yiq8 >> 2) & 0x03u;
    uint32_t q_idx = (uint32_t)yiq8 & 0x03u;
    int32_t base_y = (int32_t)ncc->yRGB[y_idx];
    uint8_t r = glide_clamp_u8(base_y + (int32_t)ncc->iRGB[i_idx][0] +
                               (int32_t)ncc->qRGB[q_idx][0]);
    uint8_t g = glide_clamp_u8(base_y + (int32_t)ncc->iRGB[i_idx][1] +
                               (int32_t)ncc->qRGB[q_idx][1]);
    uint8_t b = glide_clamp_u8(base_y + (int32_t)ncc->iRGB[i_idx][2] +
                               (int32_t)ncc->qRGB[q_idx][2]);

    return ((uint32_t)alpha << 24) |
           ((uint32_t)r << 16) |
           ((uint32_t)g << 8) |
           (uint32_t)b;
}

int nv9x_glide_decode_yiq422_to_argb8888(const nv9x_glide_ctx_t *ctx,
                                          uint32_t ncc_idx,
                                          const uint8_t *src, uint32_t count,
                                          uint32_t *dst_argb)
{
    uint32_t i;

    if (ctx == NULL || src == NULL || dst_argb == NULL || ncc_idx >= 2u) {
        return -EINVAL;
    }
    for (i = 0u; i < count; ++i) {
        dst_argb[i] = glide_ncc_decode_pixel(&ctx->ncc[ncc_idx], 0xFFu, src[i]);
    }
    return 0;
}

int nv9x_glide_decode_ayiq8422_to_argb8888(const nv9x_glide_ctx_t *ctx,
                                            uint32_t ncc_idx,
                                            const uint16_t *src, uint32_t count,
                                            uint32_t *dst_argb)
{
    uint32_t i;

    if (ctx == NULL || src == NULL || dst_argb == NULL || ncc_idx >= 2u) {
        return -EINVAL;
    }
    for (i = 0u; i < count; ++i) {
        uint8_t a = (uint8_t)((src[i] >> 8) & 0xFFu);
        uint8_t yiq = (uint8_t)(src[i] & 0xFFu);
        dst_argb[i] = glide_ncc_decode_pixel(&ctx->ncc[ncc_idx], a, yiq);
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* BAR1 LFB staging lock / unlock (bit-exact RGB565, ARGB1555, Z16)   */
/* ------------------------------------------------------------------ */

static int glide_lfb_slot(const nv9x_glide_ctx_t *ctx, GrBuffer_t buffer)
{
    switch (buffer) {
    case GR_BUFFER_FRONTBUFFER:
        return (int)ctx->front_idx;
    case GR_BUFFER_BACKBUFFER:
    case GR_BUFFER_TRIPLEBUFFER:
        return (int)ctx->back_idx;
    case GR_BUFFER_AUXBUFFER:
    case GR_BUFFER_DEPTHBUFFER:
    case GR_BUFFER_ALPHABUFFER:
        return 2;
    default:
        return -1;
    }
}

FxBool nv9x_glide_lfb_lock(nv9x_glide_ctx_t *ctx, GrLock_t type,
                           GrBuffer_t buffer, GrLfbWriteMode_t write_mode,
                           GrOriginLocation_t origin, FxBool pixel_pipeline,
                           GrLfbInfo_t *info)
{
    int slot;
    int is_write;

    (void)pixel_pipeline;
    if (ctx == NULL || ctx->win_open == 0u || info == NULL) {
        return FXFALSE;
    }
    if (info->size < (int)sizeof(GrLfbInfo_t)) {
        return FXFALSE;
    }
    if (buffer < 0 || (uint32_t)buffer >= NV9X_GLIDE_NUM_BUFFERS) {
        return FXFALSE;
    }
    slot = glide_lfb_slot(ctx, buffer);
    if (slot < 0 || ctx->lfb_buf[slot] == NULL) {
        return FXFALSE;
    }
    /* Bit-exact 16-bit staging modes supported across BAR1. */
    if (write_mode != GR_LFBWRITEMODE_565 &&
        write_mode != GR_LFBWRITEMODE_555 &&
        write_mode != GR_LFBWRITEMODE_1555 &&
        write_mode != GR_LFBWRITEMODE_ZA16 &&
        write_mode != GR_LFBWRITEMODE_ANY) {
        return FXFALSE;
    }

    is_write = ((type & GR_LFB_WRITE_ONLY) != 0);
    if (is_write) {
        if (ctx->lfb_locked_w[buffer] != 0u) {
            return FXFALSE;
        }
        ctx->lfb_locked_w[buffer] = 1u;
    } else {
        if (ctx->lfb_locked_r[buffer] != 0u) {
            return FXFALSE;
        }
        ctx->lfb_locked_r[buffer] = 1u;
    }
    ctx->lfb_mode[buffer] = write_mode;

    info->lfbPtr = ctx->lfb_buf[slot];
    info->strideInBytes = ctx->width * 2u;
    info->writeMode = write_mode;
    info->origin = origin;
    return FXTRUE;
}

FxBool nv9x_glide_lfb_unlock(nv9x_glide_ctx_t *ctx, GrLock_t type,
                             GrBuffer_t buffer)
{
    int is_write;
    uint32_t pb_start;
    uint32_t sync_words[2];

    if (ctx == NULL || ctx->win_open == 0u) {
        return FXFALSE;
    }
    if (buffer < 0 || (uint32_t)buffer >= NV9X_GLIDE_NUM_BUFFERS) {
        return FXFALSE;
    }
    is_write = ((type & GR_LFB_WRITE_ONLY) != 0);
    if (is_write) {
        if (ctx->lfb_locked_w[buffer] == 0u) {
            return FXFALSE;
        }
        ctx->lfb_locked_w[buffer] = 0u;
        glide_pb_ensure(ctx, 4u);
        pb_start = ctx->pb.count_dwords;
        sync_words[0] = (uint32_t)buffer;
        sync_words[1] = ctx->lfb_buf_bytes |
                        ((ctx->cfg.glide_lfb_mode != 0u) ? 0x80000000u : 0u);
        (void)nv9x_pb_emit(&ctx->pb, NV9X_SUBC_3D,
                           NV9X_GLIDE_METH_LFB_SYNC, 2u, sync_words);
        ctx->lfb_sync_count += 1u;
        (void)glide_dispatch_ioctl(ctx, NV9X_GLIDE_OP_LFB_SYNC,
                                   ctx->pb_buf + pb_start,
                                   (ctx->pb.count_dwords - pb_start) * 4u);
    } else {
        if (ctx->lfb_locked_r[buffer] == 0u) {
            return FXFALSE;
        }
        ctx->lfb_locked_r[buffer] = 0u;
    }
    return FXTRUE;
}

/* ------------------------------------------------------------------ */
/* Glide 2.x draw entry (selective snap bias + +0.5f shift)           */
/* ------------------------------------------------------------------ */

void nv9x_glide_draw_triangle(nv9x_glide_ctx_t *ctx,
                              const GrVertex *a,
                              const GrVertex *b,
                              const GrVertex *c)
{
    GrVertex tv[3];

    if (ctx == NULL || ctx->win_open == 0u ||
        a == NULL || b == NULL || c == NULL) {
        return;
    }
    tv[0] = *a;
    tv[1] = *b;
    tv[2] = *c;
    nv9x_glide2x_transform_xy(&ctx->cfg, a->x, a->y, &tv[0].x, &tv[0].y);
    nv9x_glide2x_transform_xy(&ctx->cfg, b->x, b->y, &tv[1].x, &tv[1].y);
    nv9x_glide2x_transform_xy(&ctx->cfg, c->x, c->y, &tv[2].x, &tv[2].y);
    glide_emit_shader_and_draw(ctx, GR_TRIANGLES, tv, 3u);
}

/* ------------------------------------------------------------------ */
/* Glide 3.0 vertex layout, native float guard-band draw, and queries */
/* ------------------------------------------------------------------ */

void nv9x_glide3_vertex_layout(nv9x_glide_ctx_t *ctx, FxU32 param,
                               FxI32 offset, FxU32 mode)
{
    nv9x_glide3_attr_t *slot = NULL;

    if (ctx == NULL) {
        return;
    }
    if (offset < 0 || offset > NV9X_GLIDE_MAX_VTX_OFFSET) {
        return;
    }
    switch (param) {
    case GR_PARAM_XY:      slot = &ctx->vlayout.xy;      break;
    case GR_PARAM_Z:       slot = &ctx->vlayout.z;       break;
    case GR_PARAM_W:       slot = &ctx->vlayout.w;       break;
    case GR_PARAM_Q:       slot = &ctx->vlayout.q;       break;
    case GR_PARAM_FOG_EXT: slot = &ctx->vlayout.fog_ext; break;
    case GR_PARAM_A:       slot = &ctx->vlayout.a;       break;
    case GR_PARAM_RGB:     slot = &ctx->vlayout.rgb;     break;
    case GR_PARAM_PARGB:   slot = &ctx->vlayout.pargb;   break;
    case GR_PARAM_ST0:     slot = &ctx->vlayout.st0;     break;
    case GR_PARAM_ST1:     slot = &ctx->vlayout.st1;     break;
    case GR_PARAM_Q0:      slot = &ctx->vlayout.q0;      break;
    case GR_PARAM_Q1:      slot = &ctx->vlayout.q1;      break;
    default:
        return;
    }
    slot->mode = (mode != GR_PARAM_DISABLE) ? GR_PARAM_ENABLE : GR_PARAM_DISABLE;
    slot->offset = offset;
}

static uint32_t glide3_min_stride(const nv9x_glide3_layout_t *l)
{
    uint32_t req = 0u;
    uint32_t end;

    if (l->xy.mode != 0u) {
        end = (uint32_t)l->xy.offset + 8u;
        if (end > req) { req = end; }
    }
    if (l->z.mode != 0u) {
        end = (uint32_t)l->z.offset + 4u;
        if (end > req) { req = end; }
    }
    if (l->w.mode != 0u) {
        end = (uint32_t)l->w.offset + 4u;
        if (end > req) { req = end; }
    }
    if (l->q.mode != 0u) {
        end = (uint32_t)l->q.offset + 4u;
        if (end > req) { req = end; }
    }
    if (l->pargb.mode != 0u) {
        end = (uint32_t)l->pargb.offset + 4u;
        if (end > req) { req = end; }
    }
    if (l->rgb.mode != 0u) {
        end = (uint32_t)l->rgb.offset + 12u;
        if (end > req) { req = end; }
    }
    if (l->a.mode != 0u) {
        end = (uint32_t)l->a.offset + 4u;
        if (end > req) { req = end; }
    }
    if (l->st0.mode != 0u) {
        end = (uint32_t)l->st0.offset + 8u;
        if (end > req) { req = end; }
    }
    if (l->st1.mode != 0u) {
        end = (uint32_t)l->st1.offset + 8u;
        if (end > req) { req = end; }
    }
    return req;
}

/* Glide 3.0 extracts float guard-band coordinates directly (NO bias stripping). */
static void glide3_unpack_vertex(const nv9x_glide3_layout_t *l,
                                 const uint8_t *raw, GrVertex *out)
{
    memset(out, 0, sizeof(*out));
    out->oow = 1.0f;
    if (l->xy.mode != 0u) {
        memcpy(&out->x, raw + l->xy.offset, sizeof(float));
        memcpy(&out->y, raw + l->xy.offset + 4, sizeof(float));
    }
    if (l->z.mode != 0u) {
        memcpy(&out->z, raw + l->z.offset, sizeof(float));
    }
    if (l->w.mode != 0u) {
        memcpy(&out->oow, raw + l->w.offset, sizeof(float));
    } else if (l->q.mode != 0u) {
        memcpy(&out->oow, raw + l->q.offset, sizeof(float));
    }
    if (l->pargb.mode != 0u) {
        uint32_t c = 0u;
        memcpy(&c, raw + l->pargb.offset, sizeof(uint32_t));
        out->a = (float)((c >> 24) & 0xFFu);
        out->r = (float)((c >> 16) & 0xFFu);
        out->g = (float)((c >> 8) & 0xFFu);
        out->b = (float)(c & 0xFFu);
    } else {
        if (l->rgb.mode != 0u) {
            memcpy(&out->r, raw + l->rgb.offset, sizeof(float));
            memcpy(&out->g, raw + l->rgb.offset + 4, sizeof(float));
            memcpy(&out->b, raw + l->rgb.offset + 8, sizeof(float));
        }
        if (l->a.mode != 0u) {
            memcpy(&out->a, raw + l->a.offset, sizeof(float));
        }
    }
    if (l->st0.mode != 0u) {
        memcpy(&out->tmuvtx[0].sow, raw + l->st0.offset, sizeof(float));
        memcpy(&out->tmuvtx[0].tow, raw + l->st0.offset + 4, sizeof(float));
        out->tmuvtx[0].oow = out->oow;
    }
    if (l->st1.mode != 0u) {
        memcpy(&out->tmuvtx[1].sow, raw + l->st1.offset, sizeof(float));
        memcpy(&out->tmuvtx[1].tow, raw + l->st1.offset + 4, sizeof(float));
        out->tmuvtx[1].oow = out->oow;
    }
}

typedef struct glide3_ptr_fetch {
    const nv9x_glide3_layout_t *layout;
    void *const                *ptrs;
} glide3_ptr_fetch_t;

typedef struct glide3_contig_fetch {
    const nv9x_glide3_layout_t *layout;
    const uint8_t              *base;
    FxU32                       stride;
} glide3_contig_fetch_t;

static int glide_fetch_g3_ptr_vert(const void *user_ctx, uint32_t idx,
                                   GrVertex *out_vert)
{
    const glide3_ptr_fetch_t *f = (const glide3_ptr_fetch_t *)user_ctx;
    if (f->ptrs[idx] == NULL) {
        return -1;
    }
    glide3_unpack_vertex(f->layout, (const uint8_t *)f->ptrs[idx], out_vert);
    return 0;
}

static int glide_fetch_g3_contig_vert(const void *user_ctx, uint32_t idx,
                                      GrVertex *out_vert)
{
    const glide3_contig_fetch_t *f = (const glide3_contig_fetch_t *)user_ctx;
    glide3_unpack_vertex(f->layout,
                         f->base + (size_t)idx * (size_t)f->stride,
                         out_vert);
    return 0;
}

void nv9x_glide3_draw_vertex_array(nv9x_glide_ctx_t *ctx, FxU32 mode,
                                   FxU32 count, void *pointers)
{
    void *const *ptrs = (void *const *)pointers;
    glide3_ptr_fetch_t fetch;
    FxU32 i;

    if (ctx == NULL || ctx->win_open == 0u || ptrs == NULL || count == 0u) {
        return;
    }
    if (ctx->vlayout.xy.mode == 0u) {
        return;
    }
    /* Validate all pointers up front so partial draws cannot emit on NULL. */
    for (i = 0u; i < count; ++i) {
        if (ptrs[i] == NULL) {
            return;
        }
    }
    fetch.layout = &ctx->vlayout;
    fetch.ptrs = ptrs;
    glide_emit_indexed_draw(ctx, mode, count, glide_fetch_g3_ptr_vert, &fetch);
}

void nv9x_glide3_draw_vertex_array_contiguous(nv9x_glide_ctx_t *ctx, FxU32 mode,
                                              FxU32 count, void *vertex,
                                              FxU32 stride)
{
    const uint8_t *base = (const uint8_t *)vertex;
    glide3_contig_fetch_t fetch;
    uint32_t min_stride;
    size_t max_size;

    if (ctx == NULL || ctx->win_open == 0u || base == NULL || count == 0u) {
        return;
    }
    if (ctx->vlayout.xy.mode == 0u) {
        return;
    }
    min_stride = glide3_min_stride(&ctx->vlayout);
    if (stride < min_stride || stride == 0u) {
        return;
    }
    /*
     * Guard offset math against 32-bit wrap and >2 GB spans across both
     * 32-bit Win98/DOS targets and 64-bit host builds.
     */
    max_size = (size_t)0x7FFFFFFFu;
    if ((size_t)min_stride >= max_size ||
        (size_t)(count - 1u) > (max_size - (size_t)min_stride) / (size_t)stride) {
        return;
    }
    fetch.layout = &ctx->vlayout;
    fetch.base = base;
    fetch.stride = stride;
    glide_emit_indexed_draw(ctx, mode, count, glide_fetch_g3_contig_vert, &fetch);
}

FxU32 nv9x_glide3_get(const nv9x_glide_ctx_t *ctx, FxU32 pname,
                      FxU32 plength, FxI32 *params)
{
    if (ctx == NULL || params == NULL || plength < (FxU32)sizeof(FxI32)) {
        return 0u;
    }
    switch (pname) {
    case GR_BITS_DEPTH:
        params[0] = 16;
        return 4u;
    case GR_BITS_RGBA:
        if (plength < 16u) {
            return 0u;
        }
        params[0] = 5;
        params[1] = 6;
        params[2] = 5;
        params[3] = 0;
        return 16u;
    case GR_FOG_TABLE_ENTRIES:
        params[0] = (FxI32)GR_FOG_TABLE_SIZE;
        return 4u;
    case GR_GAMMA_TABLE_ENTRIES:
        params[0] = (FxI32)NV9X_GLIDE_GAMMA_ENTRIES;
        return 4u;
    case GR_GLIDE_STATE_SIZE:
        params[0] = (FxI32)sizeof(nv9x_glide_comb_key_t);
        return 4u;
    case GR_GLIDE_VERTEXLAYOUT_SIZE:
        params[0] = (FxI32)sizeof(nv9x_glide3_layout_t);
        return 4u;
    case GR_MAX_TEXTURE_SIZE:
        params[0] = (FxI32)NV9X_GLIDE_MAX_TEX_DIM;
        return 4u;
    case GR_MAX_TEXTURE_ASPECT_RATIO:
        params[0] = 3; /* 8:1 */
        return 4u;
    case GR_MEMORY_FB:
        params[0] = (FxI32)(NV9X_GLIDE_FB_RAM_MB * 1024u * 1024u);
        return 4u;
    case GR_MEMORY_TMU:
        params[0] = (FxI32)NV9X_GLIDE_TMU_RAM_BYTES;
        return 4u;
    case GR_MEMORY_UMA:
        params[0] = 0;
        return 4u;
    case GR_NUM_BOARDS:
        params[0] = 1;
        return 4u;
    case GR_NUM_FB:
        params[0] = 1;
        return 4u;
    case GR_NUM_TMU:
        params[0] = (FxI32)ctx->tmu_count;
        return 4u;
    case GR_TEXTURE_ALIGN:
        params[0] = 8;
        return 4u;
    case GR_IS_BUSY:
    case GR_PENDING_BUFFERSWAPS:
    case GR_FIFO_FULLNESS:
        params[0] = 0;
        return 4u;
    case GR_REVISION_FB:
        params[0] = (ctx->tmu_count >= 2u) ? 2 : 1;
        return 4u;
    case GR_REVISION_TMU:
        params[0] = 1;
        return 4u;
    case GR_SUPPORTS_PASSTHRU:
        params[0] = 1;
        return 4u;
    default:
        return 0u;
    }
}

const char *nv9x_glide3_get_string(const nv9x_glide_ctx_t *ctx, FxU32 pname)
{
    if (ctx == NULL) {
        return "";
    }
    switch (pname) {
    case GR_VENDOR:
        return "3Dfx Interactive Inc.";
    case GR_HARDWARE:
        return (ctx->tmu_count >= 2u) ? "Voodoo2" : "Voodoo Graphics";
    case GR_RENDERER:
        return "Glide";
    case GR_VERSION:
        return "3.0";
    case GR_EXTENSION:
        return "COMBINER FOGTABLE";
    default:
        return "";
    }
}
