/* SPDX-License-Identifier: MIT */
#ifndef NV9X_SM8X_IR_H
#define NV9X_SM8X_IR_H

/*
 * Zero-dependency SSA-free IR, optimizer, native 128-bit SM86 (GA102) /
 * SM89 (AD10x) SASS encoder, and 8 MB LRU shader cache.
 *
 * Original MIT implementation referencing public architectural bitfield
 * documentation from MIT-licensed Mesa nvc0 / NAK (Volta/Ampere/Ada
 * SM70-SM89 128-bit instruction encoding and 80-byte SPH v3 header).
 *
 * Portability contract (Pre-flight Ruling #6):
 *   - ZERO __uint128_t usage anywhere; 128-bit words use sm8x_insn128_t.
 *   - Compiles cleanly under 64-bit GCC (-std=c11 -Wall -Wextra -Werror),
 *     32-bit i686-w64-mingw32-gcc (-std=c11 -Wall -Wextra -Werror), and
 *     32-bit Open Watcom wcc386 (-3s -s -zl -wx).
 *   - Zero <math.h> / -lm dependency and zero WineD3D dependency.
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>

#include "nv9x_abi.h"
#include "nv9x_pci_ids.h"

#ifndef EINVAL
#define EINVAL  22
#endif
#ifndef ENOMEM
#define ENOMEM  12
#endif
#ifndef ENOTSUP
#define ENOTSUP 95
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Architectural constants matching NVIDIA SPH v3 (Volta/Ampere/Ada). */
#define NV9X_SM8X_SPH_BYTES             80u
#define NV9X_SM8X_SPH_DWORDS            20u
#define NV9X_SPH_TYPE_1                 1u /* VTG (Vertex/Tess/Geometry) */
#define NV9X_SPH_TYPE_2                 2u /* PS/FS (Fragment/Pixel) */
#define NV9X_SPH_VERSION_V3             3u
#define NV9X_SPH_STAGE_VERTEX           1u
#define NV9X_SPH_STAGE_FRAGMENT         5u

#define NV9X_SHADER_STAGE_VS            0u
#define NV9X_SHADER_STAGE_PS            1u

#define NV9X_SM8X_MAX_GPRS              32u
#define NV9X_SM8X_ALLOC_GPRS            28u /* R0..R27 allocatable; R28..R31 scratch */
#define NV9X_SM8X_SCRATCH_BASE          28u

/*
 * SPH word 19 architectural / feature metadata flags (bytes [79:76]).
 * Word 18 (bytes [75:72]) stores sm_arch (0x86/0x89) in [7:0] and num_gprs
 * (1..32) in [23:16], matching Milestone 2's src/vxd/dos_3d_blit.c layout.
 */
#define NV9X_SM8X_FLAG_AMPERE_SM86      (1u << 0)
#define NV9X_SM8X_FLAG_ADA_SM89         (1u << 1)
#define NV9X_SM8X_FLAG_HAS_TEXKILL      (1u << 2)
#define NV9X_SM8X_FLAG_HAS_REL_ADDR     (1u << 3)
#define NV9X_SM8X_FLAG_HAS_SPILL        (1u << 4)

/* 8 MB default compiled-shader LRU cache limit and hash bucket count. */
#define NV9X_SHADER_CACHE_MAX_BYTES     (8u * 1024u * 1024u)
#define NV9X_SHADER_CACHE_BUCKETS       1024u

/* Fixed-function T&L limits matching Direct3D 8.1 hardware caps. */
#define NV9X_FF_MAX_LIGHTS              8u
#define NV9X_FF_MAX_CLIP_PLANES         6u
#define NV9X_FF_MAX_TSS_STAGES          8u
#define NV9X_FF_MAX_BONES               4u
#define NV9X_FF_MAX_PALETTE             256u

#define NV9X_FF_FVF_XYZB5               0x000Eu /* D3DFVF_XYZB5 */
#define NV9X_FF_FVF_NORMAL              0x0010u /* D3DFVF_NORMAL */
#define NV9X_FF_FVF_DIFFUSE             0x0040u /* D3DFVF_DIFFUSE */
#define NV9X_FF_FVF_SPECULAR            0x0080u /* D3DFVF_SPECULAR */
#define NV9X_FF_FVF_LASTBETA_UB4        0x1000u /* D3DFVF_LASTBETA_UBYTE4 */

