/* SPDX-License-Identifier: MIT */
/*
 * Unit tests for Task 11: Embedded zero-dependency IR -> 128-bit SM86/SM89
 * SASS compiler and 8 MB LRU shader cache.
 */

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_pci_ids.h"
#include "sm8x_ir.h"

/* DirectX 8 bytecode helpers (public Microsoft d3d8types.h token encoding). */
#define D3DVS_VER(maj, min) (0xFFFE0000u | (((uint32_t)(maj)) << 8) | ((uint32_t)(min)))
#define D3DPS_VER(maj, min) (0xFFFF0000u | (((uint32_t)(maj)) << 8) | ((uint32_t)(min)))

#define D3DSIO_NOP        0u
#define D3DSIO_MOV        1u
#define D3DSIO_ADD        2u
#define D3DSIO_SUB        3u
#define D3DSIO_MAD        4u
#define D3DSIO_MUL        5u
#define D3DSIO_RCP        6u
#define D3DSIO_RSQ        7u
#define D3DSIO_DP3        8u
#define D3DSIO_DP4        9u
#define D3DSIO_MIN        10u
#define D3DSIO_MAX        11u
#define D3DSIO_SLT        12u
#define D3DSIO_SGE        13u
#define D3DSIO_LIT        16u
#define D3DSIO_DST        17u
#define D3DSIO_LRP        18u
#define D3DSIO_FRC        19u
#define D3DSIO_M4x4       20u
#define D3DSIO_TEXCOORD   64u
#define D3DSIO_TEXKILL    65u
#define D3DSIO_TEX        66u
#define D3DSIO_TEXBEM     67u
#define D3DSIO_EXPP       78u
#define D3DSIO_LOGP       79u
#define D3DSIO_CND        80u
#define D3DSIO_DEF        81u
#define D3DSIO_CMP        88u
#define D3DSIO_BEM        89u
#define D3DSIO_COMMENT(n) (0x0000FFFEu | (((uint32_t)(n)) << 16))
#define D3DSIO_END        0x0000FFFFu

#define D3DSPR_TEMP       0u
#define D3DSPR_INPUT      1u
#define D3DSPR_CONST      2u
#define D3DSPR_ADDR       3u /* also D3DSPR_TEXTURE in PS */
#define D3DSPR_RASTOUT    4u
#define D3DSPR_ATTROUT    5u
#define D3DSPR_TEXCRDOUT  6u

#define D3DSP_SWZ(x, y, z, w) \
    (((uint32_t)(x) & 3u) | (((uint32_t)(y) & 3u) << 2) | \
     (((uint32_t)(z) & 3u) << 4) | (((uint32_t)(w) & 3u) << 6))
#define SWZ_XYZW D3DSP_SWZ(0u, 1u, 2u, 3u)
#define SWZ_XXXX D3DSP_SWZ(0u, 0u, 0u, 0u)
#define SWZ_YYYY D3DSP_SWZ(1u, 1u, 1u, 1u)
#define SWZ_ZZZZ D3DSP_SWZ(2u, 2u, 2u, 2u)
#define SWZ_WWWW D3DSP_SWZ(3u, 3u, 3u, 3u)

#define D3DSRCMOD_NONE    0u
#define D3DSRCMOD_NEG     1u
#define D3DSRCMOD_COMP    6u

#define D3DSPDM_SATURATE  1u

static uint32_t enc_dst(uint32_t regtype, uint32_t num, uint32_t wmask,
                        uint32_t resmod, uint32_t shift)
{
    return 0x80000000u |
           ((regtype & 0x7u) << 28) |
           ((shift & 0xFu) << 24) |
           ((resmod & 0xFu) << 20) |
           ((wmask & 0xFu) << 16) |
           (num & 0x7FFu);
}

static uint32_t enc_src(uint32_t regtype, uint32_t num, uint32_t swz,
                        uint32_t srcmod, uint32_t rel)
{
    return 0x80000000u |
           ((regtype & 0x7u) << 28) |
           ((srcmod & 0xFu) << 24) |
           ((swz & 0xFFu) << 16) |
           ((rel & 1u) << 13) |
           (num & 0x7FFu);
}

