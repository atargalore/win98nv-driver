/* SPDX-License-Identifier: MIT */
/*
 * Embedded shader frontends lowering into compact SSA-free SM8x IR:
 *   1. Direct3D 3-8.1 Fixed-Function T&L (8 lights, 4-bone/256-matrix indexed
 *      skinning XYZB5 | LASTBETA_UBYTE4, TEXGEN_SPHEREMAP, 6 user clip planes,
 *      fog, and 8 TSS combiner stages).
 *   2. DirectX 8 vs.1.0 / vs.1.1 bytecode (c0..c95, relative a0.x addressing).
 *   3. DirectX 8 ps.1.1 - ps.1.4 bytecode (tex/texld, texcrd, texkill, texbem,
 *      cmp, cnd, dp3, lrp, mad, source/dest modifiers).
 *   4. Glide 2.x/3.0 Dual-TMU combine (TMU1 -> TMU0 -> Color/Alpha + fog +
 *      chroma-key kill).
 *   5. PowerVR Series 1 (PCX1/PCX2) intensity-Gouraud vs FullRGBGouraud
 *      (opaque, punch-through, translucent, specular add, shadow, fog).
 *
 * Original MIT implementation; zero __uint128_t, zero <math.h> / -lm.
 */

#include "sm8x_ir.h"

#include <stdlib.h>
#include <string.h>

/* DirectX 8 shader bytecode constants (public d3d8types.h specification). */
#define DX8_VS_PREFIX           0xFFFE0000u
#define DX8_PS_PREFIX           0xFFFF0000u

#define DX8_SIO_NOP             0u
#define DX8_SIO_MOV             1u
#define DX8_SIO_ADD             2u
#define DX8_SIO_SUB             3u
#define DX8_SIO_MAD             4u
#define DX8_SIO_MUL             5u
#define DX8_SIO_RCP             6u
#define DX8_SIO_RSQ             7u
#define DX8_SIO_DP3             8u
#define DX8_SIO_DP4             9u
#define DX8_SIO_MIN             10u
#define DX8_SIO_MAX             11u
#define DX8_SIO_SLT             12u
#define DX8_SIO_SGE             13u
#define DX8_SIO_EXP             14u
#define DX8_SIO_LOG             15u
#define DX8_SIO_LIT             16u
#define DX8_SIO_DST             17u
#define DX8_SIO_LRP             18u
#define DX8_SIO_FRC             19u
#define DX8_SIO_M4x4            20u
#define DX8_SIO_M4x3            21u
#define DX8_SIO_M3x4            22u
#define DX8_SIO_M3x3            23u
#define DX8_SIO_M3x2            24u
#define DX8_SIO_TEXCOORD        64u
#define DX8_SIO_TEXKILL         65u
#define DX8_SIO_TEX             66u
#define DX8_SIO_TEXBEM          67u
#define DX8_SIO_TEXBEML         68u
#define DX8_SIO_EXPP            78u
#define DX8_SIO_LOGP            79u
#define DX8_SIO_CND             80u
#define DX8_SIO_DEF             81u
#define DX8_SIO_CMP             88u
#define DX8_SIO_BEM             89u
#define DX8_SIO_COMMENT         0xFFFEu
#define DX8_SIO_END             0xFFFFu

#define DX8_SPR_TEMP            0u
#define DX8_SPR_INPUT           1u
#define DX8_SPR_CONST           2u
#define DX8_SPR_ADDR_OR_TEX     3u
#define DX8_SPR_RASTOUT         4u
#define DX8_SPR_ATTROUT         5u
#define DX8_SPR_TEXCRDOUT       6u

#define DX8_SRCMOD_NONE         0u
#define DX8_SRCMOD_NEG          1u
#define DX8_SRCMOD_BIAS         2u
#define DX8_SRCMOD_BIASNEG      3u
#define DX8_SRCMOD_SIGN         4u
#define DX8_SRCMOD_SIGNNEG      5u
#define DX8_SRCMOD_COMP         6u
#define DX8_SRCMOD_X2           7u
#define DX8_SRCMOD_X2NEG        8u
#define DX8_SRCMOD_DZ           9u
#define DX8_SRCMOD_DW           10u

#define DX8_SWZ_IDENT           0xE4u

/* Constant buffer bank assignments for fixed-function T&L. */
#define FF_CB_STATE             0u /* MVP, view, material, lights, clip, fog */
#define FF_CB_PALETTE           1u /* 256-matrix indexed bone palette (4 vec4/mat) */

