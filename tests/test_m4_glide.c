/* SPDX-License-Identifier: MIT */
/*
 * Unit and artifact-verification tests for Task 13:
 * Authentic Dual-TMU Voodoo2 Glide 2.x (GLIDE2X.DLL, GLIDE2X.OVL) &
 * Glide 3.0 (GLIDE3X.DLL).
 */

#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"
#include "glide_core.h"

#ifndef NV9X_GLIDE2X_DLL
#define NV9X_GLIDE2X_DLL "dist/nv9x/GLIDE2X.DLL"
#endif
#ifndef NV9X_GLIDE3X_DLL
#define NV9X_GLIDE3X_DLL "dist/nv9x/GLIDE3X.DLL"
#endif
#ifndef NV9X_GLIDE2X_OVL
#define NV9X_GLIDE2X_OVL "dist/nv9x/GLIDE2X.OVL"
#endif

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint8_t *load_file(const char *path, size_t *out_size)
{
    FILE *fp = fopen(path, "rb");
    long sz;
    uint8_t *buf;
    size_t nread;

    assert(fp != NULL);
    assert(fseek(fp, 0, SEEK_END) == 0);
    sz = ftell(fp);
    assert(sz > 0);
    assert(fseek(fp, 0, SEEK_SET) == 0);
    buf = (uint8_t *)malloc((size_t)sz);
    assert(buf != NULL);
    nread = fread(buf, 1u, (size_t)sz, fp);
    fclose(fp);
    assert(nread == (size_t)sz);
    *out_size = (size_t)sz;
    return buf;
}

static int rva_to_off(const uint8_t *pe, size_t pe_size, uint32_t pe_off,
                      uint32_t rva, uint32_t *out_off)
{
    uint16_t num_secs = rd_le16(pe + pe_off + 6u);
    uint16_t opt_size = rd_le16(pe + pe_off + 20u);
    uint32_t sec_off = pe_off + 24u + opt_size;
    uint16_t i;

    for (i = 0u; i < num_secs; ++i) {
        uint32_t s = sec_off + (uint32_t)i * 40u;
        uint32_t v_size;
        uint32_t v_addr;
        uint32_t raw_size;
        uint32_t raw_ptr;
        uint32_t span;

        assert((size_t)s + 40u <= pe_size);
        v_size = rd_le32(pe + s + 8u);
        v_addr = rd_le32(pe + s + 12u);
        raw_size = rd_le32(pe + s + 16u);
        raw_ptr = rd_le32(pe + s + 20u);
        span = (v_size > raw_size) ? v_size : raw_size;
        if (rva >= v_addr && rva < v_addr + span) {
            uint32_t delta = rva - v_addr;
            if (delta < raw_size && (size_t)raw_ptr + delta < pe_size) {
                *out_off = raw_ptr + delta;
                return 1;
            }
        }
    }
    return 0;
}

static int ascii_eq_ci(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca + ('a' - 'A'));
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb + ('a' - 'A'));
        }
        if (ca != cb) {
            return 0;
        }
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0');
}

static void assert_pe_exports_and_imports(const char *path,
                                          const char *const *req_exports,
                                          size_t req_count)
{
    size_t sz = 0u;
    uint8_t *pe = load_file(path, &sz);
    uint32_t pe_off;
    uint16_t machine;
    uint16_t magic;
    uint32_t exp_rva;
    uint32_t imp_rva;
    uint32_t exp_off = 0u;
    uint32_t num_names;
    uint32_t names_rva;
    uint32_t names_off = 0u;
    size_t r;
    uint32_t i;

    assert(sz >= 128u);
    assert(pe[0] == 'M' && pe[1] == 'Z');
    pe_off = rd_le32(pe + 0x3Cu);
    assert((size_t)pe_off + 24u + 112u <= sz);
    assert(memcmp(pe + pe_off, "PE\0\0", 4u) == 0);
    machine = rd_le16(pe + pe_off + 4u);
    assert(machine == 0x014Cu); /* IMAGE_FILE_MACHINE_I386 */
    magic = rd_le16(pe + pe_off + 24u);
    assert(magic == 0x010Bu); /* PE32 */

    /* DataDirectory[0] = Export Table, DataDirectory[1] = Import Table. */
    exp_rva = rd_le32(pe + pe_off + 24u + 96u);
    imp_rva = rd_le32(pe + pe_off + 24u + 104u);
    assert(exp_rva != 0u);
    assert(rva_to_off(pe, sz, pe_off, exp_rva, &exp_off) == 1);
    num_names = rd_le32(pe + exp_off + 24u);
    names_rva = rd_le32(pe + exp_off + 32u);
    assert(num_names >= req_count);
    assert(rva_to_off(pe, sz, pe_off, names_rva, &names_off) == 1);

    for (r = 0u; r < req_count; ++r) {
        int found = 0;
        for (i = 0u; i < num_names; ++i) {
            uint32_t str_rva = rd_le32(pe + names_off + i * 4u);
            uint32_t str_off = 0u;
            if (rva_to_off(pe, sz, pe_off, str_rva, &str_off) == 1) {
                const char *ename = (const char *)(pe + str_off);
                if (strcmp(ename, req_exports[r]) == 0) {
                    found = 1;
                    break;
                }
            }
        }
        if (!found) {
            fprintf(stderr, "Missing PE export '%s' in %s\n",
                    req_exports[r], path);
        }
        assert(found == 1);
    }

    if (imp_rva != 0u) {
        uint32_t imp_off = 0u;
        assert(rva_to_off(pe, sz, pe_off, imp_rva, &imp_off) == 1);
        for (i = 0u; i < 64u; ++i) {
            uint32_t desc = imp_off + i * 20u;
            uint32_t name_rva;
            uint32_t name_off = 0u;
            const char *dll;

            assert((size_t)desc + 20u <= sz);
            name_rva = rd_le32(pe + desc + 12u);
            if (name_rva == 0u) {
                break;
            }
            assert(rva_to_off(pe, sz, pe_off, name_rva, &name_off) == 1);
            dll = (const char *)(pe + name_off);
            /* Only standard Win32/CRT imports allowed; zero WineD3D / libgcc. */
            assert(!ascii_eq_ci(dll, "wined3d.dll"));
            assert(!ascii_eq_ci(dll, "d3d8.dll"));
            assert(!ascii_eq_ci(dll, "d3d9.dll"));
            assert(strstr(dll, "libgcc") == NULL);
            assert(ascii_eq_ci(dll, "KERNEL32.dll") ||
                   ascii_eq_ci(dll, "msvcrt.dll"));
        }
    }

    free(pe);
}

typedef struct glide_mock_transport {
    uint32_t dispatch_count;
    uint32_t last_version;
    uint32_t last_opcode;
    uint32_t last_data_bytes;
    uint64_t last_data_ptr;
} glide_mock_transport_t;