static uint32_t f32_bits(float v)
{
    uint32_t u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static uint32_t read_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint64_t read_le64(const uint8_t *p)
{
    return (uint64_t)read_le32(p) | ((uint64_t)read_le32(p + 4) << 32);
}

static void assert_valid_binary(const nv9x_shader_bin_t *bin,
                                uint8_t expect_arch,
                                uint8_t expect_stage,
                                uint8_t expect_sph_type)
{
    uint32_t sph0;
    uint32_t sph18;
    uint32_t sph19;
    uint32_t code_bytes;
    const uint8_t *last_insn;
    uint64_t lo;
    uint64_t hi;
    uint32_t ctrl;

    assert(bin != NULL);
    assert(bin->bytes != NULL);
    assert(bin->sm_arch == expect_arch);
    assert(bin->stage == expect_stage);
    assert(bin->sph_type == expect_sph_type);
    assert(bin->num_gprs >= 1u && bin->num_gprs <= 32u);
    assert(bin->insn_count >= 1u);
    assert(bin->size_bytes == NV9X_SM8X_SPH_BYTES + bin->insn_count * 16u);
    assert((bin->size_bytes % 16u) == 0u);

    code_bytes = bin->size_bytes - NV9X_SM8X_SPH_BYTES;
    assert((code_bytes % 16u) == 0u);

    sph0 = read_le32(bin->bytes + 0u);
    assert((sph0 & 0x1Fu) == (uint32_t)expect_sph_type);
    assert(((sph0 >> 5) & 0x1Fu) == 3u); /* SPH v3 */
    if (expect_sph_type == NV9X_SPH_TYPE_1) {
        assert(((sph0 >> 10) & 0xFu) == 1u); /* Vertex */
    } else {
        assert(((sph0 >> 10) & 0xFu) == 5u); /* Fragment/Pixel */
    }

    sph18 = read_le32(bin->bytes + 72u);
    assert((sph18 & 0xFFu) == (uint32_t)expect_arch);
    assert(((sph18 >> 16) & 0xFFu) == (uint32_t)bin->num_gprs);
    assert(bin->bytes[74] >= 1u && bin->bytes[74] <= 32u);

    sph19 = read_le32(bin->bytes + 76u);
    if (expect_arch == NV9X_SM_ARCH_GA102) {
        assert((sph19 & NV9X_SM8X_FLAG_AMPERE_SM86) != 0u);
        assert((sph19 & NV9X_SM8X_FLAG_ADA_SM89) == 0u);
    } else {
        assert((sph19 & NV9X_SM8X_FLAG_ADA_SM89) != 0u);
        assert((sph19 & NV9X_SM8X_FLAG_AMPERE_SM86) == 0u);
    }

    /* Final 128-bit instruction must be unconditional EXIT (0x94D family). */
    last_insn = bin->bytes + bin->size_bytes - 16u;
    lo = read_le64(last_insn);
    hi = read_le64(last_insn + 8u);
    assert((lo & 0xFFFu) == 0x94Du);
    assert(((lo >> 12) & 0xFu) == 0x7u); /* PT (unconditional) */

    /* Control/stall/barrier word occupies bits [127:105] -> hi[63:41]. */
    ctrl = (uint32_t)(hi >> 41);
    assert((ctrl & 0xFu) >= 1u);             /* stall >= 1 */
    assert(((ctrl >> 5) & 0x7u) == 0x7u);    /* wrt_db = none */
    assert(((ctrl >> 8) & 0x7u) == 0x7u);    /* read_db = none */
}

static void test_portable_insn128_bitfields(void)
{
    sm8x_insn128_t insn;
    uint8_t raw[16];

    assert(sizeof(sm8x_insn128_t) == 16u);
    memset(&insn, 0, sizeof(insn));
    sm8x_insn_set_bits(&insn, 0u, 12u, 0x94Du);
    sm8x_insn_set_bits(&insn, 12u, 4u, 0x7u);
    /* Straddle the 64-bit boundary (bits 60..67). */
    sm8x_insn_set_bits(&insn, 60u, 8u, 0xABu);
    sm8x_insn_set_bits(&insn, 105u, 23u, 0x000EE5u);

    assert(sm8x_insn_get_bits(&insn, 0u, 12u) == 0x94Du);
    assert(sm8x_insn_get_bits(&insn, 12u, 4u) == 0x7u);
    assert(sm8x_insn_get_bits(&insn, 60u, 8u) == 0xABu);
    assert(sm8x_insn_get_bits(&insn, 105u, 23u) == 0x000EE5u);

    sm8x_insn_encode_le(&insn, raw);
    assert(raw[0] == 0x4Du && raw[1] == 0x79u);
    assert(raw[7] == 0xB0u && raw[8] == 0x0Au);
    assert(read_le64(raw) == insn.lo);
    assert(read_le64(raw + 8u) == insn.hi);
}

static void test_arch_validation_and_sm86_vs_sm89(void)
{
    nv9x_d3d_ff_key_t key;
    nv9x_shader_bin_t b86;
    nv9x_shader_bin_t b89;
    nv9x_shader_bin_t bad;

    memset(&key, 0, sizeof(key));
    memset(&b86, 0, sizeof(b86));
    memset(&b89, 0, sizeof(b89));
    memset(&bad, 0, sizeof(bad));

    key.stage = NV9X_SHADER_STAGE_VS;
    key.fvf = NV9X_FF_FVF_NORMAL;

    assert(sm8x_compile_d3d_ff(NULL, NV9X_SM_ARCH_GA102, &bad) == -EINVAL);
    assert(sm8x_compile_d3d_ff(&key, NV9X_SM_ARCH_GA102, NULL) == -EINVAL);
    assert(sm8x_compile_d3d_ff(&key, 0x75u, &bad) == -EINVAL);
    assert(sm8x_compile_d3d_ff(&key, 0x90u, &bad) == -EINVAL);
    assert(sm8x_compile_d3d_ff(&key, 0x00u, &bad) == -EINVAL);

    assert(sm8x_compile_d3d_ff(&key, NV9X_SM_ARCH_GA102, &b86) == 0);
    assert(sm8x_compile_d3d_ff(&key, NV9X_SM_ARCH_AD10X, &b89) == 0);

    assert_valid_binary(&b86, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);
    assert_valid_binary(&b89, NV9X_SM_ARCH_AD10X, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);

    assert(b86.size_bytes == b89.size_bytes);
    assert(memcmp(b86.bytes, b89.bytes, b86.size_bytes) != 0);

    sm8x_bin_free(&b86);
    sm8x_bin_free(&b89);
}

static void test_d3d_ff_full_tnl_and_8_tss(void)
{
    nv9x_d3d_ff_key_t min_vs;
    nv9x_d3d_ff_key_t full_vs;
    nv9x_d3d_ff_key_t full_ps;
    nv9x_shader_bin_t b_min;
    nv9x_shader_bin_t b_vs86;
    nv9x_shader_bin_t b_vs89;
    nv9x_shader_bin_t b_ps86;
    nv9x_shader_bin_t b_ps89;
    uint32_t i;

    memset(&min_vs, 0, sizeof(min_vs));
    memset(&full_vs, 0, sizeof(full_vs));
    memset(&full_ps, 0, sizeof(full_ps));
    memset(&b_min, 0, sizeof(b_min));
    memset(&b_vs86, 0, sizeof(b_vs86));
    memset(&b_vs89, 0, sizeof(b_vs89));
    memset(&b_ps86, 0, sizeof(b_ps86));
    memset(&b_ps89, 0, sizeof(b_ps89));

    min_vs.stage = NV9X_SHADER_STAGE_VS;
    assert(sm8x_compile_d3d_ff(&min_vs, NV9X_SM_ARCH_GA102, &b_min) == 0);
    assert_valid_binary(&b_min, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);

    full_vs.stage = NV9X_SHADER_STAGE_VS;
    full_vs.fvf = NV9X_FF_FVF_XYZB5 | NV9X_FF_FVF_LASTBETA_UB4 |
                  NV9X_FF_FVF_NORMAL | NV9X_FF_FVF_DIFFUSE | NV9X_FF_FVF_SPECULAR;
    full_vs.num_bones = 4u;
    full_vs.indexed_skinning = 1u;
    full_vs.num_active_lights = 8u;
    full_vs.light_types[0] = NV9X_FF_LIGHT_DIR;
    full_vs.light_types[1] = NV9X_FF_LIGHT_POINT;
    full_vs.light_types[2] = NV9X_FF_LIGHT_SPOT;
    full_vs.light_types[3] = NV9X_FF_LIGHT_DIR;
    full_vs.light_types[4] = NV9X_FF_LIGHT_POINT;
    full_vs.light_types[5] = NV9X_FF_LIGHT_SPOT;
    full_vs.light_types[6] = NV9X_FF_LIGHT_POINT;
    full_vs.light_types[7] = NV9X_FF_LIGHT_DIR;
    full_vs.lighting_enable = 1u;
    full_vs.specular_enable = 1u;
    full_vs.local_viewer = 1u;
    full_vs.normalize_normals = 1u;
    full_vs.fog_mode = NV9X_FF_FOG_LINEAR;
    full_vs.clip_plane_mask = 0x3Fu; /* 6 user clip planes */
    full_vs.num_tss_stages = 8u;
    full_vs.tss[0].texgen_mode = NV9X_FF_TEXGEN_SPHEREMAP;
    for (i = 0u; i < 8u; ++i) {
        full_vs.tss[i].color_op = NV9X_FF_TOP_MODULATE;
        full_vs.tss[i].color_arg1 = NV9X_FF_TA_TEXTURE;
        full_vs.tss[i].color_arg2 = NV9X_FF_TA_CURRENT;
        full_vs.tss[i].alpha_op = NV9X_FF_TOP_SELECTARG1;
        full_vs.tss[i].alpha_arg1 = NV9X_FF_TA_CURRENT;
        full_vs.tss[i].texcoord_idx = (uint8_t)i;
    }

    assert(sm8x_compile_d3d_ff(&full_vs, NV9X_SM_ARCH_GA102, &b_vs86) == 0);
    assert(sm8x_compile_d3d_ff(&full_vs, NV9X_SM_ARCH_AD10X, &b_vs89) == 0);
    assert_valid_binary(&b_vs86, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);
    assert_valid_binary(&b_vs89, NV9X_SM_ARCH_AD10X, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);
    assert(b_vs86.uses_rel_addr == 1u);
    assert(b_vs86.num_gprs <= 32u);
    assert(b_vs86.insn_count > b_min.insn_count + 40u);
    assert(b_vs86.num_outputs >= 8u);

    /* Reject out-of-range FF parameters. */
    {
        nv9x_d3d_ff_key_t bad_key = full_vs;
        nv9x_shader_bin_t tmp;
        memset(&tmp, 0, sizeof(tmp));
        bad_key.num_active_lights = 9u;
        assert(sm8x_compile_d3d_ff(&bad_key, NV9X_SM_ARCH_GA102, &tmp) == -EINVAL);
        bad_key = full_vs;
        bad_key.num_bones = 5u;
        assert(sm8x_compile_d3d_ff(&bad_key, NV9X_SM_ARCH_GA102, &tmp) == -EINVAL);
        bad_key = full_vs;
        bad_key.clip_plane_mask = 0x40u;
        assert(sm8x_compile_d3d_ff(&bad_key, NV9X_SM_ARCH_GA102, &tmp) == -EINVAL);
        bad_key = full_vs;
        bad_key.num_tss_stages = 9u;
        assert(sm8x_compile_d3d_ff(&bad_key, NV9X_SM_ARCH_GA102, &tmp) == -EINVAL);
    }

    /* Full 8-stage TSS combiner pixel shader with fog and alpha test. */
    full_ps.stage = NV9X_SHADER_STAGE_PS;
    full_ps.fog_mode = NV9X_FF_FOG_EXP2;
    full_ps.alpha_test_enable = 1u;
    full_ps.num_tss_stages = 8u;
    full_ps.tss[0].color_op = NV9X_FF_TOP_MODULATE;
    full_ps.tss[1].color_op = NV9X_FF_TOP_ADD;
    full_ps.tss[2].color_op = NV9X_FF_TOP_ADDSIGNED;
    full_ps.tss[3].color_op = NV9X_FF_TOP_MODULATE2X;
    full_ps.tss[4].color_op = NV9X_FF_TOP_SUBTRACT;
    full_ps.tss[5].color_op = NV9X_FF_TOP_LERP;
    full_ps.tss[6].color_op = NV9X_FF_TOP_SELECTARG1;
    full_ps.tss[7].color_op = NV9X_FF_TOP_MODULATE4X;
    for (i = 0u; i < 8u; ++i) {
        full_ps.tss[i].color_arg1 = NV9X_FF_TA_TEXTURE;
        full_ps.tss[i].color_arg2 = (uint8_t)(i == 0u ? NV9X_FF_TA_DIFFUSE : NV9X_FF_TA_CURRENT);
        full_ps.tss[i].alpha_op = NV9X_FF_TOP_MODULATE;
        full_ps.tss[i].alpha_arg1 = NV9X_FF_TA_TEXTURE;
        full_ps.tss[i].alpha_arg2 = (uint8_t)(NV9X_FF_TA_CURRENT | NV9X_FF_TA_COMPLEMENT);
        full_ps.tss[i].texcoord_idx = (uint8_t)i;
    }

    assert(sm8x_compile_d3d_ff(&full_ps, NV9X_SM_ARCH_GA102, &b_ps86) == 0);
    assert(sm8x_compile_d3d_ff(&full_ps, NV9X_SM_ARCH_AD10X, &b_ps89) == 0);
    assert_valid_binary(&b_ps86, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);
    assert_valid_binary(&b_ps89, NV9X_SM_ARCH_AD10X, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);
    assert(b_ps86.kills_pixels == 1u);
    assert((read_le32(b_ps86.bytes) & (1u << 15)) != 0u); /* SPH kills_pixels bit */
    assert(b_ps86.num_textures == 8u);

    sm8x_bin_free(&b_min);
    sm8x_bin_free(&b_vs86);
    sm8x_bin_free(&b_vs89);
    sm8x_bin_free(&b_ps86);
    sm8x_bin_free(&b_ps89);
}

static void test_d3d_vs_bytecode_and_invalid_tokens(void)
{
    uint32_t vs11[128];
    uint32_t n = 0u;
    uint32_t bad_end[1];
    uint32_t bad_ver[2];
    uint32_t bad_c96[5];
    uint32_t bad_op[3];
    uint32_t vs10[16];
    nv9x_shader_bin_t b11;
    nv9x_shader_bin_t b10;
    nv9x_shader_bin_t tmp;

    memset(&b11, 0, sizeof(b11));
    memset(&b10, 0, sizeof(b10));
    memset(&tmp, 0, sizeof(tmp));

    /* vs.1.1 exercising c0..c95, relative a0.x load, swizzles, negate, write masks, ops. */
    vs11[n++] = D3DVS_VER(1u, 1u);
    vs11[n++] = D3DSIO_COMMENT(1u);
    vs11[n++] = 0x54534554u; /* 'TEST' */
    vs11[n++] = D3DSIO_DEF;
    vs11[n++] = enc_dst(D3DSPR_CONST, 95u, 0xFu, 0u, 0u);
    vs11[n++] = f32_bits(1.0f);
    vs11[n++] = f32_bits(2.0f);
    vs11[n++] = f32_bits(0.5f);
    vs11[n++] = f32_bits(1.0f);
    /* m4x4 oPos, v0, c0 */
    vs11[n++] = D3DSIO_M4x4;
    vs11[n++] = enc_dst(D3DSPR_RASTOUT, 0u, 0xFu, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = enc_src(D3DSPR_CONST, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    /* mov a0.x, v1.x */
    vs11[n++] = D3DSIO_MOV;
    vs11[n++] = enc_dst(D3DSPR_ADDR, 0u, 0x1u, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_INPUT, 1u, SWZ_XXXX, D3DSRCMOD_NONE, 0u);
    /* mov r0, c[a0.x + 16] */
    vs11[n++] = D3DSIO_MOV;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_CONST, 16u, SWZ_XYZW, D3DSRCMOD_NEG, 1u);
    /* dp3 r1.x, r0, c95 */
    vs11[n++] = D3DSIO_DP3;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 1u, 0x1u, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = enc_src(D3DSPR_CONST, 95u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    /* rsq r1.y, r1.x; mad r2, r0, r1.yyyy, c4 */
    vs11[n++] = D3DSIO_RSQ;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 1u, 0x2u, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 1u, SWZ_XXXX, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_MAD;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 2u, 0xFu, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 1u, SWZ_YYYY, D3DSRCMOD_NONE, 0u);
    vs11[n++] = enc_src(D3DSPR_CONST, 4u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    /* max/min/slt/sge/expp/logp/frc/lit/dst */
    vs11[n++] = D3DSIO_MAX;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 2u, 0xFu, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 2u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = enc_src(D3DSPR_CONST, 95u, SWZ_ZZZZ, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_MIN;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 2u, 0xFu, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 2u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = enc_src(D3DSPR_CONST, 95u, SWZ_WWWW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_SLT;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 3u, 0x1u, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 2u, SWZ_XXXX, D3DSRCMOD_NONE, 0u);
    vs11[n++] = enc_src(D3DSPR_CONST, 5u, SWZ_XXXX, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_SGE;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 3u, 0x2u, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 2u, SWZ_YYYY, D3DSRCMOD_NONE, 0u);
    vs11[n++] = enc_src(D3DSPR_CONST, 5u, SWZ_YYYY, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_EXPP;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 3u, 0x4u, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 2u, SWZ_XXXX, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_LOGP;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 3u, 0x8u, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 2u, SWZ_YYYY, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_FRC;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 4u, 0x3u, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 3u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_LIT;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 4u, 0xFu, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 2u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_DST;
    vs11[n++] = enc_dst(D3DSPR_TEMP, 5u, 0xFu, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 2u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 4u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_MOV;
    vs11[n++] = enc_dst(D3DSPR_ATTROUT, 0u, 0xFu, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 2u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_MOV;
    vs11[n++] = enc_dst(D3DSPR_TEXCRDOUT, 0u, 0x3u, 0u, 0u);
    vs11[n++] = enc_src(D3DSPR_TEMP, 5u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs11[n++] = D3DSIO_END;

    assert(sm8x_compile_d3d_vs_bytecode(vs11, n, NV9X_SM_ARCH_GA102, &b11) == 0);
    assert_valid_binary(&b11, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);
    assert(b11.uses_rel_addr == 1u);

    /* vs.1.0 minimal pass-through. */
    n = 0u;
    vs10[n++] = D3DVS_VER(1u, 0u);
    vs10[n++] = D3DSIO_MOV;
    vs10[n++] = enc_dst(D3DSPR_RASTOUT, 0u, 0xFu, 0u, 0u);
    vs10[n++] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs10[n++] = D3DSIO_END;
    assert(sm8x_compile_d3d_vs_bytecode(vs10, n, NV9X_SM_ARCH_AD10X, &b10) == 0);
    assert_valid_binary(&b10, NV9X_SM_ARCH_AD10X, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);

    /* Invalid standalone 0x0000FFFF token must return -ENOTSUP. */
    bad_end[0] = D3DSIO_END;
    assert(sm8x_compile_d3d_vs_bytecode(bad_end, 1u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    /* Unsupported version (vs.2.0) returns -ENOTSUP. */
    bad_ver[0] = D3DVS_VER(2u, 0u);
    bad_ver[1] = D3DSIO_END;
    assert(sm8x_compile_d3d_vs_bytecode(bad_ver, 2u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    /* Constant index c96 exceeds DX8 vs.1.1 limit (c0..c95). */
    bad_c96[0] = D3DVS_VER(1u, 1u);
    bad_c96[1] = D3DSIO_MOV;
    bad_c96[2] = enc_dst(D3DSPR_RASTOUT, 0u, 0xFu, 0u, 0u);
    bad_c96[3] = enc_src(D3DSPR_CONST, 96u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    bad_c96[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_vs_bytecode(bad_c96, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    /* Unknown opcode returns -ENOTSUP. */
    bad_op[0] = D3DVS_VER(1u, 1u);
    bad_op[1] = 0x00000199u;
    bad_op[2] = D3DSIO_END;
    assert(sm8x_compile_d3d_vs_bytecode(bad_op, 3u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    sm8x_bin_free(&b11);
    sm8x_bin_free(&b10);
}

static void test_d3d_ps_1_1_to_1_4(void)
{
    uint32_t ps14[64];
    uint32_t ps11[64];
    uint32_t bad_end[1];
    uint32_t bad_ver[2];
    uint32_t n = 0u;
    nv9x_shader_bin_t b14;
    nv9x_shader_bin_t b11;
    nv9x_shader_bin_t tmp;

    memset(&b14, 0, sizeof(b14));
    memset(&b11, 0, sizeof(b11));
    memset(&tmp, 0, sizeof(tmp));

    /* ps.1.4: texld, texcrd, texkill, cmp, cnd, dp3, lrp, mad. */
    ps14[n++] = D3DPS_VER(1u, 4u);
    ps14[n++] = D3DSIO_DEF;
    ps14[n++] = enc_dst(D3DSPR_CONST, 0u, 0xFu, 0u, 0u);
    ps14[n++] = f32_bits(0.299f);
    ps14[n++] = f32_bits(0.587f);
    ps14[n++] = f32_bits(0.114f);
    ps14[n++] = f32_bits(1.0f);
    /* texld r0, t0 */
    ps14[n++] = D3DSIO_TEX;
    ps14[n++] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, 0u, 0u);
    ps14[n++] = enc_src(D3DSPR_ADDR, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    /* texcrd r1.rgb, t1 */
    ps14[n++] = D3DSIO_TEXCOORD;
    ps14[n++] = enc_dst(D3DSPR_TEMP, 1u, 0x7u, 0u, 0u);
    ps14[n++] = enc_src(D3DSPR_ADDR, 1u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    /* texkill r1 */
    ps14[n++] = D3DSIO_TEXKILL;
    ps14[n++] = enc_dst(D3DSPR_TEMP, 1u, 0x7u, 0u, 0u);
    /* dp3 r2.rgb, r0, c0 */
    ps14[n++] = D3DSIO_DP3;
    ps14[n++] = enc_dst(D3DSPR_TEMP, 2u, 0x7u, D3DSPDM_SATURATE, 0u);
    ps14[n++] = enc_src(D3DSPR_TEMP, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14[n++] = enc_src(D3DSPR_CONST, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    /* cmp r0, r1, r0, r2 */
    ps14[n++] = D3DSIO_CMP;
    ps14[n++] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, D3DSPDM_SATURATE, 1u);
    ps14[n++] = enc_src(D3DSPR_TEMP, 1u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14[n++] = enc_src(D3DSPR_TEMP, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14[n++] = enc_src(D3DSPR_TEMP, 2u, SWZ_XYZW, D3DSRCMOD_COMP, 0u);
    /* cnd r0, r0.a, r0, v0 */
    ps14[n++] = D3DSIO_CND;
    ps14[n++] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, 0u, 0u);
    ps14[n++] = enc_src(D3DSPR_TEMP, 0u, SWZ_WWWW, D3DSRCMOD_NONE, 0u);
    ps14[n++] = enc_src(D3DSPR_TEMP, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14[n++] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    /* lrp r0, v0.a, r0, c0 */
    ps14[n++] = D3DSIO_LRP;
    ps14[n++] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, D3DSPDM_SATURATE, 0u);
    ps14[n++] = enc_src(D3DSPR_INPUT, 0u, SWZ_WWWW, D3DSRCMOD_NONE, 0u);
    ps14[n++] = enc_src(D3DSPR_TEMP, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14[n++] = enc_src(D3DSPR_CONST, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14[n++] = D3DSIO_END;

    assert(sm8x_compile_d3d_ps_bytecode(ps14, n, NV9X_SM_ARCH_GA102, &b14) == 0);
    assert_valid_binary(&b14, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);
    assert(b14.kills_pixels == 1u);
    assert(b14.num_textures >= 1u);

    /* ps.1.1: tex, texbem, mad. */
    n = 0u;
    ps11[n++] = D3DPS_VER(1u, 1u);
    ps11[n++] = D3DSIO_TEX;
    ps11[n++] = enc_dst(D3DSPR_ADDR, 0u, 0xFu, 0u, 0u);
    ps11[n++] = D3DSIO_TEXBEM;
    ps11[n++] = enc_dst(D3DSPR_ADDR, 1u, 0xFu, 0u, 0u);
    ps11[n++] = enc_src(D3DSPR_ADDR, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps11[n++] = D3DSIO_MAD;
    ps11[n++] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, D3DSPDM_SATURATE, 0u);
    ps11[n++] = enc_src(D3DSPR_ADDR, 1u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps11[n++] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps11[n++] = enc_src(D3DSPR_INPUT, 1u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps11[n++] = D3DSIO_END;

    assert(sm8x_compile_d3d_ps_bytecode(ps11, n, NV9X_SM_ARCH_AD10X, &b11) == 0);
    assert_valid_binary(&b11, NV9X_SM_ARCH_AD10X, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);
    assert(b11.kills_pixels == 0u);

    bad_end[0] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(bad_end, 1u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);
    bad_ver[0] = D3DPS_VER(2u, 0u);
    bad_ver[1] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(bad_ver, 2u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);
    bad_ver[0] = D3DVS_VER(1u, 1u);
    assert(sm8x_compile_d3d_ps_bytecode(bad_ver, 2u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    sm8x_bin_free(&b14);
    sm8x_bin_free(&b11);
}

static void test_glide_and_powervr_frontends(void)
{
    nv9x_glide_comb_key_t g_dual;
    nv9x_glide_comb_key_t g_single;
    nv9x_pvr_shade_key_t p_int;
    nv9x_pvr_shade_key_t p_rgb;
    nv9x_pvr_shade_key_t p_punch;
    nv9x_pvr_shade_key_t p_trans;
    nv9x_shader_bin_t bg1, bg2, bp_int, bp_rgb, bp_punch, bp_trans;

    memset(&g_dual, 0, sizeof(g_dual));
    memset(&g_single, 0, sizeof(g_single));
    memset(&p_int, 0, sizeof(p_int));
    memset(&p_rgb, 0, sizeof(p_rgb));
    memset(&p_punch, 0, sizeof(p_punch));
    memset(&p_trans, 0, sizeof(p_trans));
    memset(&bg1, 0, sizeof(bg1));
    memset(&bg2, 0, sizeof(bg2));
    memset(&bp_int, 0, sizeof(bp_int));
    memset(&bp_rgb, 0, sizeof(bp_rgb));
    memset(&bp_punch, 0, sizeof(bp_punch));
    memset(&bp_trans, 0, sizeof(bp_trans));

    /* Glide Dual-TMU: TMU1 -> TMU0 -> Color/Alpha + fog + chroma-key. */
    g_dual.tmu_count = 2u;
    g_dual.fog_enable = 1u;
    g_dual.chroma_key_enable = 1u;
    g_dual.tmu1.enabled = 1u;
    g_dual.tmu1.rgb_func = NV9X_GLIDE_FUNC_LOCAL;
    g_dual.tmu1.alpha_func = NV9X_GLIDE_FUNC_LOCAL;
    g_dual.tmu0.enabled = 1u;
    g_dual.tmu0.rgb_func = NV9X_GLIDE_FUNC_SCALE_OTHER;
    g_dual.tmu0.rgb_factor = NV9X_GLIDE_FACT_LOCAL;
    g_dual.tmu0.alpha_func = NV9X_GLIDE_FUNC_SCALE_OTHER;
    g_dual.tmu0.alpha_factor = NV9X_GLIDE_FACT_LOCAL_ALPHA;
    g_dual.cc_func = NV9X_GLIDE_FUNC_SCALE_OTHER_ADD_LOCAL;
    g_dual.cc_factor = NV9X_GLIDE_FACT_LOCAL;
    g_dual.cc_local = NV9X_GLIDE_SRC_ITERATED;
    g_dual.cc_other = NV9X_GLIDE_SRC_TEXTURE;
    g_dual.ac_func = NV9X_GLIDE_FUNC_SCALE_OTHER;
    g_dual.ac_factor = NV9X_GLIDE_FACT_LOCAL_ALPHA;
    g_dual.ac_local = NV9X_GLIDE_SRC_ITERATED;
    g_dual.ac_other = NV9X_GLIDE_SRC_TEXTURE;

    g_single = g_dual;
    g_single.tmu_count = 1u;
    g_single.tmu1.enabled = 0u;

    assert(sm8x_compile_glide_combine(&g_dual, NV9X_SM_ARCH_GA102, &bg2) == 0);
    assert(sm8x_compile_glide_combine(&g_single, NV9X_SM_ARCH_GA102, &bg1) == 0);
    assert_valid_binary(&bg2, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);
    assert_valid_binary(&bg1, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);
    assert(bg2.kills_pixels == 1u);
    assert(bg2.num_textures == 2u);
    assert(bg1.num_textures == 1u);
    assert(bg2.size_bytes != bg1.size_bytes ||
           memcmp(bg2.bytes, bg1.bytes, bg2.size_bytes) != 0);

    /* PowerVR PCX2 intensity-Gouraud vs FullRGBGouraud must emit distinct binaries. */
    p_int.full_rgb_gouraud = 0u;
    p_int.textured = 1u;
    p_int.pass_type = NV9X_PVR_PASS_OPAQUE;
    p_int.specular_add = 1u;

    p_rgb = p_int;
    p_rgb.full_rgb_gouraud = 1u;

    p_punch = p_int;
    p_punch.pass_type = NV9X_PVR_PASS_PUNCHTHROUGH;

    p_trans = p_int;
    p_trans.pass_type = NV9X_PVR_PASS_TRANSLUCENT;

    assert(sm8x_compile_pvr_shade(&p_int, NV9X_SM_ARCH_GA102, &bp_int) == 0);
    assert(sm8x_compile_pvr_shade(&p_rgb, NV9X_SM_ARCH_GA102, &bp_rgb) == 0);
    assert(sm8x_compile_pvr_shade(&p_punch, NV9X_SM_ARCH_AD10X, &bp_punch) == 0);
    assert(sm8x_compile_pvr_shade(&p_trans, NV9X_SM_ARCH_AD10X, &bp_trans) == 0);

    assert_valid_binary(&bp_int, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);
    assert_valid_binary(&bp_rgb, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);
    assert_valid_binary(&bp_punch, NV9X_SM_ARCH_AD10X, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);
    assert_valid_binary(&bp_trans, NV9X_SM_ARCH_AD10X, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);

    assert(bp_int.kills_pixels == 0u);
    assert(bp_punch.kills_pixels == 1u);
    assert(bp_int.size_bytes != bp_rgb.size_bytes ||
           memcmp(bp_int.bytes, bp_rgb.bytes, bp_int.size_bytes) != 0);
    assert(bp_punch.size_bytes != bp_trans.size_bytes ||
           memcmp(bp_punch.bytes, bp_trans.bytes, bp_punch.size_bytes) != 0);

    sm8x_bin_free(&bg1);
    sm8x_bin_free(&bg2);
    sm8x_bin_free(&bp_int);
    sm8x_bin_free(&bp_rgb);
    sm8x_bin_free(&bp_punch);
    sm8x_bin_free(&bp_trans);
}

static void test_dce_and_const_fold(void)
{
    uint32_t dead_vs[64];
    uint32_t min_vs[16];
    uint32_t n = 0u;
    nv9x_shader_bin_t b_dead;
    nv9x_shader_bin_t b_min;

    memset(&b_dead, 0, sizeof(b_dead));
    memset(&b_min, 0, sizeof(b_min));

    min_vs[0] = D3DVS_VER(1u, 1u);
    min_vs[1] = D3DSIO_MOV;
    min_vs[2] = enc_dst(D3DSPR_RASTOUT, 0u, 0xFu, 0u, 0u);
    min_vs[3] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    min_vs[4] = D3DSIO_END;

    dead_vs[n++] = D3DVS_VER(1u, 1u);
    dead_vs[n++] = D3DSIO_DEF;
    dead_vs[n++] = enc_dst(D3DSPR_CONST, 0u, 0xFu, 0u, 0u);
    dead_vs[n++] = f32_bits(2.0f);
    dead_vs[n++] = f32_bits(3.0f);
    dead_vs[n++] = f32_bits(0.0f);
    dead_vs[n++] = f32_bits(1.0f);
    /* Dead chain writing unused r3/r4 -> must be eliminated by DCE. */
    dead_vs[n++] = D3DSIO_ADD;
    dead_vs[n++] = enc_dst(D3DSPR_TEMP, 3u, 0xFu, 0u, 0u);
    dead_vs[n++] = enc_src(D3DSPR_CONST, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    dead_vs[n++] = enc_src(D3DSPR_CONST, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    dead_vs[n++] = D3DSIO_MUL;
    dead_vs[n++] = enc_dst(D3DSPR_TEMP, 4u, 0xFu, 0u, 0u);
    dead_vs[n++] = enc_src(D3DSPR_TEMP, 3u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    dead_vs[n++] = enc_src(D3DSPR_INPUT, 1u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    dead_vs[n++] = D3DSIO_MOV;
    dead_vs[n++] = enc_dst(D3DSPR_RASTOUT, 0u, 0xFu, 0u, 0u);
    dead_vs[n++] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    dead_vs[n++] = D3DSIO_END;

    assert(sm8x_compile_d3d_vs_bytecode(min_vs, 5u, NV9X_SM_ARCH_GA102, &b_min) == 0);
    assert(sm8x_compile_d3d_vs_bytecode(dead_vs, n, NV9X_SM_ARCH_GA102, &b_dead) == 0);
    assert_valid_binary(&b_min, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);
    assert_valid_binary(&b_dead, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);
    assert(b_dead.insn_count == b_min.insn_count);

    sm8x_bin_free(&b_min);
    sm8x_bin_free(&b_dead);
}

static void test_shader_cache_8mb_lru_eviction(void)
{
    nv9x_shader_cache_t cache;
    const uint32_t chunk_bytes = 1024u * 1024u; /* 1 MB synthetic blobs */
    uint8_t *blob;
    uint8_t *huge;
    nv9x_shader_bin_t synth;
    const nv9x_shader_bin_t *hit;
    uint32_t i;

    blob = (uint8_t *)calloc(1u, chunk_bytes);
    assert(blob != NULL);
    huge = (uint8_t *)calloc(1u, (8u * 1024u * 1024u) + 16u);
    assert(huge != NULL);

    assert(sm8x_cache_init(&cache, 0u) == 0);
    assert(cache.max_bytes == NV9X_SHADER_CACHE_MAX_BYTES);
    assert(cache.max_bytes == 8u * 1024u * 1024u);
    assert(sm8x_cache_lookup_or_insert(&cache, 0x100u, NULL) == NULL);

    /* Fill cache to exactly 8 MB with keys 1..8. */
    for (i = 1u; i <= 8u; ++i) {
        memset(&synth, 0, sizeof(synth));
        blob[0] = (uint8_t)i;
        blob[72] = NV9X_SM_ARCH_GA102;
        synth.sm_arch = NV9X_SM_ARCH_GA102;
        synth.stage = NV9X_SHADER_STAGE_PS;
        synth.sph_type = NV9X_SPH_TYPE_2;
        synth.num_gprs = 8u;
        synth.insn_count = (chunk_bytes - NV9X_SM8X_SPH_BYTES) / 16u;
        synth.size_bytes = chunk_bytes;
        synth.bytes = blob;

        hit = sm8x_cache_lookup_or_insert(&cache, (uint64_t)i, &synth);
        assert(hit != NULL);
        assert(hit->bytes[0] == (uint8_t)i);
        /* Verify deep-copy isolation from caller buffer. */
        blob[0] = 0xEEu;
        assert(hit->bytes[0] == (uint8_t)i);
    }
    assert(cache.used_bytes == 8u * 1024u * 1024u);
    assert(cache.entry_count == 8u);
    assert(cache.evictions == 0u);

    /* Oversized single entry (> 8 MB) must be rejected without corrupting cache. */
    memset(&synth, 0, sizeof(synth));
    synth.sm_arch = NV9X_SM_ARCH_GA102;
    synth.size_bytes = (8u * 1024u * 1024u) + 16u;
    synth.bytes = huge;
    assert(sm8x_cache_lookup_or_insert(&cache, 9999u, &synth) == NULL);
    assert(cache.used_bytes == 8u * 1024u * 1024u);
    assert(cache.entry_count == 8u);

    /* Touch key 1 so it becomes MRU; key 2 becomes LRU. */
    hit = sm8x_cache_lookup_or_insert(&cache, 1u, NULL);
    assert(hit != NULL);
    assert(hit->bytes[0] == 1u);

    /* Insert key 9 (1 MB) -> must evict key 2 (LRU), keeping key 1! */
    memset(&synth, 0, sizeof(synth));
    blob[0] = 9u;
    synth.sm_arch = NV9X_SM_ARCH_AD10X;
    synth.size_bytes = chunk_bytes;
    synth.bytes = blob;
    hit = sm8x_cache_lookup_or_insert(&cache, 9u, &synth);
    assert(hit != NULL);
    assert(cache.used_bytes <= 8u * 1024u * 1024u);
    assert(cache.entry_count == 8u);
    assert(cache.evictions == 1u);

    assert(sm8x_cache_lookup_or_insert(&cache, 2u, NULL) == NULL);
    assert(sm8x_cache_lookup_or_insert(&cache, 1u, NULL) != NULL);

    /* Insert keys 10..12 -> total stays <= 8 MB and oldest keys evict in LRU order. */
    for (i = 10u; i <= 12u; ++i) {
        memset(&synth, 0, sizeof(synth));
        blob[0] = (uint8_t)i;
        synth.sm_arch = NV9X_SM_ARCH_GA102;
        synth.size_bytes = chunk_bytes;
        synth.bytes = blob;
        assert(sm8x_cache_lookup_or_insert(&cache, (uint64_t)i, &synth) != NULL);
        assert(cache.used_bytes <= 8u * 1024u * 1024u);
    }
    assert(cache.evictions == 4u);
    assert(sm8x_cache_lookup_or_insert(&cache, 3u, NULL) == NULL);
    assert(sm8x_cache_lookup_or_insert(&cache, 4u, NULL) == NULL);
    assert(sm8x_cache_lookup_or_insert(&cache, 5u, NULL) == NULL);
    assert(sm8x_cache_lookup_or_insert(&cache, 1u, NULL) != NULL);
    assert(sm8x_cache_lookup_or_insert(&cache, 12u, NULL) != NULL);

    sm8x_cache_destroy(&cache);
    assert(cache.entry_count == 0u);
    assert(cache.used_bytes == 0u);
    free(blob);
    free(huge);
}

static void test_spill_to_local_mem_and_tex_spill_safe(void)
{
    sm8x_ir_prog_t *prog;
    nv9x_shader_bin_t bin;
    uint32_t i;
    uint32_t seen_tex_stl_mask = 0u;
    uint32_t sph0;
    uint32_t sph1;
    uint32_t sph19;

    prog = (sm8x_ir_prog_t *)calloc(1u, sizeof(*prog));
    assert(prog != NULL);
    memset(&bin, 0, sizeof(bin));

    prog->stage = NV9X_SHADER_STAGE_PS;
    prog->next_vreg = 32u;

    /* Define 28 live scalar vregs (fills R0..R27 allocatable GPR pool). */
    for (i = 0u; i < 28u; ++i) {
        sm8x_ir_insn_t *ins = &prog->insns[prog->insn_count++];
        ins->op = (uint8_t)SM8X_IR_ATTR_LD;
        ins->dst_mask = 0x1u;
        ins->dst_vreg = (uint16_t)i;
        ins->aux = (uint8_t)(i / 4u);
        ins->aux_comp = (uint8_t)(i % 4u);
    }

    /* Sample a texture into vregs 28..31 while 0..27 remain live -> all 4 spill! */
    {
        sm8x_ir_insn_t *tex = &prog->insns[prog->insn_count++];
        tex->op = (uint8_t)SM8X_IR_TEX;
        tex->dst_mask = 0xFu;
        tex->dst_vreg = 28u;
        tex->aux = 0u;
        tex->src[0].kind = (uint8_t)SM8X_OP_VREG;
        tex->src[0].index = 0u;
        tex->src[1].kind = (uint8_t)SM8X_OP_VREG;
        tex->src[1].index = 1u;
    }

    /* Consume all 32 vregs so every live interval overlaps the TEX. */
    for (i = 0u; i < 32u; ++i) {
        sm8x_ir_insn_t *st = &prog->insns[prog->insn_count++];
        st->op = (uint8_t)SM8X_IR_ATTR_ST;
        st->dst_mask = 0x1u;
        st->aux = (uint8_t)(i / 4u);
        st->aux_comp = (uint8_t)(i % 4u);
        st->src[0].kind = (uint8_t)SM8X_OP_VREG;
        st->src[0].index = (uint16_t)i;
    }
    prog->insns[prog->insn_count++].op = (uint8_t)SM8X_IR_EXIT;

    assert(sm8x_ir_encode(prog, NV9X_SM_ARCH_GA102, &bin) == 0);
    assert_valid_binary(&bin, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);
    assert(bin.num_gprs <= 32u);
    assert(bin.local_mem_bytes >= 16u);
    assert((bin.local_mem_bytes % 16u) == 0u);

    sph0 = read_le32(bin.bytes + 0u);
    sph1 = read_le32(bin.bytes + 4u);
    sph19 = read_le32(bin.bytes + 76u);
    assert((sph0 & (1u << 26)) != 0u); /* does_load_or_store */
    assert(sph1 == bin.local_mem_bytes);
    assert((sph19 & NV9X_SM8X_FLAG_HAS_SPILL) != 0u);

    /* Confirm the 4 STL instructions after TEX source distinct regs R28..R31. */
    for (i = 0u; i < bin.insn_count; ++i) {
        const uint8_t *p = bin.bytes + NV9X_SM8X_SPH_BYTES + i * 16u;
        uint64_t lo = read_le64(p);
        uint64_t hi = read_le64(p + 8u);
        if ((lo & 0xFFFu) == 0x987u) { /* STL */
            uint32_t src_gpr = (uint32_t)(hi & 0xFFu);
            if (src_gpr >= 28u && src_gpr <= 31u) {
                seen_tex_stl_mask |= (1u << (src_gpr - 28u));
            }
        }
    }
    assert(seen_tex_stl_mask == 0xFu);

    sm8x_bin_free(&bin);
    free(prog);
}

static void test_mufu_sat_preserves_subop(void)
{
    static const uint8_t ops[4] = {
        SM8X_IR_RCP, SM8X_IR_RSQ, SM8X_IR_EXPP, SM8X_IR_LOGP
    };
    static const uint32_t expected_subops[4] = { 4u, 5u, 0u, 1u };
    sm8x_ir_prog_t *prog;
    nv9x_shader_bin_t bin;
    uint32_t k;
    uint32_t i;
    uint32_t mufu_seen = 0u;

    prog = (sm8x_ir_prog_t *)calloc(1u, sizeof(*prog));
    assert(prog != NULL);
    memset(&bin, 0, sizeof(bin));

    prog->stage = NV9X_SHADER_STAGE_PS;
    prog->next_vreg = 5u;

    {
        sm8x_ir_insn_t *ld = &prog->insns[prog->insn_count++];
        ld->op = (uint8_t)SM8X_IR_ATTR_LD;
        ld->dst_mask = 0x1u;
        ld->dst_vreg = 0u;
        ld->aux = 1u;
        ld->aux_comp = 0u;
    }
    for (k = 0u; k < 4u; ++k) {
        sm8x_ir_insn_t *ins = &prog->insns[prog->insn_count++];
        sm8x_ir_insn_t *st;
        ins->op = ops[k];
        ins->dst_mask = 0x1u;
        ins->sat = 1u;
        ins->dst_vreg = (uint16_t)(1u + k);
        ins->src[0].kind = (uint8_t)SM8X_OP_VREG;
        ins->src[0].index = 0u;

        st = &prog->insns[prog->insn_count++];
        st->op = (uint8_t)SM8X_IR_ATTR_ST;
        st->dst_mask = 0x1u;
        st->aux = 0u;
        st->aux_comp = (uint8_t)k;
        st->src[0].kind = (uint8_t)SM8X_OP_VREG;
        st->src[0].index = (uint16_t)(1u + k);
    }
    prog->insns[prog->insn_count++].op = (uint8_t)SM8X_IR_EXIT;

    assert(sm8x_ir_encode(prog, NV9X_SM_ARCH_GA102, &bin) == 0);
    assert_valid_binary(&bin, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_PS, NV9X_SPH_TYPE_2);

    for (i = 0u; i < bin.insn_count; ++i) {
        const uint8_t *p = bin.bytes + NV9X_SM8X_SPH_BYTES + i * 16u;
        sm8x_insn128_t insn;
        insn.lo = read_le64(p);
        insn.hi = read_le64(p + 8u);
        if (sm8x_insn_get_bits(&insn, 0u, 12u) == 0x308u) { /* MUFU */
            uint32_t subop = (uint32_t)sm8x_insn_get_bits(&insn, 74u, 4u);
            uint32_t dst = (uint32_t)sm8x_insn_get_bits(&insn, 16u, 8u);
            const uint8_t *pn;
            sm8x_insn128_t next;
            uint32_t next_ctrl;

            assert(mufu_seen < 4u);
            assert(subop == expected_subops[mufu_seen]);
            assert((i + 1u) < bin.insn_count);

            /* Trailing FADD.SAT must wait on barrier 0 and clamp the same dst. */
            pn = bin.bytes + NV9X_SM8X_SPH_BYTES + (i + 1u) * 16u;
            next.lo = read_le64(pn);
            next.hi = read_le64(pn + 8u);
            assert(sm8x_insn_get_bits(&next, 0u, 12u) == 0x221u);
            assert(sm8x_insn_get_bits(&next, 16u, 8u) == dst);
            assert(sm8x_insn_get_bits(&next, 24u, 8u) == dst);
            assert(sm8x_insn_get_bits(&next, 77u, 1u) == 1u);
            next_ctrl = (uint32_t)(next.hi >> 41);
            assert(((next_ctrl >> 11) & 0x3Fu) == 0x01u);

            ++mufu_seen;
        }
    }
    assert(mufu_seen == 4u);

    sm8x_bin_free(&bin);
    free(prog);
}

static void test_dx8_const_write_ps_tex_and_truncation(void)
{
    nv9x_shader_bin_t tmp;
    uint32_t vs_c0_dst[5];
    uint32_t ps_c7_dst[5];
    uint32_t ps11_tex_c6[4];
    uint32_t ps11_tex_r0[4];
    uint32_t ps11_texcrd_r0[4];
    uint32_t ps11_texbem_r0[5];
    uint32_t ps11_texbem_bad_src_r[5];
    uint32_t ps11_texbem_bad_src_c[5];
    uint32_t ps11_texkill_r0[4];
    uint32_t ps11_bem_bad[6];
    uint32_t ps14_bem_t0[6];
    uint32_t ps14_texkill_c0[4];
    uint32_t ps14_texkill_v0[4];
    uint32_t ps14_texld_c0[5];
    uint32_t ps14_texld_t0[5];
    uint32_t ps14_texld_bad_src_c[5];
    uint32_t ps14_texld_bad_src_v[5];
    uint32_t ps14_texcrd_c0[5];
    uint32_t ps14_texcrd_bad_src_r[5];
    uint32_t ps14_texcrd_bad_src_c[5];
    uint32_t vs_no_end[4];
    uint32_t ps_no_end[4];
    uint32_t vs_short_op[3];
    uint32_t ps_short_op[4];
    uint32_t vs_bad_comment[3];
    uint32_t ps_bad_comment[3];

    memset(&tmp, 0, sizeof(tmp));

    /* Constant register writes must fail with -ENOTSUP. */
    vs_c0_dst[0] = D3DVS_VER(1u, 1u);
    vs_c0_dst[1] = D3DSIO_MOV;
    vs_c0_dst[2] = enc_dst(D3DSPR_CONST, 0u, 0xFu, 0u, 0u);
    vs_c0_dst[3] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    vs_c0_dst[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_vs_bytecode(vs_c0_dst, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps_c7_dst[0] = D3DPS_VER(1u, 4u);
    ps_c7_dst[1] = D3DSIO_MOV;
    ps_c7_dst[2] = enc_dst(D3DSPR_CONST, 7u, 0xFu, 0u, 0u);
    ps_c7_dst[3] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps_c7_dst[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps_c7_dst, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    /* ps.1.1-1.3 texture ops must accept only t0..t5 (DX8_SPR_ADDR_OR_TEX). */
    ps11_tex_c6[0] = D3DPS_VER(1u, 1u);
    ps11_tex_c6[1] = D3DSIO_TEX;
    ps11_tex_c6[2] = enc_dst(D3DSPR_CONST, 6u, 0xFu, 0u, 0u);
    ps11_tex_c6[3] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps11_tex_c6, 4u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps11_tex_r0[0] = D3DPS_VER(1u, 1u);
    ps11_tex_r0[1] = D3DSIO_TEX;
    ps11_tex_r0[2] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, 0u, 0u);
    ps11_tex_r0[3] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps11_tex_r0, 4u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps11_texcrd_r0[0] = D3DPS_VER(1u, 1u);
    ps11_texcrd_r0[1] = D3DSIO_TEXCOORD;
    ps11_texcrd_r0[2] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, 0u, 0u);
    ps11_texcrd_r0[3] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps11_texcrd_r0, 4u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps11_texbem_r0[0] = D3DPS_VER(1u, 1u);
    ps11_texbem_r0[1] = D3DSIO_TEXBEM;
    ps11_texbem_r0[2] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, 0u, 0u);
    ps11_texbem_r0[3] = enc_src(D3DSPR_ADDR, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps11_texbem_r0[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps11_texbem_r0, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps11_texbem_bad_src_r[0] = D3DPS_VER(1u, 1u);
    ps11_texbem_bad_src_r[1] = D3DSIO_TEXBEM;
    ps11_texbem_bad_src_r[2] = enc_dst(D3DSPR_ADDR, 1u, 0xFu, 0u, 0u);
    ps11_texbem_bad_src_r[3] = enc_src(D3DSPR_TEMP, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps11_texbem_bad_src_r[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps11_texbem_bad_src_r, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps11_texbem_bad_src_c[0] = D3DPS_VER(1u, 1u);
    ps11_texbem_bad_src_c[1] = D3DSIO_TEXBEM;
    ps11_texbem_bad_src_c[2] = enc_dst(D3DSPR_ADDR, 1u, 0xFu, 0u, 0u);
    ps11_texbem_bad_src_c[3] = enc_src(D3DSPR_CONST, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps11_texbem_bad_src_c[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps11_texbem_bad_src_c, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps11_texkill_r0[0] = D3DPS_VER(1u, 1u);
    ps11_texkill_r0[1] = D3DSIO_TEXKILL;
    ps11_texkill_r0[2] = enc_dst(D3DSPR_TEMP, 0u, 0x7u, 0u, 0u);
    ps11_texkill_r0[3] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps11_texkill_r0, 4u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps11_bem_bad[0] = D3DPS_VER(1u, 1u);
    ps11_bem_bad[1] = D3DSIO_BEM;
    ps11_bem_bad[2] = enc_dst(D3DSPR_TEMP, 0u, 0x3u, 0u, 0u);
    ps11_bem_bad[3] = enc_src(D3DSPR_ADDR, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps11_bem_bad[4] = enc_src(D3DSPR_ADDR, 1u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps11_bem_bad[5] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps11_bem_bad, 6u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    /* ps.1.4 bem/texkill/texld/texcrd register-type validation (all with END). */
    ps14_bem_t0[0] = D3DPS_VER(1u, 4u);
    ps14_bem_t0[1] = D3DSIO_BEM;
    ps14_bem_t0[2] = enc_dst(D3DSPR_ADDR, 0u, 0x3u, 0u, 0u);
    ps14_bem_t0[3] = enc_src(D3DSPR_ADDR, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14_bem_t0[4] = enc_src(D3DSPR_ADDR, 1u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14_bem_t0[5] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps14_bem_t0, 6u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps14_texkill_c0[0] = D3DPS_VER(1u, 4u);
    ps14_texkill_c0[1] = D3DSIO_TEXKILL;
    ps14_texkill_c0[2] = enc_dst(D3DSPR_CONST, 0u, 0x7u, 0u, 0u);
    ps14_texkill_c0[3] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps14_texkill_c0, 4u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps14_texkill_v0[0] = D3DPS_VER(1u, 4u);
    ps14_texkill_v0[1] = D3DSIO_TEXKILL;
    ps14_texkill_v0[2] = enc_dst(D3DSPR_INPUT, 0u, 0x7u, 0u, 0u);
    ps14_texkill_v0[3] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps14_texkill_v0, 4u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps14_texld_c0[0] = D3DPS_VER(1u, 4u);
    ps14_texld_c0[1] = D3DSIO_TEX;
    ps14_texld_c0[2] = enc_dst(D3DSPR_CONST, 0u, 0xFu, 0u, 0u);
    ps14_texld_c0[3] = enc_src(D3DSPR_ADDR, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14_texld_c0[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps14_texld_c0, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps14_texld_t0[0] = D3DPS_VER(1u, 4u);
    ps14_texld_t0[1] = D3DSIO_TEX;
    ps14_texld_t0[2] = enc_dst(D3DSPR_ADDR, 0u, 0xFu, 0u, 0u);
    ps14_texld_t0[3] = enc_src(D3DSPR_ADDR, 1u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14_texld_t0[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps14_texld_t0, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps14_texld_bad_src_c[0] = D3DPS_VER(1u, 4u);
    ps14_texld_bad_src_c[1] = D3DSIO_TEX;
    ps14_texld_bad_src_c[2] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, 0u, 0u);
    ps14_texld_bad_src_c[3] = enc_src(D3DSPR_CONST, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14_texld_bad_src_c[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps14_texld_bad_src_c, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps14_texld_bad_src_v[0] = D3DPS_VER(1u, 4u);
    ps14_texld_bad_src_v[1] = D3DSIO_TEX;
    ps14_texld_bad_src_v[2] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, 0u, 0u);
    ps14_texld_bad_src_v[3] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14_texld_bad_src_v[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps14_texld_bad_src_v, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps14_texcrd_c0[0] = D3DPS_VER(1u, 4u);
    ps14_texcrd_c0[1] = D3DSIO_TEXCOORD;
    ps14_texcrd_c0[2] = enc_dst(D3DSPR_CONST, 0u, 0x7u, 0u, 0u);
    ps14_texcrd_c0[3] = enc_src(D3DSPR_ADDR, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14_texcrd_c0[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps14_texcrd_c0, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps14_texcrd_bad_src_r[0] = D3DPS_VER(1u, 4u);
    ps14_texcrd_bad_src_r[1] = D3DSIO_TEXCOORD;
    ps14_texcrd_bad_src_r[2] = enc_dst(D3DSPR_TEMP, 0u, 0x7u, 0u, 0u);
    ps14_texcrd_bad_src_r[3] = enc_src(D3DSPR_TEMP, 1u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14_texcrd_bad_src_r[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps14_texcrd_bad_src_r, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps14_texcrd_bad_src_c[0] = D3DPS_VER(1u, 4u);
    ps14_texcrd_bad_src_c[1] = D3DSIO_TEXCOORD;
    ps14_texcrd_bad_src_c[2] = enc_dst(D3DSPR_TEMP, 0u, 0x7u, 0u, 0u);
    ps14_texcrd_bad_src_c[3] = enc_src(D3DSPR_CONST, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    ps14_texcrd_bad_src_c[4] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps14_texcrd_bad_src_c, 5u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    /* Truncated DX8 streams (missing END, short operand, overflowing COMMENT). */
    vs_no_end[0] = D3DVS_VER(1u, 1u);
    vs_no_end[1] = D3DSIO_MOV;
    vs_no_end[2] = enc_dst(D3DSPR_RASTOUT, 0u, 0xFu, 0u, 0u);
    vs_no_end[3] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    assert(sm8x_compile_d3d_vs_bytecode(vs_no_end, 4u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps_no_end[0] = D3DPS_VER(1u, 4u);
    ps_no_end[1] = D3DSIO_MOV;
    ps_no_end[2] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, 0u, 0u);
    ps_no_end[3] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    assert(sm8x_compile_d3d_ps_bytecode(ps_no_end, 4u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    vs_short_op[0] = D3DVS_VER(1u, 1u);
    vs_short_op[1] = D3DSIO_MOV;
    vs_short_op[2] = enc_dst(D3DSPR_RASTOUT, 0u, 0xFu, 0u, 0u);
    assert(sm8x_compile_d3d_vs_bytecode(vs_short_op, 3u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps_short_op[0] = D3DPS_VER(1u, 4u);
    ps_short_op[1] = D3DSIO_MAD;
    ps_short_op[2] = enc_dst(D3DSPR_TEMP, 0u, 0xFu, 0u, 0u);
    ps_short_op[3] = enc_src(D3DSPR_INPUT, 0u, SWZ_XYZW, D3DSRCMOD_NONE, 0u);
    assert(sm8x_compile_d3d_ps_bytecode(ps_short_op, 4u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    vs_bad_comment[0] = D3DVS_VER(1u, 1u);
    vs_bad_comment[1] = D3DSIO_COMMENT(10u);
    vs_bad_comment[2] = 0x12345678u;
    assert(sm8x_compile_d3d_vs_bytecode(vs_bad_comment, 3u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);

    ps_bad_comment[0] = D3DPS_VER(1u, 1u);
    ps_bad_comment[1] = D3DSIO_COMMENT(4u);
    ps_bad_comment[2] = D3DSIO_END;
    assert(sm8x_compile_d3d_ps_bytecode(ps_bad_comment, 3u, NV9X_SM_ARCH_GA102, &tmp) == -ENOTSUP);
}

static void test_ff_specular_without_lighting(void)
{
    nv9x_d3d_ff_key_t k_zero;
    nv9x_d3d_ff_key_t k_attr;
    nv9x_shader_bin_t b_zero;
    nv9x_shader_bin_t b_attr;
    uint32_t i;
    int saw_spec_ald = 0;
    int saw_zero_mov_before_spec_ast = 0;

    memset(&k_zero, 0, sizeof(k_zero));
    memset(&k_attr, 0, sizeof(k_attr));
    memset(&b_zero, 0, sizeof(b_zero));
    memset(&b_attr, 0, sizeof(b_attr));

    k_zero.stage = NV9X_SHADER_STAGE_VS;
    k_zero.lighting_enable = 0u;
    k_zero.num_active_lights = 0u;
    k_zero.specular_enable = 1u;

    k_attr = k_zero;
    k_attr.fvf = NV9X_FF_FVF_SPECULAR;

    assert(sm8x_compile_d3d_ff(&k_zero, NV9X_SM_ARCH_GA102, &b_zero) == 0);
    assert(sm8x_compile_d3d_ff(&k_attr, NV9X_SM_ARCH_GA102, &b_attr) == 0);
    assert_valid_binary(&b_zero, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);
    assert_valid_binary(&b_attr, NV9X_SM_ARCH_GA102, NV9X_SHADER_STAGE_VS, NV9X_SPH_TYPE_1);

    /* Unlit without FVF_SPECULAR must emit MOV_IMM 0.0f before AST slot 2. */
    for (i = 0u; i < b_zero.insn_count; ++i) {
        const uint8_t *p = b_zero.bytes + NV9X_SM8X_SPH_BYTES + i * 16u;
        sm8x_insn128_t insn;
        insn.lo = read_le64(p);
        insn.hi = read_le64(p + 8u);
        if (sm8x_insn_get_bits(&insn, 0u, 12u) == 0x322u && /* AST */
            sm8x_insn_get_bits(&insn, 32u, 10u) == (2u * 16u)) { /* slot 2.x */
            assert(i > 0u);
            {
                const uint8_t *pp = b_zero.bytes + NV9X_SM8X_SPH_BYTES + (i - 1u) * 16u;
                sm8x_insn128_t prev;
                prev.lo = read_le64(pp);
                prev.hi = read_le64(pp + 8u);
                assert(sm8x_insn_get_bits(&prev, 0u, 12u) == 0x802u); /* MOV_IMM */
                assert(sm8x_insn_get_bits(&prev, 32u, 32u) == 0u);    /* 0.0f */
                saw_zero_mov_before_spec_ast = 1;
            }
        }
    }
    assert(saw_zero_mov_before_spec_ast == 1);

    /* Unlit with FVF_SPECULAR must load vertex attribute slot 5 (offset 80). */
    for (i = 0u; i < b_attr.insn_count; ++i) {
        const uint8_t *p = b_attr.bytes + NV9X_SM8X_SPH_BYTES + i * 16u;
        sm8x_insn128_t insn;
        insn.lo = read_le64(p);
        insn.hi = read_le64(p + 8u);
        if (sm8x_insn_get_bits(&insn, 0u, 12u) == 0x321u && /* ALD */
            sm8x_insn_get_bits(&insn, 32u, 10u) == (5u * 16u)) {
            saw_spec_ald = 1;
        }
    }
    assert(saw_spec_ald == 1);

    sm8x_bin_free(&b_zero);
    sm8x_bin_free(&b_attr);
}

int main(void)
{
    test_portable_insn128_bitfields();
    test_arch_validation_and_sm86_vs_sm89();
    test_d3d_ff_full_tnl_and_8_tss();
    test_d3d_vs_bytecode_and_invalid_tokens();
    test_d3d_ps_1_1_to_1_4();
    test_glide_and_powervr_frontends();
    test_dce_and_const_fold();
    test_shader_cache_8mb_lru_eviction();
    test_spill_to_local_mem_and_tex_spill_safe();
    test_mufu_sat_preserves_subop();
    test_dx8_const_write_ps_tex_and_truncation();
    test_ff_specular_without_lighting();
    printf("PASS: test_m3_sm8x_compiler\n");
    return 0;
}