#define NV9X_FF_TEXGEN_NONE             0u
#define NV9X_FF_TEXGEN_SPHEREMAP        1u
#define NV9X_FF_TEXGEN_CAM_NORM         2u
#define NV9X_FF_TEXGEN_CAM_POS          3u
#define NV9X_FF_TEXGEN_CAM_REFL         4u

#define NV9X_FF_LIGHT_DIR               0u /* default when zero-initialized */
#define NV9X_FF_LIGHT_POINT             1u
#define NV9X_FF_LIGHT_SPOT              2u
#define NV9X_FF_LIGHT_DIRECTIONAL       3u

#define NV9X_FF_FOG_NONE                0u
#define NV9X_FF_FOG_LINEAR              1u
#define NV9X_FF_FOG_EXP                 2u
#define NV9X_FF_FOG_EXP2                3u

/* Direct3D D3DTOP_* subset for fixed-function 8-stage TSS combiners. */
#define NV9X_FF_TOP_DISABLE             1u
#define NV9X_FF_TOP_SELECTARG1          2u
#define NV9X_FF_TOP_SELECTARG2          3u
#define NV9X_FF_TOP_MODULATE            4u
#define NV9X_FF_TOP_MODULATE2X          5u
#define NV9X_FF_TOP_MODULATE4X          6u
#define NV9X_FF_TOP_ADD                 7u
#define NV9X_FF_TOP_ADDSIGNED           8u
#define NV9X_FF_TOP_SUBTRACT            10u
#define NV9X_FF_TOP_LERP                26u

/* Direct3D D3DTA_* subset. */
#define NV9X_FF_TA_DIFFUSE              0u
#define NV9X_FF_TA_CURRENT              1u
#define NV9X_FF_TA_TEXTURE              2u
#define NV9X_FF_TA_TFACTOR              3u
#define NV9X_FF_TA_SPECULAR             4u
#define NV9X_FF_TA_TEMP                 5u
#define NV9X_FF_TA_COMPLEMENT           0x10u
#define NV9X_FF_TA_ALPHAREPLICATE       0x20u

/* Glide 2.x/3.0 combine functions, factors, and source selectors. */
#define NV9X_GLIDE_FUNC_ZERO                            0u
#define NV9X_GLIDE_FUNC_LOCAL                           1u
#define NV9X_GLIDE_FUNC_OTHER                           2u
#define NV9X_GLIDE_FUNC_SCALE_OTHER                     3u
#define NV9X_GLIDE_FUNC_SCALE_OTHER_ADD_LOCAL           4u
#define NV9X_GLIDE_FUNC_SCALE_MINUS_LOCAL_ADD_LOCAL     5u
#define NV9X_GLIDE_FUNC_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL 6u
#define NV9X_GLIDE_FUNC_BLEND_LOCAL                     7u
#define NV9X_GLIDE_FUNC_BLEND_OTHER                     8u

#define NV9X_GLIDE_FACT_ZERO                            0u
#define NV9X_GLIDE_FACT_LOCAL                           1u
#define NV9X_GLIDE_FACT_OTHER_ALPHA                     2u
#define NV9X_GLIDE_FACT_LOCAL_ALPHA                     3u
#define NV9X_GLIDE_FACT_ONE                             4u
#define NV9X_GLIDE_FACT_ONE_MINUS_LOCAL                 5u
#define NV9X_GLIDE_FACT_ONE_MINUS_OTHER_ALPHA           6u
#define NV9X_GLIDE_FACT_ONE_MINUS_LOCAL_ALPHA           7u

#define NV9X_GLIDE_SRC_ITERATED                         0u
#define NV9X_GLIDE_SRC_TEXTURE                          1u
#define NV9X_GLIDE_SRC_COLOR1                           2u
#define NV9X_GLIDE_SRC_CONSTANT                         3u

/* PowerVR Series 1 (PCX1/PCX2) pass types. */
#define NV9X_PVR_PASS_OPAQUE            0u
#define NV9X_PVR_PASS_PUNCHTHROUGH      1u
#define NV9X_PVR_PASS_TRANSLUCENT       2u

