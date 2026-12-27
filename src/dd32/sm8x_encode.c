/* SPDX-License-Identifier: MIT */
/*
 * Optimizer (constant folding, algebraic simplification, DCE), bounded
 * linear-scan register allocator (<= 32 GPRs with LDL/STL spill fallback),
 * native 128-bit SM86 (GA102) / SM89 (AD10x) SASS encoder, and 8 MB LRU
 * shader cache.
 *
 * Original MIT implementation documenting public Volta/Ampere/Ada (SM70-SM89)
 * 128-bit instruction and 80-byte SPH v3 architectural bitfields referenced
 * from MIT-licensed Mesa nvc0 / NAK.
 *
 * Zero __uint128_t usage, zero <math.h> / -lm dependency.
 */

#include "sm8x_ir.h"

#include <stdlib.h>
#include <string.h>

/* SM70-SM89 primary opcodes (bits [11:0]). */
#define SM8X_OPC_NOP            0x918u
#define SM8X_OPC_EXIT           0x94Du
#define SM8X_OPC_KILL           0x95Bu
#define SM8X_OPC_MOV_REG        0x202u
#define SM8X_OPC_MOV_IMM        0x802u
#define SM8X_OPC_MOV_CB         0xA02u
#define SM8X_OPC_FADD_REG       0x221u
#define SM8X_OPC_FADD_IMM       0x421u
#define SM8X_OPC_FADD_CB        0x621u
#define SM8X_OPC_FMUL_REG       0x220u
#define SM8X_OPC_FMUL_IMM       0x420u
#define SM8X_OPC_FMUL_CB        0x620u
#define SM8X_OPC_FFMA_REG       0x223u
#define SM8X_OPC_FMNMX_REG      0x209u
#define SM8X_OPC_FMNMX_IMM      0x409u
#define SM8X_OPC_FSETP_REG      0x20Bu
#define SM8X_OPC_FSETP_IMM      0x40Bu
#define SM8X_OPC_SEL_REG        0x207u
#define SM8X_OPC_MUFU_REG       0x308u
#define SM8X_OPC_LDC            0xB82u
#define SM8X_OPC_ALD            0x321u
#define SM8X_OPC_AST            0x322u
#define SM8X_OPC_IPA            0x326u
#define SM8X_OPC_TEX            0xB60u
#define SM8X_OPC_F2I            0x305u
#define SM8X_OPC_I2F            0x306u
#define SM8X_OPC_IMAD_IMM       0x424u
#define SM8X_OPC_BFE_IMM        0x416u
#define SM8X_OPC_LDL            0x980u
#define SM8X_OPC_STL            0x987u

/* MUFU sub-operations (bits [77:74]). */
#define SM8X_MUFU_EX2           0u
#define SM8X_MUFU_LG2           1u
#define SM8X_MUFU_RCP           4u
#define SM8X_MUFU_RSQ           5u

/* FSETP compare ops (bits [78:76]). */
#define SM8X_FCMP_LT            1u
#define SM8X_FCMP_GE            6u
#define SM8X_FCMP_GT            4u

/* Predicate encoding (bits [15:12]). */
#define SM8X_PRED_P0            0u
#define SM8X_PRED_PT            7u

/* Hardware zero register index. */
#define SM8X_REG_RZ             0xFFu

/* Reserved scratch GPRs (total hardware GPRs strictly <= 32). */
#define SM8X_SCR_A              28u
#define SM8X_SCR_B              29u
#define SM8X_SCR_C              30u
#define SM8X_SCR_T              31u
#define SM8X_ADDR_GPR           27u /* dedicated a0.x when uses_rel_addr != 0 */

/* Helper conversions avoiding <math.h>. */
static float sm8x_u32_to_f32(uint32_t u)
{
    float f;
    memcpy(&f, &u, sizeof(f));
    return f;
}

static uint32_t sm8x_f32_to_u32(float f)
{
    uint32_t u;
    memcpy(&u, &f, sizeof(u));
    return u;
}

static int sm8x_f32_is_finite(float f)
{
    uint32_t u = sm8x_f32_to_u32(f);
    return ((u & 0x7F800000u) != 0x7F800000u);
}

static float sm8x_fabsf(float f)
{
    return sm8x_u32_to_f32(sm8x_f32_to_u32(f) & 0x7FFFFFFFu);
}

static float sm8x_clamp01(float f)
{
    if (f < 0.0f) {
        return 0.0f;
    }
    if (f > 1.0f) {
        return 1.0f;
    }
    return f;
}

static float sm8x_inv_sqrtf(float x)
{
    float halfx;
    uint32_t i;
    float y;

    if (x <= 0.0f || !sm8x_f32_is_finite(x)) {
        return 0.0f;
    }
    halfx = 0.5f * x;
    i = sm8x_f32_to_u32(x);
    i = 0x5F3759DFu - (i >> 1);
    y = sm8x_u32_to_f32(i);
    y = y * (1.5f - (halfx * y * y));
    y = y * (1.5f - (halfx * y * y));
    return y;
}

static int sm8x_is_imm_f32(const sm8x_ir_opnd_t *o)
{
    return (o->kind == (uint8_t)SM8X_OP_IMM_F32);
}

static float sm8x_apply_mods(float v, uint8_t flags)
{
    if ((flags & SM8X_MOD_ABS) != 0u) {
        v = sm8x_fabsf(v);
    }
    if ((flags & SM8X_MOD_NEG) != 0u) {
        v = -v;
    }
    return v;
}

static sm8x_ir_opnd_t sm8x_mk_imm_f32(float v)
{
    sm8x_ir_opnd_t o;
    memset(&o, 0, sizeof(o));
    o.kind = (uint8_t)SM8X_OP_IMM_F32;
    o.imm_bits = sm8x_f32_to_u32(v);
    return o;
}

static int sm8x_op_is_vec_src(uint8_t op)
{
    return (op == (uint8_t)SM8X_IR_DP3 || op == (uint8_t)SM8X_IR_DP4);
}

static int sm8x_op_is_vec_dst(uint8_t op)
{
    return (op == (uint8_t)SM8X_IR_TEX ||
            op == (uint8_t)SM8X_IR_TEXCOORD ||
            op == (uint8_t)SM8X_IR_TEXBEM);
}

static int sm8x_op_has_side_effects(uint8_t op)
{
    return (op == (uint8_t)SM8X_IR_ATTR_ST ||
            op == (uint8_t)SM8X_IR_TEXKILL ||
            op == (uint8_t)SM8X_IR_ADDR_SET ||
            op == (uint8_t)SM8X_IR_EXIT);
}

static unsigned sm8x_op_src_count(uint8_t op)
{
    switch (op) {
    case SM8X_IR_NOP:
    case SM8X_IR_ATTR_LD:
    case SM8X_IR_TEXCOORD:
    case SM8X_IR_LDC_REL:
    case SM8X_IR_EXIT:
        return 0u;
    case SM8X_IR_MOV:
    case SM8X_IR_RCP:
    case SM8X_IR_RSQ:
    case SM8X_IR_EXPP:
    case SM8X_IR_LOGP:
    case SM8X_IR_FRAC:
    case SM8X_IR_ADDR_SET:
    case SM8X_IR_ATTR_ST:
    case SM8X_IR_UBYTE4_UNP:
        return 1u;
    case SM8X_IR_ADD:
    case SM8X_IR_MUL:
    case SM8X_IR_DP3:
    case SM8X_IR_DP4:
    case SM8X_IR_MAX:
    case SM8X_IR_MIN:
    case SM8X_IR_SGE:
    case SM8X_IR_SLT:
    case SM8X_IR_TEX:
        return 2u;
    default:
        return 3u;
    }
}

static int sm8x_op_writes_dst(uint8_t op)
{
    return (op != (uint8_t)SM8X_IR_NOP &&
            op != (uint8_t)SM8X_IR_TEXKILL &&
            op != (uint8_t)SM8X_IR_ADDR_SET &&
            op != (uint8_t)SM8X_IR_ATTR_ST &&
            op != (uint8_t)SM8X_IR_EXIT);
}