static int mock_vxd_ioctl(void *user_ctx, uint32_t code,
                          const void *in_buf, uint32_t in_len,
                          void *out_buf, uint32_t out_len,
                          uint32_t *bytes_ret)
{
    glide_mock_transport_t *t = (glide_mock_transport_t *)user_ctx;

    assert(code == NV9X_IOCTL_GLIDE_DISPATCH);
    assert(in_buf != NULL && in_len == (uint32_t)sizeof(nv9x_glide_req_t));
    {
        nv9x_glide_req_t req;
        memcpy(&req, in_buf, sizeof(req));
        t->dispatch_count += 1u;
        t->last_version = req.version;
        t->last_opcode = req.opcode;
        t->last_data_bytes = req.data_bytes;
        t->last_data_ptr = req.data_user_ptr;
        req.fence_out = (uint64_t)t->dispatch_count;
        req.status = 0u;
        if (out_buf != NULL && out_len >= (uint32_t)sizeof(req)) {
            memcpy(out_buf, &req, sizeof(req));
            if (bytes_ret != NULL) {
                *bytes_ret = (uint32_t)sizeof(req);
            }
        }
    }
    return 0;
}

/* Parse pushbuffer packets into a simple method log. */
static uint32_t count_pb_method(const uint32_t *pb, uint32_t dwords,
                                uint32_t target_method)
{
    uint32_t pos = 0u;
    uint32_t hits = 0u;

    while (pos < dwords) {
        uint32_t hdr = pb[pos++];
        uint32_t op = hdr >> 29;
        uint32_t count = (hdr >> 16) & 0x1FFFu;
        uint32_t method = (hdr & 0x1FFFu) << 2;
        uint32_t i;

        assert(op == NV9X_PB_OP_INC_METHOD || op == NV9X_PB_OP_NON_INC ||
               op == NV9X_PB_OP_ONE_INC);
        assert(pos + count <= dwords);
        for (i = 0u; i < count; ++i) {
            uint32_t m = method;
            if (op == NV9X_PB_OP_INC_METHOD) {
                m = method + i * 4u;
            } else if (op == NV9X_PB_OP_ONE_INC && i > 0u) {
                m = method + 4u;
            }
            if (m == target_method) {
                hits += 1u;
            }
        }
        pos += count;
    }
    return hits;
}

static void test_glide2x_selective_snap_bias_and_negative_guardband_coords(void)
{
    nv9x_config_t cfg;
    float ox = 0.0f;
    float oy = 0.0f;
    float nan_v = 0.0f / 0.0f;
    float inf_v = 1.0f / 0.0f;
    float neg_inf_v = -1.0f / 0.0f;

    nv9x_config_init_defaults(&cfg);
    assert(cfg.strip_snap_bias == 1u);
    assert(cfg.voodoo2_pixel_center_fix == 1u);

    /* Biased integer HUD vertex (3 << 22 = 12582912.0f) -> strip, S12.4, +0.5f. */
    nv9x_glide2x_transform_xy(&cfg, 12582912.0f + 100.0f,
                              12582912.0f + 240.0f, &ox, &oy);
    assert(ox == 100.5f);
    assert(oy == 240.5f);

    /*
     * Biased fractional vertex using authentic 3dfx S12.4 snap bias
     * (3 << 18 = 786432.0f, 1 ULP = 1/16 = 0.0625f) -> 100.5625f.
     */
    nv9x_glide2x_transform_xy(&cfg, 786432.0f + 100.0625f,
                              786432.0f + 50.125f, &ox, &oy);
    assert(ox == 100.5625f);
    assert(oy == 50.625f);

    /*
     * Note IEEE-754 float32 rounds (12582912.0f + 100.0625f) to 12583012.0f
     * before entering nv9x_glide2x_transform_xy because ULP at [2^23, 2^24) is 1.0.
     */
    assert((12582912.0f + 100.0625f) == 12583012.0f);
    nv9x_glide2x_transform_xy(&cfg, 12582912.0f + 100.0625f,
                              12582912.0f + 100.0f, &ox, &oy);
    assert(ox == 100.5f);
    assert(oy == 100.5f);

    /* Unbiased negative guard-band 3D vertex must NOT be bias-stripped. */
    nv9x_glide2x_transform_xy(&cfg, -0.25f, -12.5f, &ox, &oy);
    assert(ox == 0.25f);
    assert(oy == -12.0f);

    /* Large negative guard-band coordinates must NOT be corrupted by bias strip. */
    cfg.voodoo2_pixel_center_fix = 0u;
    nv9x_glide2x_transform_xy(&cfg, -10000000.0f, -786432.0f, &ox, &oy);
    assert(ox == -10000000.0f);
    assert(oy == -786432.0f);

    /* With Voodoo2PixelCenterFix=0, +0.5f shift is omitted. */
    nv9x_glide2x_transform_xy(&cfg, 12582912.0f + 100.0f,
                              786432.0f + 100.0625f, &ox, &oy);
    assert(ox == 100.0f);
    assert(oy == 100.0625f);
    nv9x_glide2x_transform_xy(&cfg, -0.25f, -12.5f, &ox, &oy);
    assert(ox == -0.25f);
    assert(oy == -12.5f);

    /* S12.4 round-to-nearest-even tie breaking (1/32 = 0.03125f). */
    nv9x_glide2x_transform_xy(&cfg, 1.03125f, 1.09375f, &ox, &oy);
    assert(ox == 1.0f);
    assert(oy == 1.125f);

    /* With StripSnapBias=0, bias stripping is disabled. */
    cfg.strip_snap_bias = 0u;
    nv9x_glide2x_transform_xy(&cfg, 12582912.0f + 100.0f,
                              786432.0f + 100.0625f, &ox, &oy);
    assert(ox == 12583012.0f);
    assert(oy == 786532.0625f);

    /* Non-finite coordinates pass through safely without UB. */
    cfg.strip_snap_bias = 1u;
    cfg.voodoo2_pixel_center_fix = 1u;
    nv9x_glide2x_transform_xy(&cfg, nan_v, inf_v, &ox, &oy);
    assert(isnan(ox));
    assert(isinf(oy) && oy > 0.0f);
    nv9x_glide2x_transform_xy(&cfg, neg_inf_v, 10.0f, &ox, &oy);
    assert(isinf(ox) && ox < 0.0f);
    assert(oy == 10.5f);

    printf("[PASS] test_glide2x_selective_snap_bias_and_negative_guardband_coords\n");
}