/*
 * Portable 128-bit SM86/SM89 SASS instruction word (no __uint128_t).
 *
 * SM70-SM89 architectural bit layout (MIT Mesa NAK reference):
 *   [11:0]    12-bit primary opcode (with operand-class bits in [11:9]):
 *               0x94D = EXIT  (PT EXIT => low 16 bits 0x794D)
 *               0x918 = NOP   (PT NOP  => low 16 bits 0x7918)
 *               0x95B = KILL  (fragment discard)
 *               0x202/0x802/0xA02 = MOV (reg / imm32 / cbuf)
 *               0x221/0x421/0x621 = FADD (reg / imm32 / cbuf)
 *               0x220/0x420/0x620 = FMUL (reg / imm32 / cbuf)
 *               0x223/0x423/0x623 = FFMA (reg / imm32 / cbuf)
 *               0x209/0x409/0x609 = FMNMX (bit 78 selects max=1 / min=0)
 *               0x20B/0x40B/0x60B = FSETP (compare predicate output)
 *               0x207/0x407/0x607 = SEL (predicated select)
 *               0x308             = MUFU (RCP/RSQ/EX2/LG2 subop in [77:74])
 *               0xB82             = LDC (indexed cbuf load via reg a0.x)
 *               0x321/0x322       = ALD / AST (attribute load / store)
 *               0x326             = IPA (PS attribute interpolate)
 *               0xB60             = TEX (texture sample into R28..R31)
 *               0x305/0x306       = F2I / I2F
 *               0x210/0x410       = IADD3
 *               0x216/0x416       = BFE (UBYTE4 unpack)
 *               0x980/0x987       = LDL / STL (local-memory spill load/store)
 *   [15:12]   Guard predicate ([14:12] pred reg, 7=PT; [15] negate)
 *   [23:16]   Destination register Rd (0..31, 0xFF=RZ)
 *   [31:24]   Source A register Ra (0..31, 0xFF=RZ)
 *   [63:32]   Source B (reg, 32-bit imm, or cbuf slot [58:54] + off [53:38])
 *   [71:64]   Source C register Rc (FFMA/SEL, 0xFF=RZ)
 *   [89:72]   Opcode modifiers (neg/abs/sat, MUFU subop, FSETP cmp, TEX stage)
 *   [104:90]  Extended modifiers / SM89 dual-issue hint
 *   [127:105] 23-bit scheduling control word:
 *               [108:105] stall cycles (0..15)
 *               [109]     yield hint
 *               [112:110] wrt_db (write scoreboard barrier 0..5, 7=none)
 *               [115:113] read_db (read scoreboard barrier 0..5, 7=none)
 *               [121:116] wait_mask (6-bit barrier wait mask)
 *               [125:122] reuse flags
 *               [127:126] reserved (0)
 */
typedef struct sm8x_insn128 {
    uint64_t lo; /* bits [63:0] */
    uint64_t hi; /* bits [127:64] */
} sm8x_insn128_t;

NV9X_STATIC_ASSERT(sizeof(sm8x_insn128_t) == 16u, "sm8x_insn128_t must be 16 bytes");

NV9X_INLINE uint64_t sm8x_u64_mask(unsigned width)
{
    if (width == 0u) {
        return 0u;
    }
    if (width >= 64u) {
        return ~((uint64_t)0u);
    }
    return (((uint64_t)1u) << width) - 1u;
}

NV9X_INLINE void sm8x_insn_set_bits(sm8x_insn128_t *insn, unsigned lo_bit,
                                    unsigned width, uint64_t val)
{
    uint64_t mask;
    unsigned lo_width;
    unsigned hi_width;
    uint64_t hi_mask;

    if (insn == NULL || width == 0u || lo_bit >= 128u) {
        return;
    }
    if (width > (128u - lo_bit)) {
        width = 128u - lo_bit;
    }
    if (lo_bit < 64u) {
        lo_width = 64u - lo_bit;
        if (lo_width > width) {
            lo_width = width;
        }
        mask = sm8x_u64_mask(lo_width);
        insn->lo &= ~(mask << lo_bit);
        insn->lo |= (val & mask) << lo_bit;
        if (width > lo_width) {
            hi_width = width - lo_width;
            hi_mask = sm8x_u64_mask(hi_width);
            insn->hi &= ~hi_mask;
            insn->hi |= (val >> lo_width) & hi_mask;
        }
    } else {
        unsigned hi_shift = lo_bit - 64u;
        mask = sm8x_u64_mask(width);
        insn->hi &= ~(mask << hi_shift);
        insn->hi |= (val & mask) << hi_shift;
    }
}