/* Deterministic constant-folding + algebraic simplification pass. */
static void sm8x_const_fold_pass(sm8x_ir_prog_t *prog)
{
    uint8_t known[SM8X_IR_MAX_VREGS];
    float   vals[SM8X_IR_MAX_VREGS];
    uint32_t i;
    uint32_t s;

    memset(known, 0, sizeof(known));
    memset(vals, 0, sizeof(vals));

    for (i = 0u; i < prog->insn_count; ++i) {
        sm8x_ir_insn_t *ins = &prog->insns[i];
        unsigned scnt = sm8x_op_src_count(ins->op);
        int all_imm = 1;
        float sv[3];

        sv[0] = 0.0f;
        sv[1] = 0.0f;
        sv[2] = 0.0f;

        /* Substitute known scalar constants into sources (not vec bases or packed u32). */
        if (!sm8x_op_is_vec_src(ins->op) &&
            ins->op != (uint8_t)SM8X_IR_UBYTE4_UNP) {
            for (s = 0u; s < scnt; ++s) {
                sm8x_ir_opnd_t *o = &ins->src[s];
                if (o->kind == (uint8_t)SM8X_OP_VREG &&
                    o->index < SM8X_IR_MAX_VREGS && known[o->index] != 0u) {
                    float v = sm8x_apply_mods(vals[o->index], o->flags);
                    *o = sm8x_mk_imm_f32(v);
                }
                if (!sm8x_is_imm_f32(o)) {
                    all_imm = 0;
                } else {
                    sv[s] = sm8x_apply_mods(sm8x_u32_to_f32(o->imm_bits), o->flags);
                }
            }
        } else {
            all_imm = 0;
        }

        /* Invalidate destination(s) before setting new constant status. */
        if (sm8x_op_writes_dst(ins->op)) {
            if (sm8x_op_is_vec_dst(ins->op)) {
                unsigned c;
                for (c = 0u; c < 4u; ++c) {
                    if ((ins->dst_mask & (1u << c)) != 0u &&
                        (uint32_t)ins->dst_vreg + c < SM8X_IR_MAX_VREGS) {
                        known[ins->dst_vreg + c] = 0u;
                    }
                }
            } else if (ins->dst_vreg < SM8X_IR_MAX_VREGS) {
                known[ins->dst_vreg] = 0u;
            }
        }

        if (scnt > 0u && all_imm != 0 && sm8x_op_writes_dst(ins->op) &&
            !sm8x_op_is_vec_dst(ins->op)) {
            int folded = 1;
            float res = 0.0f;

            switch (ins->op) {
            case SM8X_IR_MOV:
                res = sv[0];
                break;
            case SM8X_IR_ADD:
                res = sv[0] + sv[1];
                break;
            case SM8X_IR_MUL:
                res = sv[0] * sv[1];
                break;
            case SM8X_IR_MAD:
                res = sv[0] * sv[1] + sv[2];
                break;
            case SM8X_IR_MAX:
                res = (sv[0] > sv[1]) ? sv[0] : sv[1];
                break;
            case SM8X_IR_MIN:
                res = (sv[0] < sv[1]) ? sv[0] : sv[1];
                break;
            case SM8X_IR_RCP:
                if (sm8x_fabsf(sv[0]) > 0.0f) {
                    res = 1.0f / sv[0];
                } else {
                    folded = 0;
                }
                break;
            case SM8X_IR_RSQ:
                if (sv[0] > 0.0f) {
                    res = sm8x_inv_sqrtf(sv[0]);
                } else {
                    folded = 0;
                }
                break;
            case SM8X_IR_CMP:
                res = (sv[0] >= 0.0f) ? sv[1] : sv[2];
                break;
            case SM8X_IR_CND:
                res = (sv[0] > 0.5f) ? sv[1] : sv[2];
                break;
            case SM8X_IR_SGE:
                res = (sv[0] >= sv[1]) ? 1.0f : 0.0f;
                break;
            case SM8X_IR_SLT:
                res = (sv[0] < sv[1]) ? 1.0f : 0.0f;
                break;
            default:
                folded = 0;
                break;
            }

            if (folded != 0 && sm8x_f32_is_finite(res)) {
                if (ins->sat != 0u) {
                    res = sm8x_clamp01(res);
                }
                ins->op = (uint8_t)SM8X_IR_MOV;
                ins->sat = 0u;
                ins->src[0] = sm8x_mk_imm_f32(res);
                memset(&ins->src[1], 0, sizeof(ins->src[1]));
                memset(&ins->src[2], 0, sizeof(ins->src[2]));
                if (ins->dst_vreg < SM8X_IR_MAX_VREGS) {
                    known[ins->dst_vreg] = 1u;
                    vals[ins->dst_vreg] = res;
                }
                continue;
            }
        }

        /* Simple algebraic identities when one operand is constant. */
        if (ins->op == (uint8_t)SM8X_IR_ADD && ins->sat == 0u) {
            if (sm8x_is_imm_f32(&ins->src[1]) &&
                sm8x_apply_mods(sm8x_u32_to_f32(ins->src[1].imm_bits),
                                ins->src[1].flags) == 0.0f) {
                ins->op = (uint8_t)SM8X_IR_MOV;
                memset(&ins->src[1], 0, sizeof(ins->src[1]));
            } else if (sm8x_is_imm_f32(&ins->src[0]) &&
                       sm8x_apply_mods(sm8x_u32_to_f32(ins->src[0].imm_bits),
                                       ins->src[0].flags) == 0.0f) {
                ins->op = (uint8_t)SM8X_IR_MOV;
                ins->src[0] = ins->src[1];
                memset(&ins->src[1], 0, sizeof(ins->src[1]));
            }
        } else if (ins->op == (uint8_t)SM8X_IR_MUL && ins->sat == 0u) {
            if (sm8x_is_imm_f32(&ins->src[1])) {
                float v = sm8x_apply_mods(sm8x_u32_to_f32(ins->src[1].imm_bits),
                                          ins->src[1].flags);
                if (v == 1.0f) {
                    ins->op = (uint8_t)SM8X_IR_MOV;
                    memset(&ins->src[1], 0, sizeof(ins->src[1]));
                } else if (v == 0.0f) {
                    ins->op = (uint8_t)SM8X_IR_MOV;
                    ins->src[0] = sm8x_mk_imm_f32(0.0f);
                    memset(&ins->src[1], 0, sizeof(ins->src[1]));
                    if (ins->dst_vreg < SM8X_IR_MAX_VREGS) {
                        known[ins->dst_vreg] = 1u;
                        vals[ins->dst_vreg] = 0.0f;
                    }
                }
            } else if (sm8x_is_imm_f32(&ins->src[0])) {
                float v = sm8x_apply_mods(sm8x_u32_to_f32(ins->src[0].imm_bits),
                                          ins->src[0].flags);
                if (v == 1.0f) {
                    ins->op = (uint8_t)SM8X_IR_MOV;
                    ins->src[0] = ins->src[1];
                    memset(&ins->src[1], 0, sizeof(ins->src[1]));
                } else if (v == 0.0f) {
                    ins->op = (uint8_t)SM8X_IR_MOV;
                    ins->src[0] = sm8x_mk_imm_f32(0.0f);
                    memset(&ins->src[1], 0, sizeof(ins->src[1]));
                    if (ins->dst_vreg < SM8X_IR_MAX_VREGS) {
                        known[ins->dst_vreg] = 1u;
                        vals[ins->dst_vreg] = 0.0f;
                    }
                }
            }
        } else if (ins->op == (uint8_t)SM8X_IR_MAD && ins->sat == 0u) {
            if (sm8x_is_imm_f32(&ins->src[2]) &&
                sm8x_apply_mods(sm8x_u32_to_f32(ins->src[2].imm_bits),
                                ins->src[2].flags) == 0.0f) {
                ins->op = (uint8_t)SM8X_IR_MUL;
                memset(&ins->src[2], 0, sizeof(ins->src[2]));
            }
        }
    }
}