static void test_dual_tmu_voodoo2_and_voodoo1_fallback(void)
{
    nv9x_glide_ctx_t ctx;
    nv9x_config_t cfg;
    GrHwConfiguration hw;
    GrVertex a, b, c;
    glide_mock_transport_t tr;

    memset(&tr, 0, sizeof(tr));
    nv9x_config_init_defaults(&cfg);
    assert(cfg.glide_board_type == NV9X_GLIDE_BOARD_VOODOO2);

    assert(nv9x_glide_ctx_init(&ctx, &cfg, 2u, NV9X_SM_ARCH_GA102) == 0);
    nv9x_glide_ctx_set_transport(&ctx, mock_vxd_ioctl, &tr);
    assert(nv9x_glide_sst_query_hardware(&ctx, &hw) == FXTRUE);
    assert(hw.num_sst == 1);
    assert(hw.SSTs[0].type == GR_SSTTYPE_VOODOO2);
    assert(hw.SSTs[0].sstBoard.Voodoo2Config.fbRam == 4);
    assert(hw.SSTs[0].sstBoard.Voodoo2Config.nTexelfx == 2);
    assert(hw.SSTs[0].sstBoard.Voodoo2Config.tmuConfig[0].tmuRam == 4);
    assert(hw.SSTs[0].sstBoard.Voodoo2Config.tmuConfig[1].tmuRam == 4);

    assert(nv9x_glide_sst_win_open(&ctx, GR_RESOLUTION_640x480,
                                   GR_REFRESH_60Hz, GR_COLORFORMAT_ARGB,
                                   GR_ORIGIN_UPPER_LEFT, 2, 1) == 1u);

    /* Configure Dual-TMU combine: GR_TMU1 -> GR_TMU0 -> grColorCombine. */
    nv9x_glide_tex_combine(&ctx, GR_TMU1,
                           GR_COMBINE_FUNCTION_LOCAL, GR_COMBINE_FACTOR_NONE,
                           GR_COMBINE_FUNCTION_LOCAL, GR_COMBINE_FACTOR_NONE,
                           FXFALSE, FXFALSE, FXFALSE);
    nv9x_glide_tex_combine(&ctx, GR_TMU0,
                           GR_COMBINE_FUNCTION_SCALE_OTHER, GR_COMBINE_FACTOR_LOCAL,
                           GR_COMBINE_FUNCTION_LOCAL, GR_COMBINE_FACTOR_NONE,
                           FXFALSE, FXFALSE, FXFALSE);
    nv9x_glide_color_combine(&ctx, GR_COMBINE_FUNCTION_SCALE_OTHER,
                             GR_COMBINE_FACTOR_LOCAL,
                             GR_COMBINE_LOCAL_ITERATED,
                             GR_COMBINE_OTHER_TEXTURE, FXFALSE);
    nv9x_glide_alpha_combine(&ctx, GR_COMBINE_FUNCTION_LOCAL,
                             GR_COMBINE_FACTOR_NONE,
                             GR_COMBINE_LOCAL_ITERATED,
                             GR_COMBINE_OTHER_TEXTURE, FXFALSE);

    memset(&a, 0, sizeof(a));
    memset(&b, 0, sizeof(b));
    memset(&c, 0, sizeof(c));
    a.x = 12582912.0f + 10.0f; a.y = 12582912.0f + 10.0f; a.oow = 1.0f;
    b.x = 786432.0f + 100.0625f; b.y = -0.25f; b.oow = 1.0f;
    c.x = -12.5f; c.y = 200.0f; c.oow = 1.0f;

    nv9x_glide_draw_triangle(&ctx, &a, &b, &c);

    assert(ctx.shader_bind_count == 1u);
    assert(ctx.draw_count == 1u);
    assert(ctx.last_shader_num_textures == 2u);
    assert(ctx.last_shader_insn_count > 0u);
    assert(ctx.last_verts[0].x == 10.5f && ctx.last_verts[0].y == 10.5f);
    assert(ctx.last_verts[1].x == 100.5625f && ctx.last_verts[1].y == 0.25f);
    assert(ctx.last_verts[2].x == -12.0f && ctx.last_verts[2].y == 200.5f);
    assert(count_pb_method(ctx.pb_buf, ctx.pb.count_dwords,
                           NV9X_GLIDE_METH_BIND_SHADER) == 1u);
    assert(count_pb_method(ctx.pb_buf, ctx.pb.count_dwords,
                           NV9X_GLIDE_METH_END_DRAW) == 1u);
    assert(tr.dispatch_count == 1u);
    assert(tr.last_version == 2u);
    assert(tr.last_opcode == NV9X_GLIDE_OP_DRAW);
    assert(tr.last_data_bytes > 0u && tr.last_data_ptr != 0ULL);

    /* Second identical draw hits the shader cache. */
    nv9x_glide_draw_triangle(&ctx, &a, &b, &c);
    assert(ctx.shader_cache.hits >= 1u);
    assert(ctx.draw_count == 2u);

    nv9x_glide_ctx_destroy(&ctx);

    /* BoardType=1 -> Single-TMU Voodoo1 fallback. */
    assert(nv9x_config_set_kv(&cfg, "Glide", "BoardType", 1u) == 0);
    assert(nv9x_glide_ctx_init(&ctx, &cfg, 2u, NV9X_SM_ARCH_AD10X) == 0);
    assert(nv9x_glide_sst_win_open(&ctx, GR_RESOLUTION_640x480,
                                   GR_REFRESH_60Hz, GR_COLORFORMAT_ARGB,
                                   GR_ORIGIN_UPPER_LEFT, 2, 1) == 1u);
    assert(nv9x_glide_sst_query_hardware(&ctx, &hw) == FXTRUE);
    assert(hw.SSTs[0].type == GR_SSTTYPE_VOODOO);
    assert(hw.SSTs[0].sstBoard.VoodooConfig.nTexelfx == 1);
    assert(hw.SSTs[0].sstBoard.VoodooConfig.fbRam == 4);
    assert(hw.SSTs[0].sstBoard.VoodooConfig.tmuConfig[0].tmuRam == 4);

    nv9x_glide_tex_combine(&ctx, GR_TMU1,
                           GR_COMBINE_FUNCTION_LOCAL, GR_COMBINE_FACTOR_NONE,
                           GR_COMBINE_FUNCTION_LOCAL, GR_COMBINE_FACTOR_NONE,
                           FXFALSE, FXFALSE, FXFALSE);
    nv9x_glide_tex_combine(&ctx, GR_TMU0,
                           GR_COMBINE_FUNCTION_LOCAL, GR_COMBINE_FACTOR_NONE,
                           GR_COMBINE_FUNCTION_LOCAL, GR_COMBINE_FACTOR_NONE,
                           FXFALSE, FXFALSE, FXFALSE);
    nv9x_glide_color_combine(&ctx, GR_COMBINE_FUNCTION_SCALE_OTHER,
                             GR_COMBINE_FACTOR_LOCAL,
                             GR_COMBINE_LOCAL_ITERATED,
                             GR_COMBINE_OTHER_TEXTURE, FXFALSE);
    nv9x_glide_draw_triangle(&ctx, &a, &b, &c);
    assert(ctx.last_shader_num_textures == 1u);

    nv9x_glide_ctx_destroy(&ctx);
    printf("[PASS] test_dual_tmu_voodoo2_and_voodoo1_fallback\n");
}