static uint32_t ff_f32_bits(float v)
{
    uint32_t u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static sm8x_ir_opnd_t op_none(void)
{
    sm8x_ir_opnd_t o;
    memset(&o, 0, sizeof(o));
    return o;
}

static sm8x_ir_opnd_t op_vreg(uint16_t vr)
{
    sm8x_ir_opnd_t o;
    memset(&o, 0, sizeof(o));
    o.kind = (uint8_t)SM8X_OP_VREG;
    o.index = vr;
    return o;
}

static sm8x_ir_opnd_t op_vreg_vec(uint16_t base, uint8_t swz)
{
    sm8x_ir_opnd_t o;
    memset(&o, 0, sizeof(o));
    o.kind = (uint8_t)SM8X_OP_VREG;
    o.index = base;
    o.comp = swz;
    return o;
}

static sm8x_ir_opnd_t op_cbuf(uint8_t bank, uint16_t float_off)
{
    sm8x_ir_opnd_t o;
    memset(&o, 0, sizeof(o));
    o.kind = (uint8_t)SM8X_OP_CBUF;
    o.bank = bank;
    o.index = float_off;
    o.comp = DX8_SWZ_IDENT;
    return o;
}

static sm8x_ir_opnd_t op_imm(float v)
{
    sm8x_ir_opnd_t o;
    memset(&o, 0, sizeof(o));
    o.kind = (uint8_t)SM8X_OP_IMM_F32;
    o.imm_bits = ff_f32_bits(v);
    return o;
}

static sm8x_ir_opnd_t op_neg(sm8x_ir_opnd_t o)
{
    o.flags = (uint8_t)(o.flags ^ SM8X_MOD_NEG);
    return o;
}

typedef struct ir_builder {
    sm8x_ir_prog_t *prog;
    int             err;
} ir_builder_t;

static uint16_t ir_alloc_vregs(ir_builder_t *b, uint16_t count)
{
    uint16_t base;

    if (b->err != 0) {
        return 0u;
    }
    if ((uint32_t)b->prog->next_vreg + count > SM8X_IR_MAX_VREGS) {
        b->err = -ENOMEM;
        return 0u;
    }
    base = b->prog->next_vreg;
    b->prog->next_vreg = (uint16_t)(base + count);
    return base;
}

static sm8x_ir_insn_t *ir_push(ir_builder_t *b, uint8_t op)
{
    sm8x_ir_insn_t *ins;

    if (b->err != 0) {
        return NULL;
    }
    if (b->prog->insn_count >= SM8X_IR_MAX_INSNS) {
        b->err = -ENOMEM;
        return NULL;
    }
    ins = &b->prog->insns[b->prog->insn_count];
    memset(ins, 0, sizeof(*ins));
    ins->op = op;
    ins->dst_mask = 0x1u;
    ++b->prog->insn_count;
    return ins;
}

static void ir_emit_1(ir_builder_t *b, uint8_t op, uint16_t dst,
                      sm8x_ir_opnd_t s0, uint8_t sat)
{
    sm8x_ir_insn_t *ins = ir_push(b, op);
    if (ins == NULL) {
        return;
    }
    ins->dst_vreg = dst;
    ins->sat = sat;
    ins->src[0] = s0;
}

static void ir_emit_2(ir_builder_t *b, uint8_t op, uint16_t dst,
                      sm8x_ir_opnd_t s0, sm8x_ir_opnd_t s1, uint8_t sat)
{
    sm8x_ir_insn_t *ins = ir_push(b, op);
    if (ins == NULL) {
        return;
    }
    ins->dst_vreg = dst;
    ins->sat = sat;
    ins->src[0] = s0;
    ins->src[1] = s1;
}

static void ir_emit_3(ir_builder_t *b, uint8_t op, uint16_t dst,
                      sm8x_ir_opnd_t s0, sm8x_ir_opnd_t s1,
                      sm8x_ir_opnd_t s2, uint8_t sat)
{
    sm8x_ir_insn_t *ins = ir_push(b, op);
    if (ins == NULL) {
        return;
    }
    ins->dst_vreg = dst;
    ins->sat = sat;
    ins->src[0] = s0;
    ins->src[1] = s1;
    ins->src[2] = s2;
}

static void ir_emit_attr_ld(ir_builder_t *b, uint16_t dst, uint8_t slot,
                            uint8_t comp)
{
    sm8x_ir_insn_t *ins = ir_push(b, (uint8_t)SM8X_IR_ATTR_LD);
    if (ins == NULL) {
        return;
    }
    ins->dst_vreg = dst;
    ins->aux = slot;
    ins->aux_comp = comp;
}

static void ir_emit_attr_st(ir_builder_t *b, uint8_t slot, uint8_t comp,
                            sm8x_ir_opnd_t val)
{
    sm8x_ir_insn_t *ins = ir_push(b, (uint8_t)SM8X_IR_ATTR_ST);
    if (ins == NULL) {
        return;
    }
    ins->aux = slot;
    ins->aux_comp = comp;
    ins->src[0] = val;
    if ((b->prog->output_mask & (1u << (slot & 31u))) == 0u) {
        b->prog->output_mask |= (1u << (slot & 31u));
        ++b->prog->num_outputs;
    }
}

static void ir_emit_tex(ir_builder_t *b, uint16_t dst_base, uint8_t mask,
                        uint8_t stage, sm8x_ir_opnd_t u, sm8x_ir_opnd_t v)
{
    sm8x_ir_insn_t *ins = ir_push(b, (uint8_t)SM8X_IR_TEX);
    if (ins == NULL) {
        return;
    }
    ins->dst_vreg = dst_base;
    ins->dst_mask = mask;
    ins->aux = stage;
    ins->src[0] = u;
    ins->src[1] = v;
    if ((b->prog->tex_mask & (1u << (stage & 31u))) == 0u) {
        b->prog->tex_mask |= (1u << (stage & 31u));
        ++b->prog->num_textures;
    }
}

static void ir_emit_texbem(ir_builder_t *b, uint16_t dst_base, uint8_t mask,
                           uint8_t stage, sm8x_ir_opnd_t u, sm8x_ir_opnd_t v,
                           sm8x_ir_opnd_t duv)
{
    sm8x_ir_insn_t *ins = ir_push(b, (uint8_t)SM8X_IR_TEXBEM);
    if (ins == NULL) {
        return;
    }
    ins->dst_vreg = dst_base;
    ins->dst_mask = mask;
    ins->aux = stage;
    ins->src[0] = u;
    ins->src[1] = v;
    ins->src[2] = duv;
    if ((b->prog->tex_mask & (1u << (stage & 31u))) == 0u) {
        b->prog->tex_mask |= (1u << (stage & 31u));
        ++b->prog->num_textures;
    }
}

static void ir_emit_texcoord(ir_builder_t *b, uint16_t dst_base, uint8_t mask,
                             uint8_t stage)
{
    sm8x_ir_insn_t *ins = ir_push(b, (uint8_t)SM8X_IR_TEXCOORD);
    if (ins == NULL) {
        return;
    }
    ins->dst_vreg = dst_base;
    ins->dst_mask = mask;
    ins->aux = stage;
}

static void ir_emit_texkill(ir_builder_t *b, sm8x_ir_opnd_t x,
                            sm8x_ir_opnd_t y, sm8x_ir_opnd_t z)
{
    sm8x_ir_insn_t *ins = ir_push(b, (uint8_t)SM8X_IR_TEXKILL);
    if (ins == NULL) {
        return;
    }
    ins->src[0] = x;
    ins->src[1] = y;
    ins->src[2] = z;
    b->prog->kills_pixels = 1u;
}

static void ir_emit_addr_set(ir_builder_t *b, sm8x_ir_opnd_t idx)
{
    sm8x_ir_insn_t *ins = ir_push(b, (uint8_t)SM8X_IR_ADDR_SET);
    if (ins == NULL) {
        return;
    }
    ins->src[0] = idx;
    b->prog->uses_rel_addr = 1u;
}

static void ir_emit_ldc_rel(ir_builder_t *b, uint16_t dst, uint8_t bank,
                            uint16_t imm_off)
{
    sm8x_ir_insn_t *ins = ir_push(b, (uint8_t)SM8X_IR_LDC_REL);
    if (ins == NULL) {
        return;
    }
    ins->dst_vreg = dst;
    ins->bank = bank;
    ins->imm_off = imm_off;
    b->prog->uses_rel_addr = 1u;
}

static void ir_emit_ubyte4_unp(ir_builder_t *b, uint16_t dst,
                               sm8x_ir_opnd_t packed, uint8_t byte_idx)
{
    sm8x_ir_insn_t *ins = ir_push(b, (uint8_t)SM8X_IR_UBYTE4_UNP);
    if (ins == NULL) {
        return;
    }
    ins->dst_vreg = dst;
    ins->aux = (uint8_t)(byte_idx & 3u);
    ins->src[0] = packed;
}

static void ir_emit_exit(ir_builder_t *b)
{
    (void)ir_push(b, (uint8_t)SM8X_IR_EXIT);
}

static int ir_finalize(ir_builder_t *b, uint8_t sm_arch, nv9x_shader_bin_t *out)
{
    if (b->err != 0) {
        return b->err;
    }
    ir_emit_exit(b);
    if (b->err != 0) {
        return b->err;
    }
    sm8x_ir_optimize(b->prog);
    return sm8x_ir_encode(b->prog, sm_arch, out);
}

static int sm8x_validate_arch(uint8_t sm_arch)
{
    if (sm_arch != NV9X_SM_ARCH_GA102 && sm_arch != NV9X_SM_ARCH_AD10X) {
        return -EINVAL;
    }
    return 0;
}

/* =========================================================================
 * 1. Direct3D 3-8.1 Fixed-Function T&L + 8-Stage TSS Combiner Frontend
 * ========================================================================= */

static void ff_emit_vs(ir_builder_t *b, const nv9x_d3d_ff_key_t *key)
{
    uint16_t pos = ir_alloc_vregs(b, 4u);
    uint16_t nrm = ir_alloc_vregs(b, 3u);
    uint16_t clip_pos = ir_alloc_vregs(b, 4u);
    uint16_t eye_pos = ir_alloc_vregs(b, 3u);
    uint16_t diff = ir_alloc_vregs(b, 3u);
    uint16_t spec = ir_alloc_vregs(b, 3u);
    uint16_t tmp = ir_alloc_vregs(b, 4u);
    uint16_t s0 = ir_alloc_vregs(b, 1u);
    uint16_t s1 = ir_alloc_vregs(b, 1u);
    uint16_t s2 = ir_alloc_vregs(b, 1u);
    uint16_t c;
    uint32_t bone;
    uint32_t li;
    uint32_t stg;

    for (c = 0u; c < 3u; ++c) {
        ir_emit_attr_ld(b, (uint16_t)(pos + c), 0u, (uint8_t)c);
    }
    ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(pos + 3u), op_imm(1.0f), 0u);

    if ((key->fvf & NV9X_FF_FVF_NORMAL) != 0u) {
        for (c = 0u; c < 3u; ++c) {
            ir_emit_attr_ld(b, (uint16_t)(nrm + c), 1u, (uint8_t)c);
        }
    } else {
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, nrm, op_imm(0.0f), 0u);
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(nrm + 1u), op_imm(0.0f), 0u);
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(nrm + 2u), op_imm(1.0f), 0u);
    }

    /* 4-bone / 256-matrix indexed skinning (XYZB5 | LASTBETA_UBYTE4). */
    if (key->num_bones > 0u) {
        uint16_t bpos = ir_alloc_vregs(b, 3u);
        uint16_t bnrm = ir_alloc_vregs(b, 3u);
        uint16_t w_acc = ir_alloc_vregs(b, 1u);
        uint16_t ub4 = ir_alloc_vregs(b, 1u);
        uint16_t brow = ir_alloc_vregs(b, 4u);

        for (c = 0u; c < 3u; ++c) {
            ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(bpos + c), op_imm(0.0f), 0u);
            ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(bnrm + c), op_imm(0.0f), 0u);
        }
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, w_acc, op_imm(1.0f), 0u);

        if (key->indexed_skinning != 0u &&
            (key->fvf & NV9X_FF_FVF_LASTBETA_UB4) != 0u) {
            ir_emit_attr_ld(b, ub4, 2u, 0u);
        }

        for (bone = 0u; bone < key->num_bones; ++bone) {
            uint16_t wt = s0;
            uint16_t bidx = s1;
            uint16_t row;

            if (bone < (uint32_t)(key->num_bones - 1u)) {
                ir_emit_attr_ld(b, wt, 3u, (uint8_t)bone);
                ir_emit_2(b, (uint8_t)SM8X_IR_ADD, w_acc,
                          op_vreg(w_acc), op_neg(op_vreg(wt)), 0u);
            } else {
                ir_emit_1(b, (uint8_t)SM8X_IR_MOV, wt, op_vreg(w_acc), 0u);
            }

            if (key->indexed_skinning != 0u) {
                if ((key->fvf & NV9X_FF_FVF_LASTBETA_UB4) != 0u) {
                    ir_emit_ubyte4_unp(b, bidx, op_vreg(ub4), (uint8_t)bone);
                } else {
                    ir_emit_attr_ld(b, bidx, 2u, (uint8_t)bone);
                }
                /* Each bone matrix occupies 4 vec4 entries in FF_CB_PALETTE. */
                ir_emit_2(b, (uint8_t)SM8X_IR_MUL, bidx,
                          op_vreg(bidx), op_imm(4.0f), 0u);
                ir_emit_addr_set(b, op_vreg(bidx));
            }

            for (row = 0u; row < 3u; ++row) {
                if (key->indexed_skinning != 0u) {
                    for (c = 0u; c < 4u; ++c) {
                        ir_emit_ldc_rel(b, (uint16_t)(brow + c),
                                        FF_CB_PALETTE,
                                        (uint16_t)(row * 4u + c));
                    }
                    ir_emit_2(b, (uint8_t)SM8X_IR_DP4, s2,
                              op_vreg_vec(brow, DX8_SWZ_IDENT),
                              op_vreg_vec(pos, DX8_SWZ_IDENT), 0u);
                } else {
                    ir_emit_2(b, (uint8_t)SM8X_IR_DP4, s2,
                              op_cbuf(FF_CB_PALETTE,
                                      (uint16_t)(bone * 16u + row * 4u)),
                              op_vreg_vec(pos, DX8_SWZ_IDENT), 0u);
                }
                ir_emit_3(b, (uint8_t)SM8X_IR_MAD, (uint16_t)(bpos + row),
                          op_vreg(s2), op_vreg(wt),
                          op_vreg((uint16_t)(bpos + row)), 0u);

                if (key->indexed_skinning != 0u) {
                    ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s2,
                              op_vreg_vec(brow, DX8_SWZ_IDENT),
                              op_vreg_vec(nrm, DX8_SWZ_IDENT), 0u);
                } else {
                    ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s2,
                              op_cbuf(FF_CB_PALETTE,
                                      (uint16_t)(bone * 16u + row * 4u)),
                              op_vreg_vec(nrm, DX8_SWZ_IDENT), 0u);
                }
                ir_emit_3(b, (uint8_t)SM8X_IR_MAD, (uint16_t)(bnrm + row),
                          op_vreg(s2), op_vreg(wt),
                          op_vreg((uint16_t)(bnrm + row)), 0u);
            }
        }

        for (c = 0u; c < 3u; ++c) {
            ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(pos + c),
                      op_vreg((uint16_t)(bpos + c)), 0u);
            ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(nrm + c),
                      op_vreg((uint16_t)(bnrm + c)), 0u);
        }
    }

    /* MVP clip-space transform (c[0..3]) and eye-space position (c[4..6]). */
    for (c = 0u; c < 4u; ++c) {
        ir_emit_2(b, (uint8_t)SM8X_IR_DP4, (uint16_t)(clip_pos + c),
                  op_cbuf(FF_CB_STATE, (uint16_t)(c * 4u)),
                  op_vreg_vec(pos, DX8_SWZ_IDENT), 0u);
        ir_emit_attr_st(b, 0u, (uint8_t)c, op_vreg((uint16_t)(clip_pos + c)));
    }
    for (c = 0u; c < 3u; ++c) {
        ir_emit_2(b, (uint8_t)SM8X_IR_DP4, (uint16_t)(eye_pos + c),
                  op_cbuf(FF_CB_STATE, (uint16_t)(16u + c * 4u)),
                  op_vreg_vec(pos, DX8_SWZ_IDENT), 0u);
    }

    if (key->normalize_normals != 0u) {
        ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s0,
                  op_vreg_vec(nrm, DX8_SWZ_IDENT),
                  op_vreg_vec(nrm, DX8_SWZ_IDENT), 0u);
        ir_emit_1(b, (uint8_t)SM8X_IR_RSQ, s0, op_vreg(s0), 0u);
        for (c = 0u; c < 3u; ++c) {
            ir_emit_2(b, (uint8_t)SM8X_IR_MUL, (uint16_t)(nrm + c),
                      op_vreg((uint16_t)(nrm + c)), op_vreg(s0), 0u);
        }
    }

    /* Up to 8 active hardware lights (directional, point, spot + specular). */
    if (key->lighting_enable != 0u && key->num_active_lights > 0u) {
        for (c = 0u; c < 3u; ++c) {
            ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(diff + c),
                      op_cbuf(FF_CB_STATE, (uint16_t)(32u + c)), 0u);
            ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(spec + c),
                      op_imm(0.0f), 0u);
        }

        for (li = 0u; li < key->num_active_lights; ++li) {
            uint16_t lbase = (uint16_t)(64u + li * 16u);
            uint8_t ltype = key->light_types[li];
            uint16_t atten = s2;

            ir_emit_1(b, (uint8_t)SM8X_IR_MOV, atten, op_imm(1.0f), 0u);

            if (ltype == NV9X_FF_LIGHT_POINT || ltype == NV9X_FF_LIGHT_SPOT) {
                for (c = 0u; c < 3u; ++c) {
                    ir_emit_2(b, (uint8_t)SM8X_IR_ADD, (uint16_t)(tmp + c),
                              op_cbuf(FF_CB_STATE, (uint16_t)(lbase + c)),
                              op_neg(op_vreg((uint16_t)(eye_pos + c))), 0u);
                }
                ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s0,
                          op_vreg_vec(tmp, DX8_SWZ_IDENT),
                          op_vreg_vec(tmp, DX8_SWZ_IDENT), 0u);
                ir_emit_1(b, (uint8_t)SM8X_IR_RSQ, s1, op_vreg(s0), 0u);
                for (c = 0u; c < 3u; ++c) {
                    ir_emit_2(b, (uint8_t)SM8X_IR_MUL, (uint16_t)(tmp + c),
                              op_vreg((uint16_t)(tmp + c)), op_vreg(s1), 0u);
                }
                /* atten = 1 / (a0 + a1*d + a2*d^2) */
                ir_emit_1(b, (uint8_t)SM8X_IR_RCP, s1, op_vreg(s1), 0u);
                ir_emit_3(b, (uint8_t)SM8X_IR_MAD, atten,
                          op_cbuf(FF_CB_STATE, (uint16_t)(lbase + 14u)),
                          op_vreg(s0),
                          op_cbuf(FF_CB_STATE, (uint16_t)(lbase + 12u)), 0u);
                ir_emit_3(b, (uint8_t)SM8X_IR_MAD, atten,
                          op_cbuf(FF_CB_STATE, (uint16_t)(lbase + 13u)),
                          op_vreg(s1), op_vreg(atten), 0u);
                ir_emit_1(b, (uint8_t)SM8X_IR_RCP, atten, op_vreg(atten), 0u);
                if (ltype == NV9X_FF_LIGHT_SPOT) {
                    ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s0,
                              op_vreg_vec(tmp, DX8_SWZ_IDENT),
                              op_cbuf(FF_CB_STATE, (uint16_t)(lbase + 4u)), 0u);
                    ir_emit_2(b, (uint8_t)SM8X_IR_MAX, s0,
                              op_vreg(s0), op_imm(0.0f), 0u);
                    ir_emit_2(b, (uint8_t)SM8X_IR_MUL, atten,
                              op_vreg(atten), op_vreg(s0), 0u);
                }
            } else {
                for (c = 0u; c < 3u; ++c) {
                    ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(tmp + c),
                              op_cbuf(FF_CB_STATE, (uint16_t)(lbase + 4u + c)), 0u);
                }
            }

            ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s0,
                      op_vreg_vec(nrm, DX8_SWZ_IDENT),
                      op_vreg_vec(tmp, DX8_SWZ_IDENT), 0u);
            ir_emit_2(b, (uint8_t)SM8X_IR_MAX, s0,
                      op_vreg(s0), op_imm(0.0f), 0u);
            ir_emit_2(b, (uint8_t)SM8X_IR_MUL, s0,
                      op_vreg(s0), op_vreg(atten), 0u);
            for (c = 0u; c < 3u; ++c) {
                ir_emit_3(b, (uint8_t)SM8X_IR_MAD, (uint16_t)(diff + c),
                          op_cbuf(FF_CB_STATE, (uint16_t)(lbase + 8u + c)),
                          op_vreg(s0), op_vreg((uint16_t)(diff + c)), 0u);
            }

            if (key->specular_enable != 0u) {
                /* Half-vector specular term. */
                if (key->local_viewer != 0u) {
                    ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s1,
                              op_vreg_vec(eye_pos, DX8_SWZ_IDENT),
                              op_vreg_vec(eye_pos, DX8_SWZ_IDENT), 0u);
                    ir_emit_1(b, (uint8_t)SM8X_IR_RSQ, s1, op_vreg(s1), 0u);
                    for (c = 0u; c < 3u; ++c) {
                        ir_emit_3(b, (uint8_t)SM8X_IR_MAD, (uint16_t)(tmp + c),
                                  op_neg(op_vreg((uint16_t)(eye_pos + c))),
                                  op_vreg(s1), op_vreg((uint16_t)(tmp + c)), 0u);
                    }
                } else {
                    ir_emit_2(b, (uint8_t)SM8X_IR_ADD, (uint16_t)(tmp + 2u),
                              op_vreg((uint16_t)(tmp + 2u)), op_imm(1.0f), 0u);
                }
                ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s1,
                          op_vreg_vec(tmp, DX8_SWZ_IDENT),
                          op_vreg_vec(tmp, DX8_SWZ_IDENT), 0u);
                ir_emit_1(b, (uint8_t)SM8X_IR_RSQ, s1, op_vreg(s1), 0u);
                for (c = 0u; c < 3u; ++c) {
                    ir_emit_2(b, (uint8_t)SM8X_IR_MUL, (uint16_t)(tmp + c),
                              op_vreg((uint16_t)(tmp + c)), op_vreg(s1), 0u);
                }
                ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s0,
                          op_vreg_vec(nrm, DX8_SWZ_IDENT),
                          op_vreg_vec(tmp, DX8_SWZ_IDENT), 0u);
                ir_emit_2(b, (uint8_t)SM8X_IR_MAX, s0,
                          op_vreg(s0), op_imm(0.0f), 0u);
                ir_emit_1(b, (uint8_t)SM8X_IR_LOGP, s0, op_vreg(s0), 0u);
                ir_emit_2(b, (uint8_t)SM8X_IR_MUL, s0,
                          op_vreg(s0), op_cbuf(FF_CB_STATE, 35u), 0u);
                ir_emit_1(b, (uint8_t)SM8X_IR_EXPP, s0, op_vreg(s0), 0u);
                ir_emit_2(b, (uint8_t)SM8X_IR_MUL, s0,
                          op_vreg(s0), op_vreg(atten), 0u);
                for (c = 0u; c < 3u; ++c) {
                    ir_emit_3(b, (uint8_t)SM8X_IR_MAD, (uint16_t)(spec + c),
                              op_cbuf(FF_CB_STATE, (uint16_t)(lbase + 8u + c)),
                              op_vreg(s0), op_vreg((uint16_t)(spec + c)), 0u);
                }
            }
        }
    } else if ((key->fvf & NV9X_FF_FVF_DIFFUSE) != 0u) {
        for (c = 0u; c < 3u; ++c) {
            ir_emit_attr_ld(b, (uint16_t)(diff + c), 4u, (uint8_t)c);
        }
    } else {
        for (c = 0u; c < 3u; ++c) {
            ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(diff + c),
                      op_imm(1.0f), 0u);
        }
    }

    if (!(key->lighting_enable != 0u && key->num_active_lights > 0u) &&
        key->specular_enable != 0u) {
        if ((key->fvf & NV9X_FF_FVF_SPECULAR) != 0u) {
            for (c = 0u; c < 3u; ++c) {
                ir_emit_attr_ld(b, (uint16_t)(spec + c), 5u, (uint8_t)c);
            }
        } else {
            for (c = 0u; c < 3u; ++c) {
                ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(spec + c),
                          op_imm(0.0f), 0u);
            }
        }
    }

    for (c = 0u; c < 3u; ++c) {
        ir_emit_attr_st(b, 1u, (uint8_t)c, op_vreg((uint16_t)(diff + c)));
    }
    ir_emit_attr_st(b, 1u, 3u, op_imm(1.0f));

    if (key->specular_enable != 0u) {
        for (c = 0u; c < 3u; ++c) {
            ir_emit_attr_st(b, 2u, (uint8_t)c, op_vreg((uint16_t)(spec + c)));
        }
        ir_emit_attr_st(b, 2u, 3u, op_imm(1.0f));
    }

    /* 6 user clip planes (oClip slots 12..17). */
    for (c = 0u; c < NV9X_FF_MAX_CLIP_PLANES; ++c) {
        if ((key->clip_plane_mask & (1u << c)) != 0u) {
            ir_emit_2(b, (uint8_t)SM8X_IR_DP4, s0,
                      op_cbuf(FF_CB_STATE, (uint16_t)(200u + c * 4u)),
                      op_vreg_vec(clip_pos, DX8_SWZ_IDENT), 0u);
            ir_emit_attr_st(b, (uint8_t)(12u + c), 0u, op_vreg(s0));
        }
    }

    /* Vertex fog output (slot 11.x). */
    if (key->fog_mode != NV9X_FF_FOG_NONE) {
        ir_emit_3(b, (uint8_t)SM8X_IR_MAD, s0,
                  op_vreg((uint16_t)(eye_pos + 2u)),
                  op_cbuf(FF_CB_STATE, 240u),
                  op_cbuf(FF_CB_STATE, 241u), 1u);
        ir_emit_attr_st(b, 11u, 0u, op_vreg(s0));
    }

    /* Texture coordinate generation (incl. TEXGEN_SPHEREMAP) for up to 8 stages. */
    for (stg = 0u; stg < key->num_tss_stages; ++stg) {
        uint8_t tgen = key->tss[stg].texgen_mode;
        uint8_t out_slot = (uint8_t)(3u + stg);

        if (tgen == NV9X_FF_TEXGEN_SPHEREMAP) {
            /* r = E - 2 * dot(N, E) * N; m = 0.5 / sqrt(r.x^2+r.y^2+(r.z+1)^2) */
            ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s0,
                      op_vreg_vec(nrm, DX8_SWZ_IDENT),
                      op_vreg_vec(eye_pos, DX8_SWZ_IDENT), 0u);
            ir_emit_2(b, (uint8_t)SM8X_IR_MUL, s0,
                      op_vreg(s0), op_imm(-2.0f), 0u);
            for (c = 0u; c < 3u; ++c) {
                ir_emit_3(b, (uint8_t)SM8X_IR_MAD, (uint16_t)(tmp + c),
                          op_vreg((uint16_t)(nrm + c)), op_vreg(s0),
                          op_vreg((uint16_t)(eye_pos + c)), 0u);
            }
            ir_emit_2(b, (uint8_t)SM8X_IR_ADD, (uint16_t)(tmp + 2u),
                      op_vreg((uint16_t)(tmp + 2u)), op_imm(1.0f), 0u);
            ir_emit_2(b, (uint8_t)SM8X_IR_DP3, s0,
                      op_vreg_vec(tmp, DX8_SWZ_IDENT),
                      op_vreg_vec(tmp, DX8_SWZ_IDENT), 0u);
            ir_emit_1(b, (uint8_t)SM8X_IR_RSQ, s0, op_vreg(s0), 0u);
            ir_emit_2(b, (uint8_t)SM8X_IR_MUL, s0,
                      op_vreg(s0), op_imm(0.5f), 0u);
            ir_emit_3(b, (uint8_t)SM8X_IR_MAD, s1,
                      op_vreg(tmp), op_vreg(s0), op_imm(0.5f), 0u);
            ir_emit_attr_st(b, out_slot, 0u, op_vreg(s1));
            ir_emit_3(b, (uint8_t)SM8X_IR_MAD, s1,
                      op_vreg((uint16_t)(tmp + 1u)), op_vreg(s0),
                      op_imm(0.5f), 0u);
            ir_emit_attr_st(b, out_slot, 1u, op_vreg(s1));
        } else if (tgen == NV9X_FF_TEXGEN_CAM_NORM) {
            for (c = 0u; c < 3u; ++c) {
                ir_emit_attr_st(b, out_slot, (uint8_t)c,
                                op_vreg((uint16_t)(nrm + c)));
            }
        } else if (tgen == NV9X_FF_TEXGEN_CAM_POS) {
            for (c = 0u; c < 3u; ++c) {
                ir_emit_attr_st(b, out_slot, (uint8_t)c,
                                op_vreg((uint16_t)(eye_pos + c)));
            }
        } else {
            uint8_t tidx = (uint8_t)(key->tss[stg].texcoord_idx & 7u);
            ir_emit_attr_ld(b, s0, (uint8_t)(8u + tidx), 0u);
            ir_emit_attr_ld(b, s1, (uint8_t)(8u + tidx), 1u);
            ir_emit_attr_st(b, out_slot, 0u, op_vreg(s0));
            ir_emit_attr_st(b, out_slot, 1u, op_vreg(s1));
        }
    }
}