/* Mark source virtual register(s) live for backward DCE sweep. */
static void sm8x_mark_src_live(const sm8x_ir_insn_t *ins, uint8_t *live)
{
    unsigned scnt = sm8x_op_src_count(ins->op);
    unsigned s;

    if (sm8x_op_is_vec_src(ins->op)) {
        unsigned lanes = (ins->op == (uint8_t)SM8X_IR_DP3) ? 3u : 4u;
        for (s = 0u; s < 2u; ++s) {
            const sm8x_ir_opnd_t *o = &ins->src[s];
            if (o->kind == (uint8_t)SM8X_OP_VREG) {
                unsigned k;
                for (k = 0u; k < lanes; ++k) {
                    unsigned lane = (unsigned)((o->comp >> (k * 2u)) & 3u);
                    uint32_t vr = (uint32_t)o->index + lane;
                    if (vr < SM8X_IR_MAX_VREGS) {
                        live[vr] = 1u;
                    }
                }
            }
        }
        return;
    }

    for (s = 0u; s < scnt; ++s) {
        const sm8x_ir_opnd_t *o = &ins->src[s];
        if (o->kind == (uint8_t)SM8X_OP_VREG && o->index < SM8X_IR_MAX_VREGS) {
            live[o->index] = 1u;
        }
    }
}

/* Deterministic backward dead-code elimination + compaction. */
static void sm8x_dce_pass(sm8x_ir_prog_t *prog)
{
    uint8_t live[SM8X_IR_MAX_VREGS];
    int32_t i;
    uint32_t w = 0u;
    uint32_t r;

    memset(live, 0, sizeof(live));

    for (i = (int32_t)prog->insn_count - 1; i >= 0; --i) {
        sm8x_ir_insn_t *ins = &prog->insns[i];
        int keep = 0;

        if (ins->op == (uint8_t)SM8X_IR_NOP) {
            continue;
        }
        if (sm8x_op_has_side_effects(ins->op)) {
            keep = 1;
        } else if (sm8x_op_writes_dst(ins->op)) {
            if (sm8x_op_is_vec_dst(ins->op)) {
                unsigned c;
                for (c = 0u; c < 4u; ++c) {
                    if ((ins->dst_mask & (1u << c)) != 0u &&
                        (uint32_t)ins->dst_vreg + c < SM8X_IR_MAX_VREGS &&
                        live[ins->dst_vreg + c] != 0u) {
                        keep = 1;
                    }
                }
                for (c = 0u; c < 4u; ++c) {
                    if ((ins->dst_mask & (1u << c)) != 0u &&
                        (uint32_t)ins->dst_vreg + c < SM8X_IR_MAX_VREGS) {
                        live[ins->dst_vreg + c] = 0u;
                    }
                }
            } else if (ins->dst_vreg < SM8X_IR_MAX_VREGS) {
                if (live[ins->dst_vreg] != 0u) {
                    keep = 1;
                    live[ins->dst_vreg] = 0u;
                }
            }
        }

        if (keep != 0) {
            sm8x_mark_src_live(ins, live);
        } else {
            ins->op = (uint8_t)SM8X_IR_NOP;
        }
    }

    for (r = 0u; r < prog->insn_count; ++r) {
        if (prog->insns[r].op != (uint8_t)SM8X_IR_NOP) {
            if (w != r) {
                prog->insns[w] = prog->insns[r];
            }
            ++w;
        }
    }
    prog->insn_count = (uint16_t)w;
}

void sm8x_ir_optimize(sm8x_ir_prog_t *prog)
{
    unsigned iter;

    if (prog == NULL || prog->insn_count == 0u) {
        return;
    }
    for (iter = 0u; iter < 2u; ++iter) {
        sm8x_const_fold_pass(prog);
        sm8x_dce_pass(prog);
    }
}

/* Linear-scan bounded register allocator (<= 32 GPRs guaranteed). */
typedef struct sm8x_regalloc {
    int16_t  first_def[SM8X_IR_MAX_VREGS];
    int16_t  last_use[SM8X_IR_MAX_VREGS];
    int16_t  phys_gpr[SM8X_IR_MAX_VREGS];   /* 0..27 or -1 if spilled/unused */
    int16_t  spill_slot[SM8X_IR_MAX_VREGS]; /* >= 0 if spilled, else -1 */
    uint32_t pool_size;
    uint32_t max_gpr_used;
    uint32_t spill_count;
    uint32_t local_mem_bytes;
} sm8x_regalloc_t;

static void sm8x_touch_vreg(sm8x_regalloc_t *ra, uint32_t vr, int16_t pos,
                            int is_def)
{
    if (vr >= SM8X_IR_MAX_VREGS) {
        return;
    }
    if (ra->first_def[vr] < 0) {
        ra->first_def[vr] = pos;
    } else if (is_def != 0 && pos < ra->first_def[vr]) {
        ra->first_def[vr] = pos;
    }
    if (pos > ra->last_use[vr]) {
        ra->last_use[vr] = pos;
    }
}

static void sm8x_run_regalloc(const sm8x_ir_prog_t *prog, sm8x_regalloc_t *ra)
{
    uint32_t v;
    uint32_t i;
    int16_t  gpr_end[NV9X_SM8X_ALLOC_GPRS];

    memset(ra, 0, sizeof(*ra));
    ra->pool_size = (prog->uses_rel_addr != 0u) ? 27u : NV9X_SM8X_ALLOC_GPRS;
    ra->max_gpr_used = 1u;

    for (v = 0u; v < SM8X_IR_MAX_VREGS; ++v) {
        ra->first_def[v] = -1;
        ra->last_use[v] = -1;
        ra->phys_gpr[v] = -1;
        ra->spill_slot[v] = -1;
    }
    for (i = 0u; i < NV9X_SM8X_ALLOC_GPRS; ++i) {
        gpr_end[i] = -1;
    }

    for (i = 0u; i < prog->insn_count; ++i) {
        const sm8x_ir_insn_t *ins = &prog->insns[i];
        unsigned scnt = sm8x_op_src_count(ins->op);
        unsigned s;

        if (sm8x_op_is_vec_src(ins->op)) {
            unsigned lanes = (ins->op == (uint8_t)SM8X_IR_DP3) ? 3u : 4u;
            for (s = 0u; s < 2u; ++s) {
                const sm8x_ir_opnd_t *o = &ins->src[s];
                if (o->kind == (uint8_t)SM8X_OP_VREG) {
                    unsigned k;
                    for (k = 0u; k < lanes; ++k) {
                        unsigned lane = (unsigned)((o->comp >> (k * 2u)) & 3u);
                        sm8x_touch_vreg(ra, (uint32_t)o->index + lane,
                                        (int16_t)i, 0);
                    }
                }
            }
        } else {
            for (s = 0u; s < scnt; ++s) {
                if (ins->src[s].kind == (uint8_t)SM8X_OP_VREG) {
                    sm8x_touch_vreg(ra, ins->src[s].index, (int16_t)i, 0);
                }
            }
        }

        if (sm8x_op_writes_dst(ins->op)) {
            if (sm8x_op_is_vec_dst(ins->op)) {
                unsigned c;
                for (c = 0u; c < 4u; ++c) {
                    if ((ins->dst_mask & (1u << c)) != 0u) {
                        sm8x_touch_vreg(ra, (uint32_t)ins->dst_vreg + c,
                                        (int16_t)i, 1);
                    }
                }
            } else {
                sm8x_touch_vreg(ra, ins->dst_vreg, (int16_t)i, 1);
            }
        }
    }

    /* Assign GPRs in instruction-order scan across live intervals. */
    for (i = 0u; i < prog->insn_count; ++i) {
        for (v = 0u; v < prog->next_vreg && v < SM8X_IR_MAX_VREGS; ++v) {
            uint32_t g;
            int found = -1;

            if (ra->first_def[v] != (int16_t)i) {
                continue;
            }
            for (g = 0u; g < ra->pool_size; ++g) {
                if (gpr_end[g] < (int16_t)i) {
                    found = (int)g;
                    break;
                }
            }
            if (found >= 0) {
                ra->phys_gpr[v] = (int16_t)found;
                gpr_end[found] = ra->last_use[v];
                if ((uint32_t)(found + 1) > ra->max_gpr_used) {
                    ra->max_gpr_used = (uint32_t)(found + 1);
                }
            } else {
                ra->spill_slot[v] = (int16_t)ra->spill_count;
                ++ra->spill_count;
            }
        }
    }

    if (ra->spill_count > 0u) {
        uint32_t bytes = ra->spill_count * 4u;
        ra->local_mem_bytes = (bytes + 15u) & ~15u;
    }
}

/* Dynamic 128-bit instruction emission buffer. */
typedef struct sm8x_emit_buf {
    sm8x_insn128_t *insns;
    uint32_t        count;
    uint32_t        cap;
    uint8_t         sm_arch;
    uint8_t         pending_tex_barrier;
    uint8_t         used_scratch;
    uint8_t         pad;
    int             oom;
} sm8x_emit_buf_t;