static void test_palette_ncc_fog_and_gamma(void)
{
    nv9x_glide_ctx_t ctx;
    nv9x_config_t cfg;
    GuTexPalette pal;
    GuNccTable ncc;
    GrFog_t fog[GR_FOG_TABLE_SIZE];
    uint8_t p8_src[4] = { 0u, 1u, 128u, 255u };
    uint32_t rgba_out[4];
    uint8_t yiq_src[2];
    uint16_t ayiq_src[2];
    uint32_t i;

    nv9x_config_init_defaults(&cfg);
    assert(nv9x_glide_ctx_init(&ctx, &cfg, 2u, NV9X_SM_ARCH_GA102) == 0);

    /* P_8 256-entry palette download + decode. */
    memset(&pal, 0, sizeof(pal));
    pal.data[0] = 0xFF112233u;
    pal.data[1] = 0xFF445566u;
    pal.data[128] = 0xFF778899u;
    pal.data[255] = 0xFFAABBCCu;
    nv9x_glide_tex_download_table(&ctx, GR_TMU0, GR_TEXTABLE_PALETTE, &pal);
    assert(nv9x_glide_decode_p8_to_argb8888(&ctx, p8_src, 4u, rgba_out) == 0);
    assert(rgba_out[0] == 0xFF112233u);
    assert(rgba_out[1] == 0xFF445566u);
    assert(rgba_out[2] == 0xFF778899u);
    assert(rgba_out[3] == 0xFFAABBCCu);

    /* YIQ_422 & AYIQ_8422 NCC table decode with clamping. */
    memset(&ncc, 0, sizeof(ncc));
    ncc.yRGB[5] = 100;
    ncc.iRGB[1][0] = 200; ncc.iRGB[1][1] = -50; ncc.iRGB[1][2] = 20;
    ncc.qRGB[2][0] = 10;  ncc.qRGB[2][1] = -80; ncc.qRGB[2][2] = 30;
    ncc.yRGB[15] = 250;
    ncc.iRGB[0][0] = -10; ncc.iRGB[0][1] = 10; ncc.iRGB[0][2] = -200;
    ncc.qRGB[3][0] = 5;   ncc.qRGB[3][1] = 20; ncc.qRGB[3][2] = -100;
    nv9x_glide_tex_download_table(&ctx, GR_TMU0, GR_TEXTABLE_NCC0, &ncc);

    yiq_src[0] = (uint8_t)((5u << 4) | (1u << 2) | 2u);
    yiq_src[1] = (uint8_t)((15u << 4) | (0u << 2) | 3u);
    assert(nv9x_glide_decode_yiq422_to_argb8888(&ctx, 0u, yiq_src, 2u,
                                               rgba_out) == 0);
    /* (100+200+10=255, 100-50-80=0, 100+20+30=150) */
    assert(rgba_out[0] == 0xFFFF0096u);
    /* (250-10+5=245, 250+10+20=255, 250-200-100=0) */
    assert(rgba_out[1] == 0xFFF5FF00u);

    ayiq_src[0] = (uint16_t)((0x80u << 8) | yiq_src[0]);
    ayiq_src[1] = (uint16_t)((0x2Au << 8) | yiq_src[1]);
    assert(nv9x_glide_decode_ayiq8422_to_argb8888(&ctx, 0u, ayiq_src, 2u,
                                                  rgba_out) == 0);
    assert(rgba_out[0] == 0x80FF0096u);
    assert(rgba_out[1] == 0x2AF5FF00u);

    /* 64-entry fog table upload. */
    for (i = 0u; i < GR_FOG_TABLE_SIZE; ++i) {
        fog[i] = (GrFog_t)(i * 4u);
    }
    nv9x_glide_fog_table(&ctx, fog);
    assert(memcmp(ctx.fog_table, fog, sizeof(fog)) == 0);
    assert(count_pb_method(ctx.pb_buf, ctx.pb.count_dwords,
                           NV9X_GLIDE_METH_FOG_TABLE) == GR_FOG_TABLE_SIZE / 4u);

    /* Gamma LUT monotonic and strictly brighter for gamma > 1.0 (default 1300). */
    assert(ctx.gamma_milli == 1300u);
    assert(ctx.gamma_lut.red[0] == 0u);
    assert(ctx.gamma_lut.red[255] == 0xFFFFu);
    assert(ctx.gamma_lut.red[128] > (uint16_t)(128u * 257u));
    for (i = 1u; i < 256u; ++i) {
        assert(ctx.gamma_lut.red[i] >= ctx.gamma_lut.red[i - 1u]);
    }
    nv9x_glide_gamma_correction_value(&ctx, 1.8f);
    assert(ctx.gamma_milli == 1800u);
    assert(ctx.gamma_lut.red[128] > (uint16_t)(128u * 257u));

    nv9x_glide_ctx_destroy(&ctx);
    printf("[PASS] test_palette_ncc_fog_and_gamma\n");
}