static uint16_t ff_tss_arg_vreg(uint8_t arg, uint16_t diff, uint16_t cur,
                                uint16_t tex, uint16_t spec, uint16_t temp_reg)
{
    switch (arg & 0x0Fu) {
    case NV9X_FF_TA_DIFFUSE:  return diff;
    case NV9X_FF_TA_CURRENT:  return cur;
    case NV9X_FF_TA_TEXTURE:  return tex;
    case NV9X_FF_TA_SPECULAR: return spec;
    case NV9X_FF_TA_TEMP:     return temp_reg;
    default:                  return cur;
    }
}

static sm8x_ir_opnd_t ff_load_tss_arg(ir_builder_t *b, uint8_t arg,
                                      uint16_t comp, uint16_t diff,
                                      uint16_t cur, uint16_t tex,
                                      uint16_t spec, uint16_t temp_reg,
                                      uint16_t scratch)
{
    uint16_t src_base;
    uint16_t lane = ((arg & NV9X_FF_TA_ALPHAREPLICATE) != 0u) ? 3u : comp;
    sm8x_ir_opnd_t o;

    if ((arg & 0x0Fu) == NV9X_FF_TA_TFACTOR) {
        o = op_cbuf(FF_CB_STATE, (uint16_t)(244u + lane));
    } else {
        src_base = ff_tss_arg_vreg(arg, diff, cur, tex, spec, temp_reg);
        o = op_vreg((uint16_t)(src_base + lane));
    }
    if ((arg & NV9X_FF_TA_COMPLEMENT) != 0u) {
        ir_emit_2(b, (uint8_t)SM8X_IR_ADD, scratch,
                  op_imm(1.0f), op_neg(o), 1u);
        return op_vreg(scratch);
    }
    return o;
}