static void sm8x_emit_raw(sm8x_emit_buf_t *eb, sm8x_insn128_t insn,
                          uint32_t stall, uint32_t yield_hint,
                          uint32_t wrt_db, uint32_t read_db,
                          uint32_t wait_mask)
{
    uint32_t ctrl;

    if (eb->oom != 0) {
        return;
    }
    if (eb->count >= eb->cap) {
        uint32_t new_cap = (eb->cap == 0u) ? 128u : (eb->cap * 2u);
        sm8x_insn128_t *nb = (sm8x_insn128_t *)realloc(
            eb->insns, (size_t)new_cap * sizeof(sm8x_insn128_t));
        if (nb == NULL) {
            eb->oom = 1;
            return;
        }
        eb->insns = nb;
        eb->cap = new_cap;
    }

    /*
     * SM70-SM89 23-bit scheduling control word in bits [127:105]:
     *   [3:0] stall, [4] yield, [7:5] wrt_db, [10:8] read_db, [16:11] wait_mask.
     */
    ctrl = (stall & 0xFu) |
           ((yield_hint & 1u) << 4) |
           ((wrt_db & 0x7u) << 5) |
           ((read_db & 0x7u) << 8) |
           ((wait_mask & 0x3Fu) << 11);
    sm8x_insn_set_bits(&insn, 105u, 23u, (uint64_t)ctrl);
    eb->insns[eb->count] = insn;
    ++eb->count;
}

static void sm8x_emit_alu(sm8x_emit_buf_t *eb, sm8x_insn128_t insn,
                          uint32_t wrt_db)
{
    uint32_t stall = (eb->sm_arch == NV9X_SM_ARCH_AD10X) ? 4u : 2u;
    uint32_t yield_hint = (eb->sm_arch == NV9X_SM_ARCH_AD10X) ? 1u : 0u;
    uint32_t wait_mask = 0u;

    if (wrt_db != 7u) {
        stall = (eb->sm_arch == NV9X_SM_ARCH_AD10X) ? 8u : 6u;
    }
    if (eb->pending_tex_barrier != 0u) {
        wait_mask = 0x01u;
        eb->pending_tex_barrier = 0u;
    }
    sm8x_emit_raw(eb, insn, stall, yield_hint, wrt_db, 7u, wait_mask);
}

static sm8x_insn128_t sm8x_mk_base(uint32_t opc, uint32_t pred)
{
    sm8x_insn128_t insn;
    insn.lo = 0u;
    insn.hi = 0u;
    sm8x_insn_set_bits(&insn, 0u, 12u, (uint64_t)opc);
    sm8x_insn_set_bits(&insn, 12u, 4u, (uint64_t)pred);
    return insn;
}

static void sm8x_emit_ldl(sm8x_emit_buf_t *eb, uint32_t dst_gpr, uint32_t slot)
{
    sm8x_insn128_t insn = sm8x_mk_base(SM8X_OPC_LDL, SM8X_PRED_PT);
    sm8x_insn_set_bits(&insn, 16u, 8u, (uint64_t)dst_gpr);
    sm8x_insn_set_bits(&insn, 24u, 8u, (uint64_t)SM8X_REG_RZ);
    sm8x_insn_set_bits(&insn, 32u, 24u, (uint64_t)(slot * 4u));
    eb->used_scratch = 1u;
    sm8x_emit_alu(eb, insn, 0u);
    eb->pending_tex_barrier = 1u;
}

static void sm8x_emit_stl(sm8x_emit_buf_t *eb, uint32_t slot, uint32_t src_gpr)
{
    sm8x_insn128_t insn = sm8x_mk_base(SM8X_OPC_STL, SM8X_PRED_PT);
    sm8x_insn_set_bits(&insn, 16u, 8u, (uint64_t)SM8X_REG_RZ);
    sm8x_insn_set_bits(&insn, 24u, 8u, (uint64_t)SM8X_REG_RZ);
    sm8x_insn_set_bits(&insn, 32u, 24u, (uint64_t)(slot * 4u));
    sm8x_insn_set_bits(&insn, 64u, 8u, (uint64_t)src_gpr);
    eb->used_scratch = 1u;
    sm8x_emit_alu(eb, insn, 7u);
}

static void sm8x_emit_mov_reg(sm8x_emit_buf_t *eb, uint32_t dst, uint32_t src,
                              uint8_t flags, uint8_t sat)
{
    sm8x_insn128_t insn;
    if (dst == src && flags == 0u && sat == 0u) {
        return;
    }
    if ((flags & (SM8X_MOD_NEG | SM8X_MOD_ABS)) != 0u || sat != 0u) {
        insn = sm8x_mk_base(SM8X_OPC_FADD_REG, SM8X_PRED_PT);
        sm8x_insn_set_bits(&insn, 16u, 8u, (uint64_t)dst);
        sm8x_insn_set_bits(&insn, 24u, 8u, (uint64_t)src);
        sm8x_insn_set_bits(&insn, 32u, 8u, (uint64_t)SM8X_REG_RZ);
        if ((flags & SM8X_MOD_ABS) != 0u) {
            sm8x_insn_set_bits(&insn, 73u, 1u, 1u);
        }
        if ((flags & SM8X_MOD_NEG) != 0u) {
            sm8x_insn_set_bits(&insn, 72u, 1u, 1u);
        }
        if (sat != 0u) {
            sm8x_insn_set_bits(&insn, 77u, 1u, 1u);
        }
    } else {
        insn = sm8x_mk_base(SM8X_OPC_MOV_REG, SM8X_PRED_PT);
        sm8x_insn_set_bits(&insn, 16u, 8u, (uint64_t)dst);
        sm8x_insn_set_bits(&insn, 32u, 8u, (uint64_t)src);
    }
    sm8x_emit_alu(eb, insn, 7u);
}

static void sm8x_emit_mov_imm(sm8x_emit_buf_t *eb, uint32_t dst, uint32_t imm)
{
    sm8x_insn128_t insn = sm8x_mk_base(SM8X_OPC_MOV_IMM, SM8X_PRED_PT);
    sm8x_insn_set_bits(&insn, 16u, 8u, (uint64_t)dst);
    sm8x_insn_set_bits(&insn, 32u, 32u, (uint64_t)imm);
    sm8x_emit_alu(eb, insn, 7u);
}

static void sm8x_emit_mov_cb(sm8x_emit_buf_t *eb, uint32_t dst,
                             uint8_t bank, uint16_t float_off, uint8_t flags)
{
    sm8x_insn128_t insn = sm8x_mk_base(SM8X_OPC_MOV_CB, SM8X_PRED_PT);
    sm8x_insn_set_bits(&insn, 16u, 8u, (uint64_t)dst);
    sm8x_insn_set_bits(&insn, 38u, 16u, (uint64_t)((uint32_t)float_off * 4u));
    sm8x_insn_set_bits(&insn, 54u, 5u, (uint64_t)(bank & 0x1Fu));
    sm8x_emit_alu(eb, insn, 7u);
    if ((flags & (SM8X_MOD_NEG | SM8X_MOD_ABS)) != 0u) {
        sm8x_emit_mov_reg(eb, dst, dst, flags, 0u);
    }
}

static uint32_t sm8x_load_opnd(sm8x_emit_buf_t *eb, const sm8x_regalloc_t *ra,
                               const sm8x_ir_opnd_t *o, uint32_t scratch_gpr,
                               int allow_direct_gpr)
{
    if (o->kind == (uint8_t)SM8X_OP_VREG && o->index < SM8X_IR_MAX_VREGS) {
        if (ra->phys_gpr[o->index] >= 0) {
            uint32_t g = (uint32_t)ra->phys_gpr[o->index];
            if (allow_direct_gpr != 0 &&
                (o->flags & (SM8X_MOD_NEG | SM8X_MOD_ABS)) == 0u) {
                return g;
            }
            eb->used_scratch = 1u;
            sm8x_emit_mov_reg(eb, scratch_gpr, g, o->flags, 0u);
            return scratch_gpr;
        }
        if (ra->spill_slot[o->index] >= 0) {
            sm8x_emit_ldl(eb, scratch_gpr, (uint32_t)ra->spill_slot[o->index]);
            if ((o->flags & (SM8X_MOD_NEG | SM8X_MOD_ABS)) != 0u) {
                sm8x_emit_mov_reg(eb, scratch_gpr, scratch_gpr, o->flags, 0u);
            }
            return scratch_gpr;
        }
    } else if (o->kind == (uint8_t)SM8X_OP_CBUF) {
        eb->used_scratch = 1u;
        sm8x_emit_mov_cb(eb, scratch_gpr, o->bank, o->index, o->flags);
        return scratch_gpr;
    } else if (o->kind == (uint8_t)SM8X_OP_IMM_F32) {
        float v = sm8x_apply_mods(sm8x_u32_to_f32(o->imm_bits), o->flags);
        eb->used_scratch = 1u;
        sm8x_emit_mov_imm(eb, scratch_gpr, sm8x_f32_to_u32(v));
        return scratch_gpr;
    } else if (o->kind == (uint8_t)SM8X_OP_IMM_U32) {
        eb->used_scratch = 1u;
        sm8x_emit_mov_imm(eb, scratch_gpr, o->imm_bits);
        return scratch_gpr;
    }
    return SM8X_REG_RZ;
}