static void test_lfb_lock_bar1_staging_bit_exact(void)
{
    nv9x_glide_ctx_t ctx;
    nv9x_config_t cfg;
    uint8_t *bar1_mock;
    GrLfbInfo_t winfo, rinfo;
    uint16_t *dst;
    const uint16_t *src;
    static const uint16_t patterns[8] = {
        0x0000u, 0xFFFFu, 0x8000u, 0x7FFFu,
        0x1234u, 0xF800u, 0x07E0u, 0x001Fu
    };
    uint32_t i;

    bar1_mock = (uint8_t *)calloc(1u, 4u * 1024u * 1024u);
    assert(bar1_mock != NULL);

    nv9x_config_init_defaults(&cfg);
    cfg.glide_lfb_mode = 1u; /* FullSync */
    assert(nv9x_glide_ctx_init(&ctx, &cfg, 2u, NV9X_SM_ARCH_GA102) == 0);
    nv9x_glide_ctx_set_bar1_dos(&ctx, bar1_mock, 4u * 1024u * 1024u);
    assert(nv9x_glide_sst_win_open(&ctx, GR_RESOLUTION_320x200,
                                   GR_REFRESH_60Hz, GR_COLORFORMAT_ARGB,
                                   GR_ORIGIN_UPPER_LEFT, 2, 1) == 1u);

    /* RGB565 write -> readback bit-exact. */
    memset(&winfo, 0, sizeof(winfo));
    winfo.size = (int)sizeof(winfo);
    assert(nv9x_glide_lfb_lock(&ctx, GR_LFB_WRITE_ONLY, GR_BUFFER_BACKBUFFER,
                               GR_LFBWRITEMODE_565, GR_ORIGIN_UPPER_LEFT,
                               FXFALSE, &winfo) == FXTRUE);
    assert(winfo.lfbPtr != NULL && winfo.strideInBytes == 320u * 2u);
    dst = (uint16_t *)winfo.lfbPtr;
    for (i = 0u; i < 320u * 200u; ++i) {
        dst[i] = patterns[i & 7u];
    }
    assert(nv9x_glide_lfb_unlock(&ctx, GR_LFB_WRITE_ONLY,
                                 GR_BUFFER_BACKBUFFER) == FXTRUE);

    memset(&rinfo, 0, sizeof(rinfo));
    rinfo.size = (int)sizeof(rinfo);
    assert(nv9x_glide_lfb_lock(&ctx, GR_LFB_READ_ONLY, GR_BUFFER_BACKBUFFER,
                               GR_LFBWRITEMODE_565, GR_ORIGIN_UPPER_LEFT,
                               FXFALSE, &rinfo) == FXTRUE);
    src = (const uint16_t *)rinfo.lfbPtr;
    for (i = 0u; i < 320u * 200u; ++i) {
        assert(src[i] == patterns[i & 7u]);
    }
    assert(nv9x_glide_lfb_unlock(&ctx, GR_LFB_READ_ONLY,
                                 GR_BUFFER_BACKBUFFER) == FXTRUE);

    /* ARGB1555 write -> readback bit-exact. */
    memset(&winfo, 0, sizeof(winfo));
    winfo.size = (int)sizeof(winfo);
    assert(nv9x_glide_lfb_lock(&ctx, GR_LFB_WRITE_ONLY, GR_BUFFER_FRONTBUFFER,
                               GR_LFBWRITEMODE_1555, GR_ORIGIN_UPPER_LEFT,
                               FXFALSE, &winfo) == FXTRUE);
    dst = (uint16_t *)winfo.lfbPtr;
    for (i = 0u; i < 320u * 200u; ++i) {
        dst[i] = (uint16_t)(patterns[(i + 3u) & 7u] ^ 0xA55Au);
    }
    assert(nv9x_glide_lfb_unlock(&ctx, GR_LFB_WRITE_ONLY,
                                 GR_BUFFER_FRONTBUFFER) == FXTRUE);

    memset(&rinfo, 0, sizeof(rinfo));
    rinfo.size = (int)sizeof(rinfo);
    assert(nv9x_glide_lfb_lock(&ctx, GR_LFB_READ_ONLY, GR_BUFFER_FRONTBUFFER,
                               GR_LFBWRITEMODE_1555, GR_ORIGIN_UPPER_LEFT,
                               FXFALSE, &rinfo) == FXTRUE);
    src = (const uint16_t *)rinfo.lfbPtr;
    for (i = 0u; i < 320u * 200u; ++i) {
        assert(src[i] == (uint16_t)(patterns[(i + 3u) & 7u] ^ 0xA55Au));
    }
    assert(nv9x_glide_lfb_unlock(&ctx, GR_LFB_READ_ONLY,
                                 GR_BUFFER_FRONTBUFFER) == FXTRUE);

    /* Z16 write -> readback bit-exact. */
    memset(&winfo, 0, sizeof(winfo));
    winfo.size = (int)sizeof(winfo);
    assert(nv9x_glide_lfb_lock(&ctx, GR_LFB_WRITE_ONLY, GR_BUFFER_AUXBUFFER,
                               GR_LFBWRITEMODE_ZA16, GR_ORIGIN_UPPER_LEFT,
                               FXFALSE, &winfo) == FXTRUE);
    dst = (uint16_t *)winfo.lfbPtr;
    for (i = 0u; i < 320u * 200u; ++i) {
        dst[i] = (uint16_t)(i & 0xFFFFu);
    }
    assert(nv9x_glide_lfb_unlock(&ctx, GR_LFB_WRITE_ONLY,
                                 GR_BUFFER_AUXBUFFER) == FXTRUE);

    memset(&rinfo, 0, sizeof(rinfo));
    rinfo.size = (int)sizeof(rinfo);
    assert(nv9x_glide_lfb_lock(&ctx, GR_LFB_READ_ONLY, GR_BUFFER_AUXBUFFER,
                               GR_LFBWRITEMODE_ZA16, GR_ORIGIN_UPPER_LEFT,
                               FXFALSE, &rinfo) == FXTRUE);
    src = (const uint16_t *)rinfo.lfbPtr;
    for (i = 0u; i < 320u * 200u; ++i) {
        assert(src[i] == (uint16_t)(i & 0xFFFFu));
    }
    assert(nv9x_glide_lfb_unlock(&ctx, GR_LFB_READ_ONLY,
                                 GR_BUFFER_AUXBUFFER) == FXTRUE);

    assert(count_pb_method(ctx.pb_buf, ctx.pb.count_dwords,
                           NV9X_GLIDE_METH_LFB_SYNC) >= 3u);

    nv9x_glide_ctx_destroy(&ctx);
    free(bar1_mock);
    printf("[PASS] test_lfb_lock_bar1_staging_bit_exact\n");
}