static void ff_emit_ps(ir_builder_t *b, const nv9x_d3d_ff_key_t *key)
{
    uint16_t diff = ir_alloc_vregs(b, 4u);
    uint16_t cur = ir_alloc_vregs(b, 4u);
    uint16_t tex = ir_alloc_vregs(b, 4u);
    uint16_t spec = ir_alloc_vregs(b, 4u);
    uint16_t temp_r = ir_alloc_vregs(b, 4u);
    uint16_t uv = ir_alloc_vregs(b, 2u);
    uint16_t s0 = ir_alloc_vregs(b, 1u);
    uint16_t s1 = ir_alloc_vregs(b, 1u);
    uint16_t c;
    uint32_t stg;

    for (c = 0u; c < 4u; ++c) {
        ir_emit_attr_ld(b, (uint16_t)(diff + c), 1u, (uint8_t)c);
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(cur + c),
                  op_vreg((uint16_t)(diff + c)), 0u);
        ir_emit_attr_ld(b, (uint16_t)(spec + c), 2u, (uint8_t)c);
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(temp_r + c),
                  op_imm(0.0f), 0u);
    }

    for (stg = 0u; stg < key->num_tss_stages; ++stg) {
        const nv9x_d3d_tss_stage_key_t *ts = &key->tss[stg];
        if (ts->color_op == NV9X_FF_TOP_DISABLE) {
            break;
        }
        ir_emit_texcoord(b, uv, 0x3u, (uint8_t)(3u + stg));
        ir_emit_tex(b, tex, 0xFu, (uint8_t)stg,
                    op_vreg(uv), op_vreg((uint16_t)(uv + 1u)));

        for (c = 0u; c < 4u; ++c) {
            uint8_t op = (c < 3u) ? ts->color_op : ts->alpha_op;
            uint8_t a1 = (c < 3u) ? ts->color_arg1 : ts->alpha_arg1;
            uint8_t a2 = (c < 3u) ? ts->color_arg2 : ts->alpha_arg2;
            sm8x_ir_opnd_t o1;
            sm8x_ir_opnd_t o2;

            if (op == NV9X_FF_TOP_DISABLE) {
                continue;
            }
            o1 = ff_load_tss_arg(b, a1, c, diff, cur, tex, spec, temp_r, s0);
            o2 = ff_load_tss_arg(b, a2, c, diff, cur, tex, spec, temp_r, s1);

            switch (op) {
            case NV9X_FF_TOP_SELECTARG1:
                ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(cur + c), o1, 1u);
                break;
            case NV9X_FF_TOP_SELECTARG2:
                ir_emit_1(b, (uint8_t)SM8X_IR_MOV, (uint16_t)(cur + c), o2, 1u);
                break;
            case NV9X_FF_TOP_MODULATE:
                ir_emit_2(b, (uint8_t)SM8X_IR_MUL, (uint16_t)(cur + c),
                          o1, o2, 1u);
                break;
            case NV9X_FF_TOP_MODULATE2X:
                ir_emit_2(b, (uint8_t)SM8X_IR_MUL, (uint16_t)(cur + c),
                          o1, o2, 0u);
                ir_emit_2(b, (uint8_t)SM8X_IR_MUL, (uint16_t)(cur + c),
                          op_vreg((uint16_t)(cur + c)), op_imm(2.0f), 1u);
                break;
            case NV9X_FF_TOP_MODULATE4X:
                ir_emit_2(b, (uint8_t)SM8X_IR_MUL, (uint16_t)(cur + c),
                          o1, o2, 0u);
                ir_emit_2(b, (uint8_t)SM8X_IR_MUL, (uint16_t)(cur + c),
                          op_vreg((uint16_t)(cur + c)), op_imm(4.0f), 1u);
                break;
            case NV9X_FF_TOP_ADD:
                ir_emit_2(b, (uint8_t)SM8X_IR_ADD, (uint16_t)(cur + c),
                          o1, o2, 1u);
                break;
            case NV9X_FF_TOP_ADDSIGNED:
                ir_emit_2(b, (uint8_t)SM8X_IR_ADD, s0, o1, o2, 0u);
                ir_emit_2(b, (uint8_t)SM8X_IR_ADD, (uint16_t)(cur + c),
                          op_vreg(s0), op_imm(-0.5f), 1u);
                break;
            case NV9X_FF_TOP_SUBTRACT:
                ir_emit_2(b, (uint8_t)SM8X_IR_ADD, (uint16_t)(cur + c),
                          o1, op_neg(o2), 1u);
                break;
            case NV9X_FF_TOP_LERP:
                ir_emit_2(b, (uint8_t)SM8X_IR_ADD, s0, o1, op_neg(o2), 0u);
                ir_emit_3(b, (uint8_t)SM8X_IR_MAD, (uint16_t)(cur + c),
                          op_vreg((uint16_t)(diff + 3u)), op_vreg(s0), o2, 1u);
                break;
            default:
                ir_emit_2(b, (uint8_t)SM8X_IR_MUL, (uint16_t)(cur + c),
                          o1, o2, 1u);
                break;
            }
        }
    }

    if (key->fog_mode != NV9X_FF_FOG_NONE) {
        ir_emit_attr_ld(b, s0, 11u, 0u);
        for (c = 0u; c < 3u; ++c) {
            ir_emit_2(b, (uint8_t)SM8X_IR_ADD, s1,
                      op_vreg((uint16_t)(cur + c)),
                      op_neg(op_cbuf(FF_CB_STATE, (uint16_t)(248u + c))), 0u);
            ir_emit_3(b, (uint8_t)SM8X_IR_MAD, (uint16_t)(cur + c),
                      op_vreg(s0), op_vreg(s1),
                      op_cbuf(FF_CB_STATE, (uint16_t)(248u + c)), 1u);
        }
    }

    if (key->alpha_test_enable != 0u) {
        ir_emit_2(b, (uint8_t)SM8X_IR_ADD, s0,
                  op_vreg((uint16_t)(cur + 3u)),
                  op_neg(op_cbuf(FF_CB_STATE, 252u)), 0u);
        ir_emit_texkill(b, op_vreg(s0), op_imm(0.0f), op_imm(0.0f));
    }

    for (c = 0u; c < 4u; ++c) {
        ir_emit_attr_st(b, 0u, (uint8_t)c, op_vreg((uint16_t)(cur + c)));
    }
}