NV9X_INLINE uint64_t sm8x_insn_get_bits(const sm8x_insn128_t *insn,
                                        unsigned lo_bit, unsigned width)
{
    uint64_t out = 0u;
    unsigned lo_width;
    unsigned hi_width;

    if (insn == NULL || width == 0u || lo_bit >= 128u) {
        return 0u;
    }
    if (width > (128u - lo_bit)) {
        width = 128u - lo_bit;
    }
    if (lo_bit < 64u) {
        lo_width = 64u - lo_bit;
        if (lo_width > width) {
            lo_width = width;
        }
        out = (insn->lo >> lo_bit) & sm8x_u64_mask(lo_width);
        if (width > lo_width) {
            hi_width = width - lo_width;
            out |= (insn->hi & sm8x_u64_mask(hi_width)) << lo_width;
        }
    } else {
        out = (insn->hi >> (lo_bit - 64u)) & sm8x_u64_mask(width);
    }
    return out;
}

NV9X_INLINE void sm8x_insn_encode_le(const sm8x_insn128_t *insn, uint8_t out[16])
{
    unsigned i;

    for (i = 0u; i < 8u; ++i) {
        out[i] = (uint8_t)((insn->lo >> (i * 8u)) & 0xFFu);
        out[8u + i] = (uint8_t)((insn->hi >> (i * 8u)) & 0xFFu);
    }
}

/* Public shader binary produced by sm8x_compile_* (free via sm8x_bin_free). */
typedef struct nv9x_shader_bin {
    uint8_t        sm_arch;         /* NV9X_SM_ARCH_GA102 (0x86) or AD10X (0x89) */
    uint8_t        stage;           /* NV9X_SHADER_STAGE_VS / PS */
    uint8_t        sph_type;        /* NV9X_SPH_TYPE_1 / NV9X_SPH_TYPE_2 */
    uint8_t        num_gprs;        /* 1..32 hardware GPRs */
    uint8_t        kills_pixels;    /* 1 if TEXKILL / alpha-test / chroma-key */
    uint8_t        uses_rel_addr;   /* 1 if a0.x indexed cbuf load emitted */
    uint8_t        num_outputs;     /* distinct output attribute vectors */
    uint8_t        num_textures;    /* distinct texture stages sampled */
    uint32_t       local_mem_bytes; /* per-thread spill memory (16-byte aligned) */
    uint32_t       arch_flags;      /* mirrors SPH word 19 */
    uint32_t       insn_count;      /* count of 128-bit SASS instructions */
    uint32_t       size_bytes;      /* 80 + insn_count * 16 */
    const uint8_t *bytes;           /* owned by caller or cache entry */
} nv9x_shader_bin_t;

/* Fixed-function T&L + 8-stage TSS key. */
typedef struct nv9x_d3d_tss_stage_key {
    uint8_t color_op;
    uint8_t color_arg1;
    uint8_t color_arg2;
    uint8_t alpha_op;
    uint8_t alpha_arg1;
    uint8_t alpha_arg2;
    uint8_t texcoord_idx;
    uint8_t texgen_mode;
} nv9x_d3d_tss_stage_key_t;

typedef struct nv9x_d3d_ff_key {
    uint32_t                 fvf;
    uint8_t                  stage;             /* NV9X_SHADER_STAGE_VS or PS */
    uint8_t                  num_bones;         /* 0..4 */
    uint8_t                  indexed_skinning;  /* 0 or 1 (256-matrix palette) */
    uint8_t                  num_active_lights; /* 0..8 */
    uint8_t                  light_types[NV9X_FF_MAX_LIGHTS];
    uint8_t                  lighting_enable;
    uint8_t                  specular_enable;
    uint8_t                  local_viewer;
    uint8_t                  normalize_normals;
    uint8_t                  fog_mode;
    uint8_t                  clip_plane_mask;   /* bits [5:0] for 6 clip planes */
    uint8_t                  alpha_test_enable;
    uint8_t                  num_tss_stages;    /* 0..8 */
    nv9x_d3d_tss_stage_key_t tss[NV9X_FF_MAX_TSS_STAGES];
} nv9x_d3d_ff_key_t;

/* Glide Dual-TMU combine key. */
typedef struct nv9x_glide_tmu_key {
    uint8_t enabled;
    uint8_t rgb_func;
    uint8_t rgb_factor;
    uint8_t alpha_func;
    uint8_t alpha_factor;
    uint8_t rgb_invert;
    uint8_t alpha_invert;
    uint8_t detail_mode;
} nv9x_glide_tmu_key_t;

