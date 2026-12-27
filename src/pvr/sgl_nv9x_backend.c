/* SPDX-License-Identifier: MIT */
/*
 * PowerVR Series 1 (PCX1/PCX2) NV9X pushbuffer & shader backend.
 *
 * Implements:
 *   - D32FS8 depth format with 0..1 fInvW reversed-Z (GEQUAL, clear 0.0f)
 *   - Strict pass ordering: opaque -> punch-through -> translucent ->
 *     shadow/light volumes (with NO_SORT / MINZ_SORT translucent ordering)
 *   - Hardware two-sided 8-bit stencil ops for sgltri_shadow (shadows and
 *     light volumes) and retained-mode sgl_create_light_volume
 *   - PCX2 single-hue intensity-Gouraud default (FullRGBGouraud=0) via
 *     sm8x_compile_pvr_shade + 8 MB LRU shader cache
 *   - Zero-copy DirectDraw surface bind in sgl_use_ddraw_mode
 *   - Copy Engine 0xC7B5 (AMPERE_DMA_COPY_B) readback in sgl_use_address_mode
 */

#include "pvr_internal.h"

#include <stdlib.h>
#include <string.h>

static nv9x_pvr_ctx_t *g_default_pvr_ctx = NULL;

static uint32_t pvr_f32_bits(float v)
{
    uint32_t u = 0u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static uint32_t pvr_pack_rgb(float r, float g, float b)
{
    int ri = (int)(r * 255.0f + 0.5f);
    int gi = (int)(g * 255.0f + 0.5f);
    int bi = (int)(b * 255.0f + 0.5f);

    if (ri < 0) ri = 0; else if (ri > 255) ri = 255;
    if (gi < 0) gi = 0; else if (gi > 255) gi = 255;
    if (bi < 0) bi = 0; else if (bi > 255) bi = 255;
    return ((uint32_t)ri << 16) | ((uint32_t)gi << 8) | (uint32_t)bi;
}

nv9x_pvr_ctx_t *nv9x_pvr_get_default_ctx(void)
{
    return g_default_pvr_ctx;
}

void nv9x_pvr_set_default_ctx(nv9x_pvr_ctx_t *ctx)
{
    g_default_pvr_ctx = ctx;
}

void nv9x_pvr_set_error(nv9x_pvr_ctx_t *ctx, int err)
{
    if (ctx == NULL || err == sgl_no_err) {
        return;
    }
    if (ctx->err_earliest == sgl_no_err) {
        ctx->err_earliest = err;
    }
    ctx->err_latest = err;
}

int nv9x_pvr_ctx_init(nv9x_pvr_ctx_t *ctx, const nv9x_config_t *cfg,
                      uint8_t sm_arch)
{
    uint8_t arch = (sm_arch == 0u) ? NV9X_SM_ARCH_GA102 : sm_arch;
    sgl_int32 rx = 32;
    sgl_int32 ry = 32;

    if (ctx == NULL) {
        return -EINVAL;
    }
    if (arch != NV9X_SM_ARCH_GA102 && arch != NV9X_SM_ARCH_AD10X) {
        return -EINVAL;
    }

    memset(ctx, 0, sizeof(*ctx));
    if (cfg != NULL) {
        ctx->cfg = *cfg;
    } else {
        nv9x_config_init_defaults(&ctx->cfg);
    }

    ctx->sm_arch = arch;
    ctx->chan_handle = 1u;
    ctx->width = 640u;
    ctx->height = 480u;
    ctx->bpp = 16u;
    ctx->trans_sort_mode = (ctx->cfg.pvr_alpha_sort == 0u) ? MINZ_SORT : NO_SORT;
    ctx->frame_shadow_mode = NO_SHADOWS_OR_LIGHTVOLS;

    ctx->qual_smooth = TRUE;
    ctx->qual_texturing = TRUE;
    ctx->qual_collision = FALSE;
    ctx->qual_collision_offscreen = FALSE;
    ctx->qual_shadows = (ctx->cfg.pvr_enable_shadow_volumes != 0u) ? TRUE : FALSE;
    ctx->qual_fog = (ctx->cfg.pvr_enable_fog != 0u) ? TRUE : FALSE;
    ctx->qual_dither = (ctx->cfg.pvr_enable_dither != 0u) ? TRUE : FALSE;
    ctx->qual_tex_filter = (sgl_texture_filter_type)(
        (ctx->cfg.pvr_tex_filter <= 2u) ? ctx->cfg.pvr_tex_filter : 2u);

    ctx->smap_type = sgl_smap_plane;
    ctx->smap_su = 1.0f;
    ctx->smap_sv = 1.0f;
    ctx->omap_type = sgl_omap_obj_normal;
    ctx->omap_ri = 1.0f;

    ctx->tex_heap_total = NV9X_PVR_TEX_HEAP_BYTES;
    ctx->tex_heap_used = 0u;
    ctx->rng_state = 1u;
    ctx->cur_list = SGL_DEFAULT_LIST;
    ctx->cur_transform = -1;
    ctx->cur_convex = -1;
    ctx->cur_mesh = -1;
    ctx->cur_material = -1;
    ctx->next_name = 1;
    ctx->addr_status_ptr = &ctx->addr_status;

    (void)nv9x_pvr_ini_get_int(ctx, &rx, 32, "Default", "SW_XRegionSize");
    (void)nv9x_pvr_ini_get_int(ctx, &ry, 32, "Default", "SW_YRegionSize");
    ctx->region_x = (rx > 0) ? (uint32_t)rx : 32u;
    ctx->region_y = (ry > 0) ? (uint32_t)ry : 32u;

    if (sm8x_cache_init(&ctx->shader_cache, NV9X_SHADER_CACHE_MAX_BYTES) != 0) {
        return -ENOMEM;
    }

    ctx->pb_cap_dwords = 4096u;
    ctx->pb_buf = (uint32_t *)calloc(ctx->pb_cap_dwords, sizeof(uint32_t));
    if (ctx->pb_buf == NULL) {
        sm8x_cache_destroy(&ctx->shader_cache);
        memset(ctx, 0, sizeof(*ctx));
        return -ENOMEM;
    }
    nv9x_pb_init(&ctx->pb, ctx->pb_buf, ctx->pb_cap_dwords);

    ctx->initialized = 1u;
    return 0;
}

void nv9x_pvr_ctx_destroy(nv9x_pvr_ctx_t *ctx)
{
    uint32_t i;

    if (ctx == NULL) {
        return;
    }
    if (g_default_pvr_ctx == ctx) {
        g_default_pvr_ctx = NULL;
    }

    free(ctx->batches);
    free(ctx->verts);
    free(ctx->pb_buf);

    for (i = 0u; i < NV9X_PVR_MAX_CONVEX; ++i) {
        free(ctx->convexes[i].planes);
    }
    for (i = 0u; i < NV9X_PVR_MAX_MESHES; ++i) {
        free(ctx->meshes[i].verts);
        free(ctx->meshes[i].faces);
    }

    sm8x_cache_destroy(&ctx->shader_cache);
    memset(ctx, 0, sizeof(*ctx));
}

void nv9x_pvr_ctx_set_transport(nv9x_pvr_ctx_t *ctx,
                                nv9x_pvr_ioctl_fn fn, void *user_ctx)
{
    if (ctx == NULL) {
        return;
    }
    ctx->ioctl_fn = fn;
    ctx->ioctl_ctx = user_ctx;
}

void nv9x_pvr_ctx_set_ini_path(nv9x_pvr_ctx_t *ctx, const char *path)
{
    if (ctx == NULL) {
        return;
    }
    if (path == NULL || path[0] == '\0') {
        ctx->ini_path[0] = '\0';
        ctx->has_ini_path = 0u;
    } else {
        size_t len = strlen(path);
        if (len >= sizeof(ctx->ini_path)) {
            len = sizeof(ctx->ini_path) - 1u;
        }
        memcpy(ctx->ini_path, path, len);
        ctx->ini_path[len] = '\0';
        ctx->has_ini_path = 1u;
    }
}

int nv9x_pvr_texture_has_punchthrough(const nv9x_pvr_ctx_t *ctx, int tex_name)
{
    int idx;

    if (ctx == NULL || tex_name <= 0) {
        return 0;
    }
    idx = tex_name - 1;
    if (idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_TEXTURES) {
        return 0;
    }
    if (ctx->textures[idx].used == 0u) {
        return 0;
    }
    return (ctx->textures[idx].has_punchthrough != 0u) ? 1 : 0;
}

static int pvr_ensure_pb_space(nv9x_pvr_ctx_t *ctx, uint32_t need_dwords)
{
    uint32_t required;
    uint32_t new_cap;
    uint32_t *new_buf;

    if (need_dwords > UINT32_MAX - ctx->pb.count_dwords) {
        return -ENOMEM;
    }
    required = ctx->pb.count_dwords + need_dwords;
    if (required <= ctx->pb_cap_dwords) {
        return 0;
    }
    new_cap = (ctx->pb_cap_dwords > 0u) ? ctx->pb_cap_dwords : 4096u;
    while (new_cap < required) {
        if (new_cap > UINT32_MAX / 2u) {
            new_cap = required;
            break;
        }
        new_cap *= 2u;
    }
    if (new_cap > (UINT32_MAX / sizeof(uint32_t))) {
        return -ENOMEM;
    }
    new_buf = (uint32_t *)realloc(ctx->pb_buf, (size_t)new_cap * sizeof(uint32_t));
    if (new_buf == NULL) {
        return -ENOMEM;
    }
    ctx->pb_buf = new_buf;
    ctx->pb_cap_dwords = new_cap;
    ctx->pb.base = new_buf;
    ctx->pb.cur = new_buf + ctx->pb.count_dwords;
    ctx->pb.capacity_dwords = new_cap;
    return 0;
}

static int pvr_ensure_batches(nv9x_pvr_ctx_t *ctx, uint32_t add)
{
    uint32_t required;
    uint32_t new_cap;
    nv9x_pvr_batch_t *nb;

    if (add > UINT32_MAX - ctx->batch_count) {
        return -ENOMEM;
    }
    required = ctx->batch_count + add;
    if (required <= ctx->batch_cap) {
        return 0;
    }
    new_cap = (ctx->batch_cap > 0u) ? ctx->batch_cap : 64u;
    while (new_cap < required) {
        if (new_cap > UINT32_MAX / 2u) {
            new_cap = required;
            break;
        }
        new_cap *= 2u;
    }
    if (new_cap > (UINT32_MAX / sizeof(nv9x_pvr_batch_t))) {
        return -ENOMEM;
    }
    nb = (nv9x_pvr_batch_t *)realloc(
        ctx->batches, (size_t)new_cap * sizeof(nv9x_pvr_batch_t));
    if (nb == NULL) {
        return -ENOMEM;
    }
    ctx->batches = nb;
    ctx->batch_cap = new_cap;
    return 0;
}

static int pvr_ensure_verts(nv9x_pvr_ctx_t *ctx, uint32_t add)
{
    uint32_t required;
    uint32_t new_cap;
    SGLVERTEX *nv;

    if (add > UINT32_MAX - ctx->vert_count) {
        return -ENOMEM;
    }
    required = ctx->vert_count + add;
    if (required <= ctx->vert_cap) {
        return 0;
    }
    new_cap = (ctx->vert_cap > 0u) ? ctx->vert_cap : 256u;
    while (new_cap < required) {
        if (new_cap > UINT32_MAX / 2u) {
            new_cap = required;
            break;
        }
        new_cap *= 2u;
    }
    if (new_cap > (UINT32_MAX / sizeof(SGLVERTEX))) {
        return -ENOMEM;
    }
    nv = (SGLVERTEX *)realloc(ctx->verts, (size_t)new_cap * sizeof(SGLVERTEX));
    if (nv == NULL) {
        return -ENOMEM;
    }
    ctx->verts = nv;
    ctx->vert_cap = new_cap;
    return 0;
}

void nv9x_pvr_begin_frame(nv9x_pvr_ctx_t *ctx, const SGLCONTEXT *sc)
{
    if (ctx == NULL || ctx->initialized == 0u) {
        return;
    }
    ctx->batch_count = 0u;
    ctx->vert_count = 0u;
    ctx->last_pass_count = 0u;
    memset(ctx->last_pass_invw_order, 0, sizeof(ctx->last_pass_invw_order));
    nv9x_pb_init(&ctx->pb, ctx->pb_buf, ctx->pb_cap_dwords);
    ctx->in_frame = 1u;

    if (sc != NULL) {
        ctx->bg_colour[0] = sc->cBackgroundColour[0];
        ctx->bg_colour[1] = sc->cBackgroundColour[1];
        ctx->bg_colour[2] = sc->cBackgroundColour[2];
        ctx->frame_shadow_mode = sc->eShadowLightVolMode;
        ctx->frame_fog_on = sc->bFogOn;
        ctx->frame_fog_r = sc->fFogR;
        ctx->frame_fog_g = sc->fFogG;
        ctx->frame_fog_b = sc->fFogB;
        ctx->frame_fog_density = sc->u32FogDensity;

        if ((sc->u32Flags & SGLTT_SELECTTRANSSORT) != 0u) {
            if (sc->eTransSortMethod == NO_SORT ||
                sc->eTransSortMethod == MINZ_SORT) {
                ctx->trans_sort_mode = sc->eTransSortMethod;
            }
        } else {
            ctx->trans_sort_mode = (ctx->cfg.pvr_alpha_sort == 0u)
                ? MINZ_SORT : NO_SORT;
        }
    } else {
        ctx->frame_shadow_mode = NO_SHADOWS_OR_LIGHTVOLS;
        ctx->trans_sort_mode = (ctx->cfg.pvr_alpha_sort == 0u)
            ? MINZ_SORT : NO_SORT;
    }

    if (ctx->address_mode != 0u && ctx->addr_status_ptr != NULL) {
        *ctx->addr_status_ptr = 1u; /* render busy */
    }
}

static uint32_t pvr_classify_pass(const nv9x_pvr_ctx_t *ctx,
                                  const SGLCONTEXT *sc, int is_shadow_vol)
{
    uint32_t flags = (sc != NULL) ? sc->u32Flags : 0u;

    if (is_shadow_vol != 0) {
        return NV9X_PVR_PASS_ORDER_SHADOW_VOL;
    }
    if ((flags & (SGLTT_GLOBALTRANS | SGLTT_VERTEXTRANS)) != 0u &&
        (flags & SGLTT_OPAQUE) == 0u) {
        return NV9X_PVR_PASS_ORDER_TRANSLUCENT;
    }
    if ((flags & SGLTT_TEXTURE) != 0u && sc != NULL &&
        nv9x_pvr_texture_has_punchthrough(ctx, sc->nTextureName)) {
        return NV9X_PVR_PASS_ORDER_PUNCHTHROUGH;
    }
    return NV9X_PVR_PASS_ORDER_OPAQUE;
}

int nv9x_pvr_record_batch(nv9x_pvr_ctx_t *ctx, const SGLCONTEXT *sc,
                          uint32_t prim_type, const SGLVERTEX *verts,
                          uint32_t vert_count, int is_shadow_vol)
{
    nv9x_pvr_batch_t *b;
    uint32_t base_off;
    uint32_t i;
    float min_w = 1.0f;
    double sum_w = 0.0;
    uint32_t flags = (sc != NULL) ? sc->u32Flags : 0u;

    if (ctx == NULL || ctx->initialized == 0u || verts == NULL ||
        vert_count == 0u) {
        return -EINVAL;
    }
    if (ctx->in_frame == 0u) {
        nv9x_pvr_begin_frame(ctx, sc);
    }
    if (pvr_ensure_batches(ctx, 1u) != 0 || pvr_ensure_verts(ctx, vert_count) != 0) {
        nv9x_pvr_set_error(ctx, sgl_err_no_mem);
        return -ENOMEM;
    }

    base_off = ctx->vert_count;
    for (i = 0u; i < vert_count; ++i) {
        SGLVERTEX v = verts[i];
        if ((flags & SGLTT_BOGUSINVZPROVIDED) != 0u && sc != NULL) {
            v.fInvW = sc->fBogusInvZ;
        }
        if (sc != NULL && sc->bDoUVTimesInvW != 0) {
            v.fUOverW *= v.fInvW;
            v.fVOverW *= v.fInvW;
        }
        if (i == 0u || v.fInvW < min_w) {
            min_w = v.fInvW;
        }
        sum_w += (double)v.fInvW;
        ctx->verts[base_off + i] = v;
    }
    ctx->vert_count += vert_count;

    b = &ctx->batches[ctx->batch_count];
    memset(b, 0, sizeof(*b));
    b->pass_order = pvr_classify_pass(ctx, sc, is_shadow_vol);
    b->prim_type = prim_type;
    b->vert_offset = base_off;
    b->vert_count = vert_count;
    b->seq_index = ctx->batch_count;
    b->flags = flags;
    b->texture_name = (sc != NULL) ? sc->nTextureName : SGL_NULL_TEXTURE;
    b->fog_on = (sc != NULL && sc->bFogOn != 0) ? 1u : 0u;
    b->cull_backfacing = (sc != NULL && sc->bCullBackfacing != 0) ? 1u : 0u;
    b->bilinear = (sc != NULL && ((flags & SGLTT_BILINEAR) != 0u ||
                                  sc->eFilterType != sgl_tf_point_sample)) ? 1u : 0u;
    b->min_inv_w = min_w;
    b->centroid_inv_w = (float)(sum_w / (double)vert_count);

    if (is_shadow_vol != 0 && sc != NULL) {
        if (sc->eShadowLightVolMode == ENABLE_LIGHTVOLS) {
            b->is_light_vol = 1u;
            b->light_vol_colour = sc->u.u32LightVolColour;
        } else {
            b->is_light_vol = 0u;
            b->shadow_brightness = sc->u.fShadowBrightness;
        }
    } else if (sc != NULL) {
        b->fog_colour_packed = pvr_pack_rgb(sc->fFogR, sc->fFogG, sc->fFogB);
    }

    ctx->batch_count += 1u;
    return 0;
}

static void pvr_sort_translucent(const nv9x_pvr_ctx_t *ctx,
                                 uint32_t *idxs, uint32_t count)
{
    uint32_t i;
    uint32_t j;

    /* Insertion sort preserves submission order for ties (stable sort). */
    for (i = 1u; i < count; ++i) {
        uint32_t key_idx = idxs[i];
        float key_w = ctx->batches[key_idx].min_inv_w;
        j = i;
        /*
         * Reversed-Z fInvW (1.0 = near, 0.0 = far):
         * back-to-front places smaller fInvW FIRST.
         */
        while (j > 0u && ctx->batches[idxs[j - 1u]].min_inv_w > key_w) {
            idxs[j] = idxs[j - 1u];
            --j;
        }
        idxs[j] = key_idx;
    }
}

static int pvr_emit_batch(nv9x_pvr_ctx_t *ctx, const nv9x_pvr_batch_t *b)
{
    nv9x_pvr_shade_key_t skey;
    nv9x_shader_bin_t compiled;
    const nv9x_shader_bin_t *cached;
    uint64_t sh_hash;
    uint32_t full_rgb = (ctx->cfg.full_rgb_gouraud != 0u) ? 1u : 0u;
    uint32_t pass_dwords;
    uint32_t v;
    int rc;

    memset(&skey, 0, sizeof(skey));
    skey.full_rgb_gouraud = (uint8_t)full_rgb;
    skey.textured = ((b->flags & SGLTT_TEXTURE) != 0u) ? 1u : 0u;
    skey.specular_add = ((b->flags & SGLTT_HIGHLIGHT) != 0u) ? 1u : 0u;
    skey.fog_enable = (b->fog_on != 0u && ctx->qual_fog != 0 &&
                       ctx->cfg.pvr_enable_fog != 0u) ? 1u : 0u;
    skey.alpha_invert = 0u;

    if (b->pass_order == NV9X_PVR_PASS_ORDER_SHADOW_VOL) {
        skey.pass_type = NV9X_PVR_PASS_TRANSLUCENT;
        skey.shadow_volume = 1u;
    } else {
        skey.pass_type = (uint8_t)b->pass_order;
        skey.shadow_volume = 0u;
    }

    memset(&compiled, 0, sizeof(compiled));
    rc = sm8x_compile_pvr_shade(&skey, ctx->sm_arch, &compiled);
    if (rc != 0) {
        return rc;
    }
    sh_hash = sm8x_hash_bytes(&skey, sizeof(skey));
    cached = sm8x_cache_lookup_or_insert(&ctx->shader_cache, sh_hash, &compiled);
    sm8x_bin_free(&compiled);
    if (cached == NULL) {
        return -ENOMEM;
    }

    ctx->last_shader_hash = sh_hash;
    ctx->last_full_rgb_gouraud = (uint8_t)full_rgb;

    /* Reserve worst-case dwords for state + stencil + vertices + END_DRAW. */
    if (b->vert_count > (UINT32_MAX - 96u) / 9u) {
        return -ENOMEM;
    }
    pass_dwords = 96u + b->vert_count * 9u;
    rc = pvr_ensure_pb_space(ctx, pass_dwords);
    if (rc != 0) {
        return rc;
    }

    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_PASS_BEGIN,
                         b->pass_order);
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_CULL_ENABLE,
                         (b->pass_order == NV9X_PVR_PASS_ORDER_SHADOW_VOL)
                             ? 0u : (uint32_t)(b->cull_backfacing != 0u));

    if (b->pass_order == NV9X_PVR_PASS_ORDER_OPAQUE) {
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_WRITE_EN, 1u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_BLEND_ENABLE, 0u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_ALPHA_TEST_ENABLE, 0u);
    } else if (b->pass_order == NV9X_PVR_PASS_ORDER_PUNCHTHROUGH) {
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_WRITE_EN, 1u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_BLEND_ENABLE, 0u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_ALPHA_TEST_ENABLE, 1u);
    } else if (b->pass_order == NV9X_PVR_PASS_ORDER_TRANSLUCENT) {
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_WRITE_EN, 0u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_BLEND_ENABLE, 1u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_ALPHA_TEST_ENABLE, 0u);
    } else {
        uint32_t resolve_val = (b->is_light_vol != 0u)
            ? b->light_vol_colour
            : pvr_f32_bits(b->shadow_brightness);

        /* Pass 4: Hardware two-sided 8-bit stencil shadow/light volume. */
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_WRITE_EN, 0u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_BLEND_ENABLE, 1u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_ALPHA_TEST_ENABLE, 0u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_ENABLE, 1u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_TWOSIDED, 1u);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_FRONT_FUNC,
                             NV9X_PVR_CMP_ALWAYS);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_FRONT_ZFAIL,
                             NV9X_PVR_STENCIL_INCR_WRAP);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_BACK_FUNC,
                             NV9X_PVR_CMP_ALWAYS);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_BACK_ZFAIL,
                             NV9X_PVR_STENCIL_DECR_WRAP);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_MASK, 0xFFu);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_SHADOW_RESOLVE,
                             resolve_val);
    }

    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_BIND_SHADER,
                         cached->insn_count);
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_SHADER_HASH_LO,
                         (uint32_t)(sh_hash & 0xFFFFFFFFu));
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_SHADER_HASH_HI,
                         (uint32_t)(sh_hash >> 32));
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_SHADER_MODE,
                         full_rgb);

    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_BEGIN_DRAW,
                         (b->prim_type & 0xFu) | (b->vert_count << 8));

    for (v = 0u; v < b->vert_count; ++v) {
        const SGLVERTEX *sv = &ctx->verts[b->vert_offset + v];
        uint32_t vd[8];
        vd[0] = pvr_f32_bits(sv->fX);
        vd[1] = pvr_f32_bits(sv->fY);
        vd[2] = pvr_f32_bits(sv->fZ);
        vd[3] = pvr_f32_bits(sv->fInvW);
        vd[4] = sv->u32Colour;
        vd[5] = sv->u32Specular;
        vd[6] = pvr_f32_bits(sv->fUOverW);
        vd[7] = pvr_f32_bits(sv->fVOverW);
        (void)nv9x_pb_emit(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_VERTEX_DATA,
                           8u, vd);
    }

    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_END_DRAW, 1u);

    if (b->pass_order == NV9X_PVR_PASS_ORDER_SHADOW_VOL) {
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_ENABLE, 0u);
    }

    if (ctx->last_pass_count < NV9X_PVR_MAX_PASS_LOG) {
        ctx->last_pass_invw_order[ctx->last_pass_count] = b->min_inv_w;
    }
    ctx->last_pass_count += 1u;
    return 0;
}