int sm8x_compile_d3d_ff(const nv9x_d3d_ff_key_t *key, uint8_t sm_arch,
                        nv9x_shader_bin_t *out)
{
    ir_builder_t b;
    int rc;

    if (key == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = sm8x_validate_arch(sm_arch);
    if (rc != 0) {
        return rc;
    }
    if (key->stage != NV9X_SHADER_STAGE_VS &&
        key->stage != NV9X_SHADER_STAGE_PS) {
        return -EINVAL;
    }
    if (key->num_bones > NV9X_FF_MAX_BONES ||
        key->num_active_lights > NV9X_FF_MAX_LIGHTS ||
        key->num_tss_stages > NV9X_FF_MAX_TSS_STAGES ||
        (key->clip_plane_mask & ~0x3Fu) != 0u) {
        return -EINVAL;
    }

    memset(&b, 0, sizeof(b));
    b.prog = (sm8x_ir_prog_t *)calloc(1u, sizeof(sm8x_ir_prog_t));
    if (b.prog == NULL) {
        return -ENOMEM;
    }
    b.prog->stage = key->stage;

    if (key->stage == NV9X_SHADER_STAGE_VS) {
        ff_emit_vs(&b, key);
    } else {
        ff_emit_ps(&b, key);
    }

    rc = ir_finalize(&b, sm_arch, out);
    free(b.prog);
    return rc;
}

/* =========================================================================
 * 2 & 3. DirectX 8 Bytecode Frontend (vs.1.0/1.1 & ps.1.1-1.4)
 * ========================================================================= */

typedef struct dx8_state {
    ir_builder_t *b;
    uint8_t       is_ps;
    uint8_t       major;
    uint8_t       minor;
    uint8_t       pad;
    uint16_t      r_vreg[12];
    uint16_t      v_vreg[16];
    uint16_t      t_vreg[8];
    uint16_t      src_tmp[3][4];
    uint16_t      dst_tmp[4];
    uint16_t      dot_tmp[2][4];
    uint8_t       v_loaded[16];
    uint8_t       t_loaded[8];
    uint8_t       def_valid[96];
    float         def_vals[96][4];
} dx8_state_t;

static void dx8_state_init(dx8_state_t *st, ir_builder_t *b, uint8_t is_ps,
                           uint8_t major, uint8_t minor)
{
    uint32_t i;

    memset(st, 0, sizeof(*st));
    st->b = b;
    st->is_ps = is_ps;
    st->major = major;
    st->minor = minor;

    for (i = 0u; i < 12u; ++i) {
        st->r_vreg[i] = ir_alloc_vregs(b, 4u);
    }
    for (i = 0u; i < (is_ps ? 2u : 16u); ++i) {
        st->v_vreg[i] = ir_alloc_vregs(b, 4u);
    }
    if (is_ps != 0u) {
        for (i = 0u; i < 6u; ++i) {
            st->t_vreg[i] = ir_alloc_vregs(b, 4u);
        }
    }
    for (i = 0u; i < 3u; ++i) {
        st->src_tmp[i][0] = ir_alloc_vregs(b, 4u);
        st->src_tmp[i][1] = (uint16_t)(st->src_tmp[i][0] + 1u);
        st->src_tmp[i][2] = (uint16_t)(st->src_tmp[i][0] + 2u);
        st->src_tmp[i][3] = (uint16_t)(st->src_tmp[i][0] + 3u);
    }
    st->dst_tmp[0] = ir_alloc_vregs(b, 4u);
    st->dst_tmp[1] = (uint16_t)(st->dst_tmp[0] + 1u);
    st->dst_tmp[2] = (uint16_t)(st->dst_tmp[0] + 2u);
    st->dst_tmp[3] = (uint16_t)(st->dst_tmp[0] + 3u);

    for (i = 0u; i < 2u; ++i) {
        st->dot_tmp[i][0] = ir_alloc_vregs(b, 4u);
        st->dot_tmp[i][1] = (uint16_t)(st->dot_tmp[i][0] + 1u);
        st->dot_tmp[i][2] = (uint16_t)(st->dot_tmp[i][0] + 2u);
        st->dot_tmp[i][3] = (uint16_t)(st->dot_tmp[i][0] + 3u);
    }
}

static void dx8_ensure_input(dx8_state_t *st, uint32_t reg_num)
{
    uint16_t c;

    if (reg_num >= (st->is_ps ? 2u : 16u)) {
        return;
    }
    if (st->v_loaded[reg_num] == 0u) {
        for (c = 0u; c < 4u; ++c) {
            ir_emit_attr_ld(st->b, (uint16_t)(st->v_vreg[reg_num] + c),
                            (uint8_t)reg_num, (uint8_t)c);
        }
        st->v_loaded[reg_num] = 1u;
    }
}

static void dx8_ensure_tex_reg(dx8_state_t *st, uint32_t reg_num)
{
    if (reg_num >= 6u) {
        return;
    }
    if (st->t_loaded[reg_num] == 0u) {
        ir_emit_texcoord(st->b, st->t_vreg[reg_num], 0xFu, (uint8_t)reg_num);
        st->t_loaded[reg_num] = 1u;
    }
}

static int dx8_validate_reg(const dx8_state_t *st, uint32_t tok, int is_dst)
{
    uint32_t rtype = (tok >> 28) & 0x7u;
    uint32_t rnum = tok & 0x7FFu;

    if ((tok & 0x80000000u) == 0u) {
        return -EINVAL;
    }

    if (st->is_ps == 0u) {
        switch (rtype) {
        case DX8_SPR_TEMP:
            return (rnum < 12u) ? 0 : -ENOTSUP;
        case DX8_SPR_INPUT:
            return (!is_dst && rnum < 16u) ? 0 : -ENOTSUP;
        case DX8_SPR_CONST:
            return (!is_dst && rnum < 96u) ? 0 : -ENOTSUP;
        case DX8_SPR_ADDR_OR_TEX:
            return (is_dst && rnum == 0u) ? 0 : -ENOTSUP;
        case DX8_SPR_RASTOUT:
            return (is_dst && rnum <= 2u) ? 0 : -ENOTSUP;
        case DX8_SPR_ATTROUT:
            return (is_dst && rnum <= 1u) ? 0 : -ENOTSUP;
        case DX8_SPR_TEXCRDOUT:
            return (is_dst && rnum < 8u) ? 0 : -ENOTSUP;
        default:
            return -ENOTSUP;
        }
    } else {
        switch (rtype) {
        case DX8_SPR_TEMP:
            return (rnum < ((st->minor >= 4u) ? 6u : 2u)) ? 0 : -ENOTSUP;
        case DX8_SPR_INPUT:
            return (!is_dst && rnum < 2u) ? 0 : -ENOTSUP;
        case DX8_SPR_CONST:
            return (!is_dst && rnum < 8u) ? 0 : -ENOTSUP;
        case DX8_SPR_ADDR_OR_TEX:
            return (rnum < 6u) ? 0 : -ENOTSUP;
        default:
            return -ENOTSUP;
        }
    }
}

static sm8x_ir_opnd_t dx8_apply_srcmod(ir_builder_t *b, sm8x_ir_opnd_t o,
                                       uint32_t srcmod, uint16_t tmp)
{
    switch (srcmod) {
    case DX8_SRCMOD_NONE:
        return o;
    case DX8_SRCMOD_NEG:
        return op_neg(o);
    case DX8_SRCMOD_BIAS:
        ir_emit_2(b, (uint8_t)SM8X_IR_ADD, tmp, o, op_imm(-0.5f), 0u);
        return op_vreg(tmp);
    case DX8_SRCMOD_BIASNEG:
        ir_emit_2(b, (uint8_t)SM8X_IR_ADD, tmp, op_neg(o), op_imm(0.5f), 0u);
        return op_vreg(tmp);
    case DX8_SRCMOD_SIGN:
        ir_emit_3(b, (uint8_t)SM8X_IR_MAD, tmp, o, op_imm(2.0f), op_imm(-1.0f), 0u);
        return op_vreg(tmp);
    case DX8_SRCMOD_SIGNNEG:
        ir_emit_3(b, (uint8_t)SM8X_IR_MAD, tmp, o, op_imm(-2.0f), op_imm(1.0f), 0u);
        return op_vreg(tmp);
    case DX8_SRCMOD_COMP:
        ir_emit_2(b, (uint8_t)SM8X_IR_ADD, tmp, op_imm(1.0f), op_neg(o), 0u);
        return op_vreg(tmp);
    case DX8_SRCMOD_X2:
        ir_emit_2(b, (uint8_t)SM8X_IR_MUL, tmp, o, op_imm(2.0f), 0u);
        return op_vreg(tmp);
    case DX8_SRCMOD_X2NEG:
        ir_emit_2(b, (uint8_t)SM8X_IR_MUL, tmp, o, op_imm(-2.0f), 0u);
        return op_vreg(tmp);
    default:
        return o;
    }
}

static sm8x_ir_opnd_t dx8_read_src_comp(dx8_state_t *st, uint32_t tok,
                                        uint32_t lane, uint32_t slot_idx)
{
    uint32_t rtype = (tok >> 28) & 0x7u;
    uint32_t rnum = tok & 0x7FFu;
    uint32_t rel = (tok >> 13) & 1u;
    uint32_t swz = (tok >> 16) & 0xFFu;
    uint32_t srcmod = (tok >> 24) & 0xFu;
    uint32_t comp = (swz >> (lane * 2u)) & 3u;
    uint16_t tmp = st->src_tmp[slot_idx][lane];
    sm8x_ir_opnd_t o;

    o = op_none();
    switch (rtype) {
    case DX8_SPR_TEMP:
        o = op_vreg((uint16_t)(st->r_vreg[rnum] + comp));
        break;
    case DX8_SPR_INPUT:
        dx8_ensure_input(st, rnum);
        o = op_vreg((uint16_t)(st->v_vreg[rnum] + comp));
        break;
    case DX8_SPR_CONST:
        if (rel != 0u && st->is_ps == 0u) {
            ir_emit_ldc_rel(st->b, tmp, 0u, (uint16_t)(rnum * 4u + comp));
            o = op_vreg(tmp);
        } else if (st->def_valid[rnum] != 0u) {
            o = op_imm(st->def_vals[rnum][comp]);
        } else {
            o = op_cbuf(0u, (uint16_t)(rnum * 4u + comp));
        }
        break;
    case DX8_SPR_ADDR_OR_TEX:
        dx8_ensure_tex_reg(st, rnum);
        o = op_vreg((uint16_t)(st->t_vreg[rnum] + comp));
        break;
    default:
        o = op_imm(0.0f);
        break;
    }

    if (srcmod == DX8_SRCMOD_DZ || srcmod == DX8_SRCMOD_DW) {
        uint32_t dcomp = (srcmod == DX8_SRCMOD_DZ) ? 2u : 3u;
        uint32_t dlane = (swz >> (dcomp * 2u)) & 3u;
        sm8x_ir_opnd_t div_op = op_imm(1.0f);
        if (rtype == DX8_SPR_TEMP) {
            div_op = op_vreg((uint16_t)(st->r_vreg[rnum] + dlane));
        } else if (rtype == DX8_SPR_ADDR_OR_TEX) {
            div_op = op_vreg((uint16_t)(st->t_vreg[rnum] + dlane));
        }
        ir_emit_1(st->b, (uint8_t)SM8X_IR_RCP, tmp, div_op, 0u);
        ir_emit_2(st->b, (uint8_t)SM8X_IR_MUL, tmp, o, op_vreg(tmp), 0u);
        return op_vreg(tmp);
    }

    return dx8_apply_srcmod(st->b, o, srcmod, tmp);
}

static uint16_t dx8_load_vec_for_dot(dx8_state_t *st, uint32_t tok,
                                     uint32_t dot_slot, uint32_t lanes)
{
    uint32_t c;
    for (c = 0u; c < lanes; ++c) {
        sm8x_ir_opnd_t o = dx8_read_src_comp(st, tok, c, dot_slot);
        ir_emit_1(st->b, (uint8_t)SM8X_IR_MOV, st->dot_tmp[dot_slot][c], o, 0u);
    }
    return st->dot_tmp[dot_slot][0];
}

static void dx8_apply_ps_shift(ir_builder_t *b, uint16_t reg, uint32_t shift,
                               uint8_t sat)
{
    float scale = 1.0f;
    if (shift == 1u) {
        scale = 2.0f;
    } else if (shift == 2u) {
        scale = 4.0f;
    } else if (shift == 3u) {
        scale = 8.0f;
    } else if (shift == 15u) {
        scale = 0.5f;
    }
    if (scale != 1.0f) {
        ir_emit_2(b, (uint8_t)SM8X_IR_MUL, reg, op_vreg(reg), op_imm(scale), sat);
    }
}

static void dx8_store_dst_comp(dx8_state_t *st, uint32_t dst_tok,
                               uint32_t lane, uint16_t src_vreg,
                               uint32_t sat, uint32_t shift)
{
    uint32_t rtype = (dst_tok >> 28) & 0x7u;
    uint32_t rnum = dst_tok & 0x7FFu;

    if (st->is_ps != 0u && shift != 0u) {
        dx8_apply_ps_shift(st->b, src_vreg, shift, (uint8_t)sat);
    }

    if (st->is_ps == 0u) {
        switch (rtype) {
        case DX8_SPR_TEMP:
            ir_emit_1(st->b, (uint8_t)SM8X_IR_MOV,
                      (uint16_t)(st->r_vreg[rnum] + lane),
                      op_vreg(src_vreg), 0u);
            break;
        case DX8_SPR_ADDR_OR_TEX:
            if (lane == 0u) {
                ir_emit_addr_set(st->b, op_vreg(src_vreg));
            }
            break;
        case DX8_SPR_RASTOUT:
            if (rnum == 0u) {
                ir_emit_attr_st(st->b, 0u, (uint8_t)lane, op_vreg(src_vreg));
            } else if (rnum == 1u && lane == 0u) {
                ir_emit_attr_st(st->b, 11u, 0u, op_vreg(src_vreg));
            } else if (rnum == 2u && lane == 0u) {
                ir_emit_attr_st(st->b, 11u, 1u, op_vreg(src_vreg));
            }
            break;
        case DX8_SPR_ATTROUT:
            ir_emit_attr_st(st->b, (uint8_t)(1u + rnum),
                            (uint8_t)lane, op_vreg(src_vreg));
            break;
        case DX8_SPR_TEXCRDOUT:
            ir_emit_attr_st(st->b, (uint8_t)(3u + rnum),
                            (uint8_t)lane, op_vreg(src_vreg));
            break;
        default:
            break;
        }
    } else {
        if (rtype == DX8_SPR_TEMP) {
            ir_emit_1(st->b, (uint8_t)SM8X_IR_MOV,
                      (uint16_t)(st->r_vreg[rnum] + lane),
                      op_vreg(src_vreg), (uint8_t)sat);
        } else if (rtype == DX8_SPR_ADDR_OR_TEX) {
            ir_emit_1(st->b, (uint8_t)SM8X_IR_MOV,
                      (uint16_t)(st->t_vreg[rnum] + lane),
                      op_vreg(src_vreg), (uint8_t)sat);
            st->t_loaded[rnum] = 1u;
        }
    }
}

static unsigned dx8_operand_count(uint32_t opc, uint8_t is_ps, uint8_t minor)
{
    switch (opc) {
    case DX8_SIO_NOP:
        return 0u;
    case DX8_SIO_TEXKILL:
        return 1u;
    case DX8_SIO_TEX:
    case DX8_SIO_TEXCOORD:
        return (is_ps != 0u && minor >= 4u) ? 2u : 1u;
    case DX8_SIO_MOV:
    case DX8_SIO_RCP:
    case DX8_SIO_RSQ:
    case DX8_SIO_EXP:
    case DX8_SIO_LOG:
    case DX8_SIO_EXPP:
    case DX8_SIO_LOGP:
    case DX8_SIO_FRC:
    case DX8_SIO_LIT:
    case DX8_SIO_TEXBEM:
    case DX8_SIO_TEXBEML:
        return 2u;
    case DX8_SIO_ADD:
    case DX8_SIO_SUB:
    case DX8_SIO_MUL:
    case DX8_SIO_MIN:
    case DX8_SIO_MAX:
    case DX8_SIO_SLT:
    case DX8_SIO_SGE:
    case DX8_SIO_DP3:
    case DX8_SIO_DP4:
    case DX8_SIO_DST:
    case DX8_SIO_M4x4:
    case DX8_SIO_M4x3:
    case DX8_SIO_M3x4:
    case DX8_SIO_M3x3:
    case DX8_SIO_M3x2:
    case DX8_SIO_BEM:
        return 3u;
    case DX8_SIO_MAD:
    case DX8_SIO_LRP:
    case DX8_SIO_CMP:
    case DX8_SIO_CND:
        return 4u;
    case DX8_SIO_DEF:
        return 5u;
    default:
        return 99u;
    }
}

static int dx8_compile_common(const uint32_t *tokens, uint32_t count,
                              uint8_t is_ps, uint8_t sm_arch,
                              nv9x_shader_bin_t *out)
{
    ir_builder_t b;
    dx8_state_t *st;
    uint32_t ver;
    uint8_t major;
    uint8_t minor;
    uint32_t pos = 1u;
    int seen_end = 0;
    int rc;

    if (tokens == NULL || count == 0u || out == NULL) {
        return -EINVAL;
    }
    rc = sm8x_validate_arch(sm_arch);
    if (rc != 0) {
        return rc;
    }

    ver = tokens[0];
    if (ver == DX8_SIO_END) {
        return -ENOTSUP;
    }
    if (is_ps == 0u) {
        if ((ver & 0xFFFF0000u) != DX8_VS_PREFIX) {
            return -ENOTSUP;
        }
        major = (uint8_t)((ver >> 8) & 0xFFu);
        minor = (uint8_t)(ver & 0xFFu);
        if (major != 1u || minor > 1u) {
            return -ENOTSUP;
        }
    } else {
        if ((ver & 0xFFFF0000u) != DX8_PS_PREFIX) {
            return -ENOTSUP;
        }
        major = (uint8_t)((ver >> 8) & 0xFFu);
        minor = (uint8_t)(ver & 0xFFu);
        if (major != 1u || minor < 1u || minor > 4u) {
            return -ENOTSUP;
        }
    }

    memset(&b, 0, sizeof(b));
    b.prog = (sm8x_ir_prog_t *)calloc(1u, sizeof(sm8x_ir_prog_t));
    st = (dx8_state_t *)calloc(1u, sizeof(dx8_state_t));
    if (b.prog == NULL || st == NULL) {
        free(b.prog);
        free(st);
        return -ENOMEM;
    }
    b.prog->stage = is_ps ? NV9X_SHADER_STAGE_PS : NV9X_SHADER_STAGE_VS;
    dx8_state_init(st, &b, is_ps, major, minor);

    while (pos < count && b.err == 0) {
        uint32_t op_tok = tokens[pos++];
        uint32_t opc = op_tok & 0xFFFFu;
        unsigned nops;
        uint32_t dst_tok;
        uint32_t wmask;
        uint32_t sat = 0u;
        uint32_t shift = 0u;
        uint32_t c;

        if (opc == DX8_SIO_END) {
            seen_end = 1;
            break;
        }
        if (opc == DX8_SIO_COMMENT) {
            uint32_t clen = (op_tok >> 16) & 0x7FFFu;
            if (clen > (count - pos)) {
                rc = -ENOTSUP;
                goto fail;
            }
            pos += clen;
            continue;
        }

        nops = dx8_operand_count(opc, is_ps, minor);
        if (nops == 99u) {
            rc = -ENOTSUP;
            goto fail;
        }
        if (nops > (count - pos)) {
            rc = -ENOTSUP;
            goto fail;
        }
        if (opc == DX8_SIO_NOP) {
            continue;
        }

        dst_tok = tokens[pos];
        if (opc == DX8_SIO_DEF) {
            uint32_t rtype = (dst_tok >> 28) & 0x7u;
            uint32_t rnum = dst_tok & 0x7FFu;
            if ((dst_tok & 0x80000000u) == 0u || rtype != DX8_SPR_CONST ||
                rnum >= (is_ps ? 8u : 96u)) {
                rc = -ENOTSUP;
                goto fail;
            }
            st->def_valid[rnum] = 1u;
            for (c = 0u; c < 4u; ++c) {
                uint32_t bits = tokens[pos + 1u + c];
                memcpy(&st->def_vals[rnum][c], &bits, sizeof(float));
            }
            pos += nops;
            continue;
        }

        rc = dx8_validate_reg(st, dst_tok, 1);
        if (rc != 0) {
            goto fail;
        }
        for (c = 1u; c < nops; ++c) {
            rc = dx8_validate_reg(st, tokens[pos + c], 0);
            if (rc != 0) {
                goto fail;
            }
        }

        wmask = (dst_tok >> 16) & 0xFu;
        if (wmask == 0u) {
            wmask = 0xFu;
        }
        if (is_ps != 0u) {
            sat = ((dst_tok >> 20) & 0x1u);
            shift = (dst_tok >> 24) & 0xFu;
        }

        switch (opc) {
        case DX8_SIO_MOV:
            for (c = 0u; c < 4u; ++c) {
                if ((wmask & (1u << c)) != 0u) {
                    sm8x_ir_opnd_t s0 = dx8_read_src_comp(st, tokens[pos + 1u], c, 0u);
                    ir_emit_1(&b, (uint8_t)SM8X_IR_MOV, st->dst_tmp[c], s0,
                              (uint8_t)sat);
                    dx8_store_dst_comp(st, dst_tok, c, st->dst_tmp[c], sat, shift);
                }
            }
            break;

        case DX8_SIO_ADD:
        case DX8_SIO_SUB:
            for (c = 0u; c < 4u; ++c) {
                if ((wmask & (1u << c)) != 0u) {
                    sm8x_ir_opnd_t s0 = dx8_read_src_comp(st, tokens[pos + 1u], c, 0u);
                    sm8x_ir_opnd_t s1 = dx8_read_src_comp(st, tokens[pos + 2u], c, 1u);
                    if (opc == DX8_SIO_SUB) {
                        s1 = op_neg(s1);
                    }
                    ir_emit_2(&b, (uint8_t)SM8X_IR_ADD, st->dst_tmp[c], s0, s1,
                              (uint8_t)sat);
                    dx8_store_dst_comp(st, dst_tok, c, st->dst_tmp[c], sat, shift);
                }
            }
            break;

        case DX8_SIO_MUL:
        case DX8_SIO_MIN:
        case DX8_SIO_MAX:
        case DX8_SIO_SLT:
        case DX8_SIO_SGE: {
            uint8_t ir_op = (uint8_t)SM8X_IR_MUL;
            if (opc == DX8_SIO_MIN) { ir_op = (uint8_t)SM8X_IR_MIN; }
            else if (opc == DX8_SIO_MAX) { ir_op = (uint8_t)SM8X_IR_MAX; }
            else if (opc == DX8_SIO_SLT) { ir_op = (uint8_t)SM8X_IR_SLT; }
            else if (opc == DX8_SIO_SGE) { ir_op = (uint8_t)SM8X_IR_SGE; }
            for (c = 0u; c < 4u; ++c) {
                if ((wmask & (1u << c)) != 0u) {
                    sm8x_ir_opnd_t s0 = dx8_read_src_comp(st, tokens[pos + 1u], c, 0u);
                    sm8x_ir_opnd_t s1 = dx8_read_src_comp(st, tokens[pos + 2u], c, 1u);
                    ir_emit_2(&b, ir_op, st->dst_tmp[c], s0, s1, (uint8_t)sat);
                    dx8_store_dst_comp(st, dst_tok, c, st->dst_tmp[c], sat, shift);
                }
            }
            break;
        }

        case DX8_SIO_MAD:
        case DX8_SIO_CMP:
        case DX8_SIO_CND: {
            uint8_t ir_op = (uint8_t)SM8X_IR_MAD;
            if (opc == DX8_SIO_CMP) { ir_op = (uint8_t)SM8X_IR_CMP; }
            else if (opc == DX8_SIO_CND) { ir_op = (uint8_t)SM8X_IR_CND; }
            for (c = 0u; c < 4u; ++c) {
                if ((wmask & (1u << c)) != 0u) {
                    sm8x_ir_opnd_t s0 = dx8_read_src_comp(st, tokens[pos + 1u], c, 0u);
                    sm8x_ir_opnd_t s1 = dx8_read_src_comp(st, tokens[pos + 2u], c, 1u);
                    sm8x_ir_opnd_t s2 = dx8_read_src_comp(st, tokens[pos + 3u], c, 2u);
                    ir_emit_3(&b, ir_op, st->dst_tmp[c], s0, s1, s2, (uint8_t)sat);
                    dx8_store_dst_comp(st, dst_tok, c, st->dst_tmp[c], sat, shift);
                }
            }
            break;
        }

        case DX8_SIO_LRP:
            for (c = 0u; c < 4u; ++c) {
                if ((wmask & (1u << c)) != 0u) {
                    sm8x_ir_opnd_t s0 = dx8_read_src_comp(st, tokens[pos + 1u], c, 0u);
                    sm8x_ir_opnd_t s1 = dx8_read_src_comp(st, tokens[pos + 2u], c, 1u);
                    sm8x_ir_opnd_t s2 = dx8_read_src_comp(st, tokens[pos + 3u], c, 2u);
                    ir_emit_2(&b, (uint8_t)SM8X_IR_ADD, st->dst_tmp[c],
                              s1, op_neg(s2), 0u);
                    ir_emit_3(&b, (uint8_t)SM8X_IR_MAD, st->dst_tmp[c],
                              s0, op_vreg(st->dst_tmp[c]), s2, (uint8_t)sat);
                    dx8_store_dst_comp(st, dst_tok, c, st->dst_tmp[c], sat, shift);
                }
            }
            break;

        case DX8_SIO_RCP:
        case DX8_SIO_RSQ:
        case DX8_SIO_EXP:
        case DX8_SIO_LOG:
        case DX8_SIO_EXPP:
        case DX8_SIO_LOGP:
        case DX8_SIO_FRC: {
            uint8_t ir_op = (uint8_t)SM8X_IR_RCP;
            sm8x_ir_opnd_t s0;
            if (opc == DX8_SIO_RSQ) { ir_op = (uint8_t)SM8X_IR_RSQ; }
            else if (opc == DX8_SIO_EXP || opc == DX8_SIO_EXPP) { ir_op = (uint8_t)SM8X_IR_EXPP; }
            else if (opc == DX8_SIO_LOG || opc == DX8_SIO_LOGP) { ir_op = (uint8_t)SM8X_IR_LOGP; }
            else if (opc == DX8_SIO_FRC) { ir_op = (uint8_t)SM8X_IR_FRAC; }
            for (c = 0u; c < 4u; ++c) {
                if ((wmask & (1u << c)) != 0u) {
                    s0 = dx8_read_src_comp(st, tokens[pos + 1u], c, 0u);
                    ir_emit_1(&b, ir_op, st->dst_tmp[c], s0, (uint8_t)sat);
                    dx8_store_dst_comp(st, dst_tok, c, st->dst_tmp[c], sat, shift);
                }
            }
            break;
        }

        case DX8_SIO_DP3:
        case DX8_SIO_DP4: {
            uint32_t lanes = (opc == DX8_SIO_DP3) ? 3u : 4u;
            uint16_t va = dx8_load_vec_for_dot(st, tokens[pos + 1u], 0u, lanes);
            uint16_t vb = dx8_load_vec_for_dot(st, tokens[pos + 2u], 1u, lanes);
            ir_emit_2(&b,
                      (opc == DX8_SIO_DP3) ? (uint8_t)SM8X_IR_DP3 : (uint8_t)SM8X_IR_DP4,
                      st->dst_tmp[0],
                      op_vreg_vec(va, DX8_SWZ_IDENT),
                      op_vreg_vec(vb, DX8_SWZ_IDENT),
                      (uint8_t)sat);
            for (c = 0u; c < 4u; ++c) {
                if ((wmask & (1u << c)) != 0u) {
                    dx8_store_dst_comp(st, dst_tok, c, st->dst_tmp[0], sat, shift);
                }
            }
            break;
        }

        case DX8_SIO_M4x4:
        case DX8_SIO_M4x3:
        case DX8_SIO_M3x4:
        case DX8_SIO_M3x3:
        case DX8_SIO_M3x2: {
            uint32_t rows = (opc == DX8_SIO_M4x4 || opc == DX8_SIO_M3x4) ? 4u :
                            ((opc == DX8_SIO_M3x2) ? 2u : 3u);
            uint32_t lanes = (opc == DX8_SIO_M4x4 || opc == DX8_SIO_M4x3) ? 4u : 3u;
            uint16_t va = dx8_load_vec_for_dot(st, tokens[pos + 1u], 0u, lanes);
            uint32_t m_tok = tokens[pos + 2u];
            uint32_t m_base = m_tok & 0x7FFu;
            for (c = 0u; c < rows; ++c) {
                uint32_t row_tok = (m_tok & ~0x7FFu) | ((m_base + c) & 0x7FFu);
                if ((wmask & (1u << c)) != 0u &&
                    dx8_validate_reg(st, row_tok, 0) == 0) {
                    uint16_t vb = dx8_load_vec_for_dot(st, row_tok, 1u, lanes);
                    ir_emit_2(&b,
                              (lanes == 4u) ? (uint8_t)SM8X_IR_DP4 : (uint8_t)SM8X_IR_DP3,
                              st->dst_tmp[c],
                              op_vreg_vec(va, DX8_SWZ_IDENT),
                              op_vreg_vec(vb, DX8_SWZ_IDENT),
                              0u);
                    dx8_store_dst_comp(st, dst_tok, c, st->dst_tmp[c], sat, shift);
                }
            }
            break;
        }

        case DX8_SIO_LIT: {
            sm8x_ir_opnd_t nx = dx8_read_src_comp(st, tokens[pos + 1u], 0u, 0u);
            sm8x_ir_opnd_t ny = dx8_read_src_comp(st, tokens[pos + 1u], 1u, 1u);
            sm8x_ir_opnd_t nw = dx8_read_src_comp(st, tokens[pos + 1u], 3u, 2u);
            if ((wmask & 0x1u) != 0u) {
                ir_emit_1(&b, (uint8_t)SM8X_IR_MOV, st->dst_tmp[0], op_imm(1.0f), 0u);
                dx8_store_dst_comp(st, dst_tok, 0u, st->dst_tmp[0], 0u, 0u);
            }
            if ((wmask & 0x2u) != 0u) {
                ir_emit_2(&b, (uint8_t)SM8X_IR_MAX, st->dst_tmp[1], nx, op_imm(0.0f), 0u);
                dx8_store_dst_comp(st, dst_tok, 1u, st->dst_tmp[1], 0u, 0u);
            }
            if ((wmask & 0x4u) != 0u) {
                ir_emit_2(&b, (uint8_t)SM8X_IR_MAX, st->dst_tmp[2], ny, op_imm(0.0f), 0u);
                ir_emit_1(&b, (uint8_t)SM8X_IR_LOGP, st->dst_tmp[2],
                          op_vreg(st->dst_tmp[2]), 0u);
                ir_emit_2(&b, (uint8_t)SM8X_IR_MUL, st->dst_tmp[2],
                          op_vreg(st->dst_tmp[2]), nw, 0u);
                ir_emit_1(&b, (uint8_t)SM8X_IR_EXPP, st->dst_tmp[2],
                          op_vreg(st->dst_tmp[2]), 0u);
                dx8_store_dst_comp(st, dst_tok, 2u, st->dst_tmp[2], 0u, 0u);
            }
            if ((wmask & 0x8u) != 0u) {
                ir_emit_1(&b, (uint8_t)SM8X_IR_MOV, st->dst_tmp[3], op_imm(1.0f), 0u);
                dx8_store_dst_comp(st, dst_tok, 3u, st->dst_tmp[3], 0u, 0u);
            }
            break;
        }

        case DX8_SIO_DST:
            if ((wmask & 0x1u) != 0u) {
                ir_emit_1(&b, (uint8_t)SM8X_IR_MOV, st->dst_tmp[0], op_imm(1.0f), 0u);
                dx8_store_dst_comp(st, dst_tok, 0u, st->dst_tmp[0], 0u, 0u);
            }
            if ((wmask & 0x2u) != 0u) {
                sm8x_ir_opnd_t a = dx8_read_src_comp(st, tokens[pos + 1u], 1u, 0u);
                sm8x_ir_opnd_t c2 = dx8_read_src_comp(st, tokens[pos + 2u], 1u, 1u);
                ir_emit_2(&b, (uint8_t)SM8X_IR_MUL, st->dst_tmp[1], a, c2, 0u);
                dx8_store_dst_comp(st, dst_tok, 1u, st->dst_tmp[1], 0u, 0u);
            }
            if ((wmask & 0x4u) != 0u) {
                sm8x_ir_opnd_t a = dx8_read_src_comp(st, tokens[pos + 1u], 2u, 0u);
                ir_emit_1(&b, (uint8_t)SM8X_IR_MOV, st->dst_tmp[2], a, 0u);
                dx8_store_dst_comp(st, dst_tok, 2u, st->dst_tmp[2], 0u, 0u);
            }
            if ((wmask & 0x8u) != 0u) {
                sm8x_ir_opnd_t c2 = dx8_read_src_comp(st, tokens[pos + 2u], 3u, 1u);
                ir_emit_1(&b, (uint8_t)SM8X_IR_MOV, st->dst_tmp[3], c2, 0u);
                dx8_store_dst_comp(st, dst_tok, 3u, st->dst_tmp[3], 0u, 0u);
            }
            break;

        case DX8_SIO_TEXCOORD: {
            uint32_t rtype = (dst_tok >> 28) & 0x7u;
            uint32_t dnum = dst_tok & 0x7FFu;
            if (is_ps == 0u) {
                rc = -ENOTSUP;
                goto fail;
            }
            if (minor >= 4u) {
                uint32_t src_tok = tokens[pos + 1u];
                uint32_t stype = (src_tok >> 28) & 0x7u;
                uint32_t snum = src_tok & 0x7FFu;
                if (rtype != DX8_SPR_TEMP || dnum >= 6u ||
                    stype != DX8_SPR_ADDR_OR_TEX || snum >= 6u) {
                    rc = -ENOTSUP;
                    goto fail;
                }
                ir_emit_texcoord(&b, st->r_vreg[dnum], (uint8_t)wmask, (uint8_t)snum);
            } else {
                if (rtype != DX8_SPR_ADDR_OR_TEX || dnum >= 6u) {
                    rc = -ENOTSUP;
                    goto fail;
                }
                ir_emit_texcoord(&b, st->t_vreg[dnum], 0xFu, (uint8_t)dnum);
                st->t_loaded[dnum] = 1u;
            }
            break;
        }

        case DX8_SIO_TEX: {
            uint32_t rtype = (dst_tok >> 28) & 0x7u;
            uint32_t dnum = dst_tok & 0x7FFu;
            if (is_ps == 0u) {
                rc = -ENOTSUP;
                goto fail;
            }
            if (minor >= 4u) {
                uint32_t src_tok = tokens[pos + 1u];
                uint32_t stype = (src_tok >> 28) & 0x7u;
                uint32_t snum = src_tok & 0x7FFu;
                sm8x_ir_opnd_t u;
                sm8x_ir_opnd_t v;
                if (rtype != DX8_SPR_TEMP || dnum >= 6u ||
                    ((stype != DX8_SPR_ADDR_OR_TEX && stype != DX8_SPR_TEMP) ||
                     snum >= 6u)) {
                    rc = -ENOTSUP;
                    goto fail;
                }
                u = dx8_read_src_comp(st, src_tok, 0u, 0u);
                v = dx8_read_src_comp(st, src_tok, 1u, 1u);
                ir_emit_tex(&b, st->r_vreg[dnum], 0xFu, (uint8_t)dnum, u, v);
            } else {
                if (rtype != DX8_SPR_ADDR_OR_TEX || dnum >= 6u) {
                    rc = -ENOTSUP;
                    goto fail;
                }
                dx8_ensure_tex_reg(st, dnum);
                ir_emit_tex(&b, st->t_vreg[dnum], 0xFu, (uint8_t)dnum,
                            op_vreg(st->t_vreg[dnum]),
                            op_vreg((uint16_t)(st->t_vreg[dnum] + 1u)));
            }
            break;
        }

        case DX8_SIO_TEXBEM:
        case DX8_SIO_TEXBEML:
        case DX8_SIO_BEM: {
            uint32_t rtype = (dst_tok >> 28) & 0x7u;
            uint32_t dnum = dst_tok & 0x7FFu;
            uint32_t src_tok = tokens[pos + 1u];
            uint32_t stype = (src_tok >> 28) & 0x7u;
            uint32_t snum = src_tok & 0x7FFu;
            sm8x_ir_opnd_t duv;
            if (is_ps == 0u) {
                rc = -ENOTSUP;
                goto fail;
            }
            if (opc == DX8_SIO_BEM) {
                if (minor < 4u || rtype != DX8_SPR_TEMP || dnum >= 6u) {
                    rc = -ENOTSUP;
                    goto fail;
                }
            } else {
                if (rtype != DX8_SPR_ADDR_OR_TEX || dnum >= 6u ||
                    stype != DX8_SPR_ADDR_OR_TEX || snum >= 6u) {
                    rc = -ENOTSUP;
                    goto fail;
                }
            }
            dx8_ensure_tex_reg(st, dnum);
            duv = dx8_read_src_comp(st, src_tok, 0u, 0u);
            ir_emit_texbem(&b,
                           (opc == DX8_SIO_BEM) ? st->r_vreg[dnum] : st->t_vreg[dnum],
                           0xFu, (uint8_t)dnum,
                           op_vreg(st->t_vreg[dnum]),
                           op_vreg((uint16_t)(st->t_vreg[dnum] + 1u)),
                           duv);
            break;
        }

        case DX8_SIO_TEXKILL: {
            uint32_t rtype = (dst_tok >> 28) & 0x7u;
            uint32_t rnum = dst_tok & 0x7FFu;
            uint16_t base;
            if (is_ps == 0u) {
                rc = -ENOTSUP;
                goto fail;
            }
            if (minor >= 4u) {
                if (rtype == DX8_SPR_TEMP && rnum < 6u) {
                    base = st->r_vreg[rnum];
                } else if (rtype == DX8_SPR_ADDR_OR_TEX && rnum < 6u) {
                    dx8_ensure_tex_reg(st, rnum);
                    base = st->t_vreg[rnum];
                } else {
                    rc = -ENOTSUP;
                    goto fail;
                }
            } else {
                if (rtype != DX8_SPR_ADDR_OR_TEX || rnum >= 6u) {
                    rc = -ENOTSUP;
                    goto fail;
                }
                dx8_ensure_tex_reg(st, rnum);
                base = st->t_vreg[rnum];
            }
            ir_emit_texkill(&b, op_vreg(base),
                            op_vreg((uint16_t)(base + 1u)),
                            op_vreg((uint16_t)(base + 2u)));
            break;
        }

        default:
            rc = -ENOTSUP;
            goto fail;
        }

        pos += nops;
    }

    if (b.err != 0) {
        rc = b.err;
        goto fail;
    }
    if (seen_end == 0) {
        rc = -ENOTSUP;
        goto fail;
    }

    if (is_ps != 0u) {
        uint32_t c;
        for (c = 0u; c < 4u; ++c) {
            ir_emit_attr_st(&b, 0u, (uint8_t)c,
                            op_vreg((uint16_t)(st->r_vreg[0] + c)));
        }
    }

    rc = ir_finalize(&b, sm_arch, out);
fail:
    free(st);
    free(b.prog);
    return rc;
}

int sm8x_compile_d3d_vs_bytecode(const uint32_t *tokens, uint32_t count,
                                 uint8_t sm_arch, nv9x_shader_bin_t *out)
{
    return dx8_compile_common(tokens, count, 0u, sm_arch, out);
}

int sm8x_compile_d3d_ps_bytecode(const uint32_t *tokens, uint32_t count,
                                 uint8_t sm_arch, nv9x_shader_bin_t *out)
{
    return dx8_compile_common(tokens, count, 1u, sm_arch, out);
}

/* =========================================================================
 * 4. Glide 2.x/3.0 Dual-TMU Combine Frontend (TMU1 -> TMU0 -> Color/Alpha)
 * ========================================================================= */

static void glide_emit_factor(ir_builder_t *b, uint16_t dst, uint8_t fact,
                              sm8x_ir_opnd_t local, sm8x_ir_opnd_t local_a,
                              sm8x_ir_opnd_t other_a)
{
    switch (fact) {
    case NV9X_GLIDE_FACT_ZERO:
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, dst, op_imm(0.0f), 0u);
        break;
    case NV9X_GLIDE_FACT_LOCAL:
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, dst, local, 0u);
        break;
    case NV9X_GLIDE_FACT_OTHER_ALPHA:
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, dst, other_a, 0u);
        break;
    case NV9X_GLIDE_FACT_LOCAL_ALPHA:
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, dst, local_a, 0u);
        break;
    case NV9X_GLIDE_FACT_ONE:
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, dst, op_imm(1.0f), 0u);
        break;
    case NV9X_GLIDE_FACT_ONE_MINUS_LOCAL:
        ir_emit_2(b, (uint8_t)SM8X_IR_ADD, dst, op_imm(1.0f), op_neg(local), 1u);
        break;
    case NV9X_GLIDE_FACT_ONE_MINUS_OTHER_ALPHA:
        ir_emit_2(b, (uint8_t)SM8X_IR_ADD, dst, op_imm(1.0f), op_neg(other_a), 1u);
        break;
    case NV9X_GLIDE_FACT_ONE_MINUS_LOCAL_ALPHA:
        ir_emit_2(b, (uint8_t)SM8X_IR_ADD, dst, op_imm(1.0f), op_neg(local_a), 1u);
        break;
    default:
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, dst, op_imm(1.0f), 0u);
        break;
    }
}