static void test_glide3x_vertex_layout_and_guardband_passthrough(void)
{
    typedef struct custom_vtx {
        float    x, y, z, w;
        uint32_t pargb;
        float    s0, t0;
    } custom_vtx_t;

    nv9x_glide_ctx_t ctx;
    nv9x_config_t cfg;
    custom_vtx_t verts[3];
    void *ptrs[3];
    FxI32 val = 0;

    nv9x_config_init_defaults(&cfg);
    assert(nv9x_glide_ctx_init(&ctx, &cfg, 3u, NV9X_SM_ARCH_GA102) == 0);
    assert(nv9x_glide_sst_win_open(&ctx, GR_RESOLUTION_640x480,
                                   GR_REFRESH_60Hz, GR_COLORFORMAT_ARGB,
                                   GR_ORIGIN_UPPER_LEFT, 2, 1) == 1u);

    assert(nv9x_glide3_get(&ctx, GR_NUM_TMU, 4u, &val) == 4u && val == 2);
    assert(nv9x_glide3_get(&ctx, GR_MEMORY_FB, 4u, &val) == 4u &&
           val == 4 * 1024 * 1024);
    assert(nv9x_glide3_get(&ctx, GR_MEMORY_TMU, 4u, &val) == 4u &&
           val == 4 * 1024 * 1024);
    assert(nv9x_glide3_get(&ctx, GR_MAX_TEXTURE_SIZE, 4u, &val) == 4u &&
           val == 256);
    assert(nv9x_glide3_get(&ctx, GR_FOG_TABLE_ENTRIES, 4u, &val) == 4u &&
           val == 64);
    assert(nv9x_glide3_get(&ctx, GR_GAMMA_TABLE_ENTRIES, 4u, &val) == 4u &&
           val == 256);
    assert(strcmp(nv9x_glide3_get_string(&ctx, GR_HARDWARE), "Voodoo2") == 0);
    assert(strcmp(nv9x_glide3_get_string(&ctx, GR_VENDOR),
                  "3Dfx Interactive Inc.") == 0);
    assert(strcmp(nv9x_glide3_get_string(&ctx, GR_VERSION), "3.0") == 0);

    nv9x_glide3_vertex_layout(&ctx, GR_PARAM_XY, 0, GR_PARAM_ENABLE);
    nv9x_glide3_vertex_layout(&ctx, GR_PARAM_Z, 8, GR_PARAM_ENABLE);
    nv9x_glide3_vertex_layout(&ctx, GR_PARAM_W, 12, GR_PARAM_ENABLE);
    nv9x_glide3_vertex_layout(&ctx, GR_PARAM_PARGB, 16, GR_PARAM_ENABLE);
    nv9x_glide3_vertex_layout(&ctx, GR_PARAM_ST0, 20, GR_PARAM_ENABLE);

    /* Glide 3.0 skips 3<<18 / 3<<22 snap bias stripping and +0.5f shift. */
    verts[0].x = -0.25f; verts[0].y = -12.5f; verts[0].z = 0.5f; verts[0].w = 1.0f;
    verts[1].x = 12582912.0f + 100.0f; verts[1].y = 786432.0f + 100.0625f;
    verts[1].z = 0.5f; verts[1].w = 1.0f;
    verts[2].x = 320.25f; verts[2].y = 240.75f; verts[2].z = 0.5f; verts[2].w = 1.0f;
    verts[0].pargb = verts[1].pargb = verts[2].pargb = 0xFFFFFFFFu;
    verts[0].s0 = 0.0f; verts[0].t0 = 0.0f;
    verts[1].s0 = 1.0f; verts[1].t0 = 0.0f;
    verts[2].s0 = 0.5f; verts[2].t0 = 1.0f;
    ptrs[0] = &verts[0];
    ptrs[1] = &verts[1];
    ptrs[2] = &verts[2];

    nv9x_glide3_draw_vertex_array(&ctx, GR_TRIANGLES, 3u, ptrs);
    assert(ctx.draw_count == 1u);
    assert(ctx.last_verts[0].x == -0.25f && ctx.last_verts[0].y == -12.5f);
    assert(ctx.last_verts[1].x == 12583012.0f && ctx.last_verts[1].y == 786532.0625f);
    assert(ctx.last_verts[2].x == 320.25f && ctx.last_verts[2].y == 240.75f);

    /* Contiguous draw also passes guard-band coordinates directly. */
    nv9x_glide3_draw_vertex_array_contiguous(&ctx, GR_TRIANGLES, 3u,
                                             verts, (FxU32)sizeof(custom_vtx_t));
    assert(ctx.draw_count == 2u);
    assert(ctx.last_verts[0].x == -0.25f && ctx.last_verts[0].y == -12.5f);
    assert(ctx.last_verts[1].x == 12583012.0f && ctx.last_verts[1].y == 786532.0625f);

    /* Invalid stride is rejected cleanly. */
    nv9x_glide3_draw_vertex_array_contiguous(&ctx, GR_TRIANGLES, 3u, verts, 4u);
    assert(ctx.draw_count == 2u);

    nv9x_glide_ctx_destroy(&ctx);
    printf("[PASS] test_glide3x_vertex_layout_and_guardband_passthrough\n");
}

static void test_cross_built_artifacts_pe_and_ovl(void)
{
    static const char *const g2_exports[] = {
        "grGlideInit",
        "grGlideShutdown",
        "grSstQueryHardware",
        "grSstSelect",
        "grSstWinOpen",
        "grSstWinClose",
        "grBufferClear",
        "grBufferSwap",
        "grDrawTriangle",
        "grColorCombine",
        "grAlphaCombine",
        "grTexCombine",
        "grTexDownloadMipMap",
        "grTexDownloadTable",
        "grTexSource",
        "grFogMode",
        "grFogTable",
        "grChromakeyMode",
        "grChromakeyValue",
        "grGammaCorrectionValue",
        "grLfbLock",
        "grLfbUnlock"
    };
    static const char *const g3_exports[] = {
        "grGlideInit",
        "grGlideShutdown",
        "grSstSelect",
        "grSstWinOpen",
        "grSstWinClose",
        "grBufferClear",
        "grBufferSwap",
        "grColorCombine",
        "grAlphaCombine",
        "grTexCombine",
        "grTexDownloadMipMap",
        "grTexDownloadTable",
        "grTexSource",
        "grFogMode",
        "grFogTable",
        "grGammaCorrectionValue",
        "grLfbLock",
        "grLfbUnlock",
        "grVertexLayout",
        "grDrawVertexArray",
        "grDrawVertexArrayContiguous",
        "grGet",
        "grGetString"
    };
    size_t ovl_sz = 0u;
    uint8_t *ovl;
    uint32_t le_off;
    uint16_t cpu_type;
    uint32_t module_flags;

    assert_pe_exports_and_imports(NV9X_GLIDE2X_DLL, g2_exports,
                                  sizeof(g2_exports) / sizeof(g2_exports[0]));
    assert_pe_exports_and_imports(NV9X_GLIDE3X_DLL, g3_exports,
                                  sizeof(g3_exports) / sizeof(g3_exports[0]));

    /* Verify Watcom 32-bit LE DOS overlay image (DOS/4GW, DOS/32A, PMODE/W, CauseWay). */
    ovl = load_file(NV9X_GLIDE2X_OVL, &ovl_sz);
    assert(ovl_sz >= 256u);
    if (ovl[0] == 'M' && ovl[1] == 'Z') {
        le_off = rd_le32(ovl + 0x3Cu);
        assert((size_t)le_off + 0x40u <= ovl_sz);
    } else {
        le_off = 0u;
    }
    assert(ovl[le_off] == 'L' && ovl[le_off + 1u] == 'E');
    cpu_type = rd_le16(ovl + le_off + 0x08u);
    assert(cpu_type >= 2u); /* LE spec: 2 = 80386, 3 = 80486, 4 = Pentium */
    module_flags = rd_le32(ovl + le_off + 0x10u);
    assert((module_flags & 0x00008000u) != 0u); /* Library/DLL module flag */
    {
        uint32_t res_off = le_off + rd_le32(ovl + le_off + 0x58u);
        uint32_t found_exports = 0u;
        size_t pos = res_off;
        assert(pos < ovl_sz);
        while (pos < ovl_sz && ovl[pos] != 0u) {
            uint8_t nlen = ovl[pos];
            assert(pos + 1u + (size_t)nlen + 2u <= ovl_sz);
            if ((nlen == 11u && memcmp(ovl + pos + 1u, "grGlideInit", 11u) == 0) ||
                (nlen == 14u && memcmp(ovl + pos + 1u, "grDrawTriangle", 14u) == 0) ||
                (nlen == 12u && memcmp(ovl + pos + 1u, "grTexCombine", 12u) == 0) ||
                (nlen == 9u  && memcmp(ovl + pos + 1u, "grLfbLock", 9u) == 0) ||
                (nlen == 11u && memcmp(ovl + pos + 1u, "grLfbUnlock", 11u) == 0)) {
                found_exports += 1u;
            }
            pos += 1u + (size_t)nlen + 2u;
        }
        assert(found_exports == 5u);
    }
    free(ovl);

    printf("[PASS] test_cross_built_artifacts_pe_and_ovl\n");
}