static uint32_t sm8x_dst_gpr(const sm8x_regalloc_t *ra, uint16_t vr,
                             int *out_spill_slot)
{
    if (vr < SM8X_IR_MAX_VREGS && ra->phys_gpr[vr] >= 0) {
        *out_spill_slot = -1;
        return (uint32_t)ra->phys_gpr[vr];
    }
    if (vr < SM8X_IR_MAX_VREGS && ra->spill_slot[vr] >= 0) {
        *out_spill_slot = ra->spill_slot[vr];
        return SM8X_SCR_C;
    }
    *out_spill_slot = -1;
    return SM8X_SCR_C;
}

static void sm8x_store_dst_if_spilled(sm8x_emit_buf_t *eb, int spill_slot,
                                      uint32_t src_gpr)
{
    if (spill_slot >= 0) {
        sm8x_emit_stl(eb, (uint32_t)spill_slot, src_gpr);
    }
}

static void sm8x_emit_mufu(sm8x_emit_buf_t *eb, uint32_t dst, uint32_t src,
                           uint32_t subop, uint8_t sat)
{
    sm8x_insn128_t insn = sm8x_mk_base(SM8X_OPC_MUFU_REG, SM8X_PRED_PT);
    sm8x_insn_set_bits(&insn, 16u, 8u, (uint64_t)dst);
    sm8x_insn_set_bits(&insn, 32u, 8u, (uint64_t)src);
    sm8x_insn_set_bits(&insn, 74u, 4u, (uint64_t)subop);
    sm8x_emit_alu(eb, insn, 0u);
    eb->pending_tex_barrier = 1u;
    if (sat != 0u) {
        /* Real SM86/SM89 MUFU lacks inline SAT; bit 77 belongs to subop[3]. */
        sm8x_emit_mov_reg(eb, dst, dst, 0u, 1u);
    }
}

static void sm8x_emit_fsetp_imm(sm8x_emit_buf_t *eb, uint32_t src_a,
                                float imm_val, uint32_t cmp_op)
{
    sm8x_insn128_t insn = sm8x_mk_base(SM8X_OPC_FSETP_IMM, SM8X_PRED_PT);
    sm8x_insn_set_bits(&insn, 24u, 8u, (uint64_t)src_a);
    sm8x_insn_set_bits(&insn, 32u, 32u, (uint64_t)sm8x_f32_to_u32(imm_val));
    sm8x_insn_set_bits(&insn, 76u, 3u, (uint64_t)cmp_op);
    sm8x_insn_set_bits(&insn, 81u, 3u, (uint64_t)SM8X_PRED_P0);
    sm8x_emit_alu(eb, insn, 7u);
}

static void sm8x_emit_fsetp_reg(sm8x_emit_buf_t *eb, uint32_t src_a,
                                uint32_t src_b, uint32_t cmp_op)
{
    sm8x_insn128_t insn = sm8x_mk_base(SM8X_OPC_FSETP_REG, SM8X_PRED_PT);
    sm8x_insn_set_bits(&insn, 24u, 8u, (uint64_t)src_a);
    sm8x_insn_set_bits(&insn, 32u, 8u, (uint64_t)src_b);
    sm8x_insn_set_bits(&insn, 76u, 3u, (uint64_t)cmp_op);
    sm8x_insn_set_bits(&insn, 81u, 3u, (uint64_t)SM8X_PRED_P0);
    sm8x_emit_alu(eb, insn, 7u);
}

static void sm8x_emit_sel(sm8x_emit_buf_t *eb, uint32_t dst,
                          uint32_t src_t, uint32_t src_f, uint8_t sat)
{
    sm8x_insn128_t insn = sm8x_mk_base(SM8X_OPC_SEL_REG, SM8X_PRED_PT);
    sm8x_insn_set_bits(&insn, 16u, 8u, (uint64_t)dst);
    sm8x_insn_set_bits(&insn, 24u, 8u, (uint64_t)src_t);
    sm8x_insn_set_bits(&insn, 32u, 8u, (uint64_t)src_f);
    sm8x_insn_set_bits(&insn, 87u, 3u, (uint64_t)SM8X_PRED_P0);
    sm8x_emit_alu(eb, insn, 7u);
    if (sat != 0u) {
        sm8x_emit_mov_reg(eb, dst, dst, 0u, 1u);
    }
}

static void sm8x_emit_dot(sm8x_emit_buf_t *eb, const sm8x_regalloc_t *ra,
                          const sm8x_ir_insn_t *ins, unsigned lanes)
{
    int dst_spill = -1;
    uint32_t dst = sm8x_dst_gpr(ra, ins->dst_vreg, &dst_spill);
    unsigned k;

    eb->used_scratch = 1u;
    for (k = 0u; k < lanes; ++k) {
        sm8x_ir_opnd_t oa = ins->src[0];
        sm8x_ir_opnd_t ob = ins->src[1];
        uint32_t ra_g;
        uint32_t rb_g;
        sm8x_insn128_t sass;

        if (oa.kind == (uint8_t)SM8X_OP_VREG || oa.kind == (uint8_t)SM8X_OP_CBUF) {
            unsigned lane = (unsigned)((oa.comp >> (k * 2u)) & 3u);
            oa.index = (uint16_t)(oa.index + lane);
        }
        if (ob.kind == (uint8_t)SM8X_OP_VREG || ob.kind == (uint8_t)SM8X_OP_CBUF) {
            unsigned lane = (unsigned)((ob.comp >> (k * 2u)) & 3u);
            ob.index = (uint16_t)(ob.index + lane);
        }

        ra_g = sm8x_load_opnd(eb, ra, &oa, SM8X_SCR_A, 1);
        rb_g = sm8x_load_opnd(eb, ra, &ob, SM8X_SCR_B, 1);

        if (k == 0u) {
            sass = sm8x_mk_base(SM8X_OPC_FMUL_REG, SM8X_PRED_PT);
            sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)SM8X_SCR_C);
            sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)ra_g);
            sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)rb_g);
        } else {
            sass = sm8x_mk_base(SM8X_OPC_FFMA_REG, SM8X_PRED_PT);
            sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)SM8X_SCR_C);
            sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)ra_g);
            sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)rb_g);
            sm8x_insn_set_bits(&sass, 64u, 8u, (uint64_t)SM8X_SCR_C);
            if (k == (lanes - 1u) && ins->sat != 0u) {
                sm8x_insn_set_bits(&sass, 77u, 1u, 1u);
            }
        }
        sm8x_emit_alu(eb, sass, 7u);
    }

    if (dst != SM8X_SCR_C) {
        sm8x_emit_mov_reg(eb, dst, SM8X_SCR_C, 0u, 0u);
    }
    sm8x_store_dst_if_spilled(eb, dst_spill, SM8X_SCR_C);
}