static void glide_emit_combine(ir_builder_t *b, uint16_t dst, uint8_t func,
                               uint8_t fact, uint8_t invert,
                               sm8x_ir_opnd_t local, sm8x_ir_opnd_t other,
                               sm8x_ir_opnd_t local_a, sm8x_ir_opnd_t other_a,
                               uint16_t scr0, uint16_t scr1)
{
    glide_emit_factor(b, scr0, fact, local, local_a, other_a);

    switch (func) {
    case NV9X_GLIDE_FUNC_ZERO:
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, dst, op_imm(0.0f), 0u);
        break;
    case NV9X_GLIDE_FUNC_LOCAL:
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, dst, local, 1u);
        break;
    case NV9X_GLIDE_FUNC_OTHER:
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, dst, other, 1u);
        break;
    case NV9X_GLIDE_FUNC_SCALE_OTHER:
        ir_emit_2(b, (uint8_t)SM8X_IR_MUL, dst, other, op_vreg(scr0), 1u);
        break;
    case NV9X_GLIDE_FUNC_SCALE_OTHER_ADD_LOCAL:
        ir_emit_3(b, (uint8_t)SM8X_IR_MAD, dst, other, op_vreg(scr0), local, 1u);
        break;
    case NV9X_GLIDE_FUNC_SCALE_MINUS_LOCAL_ADD_LOCAL:
        ir_emit_3(b, (uint8_t)SM8X_IR_MAD, dst, op_neg(local), op_vreg(scr0), local, 1u);
        break;
    case NV9X_GLIDE_FUNC_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL:
    case NV9X_GLIDE_FUNC_BLEND_LOCAL:
    case NV9X_GLIDE_FUNC_BLEND_OTHER:
        ir_emit_2(b, (uint8_t)SM8X_IR_ADD, scr1, other, op_neg(local), 0u);
        ir_emit_3(b, (uint8_t)SM8X_IR_MAD, dst, op_vreg(scr1), op_vreg(scr0), local, 1u);
        break;
    default:
        ir_emit_1(b, (uint8_t)SM8X_IR_MOV, dst, local, 1u);
        break;
    }

    if (invert != 0u) {
        ir_emit_2(b, (uint8_t)SM8X_IR_ADD, dst, op_imm(1.0f),
                  op_neg(op_vreg(dst)), 1u);
    }
}