typedef struct nv9x_glide_comb_key {
    uint8_t              tmu_count; /* 1 (Voodoo1) or 2 (Voodoo2 Dual-TMU) */
    uint8_t              fog_enable;
    uint8_t              chroma_key_enable;
    uint8_t              alpha_test_enable;
    nv9x_glide_tmu_key_t tmu1;      /* upstream TMU1 -> feeds TMU0 'other' */
    nv9x_glide_tmu_key_t tmu0;      /* downstream TMU0 -> feeds CC/AC 'other' */
    uint8_t              cc_func;
    uint8_t              cc_factor;
    uint8_t              cc_local;
    uint8_t              cc_other;
    uint8_t              cc_invert;
    uint8_t              ac_func;
    uint8_t              ac_factor;
    uint8_t              ac_local;
    uint8_t              ac_other;
    uint8_t              ac_invert;
} nv9x_glide_comb_key_t;

/* PowerVR Series 1 (PCX1/PCX2) shading key. */
typedef struct nv9x_pvr_shade_key {
    uint8_t full_rgb_gouraud; /* 0 = PCX2 intensity-Gouraud, 1 = FullRGBGouraud */
    uint8_t textured;
    uint8_t pass_type;        /* NV9X_PVR_PASS_* */
    uint8_t specular_add;
    uint8_t fog_enable;
    uint8_t alpha_invert;
    uint8_t shadow_volume;
    uint8_t reserved;
} nv9x_pvr_shade_key_t;

/* Internal 8 MB LRU shader cache structures. */
typedef struct sm8x_cache_entry sm8x_cache_entry_t;

struct sm8x_cache_entry {
    uint64_t            key_hash;
    sm8x_cache_entry_t *hash_next;
    sm8x_cache_entry_t *lru_prev;
    sm8x_cache_entry_t *lru_next;
    nv9x_shader_bin_t   bin;
};

typedef struct nv9x_shader_cache {
    uint32_t            initialized;
    uint32_t            max_bytes;
    uint32_t            used_bytes;
    uint32_t            entry_count;
    uint32_t            hits;
    uint32_t            misses;
    uint32_t            evictions;
    sm8x_cache_entry_t *lru_head; /* MRU */
    sm8x_cache_entry_t *lru_tail; /* LRU */
    sm8x_cache_entry_t *buckets[NV9X_SHADER_CACHE_BUCKETS];
} nv9x_shader_cache_t;

/*
 * Compact SSA-free internal IR shared between sm8x_frontend.c and
 * sm8x_encode.c. Allocated on heap during compilation to keep Open Watcom
 * stack frames small.
 */
#define SM8X_IR_MAX_INSNS               1024u
#define SM8X_IR_MAX_VREGS               512u

typedef enum sm8x_ir_op {
    SM8X_IR_NOP = 0,
    SM8X_IR_MOV,
    SM8X_IR_ADD,
    SM8X_IR_MUL,
    SM8X_IR_MAD,
    SM8X_IR_DP3,        /* vec3 dot: src[0], src[1] -> scalar dst */
    SM8X_IR_DP4,        /* vec4 dot: src[0], src[1] -> scalar dst */
    SM8X_IR_RCP,
    SM8X_IR_RSQ,
    SM8X_IR_MAX,
    SM8X_IR_MIN,
    SM8X_IR_CMP,        /* dst = (src0 >= 0.0f) ? src1 : src2 */
    SM8X_IR_CND,        /* dst = (src0 >  0.5f) ? src1 : src2 */
    SM8X_IR_SGE,        /* dst = (src0 >= src1) ? 1.0f : 0.0f */
    SM8X_IR_SLT,        /* dst = (src0 <  src1) ? 1.0f : 0.0f */
    SM8X_IR_EXPP,
    SM8X_IR_LOGP,
    SM8X_IR_FRAC,
    SM8X_IR_TEX,        /* dst..dst+3 (dst_mask) = tex(stage, src0=u, src1=v) */
    SM8X_IR_TEXCOORD,   /* dst..dst+3 (dst_mask) = texcoord(stage) */
    SM8X_IR_TEXKILL,    /* discard if src0 < 0 || src1 < 0 || src2 < 0 */
    SM8X_IR_TEXBEM,     /* bump-env map sample: stage, src0=u, src1=v, src2=duv */
    SM8X_IR_LDC_REL,    /* dst = c[bank][a0.x + imm_index] */
    SM8X_IR_ADDR_SET,   /* a0.x = float_to_int(src0) */
    SM8X_IR_ATTR_LD,    /* dst = input_attr[slot].comp */
    SM8X_IR_ATTR_ST,    /* output_attr[slot].comp = src0 */
    SM8X_IR_UBYTE4_UNP, /* dst = float((raw_u32 >> (byte_idx * 8)) & 0xFF) */
    SM8X_IR_EXIT
} sm8x_ir_op_t;