static void sm8x_emit_ir_insn(sm8x_emit_buf_t *eb, const sm8x_regalloc_t *ra,
                              const sm8x_ir_prog_t *prog,
                              const sm8x_ir_insn_t *ins)
{
    int dst_spill = -1;
    uint32_t dst = sm8x_dst_gpr(ra, ins->dst_vreg, &dst_spill);
    uint32_t ra_g;
    uint32_t rb_g;
    uint32_t rc_g;
    sm8x_insn128_t sass;
    unsigned c;

    switch (ins->op) {
    case SM8X_IR_NOP:
        break;

    case SM8X_IR_MOV:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sm8x_emit_mov_reg(eb, dst, ra_g, 0u, ins->sat);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_ADD:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        rb_g = sm8x_load_opnd(eb, ra, &ins->src[1], SM8X_SCR_B, 1);
        sass = sm8x_mk_base(SM8X_OPC_FADD_REG, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)dst);
        sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)ra_g);
        sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)rb_g);
        if (ins->sat != 0u) {
            sm8x_insn_set_bits(&sass, 77u, 1u, 1u);
        }
        sm8x_emit_alu(eb, sass, 7u);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_MUL:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        rb_g = sm8x_load_opnd(eb, ra, &ins->src[1], SM8X_SCR_B, 1);
        sass = sm8x_mk_base(SM8X_OPC_FMUL_REG, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)dst);
        sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)ra_g);
        sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)rb_g);
        if (ins->sat != 0u) {
            sm8x_insn_set_bits(&sass, 77u, 1u, 1u);
        }
        sm8x_emit_alu(eb, sass, 7u);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_MAD:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        rb_g = sm8x_load_opnd(eb, ra, &ins->src[1], SM8X_SCR_B, 1);
        rc_g = sm8x_load_opnd(eb, ra, &ins->src[2], SM8X_SCR_T, 1);
        sass = sm8x_mk_base(SM8X_OPC_FFMA_REG, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)dst);
        sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)ra_g);
        sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)rb_g);
        sm8x_insn_set_bits(&sass, 64u, 8u, (uint64_t)rc_g);
        if (ins->sat != 0u) {
            sm8x_insn_set_bits(&sass, 77u, 1u, 1u);
        }
        sm8x_emit_alu(eb, sass, 7u);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_DP3:
        sm8x_emit_dot(eb, ra, ins, 3u);
        break;

    case SM8X_IR_DP4:
        sm8x_emit_dot(eb, ra, ins, 4u);
        break;

    case SM8X_IR_RCP:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sm8x_emit_mufu(eb, dst, ra_g, SM8X_MUFU_RCP, ins->sat);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_RSQ:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sm8x_emit_mufu(eb, dst, ra_g, SM8X_MUFU_RSQ, ins->sat);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_EXPP:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sm8x_emit_mufu(eb, dst, ra_g, SM8X_MUFU_EX2, ins->sat);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_LOGP:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sm8x_emit_mufu(eb, dst, ra_g, SM8X_MUFU_LG2, ins->sat);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_FRAC:
        eb->used_scratch = 1u;
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sass = sm8x_mk_base(SM8X_OPC_F2I, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)SM8X_SCR_B);
        sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)ra_g);
        sm8x_insn_set_bits(&sass, 78u, 2u, 2u); /* floor */
        sm8x_emit_alu(eb, sass, 7u);
        sass = sm8x_mk_base(SM8X_OPC_I2F, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)SM8X_SCR_B);
        sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)SM8X_SCR_B);
        sm8x_emit_alu(eb, sass, 7u);
        sass = sm8x_mk_base(SM8X_OPC_FADD_REG, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)dst);
        sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)ra_g);
        sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)SM8X_SCR_B);
        sm8x_insn_set_bits(&sass, 74u, 1u, 1u); /* negate srcB */
        sm8x_emit_alu(eb, sass, 7u);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_MAX:
    case SM8X_IR_MIN:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        rb_g = sm8x_load_opnd(eb, ra, &ins->src[1], SM8X_SCR_B, 1);
        sass = sm8x_mk_base(SM8X_OPC_FMNMX_REG, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)dst);
        sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)ra_g);
        sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)rb_g);
        sm8x_insn_set_bits(&sass, 78u, 1u,
                           (ins->op == (uint8_t)SM8X_IR_MAX) ? 1u : 0u);
        if (ins->sat != 0u) {
            sm8x_insn_set_bits(&sass, 77u, 1u, 1u);
        }
        sm8x_emit_alu(eb, sass, 7u);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_CMP:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sm8x_emit_fsetp_imm(eb, ra_g, 0.0f, SM8X_FCMP_GE);
        rb_g = sm8x_load_opnd(eb, ra, &ins->src[1], SM8X_SCR_A, 1);
        rc_g = sm8x_load_opnd(eb, ra, &ins->src[2], SM8X_SCR_B, 1);
        sm8x_emit_sel(eb, dst, rb_g, rc_g, ins->sat);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_CND:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sm8x_emit_fsetp_imm(eb, ra_g, 0.5f, SM8X_FCMP_GT);
        rb_g = sm8x_load_opnd(eb, ra, &ins->src[1], SM8X_SCR_A, 1);
        rc_g = sm8x_load_opnd(eb, ra, &ins->src[2], SM8X_SCR_B, 1);
        sm8x_emit_sel(eb, dst, rb_g, rc_g, ins->sat);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_SGE:
    case SM8X_IR_SLT:
        eb->used_scratch = 1u;
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        rb_g = sm8x_load_opnd(eb, ra, &ins->src[1], SM8X_SCR_B, 1);
        sm8x_emit_fsetp_reg(eb, ra_g, rb_g,
                            (ins->op == (uint8_t)SM8X_IR_SGE) ?
                                SM8X_FCMP_GE : SM8X_FCMP_LT);
        sm8x_emit_mov_imm(eb, SM8X_SCR_A, sm8x_f32_to_u32(1.0f));
        sm8x_emit_mov_imm(eb, SM8X_SCR_B, sm8x_f32_to_u32(0.0f));
        sm8x_emit_sel(eb, dst, SM8X_SCR_A, SM8X_SCR_B, ins->sat);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_TEX:
    case SM8X_IR_TEXBEM:
        eb->used_scratch = 1u;
        (void)sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 0);
        (void)sm8x_load_opnd(eb, ra, &ins->src[1], SM8X_SCR_B, 0);
        if (ins->op == (uint8_t)SM8X_IR_TEXBEM) {
            rc_g = sm8x_load_opnd(eb, ra, &ins->src[2], SM8X_SCR_T, 1);
            sass = sm8x_mk_base(SM8X_OPC_FADD_REG, SM8X_PRED_PT);
            sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)SM8X_SCR_A);
            sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)SM8X_SCR_A);
            sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)rc_g);
            sm8x_emit_alu(eb, sass, 7u);
            sass = sm8x_mk_base(SM8X_OPC_FADD_REG, SM8X_PRED_PT);
            sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)SM8X_SCR_B);
            sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)SM8X_SCR_B);
            sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)rc_g);
            sm8x_emit_alu(eb, sass, 7u);
        }
        sass = sm8x_mk_base(SM8X_OPC_TEX, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)SM8X_SCR_A);
        sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)SM8X_SCR_A);
        sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)SM8X_SCR_B);
        sm8x_insn_set_bits(&sass, 72u, 4u, (uint64_t)(ins->dst_mask & 0xFu));
        sm8x_insn_set_bits(&sass, 76u, 5u, (uint64_t)(ins->aux & 0x1Fu));
        sm8x_insn_set_bits(&sass, 81u, 1u,
                           (ins->op == (uint8_t)SM8X_IR_TEXBEM) ? 1u : 0u);
        sm8x_emit_alu(eb, sass, 0u);
        eb->pending_tex_barrier = 1u;
        for (c = 0u; c < 4u; ++c) {
            if ((ins->dst_mask & (1u << c)) != 0u) {
                int sp = -1;
                uint32_t src_lane = SM8X_SCR_A + c;
                uint32_t dg = sm8x_dst_gpr(ra, (uint16_t)(ins->dst_vreg + c), &sp);
                if (sp >= 0) {
                    /* Avoid bouncing through SM8X_SCR_C (R30), which holds lane 2. */
                    if (ins->sat != 0u) {
                        sm8x_emit_mov_reg(eb, src_lane, src_lane, 0u, 1u);
                    }
                    sm8x_emit_stl(eb, (uint32_t)sp, src_lane);
                } else {
                    sm8x_emit_mov_reg(eb, dg, src_lane, 0u, ins->sat);
                }
            }
        }
        break;

    case SM8X_IR_TEXCOORD:
        for (c = 0u; c < 4u; ++c) {
            if ((ins->dst_mask & (1u << c)) != 0u) {
                int sp = -1;
                uint32_t dg = sm8x_dst_gpr(ra, (uint16_t)(ins->dst_vreg + c), &sp);
                sass = sm8x_mk_base(SM8X_OPC_IPA, SM8X_PRED_PT);
                sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)dg);
                sm8x_insn_set_bits(&sass, 32u, 10u,
                                   (uint64_t)(((uint32_t)ins->aux * 4u + c) * 4u));
                sm8x_emit_alu(eb, sass, 7u);
                sm8x_store_dst_if_spilled(eb, sp, dg);
            }
        }
        break;

    case SM8X_IR_TEXKILL:
        for (c = 0u; c < 3u; ++c) {
            if (sm8x_is_imm_f32(&ins->src[c]) &&
                sm8x_apply_mods(sm8x_u32_to_f32(ins->src[c].imm_bits),
                                ins->src[c].flags) >= 0.0f) {
                continue;
            }
            ra_g = sm8x_load_opnd(eb, ra, &ins->src[c], SM8X_SCR_A, 1);
            sm8x_emit_fsetp_imm(eb, ra_g, 0.0f, SM8X_FCMP_LT);
            sass = sm8x_mk_base(SM8X_OPC_KILL, SM8X_PRED_P0);
            sm8x_emit_alu(eb, sass, 7u);
        }
        break;

    case SM8X_IR_ADDR_SET:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sass = sm8x_mk_base(SM8X_OPC_F2I, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)SM8X_ADDR_GPR);
        sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)ra_g);
        sm8x_emit_alu(eb, sass, 7u);
        break;

    case SM8X_IR_LDC_REL:
        eb->used_scratch = 1u;
        /* byte_off = a0.x * 16 + imm_off * 4 */
        sass = sm8x_mk_base(SM8X_OPC_IMAD_IMM, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)SM8X_SCR_B);
        sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)SM8X_ADDR_GPR);
        sm8x_insn_set_bits(&sass, 32u, 32u, 16u);
        sm8x_insn_set_bits(&sass, 64u, 8u, (uint64_t)SM8X_REG_RZ);
        sm8x_emit_alu(eb, sass, 7u);
        sass = sm8x_mk_base(SM8X_OPC_LDC, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)dst);
        sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)SM8X_SCR_B);
        sm8x_insn_set_bits(&sass, 38u, 16u, (uint64_t)((uint32_t)ins->imm_off * 4u));
        sm8x_insn_set_bits(&sass, 54u, 5u, (uint64_t)(ins->bank & 0x1Fu));
        sm8x_emit_alu(eb, sass, 0u);
        eb->pending_tex_barrier = 1u;
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_ATTR_LD:
        sass = sm8x_mk_base(
            (prog->stage == NV9X_SHADER_STAGE_PS) ? SM8X_OPC_IPA : SM8X_OPC_ALD,
            SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)dst);
        sm8x_insn_set_bits(&sass, 32u, 10u,
                           (uint64_t)(((uint32_t)ins->aux * 4u + ins->aux_comp) * 4u));
        sm8x_emit_alu(eb, sass, 7u);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_ATTR_ST:
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sass = sm8x_mk_base(SM8X_OPC_AST, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)ra_g);
        sm8x_insn_set_bits(&sass, 32u, 10u,
                           (uint64_t)(((uint32_t)ins->aux * 4u + ins->aux_comp) * 4u));
        sm8x_emit_alu(eb, sass, 7u);
        break;

    case SM8X_IR_UBYTE4_UNP:
        eb->used_scratch = 1u;
        ra_g = sm8x_load_opnd(eb, ra, &ins->src[0], SM8X_SCR_A, 1);
        sass = sm8x_mk_base(SM8X_OPC_BFE_IMM, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)SM8X_SCR_B);
        sm8x_insn_set_bits(&sass, 24u, 8u, (uint64_t)ra_g);
        sm8x_insn_set_bits(&sass, 32u, 16u,
                           (uint64_t)(((uint32_t)(ins->aux & 3u) * 8u) | (8u << 8)));
        sm8x_emit_alu(eb, sass, 7u);
        sass = sm8x_mk_base(SM8X_OPC_I2F, SM8X_PRED_PT);
        sm8x_insn_set_bits(&sass, 16u, 8u, (uint64_t)dst);
        sm8x_insn_set_bits(&sass, 32u, 8u, (uint64_t)SM8X_SCR_B);
        sm8x_emit_alu(eb, sass, 7u);
        sm8x_store_dst_if_spilled(eb, dst_spill, dst);
        break;

    case SM8X_IR_EXIT:
        sass = sm8x_mk_base(SM8X_OPC_EXIT, SM8X_PRED_PT);
        sm8x_emit_raw(eb, sass,
                      (eb->sm_arch == NV9X_SM_ARCH_AD10X) ? 6u : 5u,
                      0u, 7u, 7u,
                      (eb->pending_tex_barrier != 0u) ? 0x01u : 0u);
        eb->pending_tex_barrier = 0u;
        break;

    default:
        break;
    }
}