static uint16_t glide_pick_src(uint8_t sel, uint16_t iter, uint16_t tex,
                               uint16_t col1, uint16_t cnst)
{
    switch (sel) {
    case NV9X_GLIDE_SRC_ITERATED: return iter;
    case NV9X_GLIDE_SRC_TEXTURE:  return tex;
    case NV9X_GLIDE_SRC_COLOR1:   return col1;
    case NV9X_GLIDE_SRC_CONSTANT: return cnst;
    default:                      return iter;
    }
}

int sm8x_compile_glide_combine(const nv9x_glide_comb_key_t *key, uint8_t sm_arch,
                               nv9x_shader_bin_t *out)
{
    ir_builder_t b;
    uint16_t iter;
    uint16_t col1;
    uint16_t cnst;
    uint16_t tmu_out;
    uint16_t tex0;
    uint16_t tex1;
    uint16_t res;
    uint16_t uv;
    uint16_t scr0;
    uint16_t scr1;
    uint16_t c;
    uint16_t lbase;
    uint16_t obase;
    int rc;

    if (key == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = sm8x_validate_arch(sm_arch);
    if (rc != 0) {
        return rc;
    }

    memset(&b, 0, sizeof(b));
    b.prog = (sm8x_ir_prog_t *)calloc(1u, sizeof(sm8x_ir_prog_t));
    if (b.prog == NULL) {
        return -ENOMEM;
    }
    b.prog->stage = NV9X_SHADER_STAGE_PS;

    iter = ir_alloc_vregs(&b, 4u);
    col1 = ir_alloc_vregs(&b, 4u);
    cnst = ir_alloc_vregs(&b, 4u);
    tmu_out = ir_alloc_vregs(&b, 4u);
    tex0 = ir_alloc_vregs(&b, 4u);
    tex1 = ir_alloc_vregs(&b, 4u);
    res = ir_alloc_vregs(&b, 4u);
    uv = ir_alloc_vregs(&b, 2u);
    scr0 = ir_alloc_vregs(&b, 1u);
    scr1 = ir_alloc_vregs(&b, 1u);

    for (c = 0u; c < 4u; ++c) {
        ir_emit_attr_ld(&b, (uint16_t)(iter + c), 1u, (uint8_t)c);
        ir_emit_attr_ld(&b, (uint16_t)(col1 + c), 2u, (uint8_t)c);
        ir_emit_1(&b, (uint8_t)SM8X_IR_MOV, (uint16_t)(cnst + c),
                  op_cbuf(0u, (uint16_t)(c)), 0u);
        ir_emit_1(&b, (uint8_t)SM8X_IR_MOV, (uint16_t)(tmu_out + c),
                  op_imm(0.0f), 0u);
    }

    /* Upstream TMU1 -> feeds TMU0 'other' (Voodoo2 Dual-TMU). */
    if (key->tmu_count >= 2u && key->tmu1.enabled != 0u) {
        ir_emit_texcoord(&b, uv, 0x3u, 4u);
        ir_emit_tex(&b, tex1, 0xFu, 1u, op_vreg(uv), op_vreg((uint16_t)(uv + 1u)));
        for (c = 0u; c < 4u; ++c) {
            glide_emit_combine(
                &b, (uint16_t)(tmu_out + c),
                (c < 3u) ? key->tmu1.rgb_func : key->tmu1.alpha_func,
                (c < 3u) ? key->tmu1.rgb_factor : key->tmu1.alpha_factor,
                (c < 3u) ? key->tmu1.rgb_invert : key->tmu1.alpha_invert,
                op_vreg((uint16_t)(tex1 + c)), op_imm(0.0f),
                op_vreg((uint16_t)(tex1 + 3u)), op_imm(0.0f),
                scr0, scr1);
        }
    }

    /* Downstream TMU0 -> feeds grColorCombine / grAlphaCombine 'other'. */
    if (key->tmu0.enabled != 0u) {
        ir_emit_texcoord(&b, uv, 0x3u, 3u);
        ir_emit_tex(&b, tex0, 0xFu, 0u, op_vreg(uv), op_vreg((uint16_t)(uv + 1u)));
        for (c = 0u; c < 4u; ++c) {
            glide_emit_combine(
                &b, (uint16_t)(tmu_out + c),
                (c < 3u) ? key->tmu0.rgb_func : key->tmu0.alpha_func,
                (c < 3u) ? key->tmu0.rgb_factor : key->tmu0.alpha_factor,
                (c < 3u) ? key->tmu0.rgb_invert : key->tmu0.alpha_invert,
                op_vreg((uint16_t)(tex0 + c)), op_vreg((uint16_t)(tmu_out + c)),
                op_vreg((uint16_t)(tex0 + 3u)), op_vreg((uint16_t)(tmu_out + 3u)),
                scr0, scr1);
        }
    }

    /* grColorCombine (RGB). */
    lbase = glide_pick_src(key->cc_local, iter, tmu_out, col1, cnst);
    obase = glide_pick_src(key->cc_other, iter, tmu_out, col1, cnst);
    for (c = 0u; c < 3u; ++c) {
        glide_emit_combine(
            &b, (uint16_t)(res + c),
            key->cc_func, key->cc_factor, key->cc_invert,
            op_vreg((uint16_t)(lbase + c)), op_vreg((uint16_t)(obase + c)),
            op_vreg((uint16_t)(lbase + 3u)), op_vreg((uint16_t)(obase + 3u)),
            scr0, scr1);
    }

    /* grAlphaCombine (A). */
    lbase = glide_pick_src(key->ac_local, iter, tmu_out, col1, cnst);
    obase = glide_pick_src(key->ac_other, iter, tmu_out, col1, cnst);
    glide_emit_combine(
        &b, (uint16_t)(res + 3u),
        key->ac_func, key->ac_factor, key->ac_invert,
        op_vreg((uint16_t)(lbase + 3u)), op_vreg((uint16_t)(obase + 3u)),
        op_vreg((uint16_t)(lbase + 3u)), op_vreg((uint16_t)(obase + 3u)),
        scr0, scr1);

    /* Chroma-key discard against c[0][4..6]. */
    if (key->chroma_key_enable != 0u) {
        ir_emit_2(&b, (uint8_t)SM8X_IR_ADD, scr0,
                  op_vreg(res), op_neg(op_cbuf(0u, 4u)), 0u);
        ir_emit_2(&b, (uint8_t)SM8X_IR_ADD, scr1,
                  op_vreg((uint16_t)(res + 1u)), op_neg(op_cbuf(0u, 5u)), 0u);
        ir_emit_texkill(&b, op_vreg(scr0), op_vreg(scr1), op_imm(0.0f));
    }

    if (key->alpha_test_enable != 0u) {
        ir_emit_2(&b, (uint8_t)SM8X_IR_ADD, scr0,
                  op_vreg((uint16_t)(res + 3u)), op_neg(op_cbuf(0u, 7u)), 0u);
        ir_emit_texkill(&b, op_vreg(scr0), op_imm(0.0f), op_imm(0.0f));
    }

    if (key->fog_enable != 0u) {
        ir_emit_attr_ld(&b, scr0, 11u, 0u);
        for (c = 0u; c < 3u; ++c) {
            ir_emit_2(&b, (uint8_t)SM8X_IR_ADD, scr1,
                      op_vreg((uint16_t)(res + c)),
                      op_neg(op_cbuf(0u, (uint16_t)(8u + c))), 0u);
            ir_emit_3(&b, (uint8_t)SM8X_IR_MAD, (uint16_t)(res + c),
                      op_vreg(scr0), op_vreg(scr1),
                      op_cbuf(0u, (uint16_t)(8u + c)), 1u);
        }
    }

    for (c = 0u; c < 4u; ++c) {
        ir_emit_attr_st(&b, 0u, (uint8_t)c, op_vreg((uint16_t)(res + c)));
    }

    rc = ir_finalize(&b, sm_arch, out);
    free(b.prog);
    return rc;
}

/* =========================================================================
 * 5. PowerVR Series 1 (PCX1/PCX2) Shade Frontend
 * ========================================================================= */

int sm8x_compile_pvr_shade(const nv9x_pvr_shade_key_t *key, uint8_t sm_arch,
                           nv9x_shader_bin_t *out)
{
    ir_builder_t b;
    uint16_t col;
    uint16_t tex;
    uint16_t spec;
    uint16_t uv;
    uint16_t s0;
    uint16_t s1;
    uint16_t c;
    int rc;

    if (key == NULL || out == NULL) {
        return -EINVAL;
    }
    rc = sm8x_validate_arch(sm_arch);
    if (rc != 0) {
        return rc;
    }
    if (key->pass_type > NV9X_PVR_PASS_TRANSLUCENT) {
        return -EINVAL;
    }

    memset(&b, 0, sizeof(b));
    b.prog = (sm8x_ir_prog_t *)calloc(1u, sizeof(sm8x_ir_prog_t));
    if (b.prog == NULL) {
        return -ENOMEM;
    }
    b.prog->stage = NV9X_SHADER_STAGE_PS;

    col = ir_alloc_vregs(&b, 4u);
    tex = ir_alloc_vregs(&b, 4u);
    spec = ir_alloc_vregs(&b, 3u);
    uv = ir_alloc_vregs(&b, 2u);
    s0 = ir_alloc_vregs(&b, 1u);
    s1 = ir_alloc_vregs(&b, 1u);

    if (key->full_rgb_gouraud == 0u) {
        /* Authentic PCX2 single-hue intensity-Gouraud: base_rgb * scalar_I. */
        ir_emit_attr_ld(&b, s0, 1u, 0u);
        for (c = 0u; c < 3u; ++c) {
            ir_emit_2(&b, (uint8_t)SM8X_IR_MUL, (uint16_t)(col + c),
                      op_cbuf(0u, (uint16_t)c), op_vreg(s0), 1u);
        }
        ir_emit_attr_ld(&b, (uint16_t)(col + 3u), 1u, 3u);
    } else {
        /* FullRGBGouraud override: per-channel interpolated RGB vertex color. */
        for (c = 0u; c < 4u; ++c) {
            ir_emit_attr_ld(&b, (uint16_t)(col + c), 1u, (uint8_t)c);
        }
    }

    if (key->textured != 0u) {
        ir_emit_texcoord(&b, uv, 0x3u, 3u);
        ir_emit_tex(&b, tex, 0xFu, 0u, op_vreg(uv), op_vreg((uint16_t)(uv + 1u)));
        for (c = 0u; c < 4u; ++c) {
            ir_emit_2(&b, (uint8_t)SM8X_IR_MUL, (uint16_t)(col + c),
                      op_vreg((uint16_t)(col + c)),
                      op_vreg((uint16_t)(tex + c)), 1u);
        }
    }

    if (key->specular_add != 0u) {
        for (c = 0u; c < 3u; ++c) {
            ir_emit_attr_ld(&b, (uint16_t)(spec + c), 2u, (uint8_t)c);
            ir_emit_2(&b, (uint8_t)SM8X_IR_ADD, (uint16_t)(col + c),
                      op_vreg((uint16_t)(col + c)),
                      op_vreg((uint16_t)(spec + c)), 1u);
        }
    }

    if (key->shadow_volume != 0u) {
        for (c = 0u; c < 3u; ++c) {
            ir_emit_2(&b, (uint8_t)SM8X_IR_MUL, (uint16_t)(col + c),
                      op_vreg((uint16_t)(col + c)), op_imm(0.5f), 1u);
        }
    }

    if (key->alpha_invert != 0u) {
        ir_emit_2(&b, (uint8_t)SM8X_IR_ADD, (uint16_t)(col + 3u),
                  op_imm(1.0f), op_neg(op_vreg((uint16_t)(col + 3u))), 1u);
    }

    if (key->pass_type == NV9X_PVR_PASS_PUNCHTHROUGH) {
        /* Discard transparent punch-through texels (alpha < 0.5). */
        ir_emit_2(&b, (uint8_t)SM8X_IR_ADD, s0,
                  op_vreg((uint16_t)(col + 3u)), op_imm(-0.5f), 0u);
        ir_emit_texkill(&b, op_vreg(s0), op_imm(0.0f), op_imm(0.0f));
    } else if (key->pass_type == NV9X_PVR_PASS_OPAQUE) {
        ir_emit_1(&b, (uint8_t)SM8X_IR_MOV, (uint16_t)(col + 3u),
                  op_imm(1.0f), 0u);
    }

    if (key->fog_enable != 0u) {
        ir_emit_attr_ld(&b, s0, 11u, 0u);
        for (c = 0u; c < 3u; ++c) {
            ir_emit_2(&b, (uint8_t)SM8X_IR_ADD, s1,
                      op_vreg((uint16_t)(col + c)),
                      op_neg(op_cbuf(0u, (uint16_t)(4u + c))), 0u);
            ir_emit_3(&b, (uint8_t)SM8X_IR_MAD, (uint16_t)(col + c),
                      op_vreg(s0), op_vreg(s1),
                      op_cbuf(0u, (uint16_t)(4u + c)), 1u);
        }
    }

    for (c = 0u; c < 4u; ++c) {
        ir_emit_attr_st(&b, 0u, (uint8_t)c, op_vreg((uint16_t)(col + c)));
    }

    rc = ir_finalize(&b, sm_arch, out);
    free(b.prog);
    return rc;
}