static uint32_t read_pb_last_u32(const uint32_t *pb, uint32_t dwords,
                                 uint32_t target_method, uint32_t *out_word0,
                                 uint32_t *out_word1)
{
    uint32_t pos = 0u;
    uint32_t hits = 0u;

    while (pos < dwords) {
        uint32_t hdr = pb[pos++];
        uint32_t op = hdr >> 29;
        uint32_t count = (hdr >> 16) & 0x1FFFu;
        uint32_t method = (hdr & 0x1FFFu) << 2;

        assert(op == NV9X_PB_OP_INC_METHOD || op == NV9X_PB_OP_NON_INC ||
               op == NV9X_PB_OP_ONE_INC);
        assert(pos + count <= dwords);
        if (method == target_method && count >= 1u) {
            hits += 1u;
            if (out_word0 != NULL) {
                *out_word0 = pb[pos];
            }
            if (out_word1 != NULL && count >= 2u) {
                *out_word1 = pb[pos + 1u];
            }
        }
        pos += count;
    }
    return hits;
}

typedef struct glide_chunk_capture {
    uint32_t draw_calls;
    uint32_t end_draw_counts[8];
    uint32_t first_xy_x_bits[8];
    uint32_t second_xy_x_bits[8];
    uint32_t last_xy_x_bits[8];
} glide_chunk_capture_t;

static int mock_chunk_ioctl(void *user_ctx, uint32_t code,
                            const void *in_buf, uint32_t in_len,
                            void *out_buf, uint32_t out_len,
                            uint32_t *bytes_ret)
{
    glide_chunk_capture_t *cap = (glide_chunk_capture_t *)user_ctx;
    nv9x_glide_req_t req;
    const uint32_t *pb;
    uint32_t dwords;
    uint32_t pos = 0u;
    uint32_t idx;
    uint32_t xy_seen = 0u;

    assert(code == NV9X_IOCTL_GLIDE_DISPATCH);
    assert(in_buf != NULL && in_len == (uint32_t)sizeof(req));
    memcpy(&req, in_buf, sizeof(req));
    if (req.opcode == NV9X_GLIDE_OP_DRAW) {
        idx = cap->draw_calls;
        assert(idx < 8u);
        pb = (const uint32_t *)(uintptr_t)req.data_user_ptr;
        dwords = req.data_bytes / 4u;
        while (pos < dwords) {
            uint32_t hdr = pb[pos++];
            uint32_t count = (hdr >> 16) & 0x1FFFu;
            uint32_t method = (hdr & 0x1FFFu) << 2;
            assert(pos + count <= dwords);
            if (method == NV9X_GLIDE_METH_VERTEX_XY && count == 2u) {
                if (xy_seen == 0u) {
                    cap->first_xy_x_bits[idx] = pb[pos];
                } else if (xy_seen == 1u) {
                    cap->second_xy_x_bits[idx] = pb[pos];
                }
                cap->last_xy_x_bits[idx] = pb[pos];
                xy_seen += 1u;
            } else if (method == NV9X_GLIDE_METH_END_DRAW && count == 1u) {
                cap->end_draw_counts[idx] = pb[pos];
            }
            pos += count;
        }
        assert(cap->end_draw_counts[idx] == xy_seen);
        cap->draw_calls += 1u;
    }
    if (out_buf != NULL && out_len >= (uint32_t)sizeof(req)) {
        req.status = 0u;
        memcpy(out_buf, &req, sizeof(req));
        if (bytes_ret != NULL) {
            *bytes_ret = (uint32_t)sizeof(req);
        }
    }
    return 0;
}

static void test_dual_tmu_pb_wrap_no_drop(void)
{
    typedef struct vtx16 {
        float x, y, s0, t0, s1, t1;
    } vtx16_t;

    nv9x_glide_ctx_t ctx;
    nv9x_config_t cfg;
    vtx16_t verts[16];
    uint32_t i;
    uint32_t end_val = 0u;
    uint32_t last_x_bits = 0u;
    uint32_t last_y_bits = 0u;
    float last_x = 0.0f;
    float last_y = 0.0f;

    nv9x_config_init_defaults(&cfg);
    assert(nv9x_glide_ctx_init(&ctx, &cfg, 3u, NV9X_SM_ARCH_GA102) == 0);
    assert(nv9x_glide_sst_win_open(&ctx, GR_RESOLUTION_640x480,
                                   GR_REFRESH_60Hz, GR_COLORFORMAT_ARGB,
                                   GR_ORIGIN_UPPER_LEFT, 2, 1) == 1u);
    nv9x_glide3_vertex_layout(&ctx, GR_PARAM_XY, 0, GR_PARAM_ENABLE);
    nv9x_glide3_vertex_layout(&ctx, GR_PARAM_ST0, 8, GR_PARAM_ENABLE);
    nv9x_glide3_vertex_layout(&ctx, GR_PARAM_ST1, 16, GR_PARAM_ENABLE);

    for (i = 0u; i < 16u; ++i) {
        verts[i].x = (float)i;
        verts[i].y = (float)(i + 100u);
        verts[i].s0 = 0.25f;
        verts[i].t0 = 0.5f;
        verts[i].s1 = 0.75f;
        verts[i].t1 = 0.125f;
    }

    /*
     * Position pushbuffer with exactly 275 dwords remaining. Old reservation
     * (16 + 16*16 = 272 <= 275) failed to wrap and dropped UV1/END_DRAW on
     * Dual-TMU (17 dwords/vert -> 281 dwords actual, 288 reserved).
     */
    ctx.pb.count_dwords = NV9X_GLIDE_PB_CAP_DWORDS - 275u;
    ctx.pb.cur = ctx.pb.base + ctx.pb.count_dwords;
    assert(nv9x_pb_remaining(&ctx.pb) == 275u);

    nv9x_glide3_draw_vertex_array_contiguous(&ctx, GR_POINTS, 16u,
                                             verts, (FxU32)sizeof(vtx16_t));

    assert(ctx.draw_count == 1u);
    assert(ctx.pb.count_dwords == 281u); /* BIND(5)+BEGIN(2)+16*17(272)+END(2) */
    assert(count_pb_method(ctx.pb_buf, ctx.pb.count_dwords,
                           NV9X_GLIDE_METH_BIND_SHADER) == 1u);
    assert(count_pb_method(ctx.pb_buf, ctx.pb.count_dwords,
                           NV9X_GLIDE_METH_VERTEX_UV1) == 16u);
    assert(read_pb_last_u32(ctx.pb_buf, ctx.pb.count_dwords,
                            NV9X_GLIDE_METH_END_DRAW, &end_val, NULL) == 1u);
    assert(end_val == 16u);
    assert(read_pb_last_u32(ctx.pb_buf, ctx.pb.count_dwords,
                            NV9X_GLIDE_METH_VERTEX_XY,
                            &last_x_bits, &last_y_bits) == 16u);
    memcpy(&last_x, &last_x_bits, sizeof(last_x));
    memcpy(&last_y, &last_y_bits, sizeof(last_y));
    assert(last_x == 15.0f && last_y == 115.0f);

    nv9x_glide_ctx_destroy(&ctx);
    printf("[PASS] test_dual_tmu_pb_wrap_no_drop\n");
}