static void sm8x_write_le32(uint8_t *dst, uint32_t v)
{
    dst[0] = (uint8_t)(v & 0xFFu);
    dst[1] = (uint8_t)((v >> 8) & 0xFFu);
    dst[2] = (uint8_t)((v >> 16) & 0xFFu);
    dst[3] = (uint8_t)((v >> 24) & 0xFFu);
}

int sm8x_ir_encode(const sm8x_ir_prog_t *prog, uint8_t sm_arch,
                   nv9x_shader_bin_t *out)
{
    sm8x_regalloc_t *ra;
    sm8x_emit_buf_t eb;
    uint32_t i;
    uint32_t num_gprs;
    uint32_t total_bytes;
    uint32_t sph_type;
    uint32_t sph_stage;
    uint32_t sph0;
    uint32_t arch_flags;
    uint8_t *buf;

    if (prog == NULL || out == NULL) {
        return -EINVAL;
    }
    if (sm_arch != NV9X_SM_ARCH_GA102 && sm_arch != NV9X_SM_ARCH_AD10X) {
        return -EINVAL;
    }

    memset(out, 0, sizeof(*out));
    ra = (sm8x_regalloc_t *)calloc(1u, sizeof(sm8x_regalloc_t));
    if (ra == NULL) {
        return -ENOMEM;
    }

    sm8x_run_regalloc(prog, ra);

    memset(&eb, 0, sizeof(eb));
    eb.sm_arch = sm_arch;

    for (i = 0u; i < prog->insn_count; ++i) {
        sm8x_emit_ir_insn(&eb, ra, prog, &prog->insns[i]);
    }

    /* Guarantee every emitted shader terminates with unconditional EXIT. */
    if (eb.count == 0u ||
        sm8x_insn_get_bits(&eb.insns[eb.count - 1u], 0u, 12u) != SM8X_OPC_EXIT) {
        sm8x_insn128_t exit_ins = sm8x_mk_base(SM8X_OPC_EXIT, SM8X_PRED_PT);
        sm8x_emit_raw(&eb, exit_ins,
                      (sm_arch == NV9X_SM_ARCH_AD10X) ? 6u : 5u,
                      0u, 7u, 7u,
                      (eb.pending_tex_barrier != 0u) ? 0x01u : 0u);
    }

    if (eb.oom != 0) {
        free(eb.insns);
        free(ra);
        return -ENOMEM;
    }

    num_gprs = ra->max_gpr_used;
    if (eb.used_scratch != 0u) {
        num_gprs = NV9X_SM8X_MAX_GPRS;
    } else if (prog->uses_rel_addr != 0u && num_gprs < (SM8X_ADDR_GPR + 1u)) {
        num_gprs = SM8X_ADDR_GPR + 1u;
    }
    if (num_gprs < 1u) {
        num_gprs = 1u;
    }
    if (num_gprs > NV9X_SM8X_MAX_GPRS) {
        num_gprs = NV9X_SM8X_MAX_GPRS;
    }

    total_bytes = NV9X_SM8X_SPH_BYTES + eb.count * 16u;
    buf = (uint8_t *)calloc(1u, total_bytes);
    if (buf == NULL) {
        free(eb.insns);
        free(ra);
        return -ENOMEM;
    }

    sph_type = (prog->stage == NV9X_SHADER_STAGE_PS) ?
                   NV9X_SPH_TYPE_2 : NV9X_SPH_TYPE_1;
    sph_stage = (prog->stage == NV9X_SHADER_STAGE_PS) ?
                    NV9X_SPH_STAGE_FRAGMENT : NV9X_SPH_STAGE_VERTEX;

    /* SPH v3 word 0: type[4:0], version[9:5]=3, stage[13:10], kills[15]. */
    sph0 = (sph_type & 0x1Fu) |
           ((NV9X_SPH_VERSION_V3 & 0x1Fu) << 5) |
           ((sph_stage & 0xFu) << 10) |
           ((prog->kills_pixels != 0u) ? (1u << 15) : 0u) |
           ((ra->local_mem_bytes > 0u) ? (1u << 26) : 0u);

    arch_flags = (sm_arch == NV9X_SM_ARCH_AD10X) ?
                     NV9X_SM8X_FLAG_ADA_SM89 : NV9X_SM8X_FLAG_AMPERE_SM86;
    if (prog->kills_pixels != 0u) {
        arch_flags |= NV9X_SM8X_FLAG_HAS_TEXKILL;
    }
    if (prog->uses_rel_addr != 0u) {
        arch_flags |= NV9X_SM8X_FLAG_HAS_REL_ADDR;
    }
    if (ra->local_mem_bytes > 0u) {
        arch_flags |= NV9X_SM8X_FLAG_HAS_SPILL;
    }

    sm8x_write_le32(buf + 0u, sph0);
    sm8x_write_le32(buf + 4u, ra->local_mem_bytes & 0x00FFFFFFu);
    sm8x_write_le32(buf + 24u,
                    (prog->stage == NV9X_SHADER_STAGE_PS) ? 0x0Fu : 0x80u);
    sm8x_write_le32(buf + 56u, prog->output_mask);
    sm8x_write_le32(buf + 72u,
                    ((uint32_t)sm_arch & 0xFFu) | ((num_gprs & 0xFFu) << 16));
    sm8x_write_le32(buf + 76u, arch_flags);

    for (i = 0u; i < eb.count; ++i) {
        sm8x_insn_encode_le(&eb.insns[i],
                            buf + NV9X_SM8X_SPH_BYTES + i * 16u);
    }

    out->sm_arch = sm_arch;
    out->stage = prog->stage;
    out->sph_type = (uint8_t)sph_type;
    out->num_gprs = (uint8_t)num_gprs;
    out->kills_pixels = prog->kills_pixels;
    out->uses_rel_addr = prog->uses_rel_addr;
    out->num_outputs = prog->num_outputs;
    out->num_textures = prog->num_textures;
    out->local_mem_bytes = ra->local_mem_bytes;
    out->arch_flags = arch_flags;
    out->insn_count = eb.count;
    out->size_bytes = total_bytes;
    out->bytes = buf;

    free(eb.insns);
    free(ra);
    return 0;
}