static uint32_t pvr_bpp_to_bytes(uint8_t bpp)
{
    switch (bpp) {
    case 8u:
        return 1u;
    case 15u:
    case 16u:
        return 2u;
    case 24u:
        return 3u;
    case 32u:
        return 4u;
    default:
        return 0u;
    }
}

static void pvr_finish_frame_state(nv9x_pvr_ctx_t *ctx, int failed)
{
    ctx->batch_count = 0u;
    ctx->vert_count = 0u;
    ctx->in_frame = 0u;
    if (ctx->address_mode != 0u && ctx->addr_status_ptr != NULL) {
        *ctx->addr_status_ptr = (failed != 0) ? NV9X_PVR_STATUS_ERROR : 0u;
    }
}

int nv9x_pvr_submit_frame(nv9x_pvr_ctx_t *ctx)
{
    uint32_t cls_3d;
    uint32_t *order = NULL;
    uint32_t trans_start = 0u;
    uint32_t trans_count = 0u;
    uint32_t total_ordered = 0u;
    uint32_t p;
    uint32_t i;
    int rc = 0;

    if (ctx == NULL || ctx->initialized == 0u) {
        return -EINVAL;
    }

    nv9x_pb_init(&ctx->pb, ctx->pb_buf, ctx->pb_cap_dwords);
    ctx->last_pass_count = 0u;
    memset(ctx->last_pass_invw_order, 0, sizeof(ctx->last_pass_invw_order));
    ctx->ddraw_zero_copy_bound = 0u;

    rc = pvr_ensure_pb_space(ctx, 128u);
    if (rc != 0) {
        nv9x_pvr_set_error(ctx, sgl_err_no_mem);
        pvr_finish_frame_state(ctx, 1);
        return rc;
    }

    cls_3d = (ctx->sm_arch == NV9X_SM_ARCH_AD10X)
        ? NV9X_CLS_3D_ADA_A : NV9X_CLS_3D_AMPERE_B;
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_SET_OBJECT, cls_3d);

    /* Zero-copy DirectDraw surface bind when operating in sgl_use_ddraw_mode. */
    if (ctx->ddraw_mode != 0u && ctx->ddraw_surface.p3DSurfaceMemory != NULL) {
        uint64_t surf_addr = (uint64_t)(uintptr_t)ctx->ddraw_surface.p3DSurfaceMemory;
        uint32_t dim = ((uint32_t)ctx->ddraw_surface.wHeight << 16) |
                       (uint32_t)ctx->ddraw_surface.wWidth;
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_RT_BIND_ZERO_COPY,
                             (uint32_t)(surf_addr & 0xFFFFFFFFu));
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_RT_ADDR_HI,
                             (uint32_t)(surf_addr >> 32));
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_RT_STRIDE,
                             ctx->ddraw_surface.dwStride);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_RT_DIM, dim);
        (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_RT_BPP,
                             (uint32_t)ctx->ddraw_surface.wBitsPerPixel);
        ctx->ddraw_zero_copy_bound = 1u;
    }

    /* D32FS8 depth buffer with 0..1 fInvW reversed-Z (GEQUAL, clear 0.0f). */
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_FORMAT,
                         NV9X_PVR_DEPTH_FMT_D32FS8);
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_FUNC,
                         NV9X_PVR_CMP_GEQUAL);
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_CLEAR_VAL,
                         pvr_f32_bits(0.0f));
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_RANGE_MIN,
                         pvr_f32_bits(0.0f));
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_RANGE_MAX,
                         pvr_f32_bits(1.0f));
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_ENABLE, 0u);

    /* Background clear & fog state. */
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_CLEAR_COLOR_R,
                         pvr_f32_bits(ctx->bg_colour[0]));
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_CLEAR_COLOR_G,
                         pvr_f32_bits(ctx->bg_colour[1]));
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_CLEAR_COLOR_B,
                         pvr_f32_bits(ctx->bg_colour[2]));
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_FOG_STATE,
                         (ctx->frame_fog_on && ctx->qual_fog &&
                          ctx->cfg.pvr_enable_fog) ? (1u | (ctx->frame_fog_density << 8)) : 0u);
    (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_3D, NV9X_PVR_METH_FOG_COLOR,
                         pvr_pack_rgb(ctx->frame_fog_r, ctx->frame_fog_g, ctx->frame_fog_b));

    /*
     * Partition draw batches strictly into:
     *   0: Opaque -> 1: Punch-through -> 2: Translucent -> 3: Shadow/Light volumes
     */
    if (ctx->batch_count > 0u) {
        order = (uint32_t *)malloc((size_t)ctx->batch_count * sizeof(uint32_t));
        if (order == NULL) {
            nv9x_pvr_set_error(ctx, sgl_err_no_mem);
            pvr_finish_frame_state(ctx, 1);
            return -ENOMEM;
        }
        for (p = 0u; p <= NV9X_PVR_PASS_ORDER_SHADOW_VOL; ++p) {
            if (p == NV9X_PVR_PASS_ORDER_SHADOW_VOL &&
                (ctx->cfg.pvr_enable_shadow_volumes == 0u ||
                 ctx->qual_shadows == 0)) {
                continue;
            }
            if (p == NV9X_PVR_PASS_ORDER_TRANSLUCENT) {
                trans_start = total_ordered;
            }
            for (i = 0u; i < ctx->batch_count; ++i) {
                if (ctx->batches[i].pass_order == p) {
                    order[total_ordered++] = i;
                }
            }
            if (p == NV9X_PVR_PASS_ORDER_TRANSLUCENT) {
                trans_count = total_ordered - trans_start;
                if (ctx->trans_sort_mode == MINZ_SORT && trans_count > 1u) {
                    pvr_sort_translucent(ctx, order + trans_start, trans_count);
                }
            }
        }

        for (i = 0u; i < total_ordered; ++i) {
            rc = pvr_emit_batch(ctx, &ctx->batches[order[i]]);
            if (rc != 0) {
                free(order);
                nv9x_pvr_set_error(ctx, sgl_err_no_mem);
                pvr_finish_frame_state(ctx, 1);
                return rc;
            }
        }
        free(order);
    }

    /* Address-mode readback using AMPERE_DMA_COPY_B (0xC7B5, NEVER 0xC8B5). */
    if (ctx->address_mode != 0u) {
        if (ctx->addr_callback != NULL) {
            memset(&ctx->addr_params, 0, sizeof(ctx->addr_params));
            (void)ctx->addr_callback(&ctx->addr_params);
        }
        if (ctx->addr_params.pMem != NULL) {
            uint64_t dst_addr = (uint64_t)(uintptr_t)ctx->addr_params.pMem;
            uint32_t bpp_bytes = pvr_bpp_to_bytes(ctx->addr_params.bBitsPerPixel);
            uint32_t line_len;
            uint32_t pitch_out;

            if (bpp_bytes == 0u) {
                nv9x_pvr_set_error(ctx, sgl_err_pixel_format_not_supported);
                pvr_finish_frame_state(ctx, 1);
                return -EINVAL;
            }
            if (ctx->width == 0u || ctx->height == 0u ||
                ctx->width > UINT32_MAX / bpp_bytes) {
                nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
                pvr_finish_frame_state(ctx, 1);
                return -EINVAL;
            }
            line_len = ctx->width * bpp_bytes;
            pitch_out = (ctx->addr_params.wStride > 0u)
                ? (uint32_t)ctx->addr_params.wStride : line_len;
            if (pitch_out < line_len) {
                nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
                pvr_finish_frame_state(ctx, 1);
                return -EINVAL;
            }

            rc = pvr_ensure_pb_space(ctx, 32u);
            if (rc != 0) {
                nv9x_pvr_set_error(ctx, sgl_err_no_mem);
                pvr_finish_frame_state(ctx, 1);
                return rc;
            }
            (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_CE,
                                 NV9X_PVR_METH_CE_SET_OBJECT, NV9X_CLS_CE);
            (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_CE,
                                 NV9X_PVR_METH_CE_SRC_ADDR_LO, 0u);
            (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_CE,
                                 NV9X_PVR_METH_CE_SRC_ADDR_HI, 0u);
            (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_CE,
                                 NV9X_PVR_METH_CE_DST_ADDR_LO,
                                 (uint32_t)(dst_addr & 0xFFFFFFFFu));
            (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_CE,
                                 NV9X_PVR_METH_CE_DST_ADDR_HI,
                                 (uint32_t)(dst_addr >> 32));
            (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_CE,
                                 NV9X_PVR_METH_CE_PITCH_OUT, pitch_out);
            (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_CE,
                                 NV9X_PVR_METH_CE_LINE_LENGTH, line_len);
            (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_CE,
                                 NV9X_PVR_METH_CE_LINE_COUNT, ctx->height);
            (void)nv9x_pb_emit_1(&ctx->pb, NV9X_SUBC_CE,
                                 NV9X_PVR_METH_CE_LAUNCH, 0x00000106u);
            ctx->ce_readback_class = NV9X_CLS_CE;
            ctx->ce_readback_count += 1u;
        }
    }

    if (ctx->ioctl_fn != NULL) {
        nv9x_chan_submit_req_t req;
        uint32_t bytes_ret = 0u;
        memset(&req, 0, sizeof(req));
        req.cmd_user_ptr = (uint64_t)(uintptr_t)ctx->pb_buf;
        req.chan_handle = ctx->chan_handle;
        req.num_dwords = ctx->pb.count_dwords;
        rc = ctx->ioctl_fn(ctx->ioctl_ctx, NV9X_IOCTL_CHAN_SUBMIT,
                           &req, (uint32_t)sizeof(req),
                           &req, (uint32_t)sizeof(req), &bytes_ret);
        if (rc != 0) {
            nv9x_pvr_set_error(ctx, sgl_err_failed_init);
            pvr_finish_frame_state(ctx, 1);
            return rc;
        }
    }

    if (ctx->eor_callback != NULL) {
        (void)ctx->eor_callback();
    }

    ctx->frame_count += 1u;
    /* Signal render complete (0) only after ioctl_fn succeeds. */
    pvr_finish_frame_state(ctx, 0);
    return 0;
}