typedef enum sm8x_op_kind {
    SM8X_OP_NONE = 0,
    SM8X_OP_VREG,
    SM8X_OP_CBUF,
    SM8X_OP_IMM_F32,
    SM8X_OP_IMM_U32,
    SM8X_OP_ADDR
} sm8x_op_kind_t;

#define SM8X_MOD_NEG                    (1u << 0)
#define SM8X_MOD_ABS                    (1u << 1)
#define SM8X_MOD_SAT                    (1u << 2)
#define SM8X_MOD_REL                    (1u << 3) /* c[bank][a0.x + index] */

typedef struct sm8x_ir_opnd {
    uint8_t  kind;     /* SM8X_OP_* */
    uint8_t  bank;     /* cbuf bank (0..15) */
    uint8_t  comp;     /* scalar component (0..3) or packed vec swizzle for DP3/DP4 */
    uint8_t  flags;    /* SM8X_MOD_* */
    uint16_t index;    /* vreg id or cbuf float offset */
    uint16_t pad;
    uint32_t imm_bits; /* IEEE-754 float bits or uint32 immediate */
} sm8x_ir_opnd_t;

typedef struct sm8x_ir_insn {
    uint8_t        op;       /* sm8x_ir_op_t */
    uint8_t        dst_mask; /* 4-bit write mask (scalar ops use 0x1) */
    uint8_t        sat;      /* clamp result to [0, 1] */
    uint8_t        aux;      /* tex stage, attr slot, or ubyte4 byte index */
    uint8_t        aux_comp; /* attr component (0..3) */
    uint8_t        bank;     /* cbuf bank for SM8X_IR_LDC_REL */
    uint16_t       dst_vreg; /* destination vreg (or base for TEX/TEXCOORD/TEXBEM) */
    uint16_t       imm_off;  /* offset for SM8X_IR_LDC_REL */
    uint16_t       pad;
    sm8x_ir_opnd_t src[3];
} sm8x_ir_insn_t;

typedef struct sm8x_ir_prog {
    uint8_t        stage;         /* NV9X_SHADER_STAGE_VS / PS */
    uint8_t        kills_pixels;
    uint8_t        uses_rel_addr;
    uint8_t        num_outputs;
    uint8_t        num_textures;
    uint8_t        pad[3];
    uint16_t       next_vreg;
    uint16_t       insn_count;
    uint32_t       output_mask;
    uint32_t       tex_mask;
    sm8x_ir_insn_t insns[SM8X_IR_MAX_INSNS];
} sm8x_ir_prog_t;

/* Public compilation API. */
int sm8x_compile_d3d_ff(const nv9x_d3d_ff_key_t *key, uint8_t sm_arch,
                        nv9x_shader_bin_t *out);
int sm8x_compile_d3d_vs_bytecode(const uint32_t *tokens, uint32_t count,
                                 uint8_t sm_arch, nv9x_shader_bin_t *out);
int sm8x_compile_d3d_ps_bytecode(const uint32_t *tokens, uint32_t count,
                                 uint8_t sm_arch, nv9x_shader_bin_t *out);
int sm8x_compile_glide_combine(const nv9x_glide_comb_key_t *key, uint8_t sm_arch,
                               nv9x_shader_bin_t *out);
int sm8x_compile_pvr_shade(const nv9x_pvr_shade_key_t *key, uint8_t sm_arch,
                           nv9x_shader_bin_t *out);
void sm8x_bin_free(nv9x_shader_bin_t *bin);

/* Public 8 MB LRU shader cache API. */
int  sm8x_cache_init(nv9x_shader_cache_t *c, uint32_t max_bytes);
void sm8x_cache_destroy(nv9x_shader_cache_t *c);
const nv9x_shader_bin_t *sm8x_cache_lookup_or_insert(
    nv9x_shader_cache_t *c, uint64_t key_hash,
    const nv9x_shader_bin_t *compiled);
uint64_t sm8x_hash_bytes(const void *data, size_t len);

/* Internal IR -> optimize -> encode bridge (implemented in sm8x_encode.c). */
void sm8x_ir_optimize(sm8x_ir_prog_t *prog);
int  sm8x_ir_encode(const sm8x_ir_prog_t *prog, uint8_t sm_arch,
                    nv9x_shader_bin_t *out);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_SM8X_IR_H */