void sm8x_bin_free(nv9x_shader_bin_t *bin)
{
    if (bin == NULL) {
        return;
    }
    if (bin->bytes != NULL) {
        free((void *)bin->bytes);
    }
    memset(bin, 0, sizeof(*bin));
}

/* FNV-1a 64-bit hash helper for shader cache keys. */
uint64_t sm8x_hash_bytes(const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    uint64_t h = ((uint64_t)0xCBF29CE4u << 32) | (uint64_t)0x84222325u;
    uint64_t prime = ((uint64_t)0x00000100u << 32) | (uint64_t)0x000001B3u;
    size_t i;

    if (p == NULL) {
        return 0u;
    }
    for (i = 0u; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= prime;
    }
    return h;
}

/* 8 MB LRU shader cache implementation. */
static uint32_t sm8x_bucket_idx(uint64_t key_hash)
{
    return (uint32_t)((key_hash ^ (key_hash >> 32)) &
                      (NV9X_SHADER_CACHE_BUCKETS - 1u));
}

static void sm8x_lru_unlink(nv9x_shader_cache_t *c, sm8x_cache_entry_t *e)
{
    if (e->lru_prev != NULL) {
        e->lru_prev->lru_next = e->lru_next;
    } else if (c->lru_head == e) {
        c->lru_head = e->lru_next;
    }
    if (e->lru_next != NULL) {
        e->lru_next->lru_prev = e->lru_prev;
    } else if (c->lru_tail == e) {
        c->lru_tail = e->lru_prev;
    }
    e->lru_prev = NULL;
    e->lru_next = NULL;
}

static void sm8x_lru_push_front(nv9x_shader_cache_t *c, sm8x_cache_entry_t *e)
{
    e->lru_prev = NULL;
    e->lru_next = c->lru_head;
    if (c->lru_head != NULL) {
        c->lru_head->lru_prev = e;
    } else {
        c->lru_tail = e;
    }
    c->lru_head = e;
}

static void sm8x_evict_tail(nv9x_shader_cache_t *c)
{
    sm8x_cache_entry_t *victim = c->lru_tail;
    uint32_t b;
    sm8x_cache_entry_t **pp;

    if (victim == NULL) {
        return;
    }
    sm8x_lru_unlink(c, victim);

    b = sm8x_bucket_idx(victim->key_hash);
    pp = &c->buckets[b];
    while (*pp != NULL) {
        if (*pp == victim) {
            *pp = victim->hash_next;
            break;
        }
        pp = &(*pp)->hash_next;
    }

    if (c->used_bytes >= victim->bin.size_bytes) {
        c->used_bytes -= victim->bin.size_bytes;
    } else {
        c->used_bytes = 0u;
    }
    if (c->entry_count > 0u) {
        --c->entry_count;
    }
    ++c->evictions;

    sm8x_bin_free(&victim->bin);
    free(victim);
}

int sm8x_cache_init(nv9x_shader_cache_t *c, uint32_t max_bytes)
{
    if (c == NULL) {
        return -EINVAL;
    }
    memset(c, 0, sizeof(*c));
    c->max_bytes = (max_bytes == 0u) ? NV9X_SHADER_CACHE_MAX_BYTES : max_bytes;
    c->initialized = 1u;
    return 0;
}

void sm8x_cache_destroy(nv9x_shader_cache_t *c)
{
    sm8x_cache_entry_t *e;
    sm8x_cache_entry_t *next;

    if (c == NULL) {
        return;
    }
    e = c->lru_head;
    while (e != NULL) {
        next = e->lru_next;
        sm8x_bin_free(&e->bin);
        free(e);
        e = next;
    }
    memset(c, 0, sizeof(*c));
}

const nv9x_shader_bin_t *sm8x_cache_lookup_or_insert(
    nv9x_shader_cache_t *c, uint64_t key_hash,
    const nv9x_shader_bin_t *compiled)
{
    uint32_t b;
    sm8x_cache_entry_t *e;
    sm8x_cache_entry_t *ne;
    uint8_t *payload;

    if (c == NULL || c->initialized == 0u || c->max_bytes == 0u) {
        return NULL;
    }

    b = sm8x_bucket_idx(key_hash);
    e = c->buckets[b];
    while (e != NULL) {
        if (e->key_hash == key_hash) {
            if (c->lru_head != e) {
                sm8x_lru_unlink(c, e);
                sm8x_lru_push_front(c, e);
            }
            ++c->hits;
            return &e->bin;
        }
        e = e->hash_next;
    }

    ++c->misses;
    if (compiled == NULL || compiled->bytes == NULL ||
        compiled->size_bytes == 0u) {
        return NULL;
    }
    if (compiled->size_bytes > c->max_bytes) {
        return NULL;
    }

    /* Allocate new entry + deep copy before evicting to stay atomic on OOM. */
    ne = (sm8x_cache_entry_t *)calloc(1u, sizeof(*ne));
    if (ne == NULL) {
        return NULL;
    }
    payload = (uint8_t *)malloc(compiled->size_bytes);
    if (payload == NULL) {
        free(ne);
        return NULL;
    }
    memcpy(payload, compiled->bytes, compiled->size_bytes);

    ne->key_hash = key_hash;
    ne->bin = *compiled;
    ne->bin.bytes = payload;

    while (c->used_bytes > (c->max_bytes - compiled->size_bytes) &&
           c->lru_tail != NULL) {
        sm8x_evict_tail(c);
    }

    ne->hash_next = c->buckets[b];
    c->buckets[b] = ne;
    sm8x_lru_push_front(c, ne);
    c->used_bytes += compiled->size_bytes;
    ++c->entry_count;
    return &ne->bin;
}