static void test_glide3x_large_vertex_array_and_stride_overflow(void)
{
    typedef struct vtx_xy {
        float x, y;
    } vtx_xy_t;

    nv9x_glide_ctx_t ctx;
    nv9x_config_t cfg;
    vtx_xy_t verts[140];
    void *ptrs[40];
    glide_chunk_capture_t cap;
    uint32_t i;
    uint32_t end_val = 0u;
    uint32_t last_x_bits = 0u;
    uint32_t last_y_bits = 0u;
    float fx = 0.0f;
    float fy = 0.0f;

    memset(&cap, 0, sizeof(cap));
    nv9x_config_init_defaults(&cfg);
    assert(nv9x_glide_ctx_init(&ctx, &cfg, 3u, NV9X_SM_ARCH_GA102) == 0);
    nv9x_glide_ctx_set_transport(&ctx, mock_chunk_ioctl, &cap);
    assert(nv9x_glide_sst_win_open(&ctx, GR_RESOLUTION_640x480,
                                   GR_REFRESH_60Hz, GR_COLORFORMAT_ARGB,
                                   GR_ORIGIN_UPPER_LEFT, 2, 1) == 1u);
    nv9x_glide3_vertex_layout(&ctx, GR_PARAM_XY, 0, GR_PARAM_ENABLE);

    for (i = 0u; i < 140u; ++i) {
        verts[i].x = (float)i;
        verts[i].y = (float)(i * 2u);
        if (i < 40u) {
            ptrs[i] = &verts[i];
        }
    }

    /* 40-vertex pointer array: ALL 40 emitted (previously truncated to 16). */
    nv9x_glide3_draw_vertex_array(&ctx, GR_TRIANGLES, 40u, ptrs);
    assert(ctx.draw_count == 1u);
    assert(cap.draw_calls == 1u);
    assert(cap.end_draw_counts[0] == 40u);
    memcpy(&fx, &cap.last_xy_x_bits[0], sizeof(fx));
    assert(fx == 39.0f);
    assert(read_pb_last_u32(ctx.pb_buf, ctx.pb.count_dwords,
                            NV9X_GLIDE_METH_END_DRAW, &end_val, NULL) == 1u);
    assert(end_val == 40u);
    assert(read_pb_last_u32(ctx.pb_buf, ctx.pb.count_dwords,
                            NV9X_GLIDE_METH_VERTEX_XY,
                            &last_x_bits, &last_y_bits) == 40u);
    memcpy(&fx, &last_x_bits, sizeof(fx));
    memcpy(&fy, &last_y_bits, sizeof(fy));
    assert(fx == 39.0f && fy == 78.0f);

    /* NULL beyond index 15 must reject entire draw without partial emit. */
    ptrs[39] = NULL;
    nv9x_glide3_draw_vertex_array(&ctx, GR_TRIANGLES, 40u, ptrs);
    assert(ctx.draw_count == 1u);
    assert(cap.draw_calls == 1u);

    /* 40-vertex contiguous GR_TRIANGLE_STRIP emits all 40 vertices. */
    nv9x_glide3_draw_vertex_array_contiguous(&ctx, GR_TRIANGLE_STRIP, 40u,
                                             verts, (FxU32)sizeof(vtx_xy_t));
    assert(ctx.draw_count == 2u);
    assert(cap.draw_calls == 2u);
    assert(cap.end_draw_counts[1] == 40u);
    memcpy(&fx, &cap.last_xy_x_bits[1], sizeof(fx));
    assert(fx == 39.0f);

    /* 140-vertex contiguous GR_TRIANGLE_STRIP chunks cleanly (118 + 24). */
    nv9x_glide3_draw_vertex_array_contiguous(&ctx, GR_TRIANGLE_STRIP, 140u,
                                             verts, (FxU32)sizeof(vtx_xy_t));
    assert(ctx.draw_count == 4u);
    assert(cap.draw_calls == 4u);
    assert(cap.end_draw_counts[2] == 118u);
    assert(cap.end_draw_counts[3] == 24u);
    /* Verify even-winding strip continuation repeats vertices [116, 117]. */
    memcpy(&fx, &cap.first_xy_x_bits[3], sizeof(fx));
    assert(fx == 116.0f);
    memcpy(&fx, &cap.second_xy_x_bits[3], sizeof(fx));
    assert(fx == 117.0f);
    memcpy(&fx, &cap.last_xy_x_bits[3], sizeof(fx));
    assert(fx == 139.0f);

    /* Huge count * stride overflow is rejected cleanly without touching memory. */
    nv9x_glide3_draw_vertex_array_contiguous(&ctx, GR_TRIANGLES,
                                             0xFFFFFFFFu, verts, 0xFFFFFFFFu);
    assert(ctx.draw_count == 4u);
    assert(cap.draw_calls == 4u);

    nv9x_glide_ctx_destroy(&ctx);
    printf("[PASS] test_glide3x_large_vertex_array_and_stride_overflow\n");
}

int main(void)
{
    test_glide2x_selective_snap_bias_and_negative_guardband_coords();
    test_dual_tmu_voodoo2_and_voodoo1_fallback();
    test_palette_ncc_fog_and_gamma();
    test_lfb_lock_bar1_staging_bit_exact();
    test_glide3x_vertex_layout_and_guardband_passthrough();
    test_dual_tmu_pb_wrap_no_drop();
    test_glide3x_large_vertex_array_and_stride_overflow();
    test_cross_built_artifacts_pe_and_ovl();
    printf("ALL M4 GLIDE TESTS PASSED\n");
    return 0;
}
