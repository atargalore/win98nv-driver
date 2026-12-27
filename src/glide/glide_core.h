/* SPDX-License-Identifier: MIT */
#ifndef NV9X_GLIDE_CORE_H
#define NV9X_GLIDE_CORE_H

/*
 * Shared Dual-TMU Voodoo2 (SST-2) / Voodoo1 (SST-1) Glide 2.x & Glide 3.0
 * core encoder targeting Ampere SM86 (0xC797) and Ada SM89 (0xC997).
 *
 * Original MIT implementation referencing public 3dfx Glide 2.43 / 3.10
 * ABI specifications. Compiles cleanly under:
 *   - 64-bit GCC (-std=c11 -Wall -Wextra -Werror)
 *   - 32-bit i686-w64-mingw32-gcc (-std=c11 -Wall -Wextra -Werror)
 *   - 32-bit Open Watcom wcc386 (-3s -s -zl -wx -fpc)
 *
 * Zero <math.h> / -lm, zero __uint128_t, and zero WineD3D dependencies.
 */

#include <stddef.h>
#include <stdint.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"
#include "sm8x_ir.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Standard public Glide primitive types. */
typedef uint8_t  FxU8;
typedef int8_t   FxI8;
typedef uint16_t FxU16;
typedef int16_t  FxI16;
typedef uint32_t FxU32;
typedef int32_t  FxI32;
typedef float    FxFloat;
typedef int32_t  FxBool;

typedef FxU32 GrColor_t;
typedef FxU8  GrAlpha_t;
typedef FxU32 GrMipMapId_t;
typedef FxU8  GrFog_t;
typedef FxU32 GrContext_t;
typedef FxI32 GrChipID_t;
typedef FxI32 GrScreenResolution_t;
typedef FxI32 GrScreenRefresh_t;
typedef FxI32 GrColorFormat_t;
typedef FxI32 GrOriginLocation_t;
typedef FxI32 GrTextureFormat_t;
typedef FxI32 GrLOD_t;
typedef FxI32 GrAspectRatio_t;
typedef FxI32 GrTexTable_t;
typedef FxI32 GrCombineFunction_t;
typedef FxI32 GrCombineFactor_t;
typedef FxI32 GrCombineLocal_t;
typedef FxI32 GrCombineOther_t;
typedef FxI32 GrBuffer_t;
typedef FxI32 GrLock_t;
typedef FxI32 GrLfbWriteMode_t;
typedef FxI32 GrFogMode_t;
typedef FxI32 GrCmpFnc_t;

#define FXFALSE                         0
#define FXTRUE                          1

/* Board geometry constants (authentic Voodoo2 SST-2 / Voodoo1 SST-1). */
#define NV9X_GLIDE_NUM_TMU_MAX          2u
#define NV9X_GLIDE_FB_RAM_MB            4u
#define NV9X_GLIDE_TMU_RAM_MB           4u
#define NV9X_GLIDE_TMU_RAM_BYTES        (NV9X_GLIDE_TMU_RAM_MB * 1024u * 1024u)
#define NV9X_GLIDE_MAX_TEX_DIM          256u
#define GR_FOG_TABLE_SIZE               64u
#define NV9X_GLIDE_GAMMA_ENTRIES        256u

/* Chip IDs. */
#define GR_TMU0                         0
#define GR_TMU1                         1
#define GR_TMU2                         2
#define GR_FBI                          3

/* SST board types. */
#define GR_SSTTYPE_VOODOO               0
#define GR_SSTTYPE_SST96                1
#define GR_SSTTYPE_AT3D                 2
#define GR_SSTTYPE_VOODOO2              3

/* Screen resolutions. */
#define GR_RESOLUTION_320x200           0x0
#define GR_RESOLUTION_320x240           0x1
#define GR_RESOLUTION_400x256           0x2
#define GR_RESOLUTION_512x384           0x3
#define GR_RESOLUTION_640x200           0x4
#define GR_RESOLUTION_640x350           0x5
#define GR_RESOLUTION_640x400           0x6
#define GR_RESOLUTION_640x480           0x7
#define GR_RESOLUTION_800x600           0x8
#define GR_RESOLUTION_960x720           0x9
#define GR_RESOLUTION_856x480           0xA
#define GR_RESOLUTION_512x256           0xB
#define GR_RESOLUTION_1024x768          0xC
#define GR_RESOLUTION_1280x1024         0xD
#define GR_RESOLUTION_1600x1200         0xE

/* Refresh rates. */
#define GR_REFRESH_60Hz                 0
#define GR_REFRESH_70Hz                 1
#define GR_REFRESH_72Hz                 2
#define GR_REFRESH_75Hz                 3
#define GR_REFRESH_80Hz                 4
#define GR_REFRESH_90Hz                 5
#define GR_REFRESH_100Hz                6
#define GR_REFRESH_85Hz                 7
#define GR_REFRESH_120Hz                8

/* Color formats & origin. */
#define GR_COLORFORMAT_ARGB             0
#define GR_COLORFORMAT_ABGR             1
#define GR_COLORFORMAT_RGBA             2
#define GR_COLORFORMAT_BGRA             3

#define GR_ORIGIN_UPPER_LEFT            0
#define GR_ORIGIN_LOWER_LEFT            1

/* Texture formats (Glide 2.x / 3.0). */
#define GR_TEXFMT_RGB_332               0x0
#define GR_TEXFMT_YIQ_422               0x1
#define GR_TEXFMT_ALPHA_8               0x2
#define GR_TEXFMT_INTENSITY_8           0x3
#define GR_TEXFMT_ALPHA_INTENSITY_44    0x4
#define GR_TEXFMT_P_8                   0x5
#define GR_TEXFMT_ARGB_8332             0x8
#define GR_TEXFMT_AYIQ_8422             0x9
#define GR_TEXFMT_RGB_565               0xA
#define GR_TEXFMT_ARGB_1555             0xB
#define GR_TEXFMT_ARGB_4444             0xC
#define GR_TEXFMT_ALPHA_INTENSITY_88    0xD
#define GR_TEXFMT_AP_88                 0xE

/* Glide 2.x LOD values (max 256x256). */
#define GR_LOD_256                      0
#define GR_LOD_128                      1
#define GR_LOD_64                       2
#define GR_LOD_32                       3
#define GR_LOD_16                       4
#define GR_LOD_8                        5
#define GR_LOD_4                        6
#define GR_LOD_2                        7
#define GR_LOD_1                        8

/* Aspect ratios. */
#define GR_ASPECT_8x1                   0
#define GR_ASPECT_4x1                   1
#define GR_ASPECT_2x1                   2
#define GR_ASPECT_1x1                   3
#define GR_ASPECT_1x2                   4
#define GR_ASPECT_1x4                   5
#define GR_ASPECT_1x8                   6

/* Texture table types. */
#define GR_TEXTABLE_NCC0                0
#define GR_TEXTABLE_NCC1                1
#define GR_TEXTABLE_PALETTE             2

/* Combine functions. */
#define GR_COMBINE_FUNCTION_ZERO                                0
#define GR_COMBINE_FUNCTION_NONE                                0
#define GR_COMBINE_FUNCTION_LOCAL                               1
#define GR_COMBINE_FUNCTION_LOCAL_ALPHA                         2
#define GR_COMBINE_FUNCTION_SCALE_OTHER                         3
#define GR_COMBINE_FUNCTION_BLEND_OTHER                         3
#define GR_COMBINE_FUNCTION_SCALE_OTHER_ADD_LOCAL               4
#define GR_COMBINE_FUNCTION_SCALE_OTHER_ADD_LOCAL_ALPHA         5
#define GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL             6
#define GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL   7
#define GR_COMBINE_FUNCTION_BLEND                               7
#define GR_COMBINE_FUNCTION_SCALE_OTHER_MINUS_LOCAL_ADD_LOCAL_ALPHA 8
#define GR_COMBINE_FUNCTION_SCALE_MINUS_LOCAL_ADD_LOCAL         9
#define GR_COMBINE_FUNCTION_BLEND_LOCAL                         9
#define GR_COMBINE_FUNCTION_SCALE_MINUS_LOCAL_ADD_LOCAL_ALPHA   10

/* Combine factors. */
#define GR_COMBINE_FACTOR_ZERO                                  0
#define GR_COMBINE_FACTOR_NONE                                  0
#define GR_COMBINE_FACTOR_LOCAL                                 1
#define GR_COMBINE_FACTOR_OTHER_ALPHA                           2
#define GR_COMBINE_FACTOR_LOCAL_ALPHA                           3
#define GR_COMBINE_FACTOR_TEXTURE_ALPHA                         4
#define GR_COMBINE_FACTOR_TEXTURE_RGB                           5
#define GR_COMBINE_FACTOR_DETAIL_FACTOR                         4
#define GR_COMBINE_FACTOR_LOD_FRACTION                          5
#define GR_COMBINE_FACTOR_ONE                                   8
#define GR_COMBINE_FACTOR_ONE_MINUS_LOCAL                       9
#define GR_COMBINE_FACTOR_ONE_MINUS_OTHER_ALPHA                 10
#define GR_COMBINE_FACTOR_ONE_MINUS_LOCAL_ALPHA                 11
#define GR_COMBINE_FACTOR_ONE_MINUS_TEXTURE_ALPHA               12
#define GR_COMBINE_FACTOR_ONE_MINUS_DETAIL_FACTOR               12
#define GR_COMBINE_FACTOR_ONE_MINUS_LOD_FRACTION                13

/* Combine local/other sources. */
#define GR_COMBINE_LOCAL_ITERATED       0
#define GR_COMBINE_LOCAL_CONSTANT       1
#define GR_COMBINE_LOCAL_NONE           1
#define GR_COMBINE_LOCAL_DEPTH          2

#define GR_COMBINE_OTHER_ITERATED       0
#define GR_COMBINE_OTHER_TEXTURE        1
#define GR_COMBINE_OTHER_CONSTANT       2

/* Buffers, LFB lock flags, and write modes. */
#define GR_BUFFER_FRONTBUFFER           0
#define GR_BUFFER_BACKBUFFER            1
#define GR_BUFFER_AUXBUFFER             2
#define GR_BUFFER_DEPTHBUFFER           3
#define GR_BUFFER_ALPHABUFFER           4
#define GR_BUFFER_TRIPLEBUFFER          5
#define NV9X_GLIDE_NUM_BUFFERS          6u

#define GR_LFB_READ_ONLY                0x00
#define GR_LFB_WRITE_ONLY               0x01
#define GR_LFB_IDLE                     0x00
#define GR_LFB_NOIDLE                   0x10

#define GR_LFBWRITEMODE_565             0
#define GR_LFBWRITEMODE_555             1
#define GR_LFBWRITEMODE_1555            2
#define GR_LFBWRITEMODE_888             4
#define GR_LFBWRITEMODE_8888            5
#define GR_LFBWRITEMODE_ZA16            12
#define GR_LFBWRITEMODE_ANY             0xFF

/* Fog / chroma-key / compare modes. */
#define GR_FOG_DISABLE                  0
#define GR_FOG_WITH_ITERATED_ALPHA      1
#define GR_FOG_WITH_TABLE               2
#define GR_CHROMAKEY_DISABLE            0
#define GR_CHROMAKEY_ENABLE             1
#define GR_CMP_NEVER                    0
#define GR_CMP_ALWAYS                   7

/* Glide 3.0 vertex layout params & draw modes. */
#define GR_PARAM_DISABLE                0
#define GR_PARAM_ENABLE                 1

#define GR_PARAM_XY                     0x01
#define GR_PARAM_Z                      0x02
#define GR_PARAM_W                      0x03
#define GR_PARAM_Q                      0x04
#define GR_PARAM_FOG_EXT                0x05
#define GR_PARAM_A                      0x10
#define GR_PARAM_RGB                    0x20
#define GR_PARAM_PARGB                  0x30
#define GR_PARAM_ST0                    0x40
#define GR_PARAM_ST1                    0x41
#define GR_PARAM_ST2                    0x42
#define GR_PARAM_Q0                     0x50
#define GR_PARAM_Q1                     0x51
#define GR_PARAM_Q2                     0x52

#define GR_POINTS                       0
#define GR_LINES                        1
#define GR_LINE_STRIP                   2
#define GR_TRIANGLES                    3
#define GR_TRIANGLE_STRIP               4
#define GR_TRIANGLE_FAN                 5
#define GR_POLYGON                      6

/* Glide 3.0 grGet / grGetString parameter names. */
#define GR_BITS_DEPTH                   0x01
#define GR_BITS_RGBA                    0x02
#define GR_FIFO_FULLNESS                0x03
#define GR_FOG_TABLE_ENTRIES            0x04
#define GR_GAMMA_TABLE_ENTRIES          0x05
#define GR_GLIDE_STATE_SIZE             0x06
#define GR_GLIDE_VERTEXLAYOUT_SIZE      0x07
#define GR_IS_BUSY                      0x08
#define GR_LFB_PIXEL_PIPE               0x09
#define GR_MAX_TEXTURE_SIZE             0x0A
#define GR_MAX_TEXTURE_ASPECT_RATIO     0x0B
#define GR_MEMORY_FB                    0x0C
#define GR_MEMORY_TMU                   0x0D
#define GR_MEMORY_UMA                   0x0E
#define GR_NUM_BOARDS                   0x0F
#define GR_NUM_POWER_OF_TWO_TEXTURES    0x10
#define GR_NUM_FB                       0x11
#define GR_NUM_SWAP_HISTORY_BUFFER      0x12
#define GR_NUM_TMU                      0x13
#define GR_PENDING_BUFFERSWAPS          0x14
#define GR_REVISION_FB                  0x15
#define GR_REVISION_TMU                 0x16
#define GR_SUPPORTS_PASSTHRU            0x23
#define GR_TEXTURE_ALIGN                0x24
#define GR_EXTENSION                    0xA0
#define GR_HARDWARE                     0xA1
#define GR_RENDERER                     0xA2
#define GR_VENDOR                       0xA3
#define GR_VERSION                      0xA4

/* Glide 2.x/3.0 snap-bias magic constants (see nv9x_glide2x_transform_xy). */
#define NV9X_GLIDE_BIAS_F32_INT         12582912.0f /* 3 << 22, [2^23, 2^24] */
#define NV9X_GLIDE_BIAS_F32_INT_LO      8388608.0f  /* 2^23 */
#define NV9X_GLIDE_BIAS_F32_INT_HI      16777216.0f /* 2^24 */
#define NV9X_GLIDE_BIAS_F32_S12_4       786432.0f   /* 3 << 18, [2^19, 2^20] */
#define NV9X_GLIDE_BIAS_F32_S12_4_LO    524288.0f   /* 2^19 */
#define NV9X_GLIDE_BIAS_F32_S12_4_HI    1048576.0f  /* 2^20 */

/* NV9X Glide pushbuffer methods (emitted on NV9X_SUBC_3D). */
#define NV9X_GLIDE_METH_SET_OBJECT      0x0000u
#define NV9X_GLIDE_METH_BIND_SHADER     0x0900u
#define NV9X_GLIDE_METH_BEGIN_DRAW      0x0910u
#define NV9X_GLIDE_METH_VERTEX_XY       0x0920u
#define NV9X_GLIDE_METH_VERTEX_ZW       0x0928u
#define NV9X_GLIDE_METH_VERTEX_RGBA     0x0930u
#define NV9X_GLIDE_METH_VERTEX_UV0      0x0938u
#define NV9X_GLIDE_METH_VERTEX_UV1      0x0940u
#define NV9X_GLIDE_METH_END_DRAW        0x0950u
#define NV9X_GLIDE_METH_FOG_TABLE       0x0980u
#define NV9X_GLIDE_METH_PALETTE         0x09C0u
#define NV9X_GLIDE_METH_CLEAR           0x09E0u
#define NV9X_GLIDE_METH_SWAP            0x09E8u
#define NV9X_GLIDE_METH_LFB_SYNC        0x09F0u

/* NV9X_IOCTL_GLIDE_DISPATCH opcodes. */
#define NV9X_GLIDE_OP_DRAW              1u
#define NV9X_GLIDE_OP_CLEAR             2u
#define NV9X_GLIDE_OP_SWAP              3u
#define NV9X_GLIDE_OP_LFB_SYNC          4u
#define NV9X_GLIDE_OP_FOG_TABLE         5u
#define NV9X_GLIDE_OP_TEX_TABLE         6u

#define NV9X_GLIDE_PB_CAP_DWORDS        2048u
#define NV9X_GLIDE_MAX_TRACKED_VERTS    16u
#define NV9X_GLIDE_MAX_VTX_OFFSET       256

/* Public Glide structs. */
typedef struct GrTmuVertex {
    FxFloat sow;
    FxFloat tow;
    FxFloat oow;
} GrTmuVertex;

typedef struct GrVertex {
    FxFloat     x;
    FxFloat     y;
    FxFloat     z;
    FxFloat     r;
    FxFloat     g;
    FxFloat     b;
    FxFloat     ooz;
    FxFloat     a;
    FxFloat     oow;
    GrTmuVertex tmuvtx[NV9X_GLIDE_NUM_TMU_MAX];
} GrVertex;

typedef struct GuTexPalette {
    FxU32 data[256];
} GuTexPalette;

typedef struct GuNccTable {
    FxU8  yRGB[16];
    FxI16 iRGB[4][3];
    FxI16 qRGB[4][3];
    FxU32 packed_data[12];
} GuNccTable;

typedef struct GrTexInfo {
    GrLOD_t           smallLod;
    GrLOD_t           largeLod;
    GrAspectRatio_t   aspectRatio;
    GrTextureFormat_t format;
    void             *data;
} GrTexInfo;

typedef struct GrLfbInfo_t {
    int                size;
    void              *lfbPtr;
    FxU32              strideInBytes;
    GrLfbWriteMode_t   writeMode;
    GrOriginLocation_t origin;
} GrLfbInfo_t;

typedef struct GrVoodooConfig {
    int fbRam;
    int fbiRev;
    int nTexelfx;
    FxBool sliDetect;
    struct {
        int tmuRev;
        int tmuRam;
    } tmuConfig[NV9X_GLIDE_NUM_TMU_MAX];
} GrVoodooConfig_t;

typedef struct GrVoodoo2Config {
    int fbRam;
    int fbiRev;
    int nTexelfx;
    FxBool sliDetect;
    struct {
        int tmuRev;
        int tmuRam;
    } tmuConfig[NV9X_GLIDE_NUM_TMU_MAX];
} GrVoodoo2Config_t;

typedef struct GrHwConfiguration {
    int num_sst;
    struct {
        int type;
        union {
            GrVoodooConfig_t  VoodooConfig;
            GrVoodoo2Config_t Voodoo2Config;
        } sstBoard;
    } SSTs[4];
} GrHwConfiguration;

/* Optional VxD IOCTL transport callback (NV9X_IOCTL_GLIDE_DISPATCH). */
typedef int (*nv9x_glide_ioctl_fn)(void *user_ctx, uint32_t code,
                                   const void *in_buf, uint32_t in_len,
                                   void *out_buf, uint32_t out_len,
                                   uint32_t *bytes_ret);

/* Glide 3.0 vertex attribute slot configuration. */
typedef struct nv9x_glide3_attr {
    FxU32 mode;
    FxI32 offset;
} nv9x_glide3_attr_t;

typedef struct nv9x_glide3_layout {
    nv9x_glide3_attr_t xy;
    nv9x_glide3_attr_t z;
    nv9x_glide3_attr_t w;
    nv9x_glide3_attr_t q;
    nv9x_glide3_attr_t fog_ext;
    nv9x_glide3_attr_t a;
    nv9x_glide3_attr_t rgb;
    nv9x_glide3_attr_t pargb;
    nv9x_glide3_attr_t st0;
    nv9x_glide3_attr_t st1;
    nv9x_glide3_attr_t q0;
    nv9x_glide3_attr_t q1;
} nv9x_glide3_layout_t;

/* Shared Glide 2.x / 3.0 context state. */
typedef struct nv9x_glide_ctx {
    nv9x_config_t         cfg;
    uint32_t              glide_version; /* 2 or 3 */
    uint8_t               sm_arch;       /* NV9X_SM_ARCH_GA102 / AD10X */
    uint8_t               tmu_count;     /* 2 (Voodoo2) or 1 (Voodoo1) */
    uint8_t               initialized;
    uint8_t               win_open;
    uint32_t              active_sst;
    uint32_t              chan_handle;

    /* Display / swap state. */
    uint32_t              width;
    uint32_t              height;
    GrColorFormat_t       color_format;
    GrOriginLocation_t    origin;
    uint32_t              front_idx;
    uint32_t              back_idx;
    uint32_t              num_col_bufs;
    uint32_t              num_aux_bufs;
    uint32_t              swap_count;
    uint32_t              clear_count;
    uint32_t              lfb_sync_count;

    /* Combine & raster state. */
    nv9x_glide_comb_key_t combine_key;
    GrFogMode_t           fog_mode;
    GrColor_t             fog_color;
    GrFog_t               fog_table[GR_FOG_TABLE_SIZE];
    FxBool                chromakey_enable;
    GrColor_t             chromakey_value;
    GrCmpFnc_t            alpha_test_func;
    GrAlpha_t             alpha_test_ref;
    uint32_t              gamma_milli;
    nv9x_gamma_lut_t      gamma_lut;

    /* Texture state (P_8 palette + NCC0/NCC1 tables + lazy 4 MB/TMU heaps). */
    GuTexPalette          palette;
    GuNccTable            ncc[2];
    uint8_t              *tmu_mem[NV9X_GLIDE_NUM_TMU_MAX];
    uint32_t              tmu_bound_addr[NV9X_GLIDE_NUM_TMU_MAX];
    GrTexInfo             tmu_bound_info[NV9X_GLIDE_NUM_TMU_MAX];

    /* BAR1 DOS LFB staging backing store. */
    uint8_t              *bar1_dos_ptr;
    uint32_t              bar1_dos_size;
    uint8_t              *lfb_buf[3]; /* 0=front, 1=back, 2=aux/depth */
    uint8_t               lfb_owns_buf;
    uint8_t               lfb_locked_w[NV9X_GLIDE_NUM_BUFFERS];
    uint8_t               lfb_locked_r[NV9X_GLIDE_NUM_BUFFERS];
    GrLfbWriteMode_t      lfb_mode[NV9X_GLIDE_NUM_BUFFERS];
    uint32_t              lfb_buf_bytes;

    /* Shader compiler cache and pushbuffer encoder. */
    nv9x_shader_cache_t   shader_cache;
    uint64_t              last_shader_hash;
    uint32_t              last_shader_insn_count;
    uint8_t               last_shader_num_textures;
    uint8_t               pad_s[3];
    uint32_t              shader_bind_count;
    uint32_t              draw_count;
    nv9x_pb_t             pb;
    uint32_t              pb_buf[NV9X_GLIDE_PB_CAP_DWORDS];

    /* Tracked post-transform vertices (for diagnostics and unit verification). */
    GrVertex              last_verts[NV9X_GLIDE_MAX_TRACKED_VERTS];
    uint32_t              last_vert_count;

    /* Glide 3.0 vertex layout. */
    nv9x_glide3_layout_t  vlayout;

    /* Optional VxD transport callback. */
    nv9x_glide_ioctl_fn   ioctl_fn;
    void                 *ioctl_ctx;
} nv9x_glide_ctx_t;

/* Core coordinate transform (Review Focus #4). */
void nv9x_glide2x_transform_xy(const nv9x_config_t *cfg,
                               float in_x, float in_y,
                               float *out_x, float *out_y);

/* Context lifecycle & configuration. */
int  nv9x_glide_ctx_init(nv9x_glide_ctx_t *ctx, const nv9x_config_t *cfg,
                         uint32_t glide_version, uint8_t sm_arch);
void nv9x_glide_ctx_destroy(nv9x_glide_ctx_t *ctx);
void nv9x_glide_ctx_set_transport(nv9x_glide_ctx_t *ctx,
                                  nv9x_glide_ioctl_fn fn, void *user_ctx);
void nv9x_glide_ctx_set_bar1_dos(nv9x_glide_ctx_t *ctx,
                                 uint8_t *ptr, uint32_t size);

/* Shared Glide 2.x/3.0 operations. */
FxBool nv9x_glide_sst_query_hardware(const nv9x_glide_ctx_t *ctx,
                                     GrHwConfiguration *hwconfig);
GrContext_t nv9x_glide_sst_win_open(nv9x_glide_ctx_t *ctx,
                                    GrScreenResolution_t screen_resolution,
                                    GrScreenRefresh_t refresh_rate,
                                    GrColorFormat_t color_format,
                                    GrOriginLocation_t origin_location,
                                    int nColBuffers, int nAuxBuffers);
FxBool nv9x_glide_sst_win_close(nv9x_glide_ctx_t *ctx);
void nv9x_glide_buffer_clear(nv9x_glide_ctx_t *ctx, GrColor_t color,
                             GrAlpha_t alpha, FxU16 depth);
void nv9x_glide_buffer_swap(nv9x_glide_ctx_t *ctx, int swap_interval);

void nv9x_glide_color_combine(nv9x_glide_ctx_t *ctx,
                              GrCombineFunction_t function,
                              GrCombineFactor_t factor,
                              GrCombineLocal_t local,
                              GrCombineOther_t other,
                              FxBool invert);
void nv9x_glide_alpha_combine(nv9x_glide_ctx_t *ctx,
                              GrCombineFunction_t function,
                              GrCombineFactor_t factor,
                              GrCombineLocal_t local,
                              GrCombineOther_t other,
                              FxBool invert);
void nv9x_glide_tex_combine(nv9x_glide_ctx_t *ctx, GrChipID_t tmu,
                            GrCombineFunction_t rgb_function,
                            GrCombineFactor_t rgb_factor,
                            GrCombineFunction_t alpha_function,
                            GrCombineFactor_t alpha_factor,
                            FxBool rgb_invert,
                            FxBool alpha_invert,
                            FxBool alpha_local_is_other);
void nv9x_glide_fog_mode(nv9x_glide_ctx_t *ctx, GrFogMode_t mode);
void nv9x_glide_fog_color_value(nv9x_glide_ctx_t *ctx, GrColor_t fogcolor);
void nv9x_glide_fog_table(nv9x_glide_ctx_t *ctx, const GrFog_t *ft);
void nv9x_glide_chromakey_mode(nv9x_glide_ctx_t *ctx, FxBool mode);
void nv9x_glide_chromakey_value(nv9x_glide_ctx_t *ctx, GrColor_t value);
void nv9x_glide_alpha_test_function(nv9x_glide_ctx_t *ctx, GrCmpFnc_t function);
void nv9x_glide_alpha_test_reference_value(nv9x_glide_ctx_t *ctx, GrAlpha_t value);
void nv9x_glide_gamma_correction_value(nv9x_glide_ctx_t *ctx, float value);

/* Texture download and table decode helpers. */
FxU32 nv9x_glide_tex_calc_mem_required(GrLOD_t small_lod, GrLOD_t large_lod,
                                       GrAspectRatio_t aspect,
                                       GrTextureFormat_t fmt);
void  nv9x_glide_tex_download_mipmap(nv9x_glide_ctx_t *ctx, GrChipID_t tmu,
                                     FxU32 start_address,
                                     FxU32 even_odd, GrTexInfo *info);
void  nv9x_glide_tex_download_table(nv9x_glide_ctx_t *ctx, GrChipID_t tmu,
                                    GrTexTable_t type, const void *data);
void  nv9x_glide_tex_source(nv9x_glide_ctx_t *ctx, GrChipID_t tmu,
                            FxU32 start_address, FxU32 even_odd,
                            GrTexInfo *info);
int   nv9x_glide_decode_p8_to_argb8888(const nv9x_glide_ctx_t *ctx,
                                       const uint8_t *src, uint32_t count,
                                       uint32_t *dst_argb);
int   nv9x_glide_decode_yiq422_to_argb8888(const nv9x_glide_ctx_t *ctx,
                                           uint32_t ncc_idx,
                                           const uint8_t *src, uint32_t count,
                                           uint32_t *dst_argb);
int   nv9x_glide_decode_ayiq8422_to_argb8888(const nv9x_glide_ctx_t *ctx,
                                             uint32_t ncc_idx,
                                             const uint16_t *src, uint32_t count,
                                             uint32_t *dst_argb);

/* BAR1 LFB staging lock/unlock. */
FxBool nv9x_glide_lfb_lock(nv9x_glide_ctx_t *ctx, GrLock_t type,
                           GrBuffer_t buffer, GrLfbWriteMode_t write_mode,
                           GrOriginLocation_t origin, FxBool pixel_pipeline,
                           GrLfbInfo_t *info);
FxBool nv9x_glide_lfb_unlock(nv9x_glide_ctx_t *ctx, GrLock_t type,
                             GrBuffer_t buffer);

/* Glide 2.x triangle draw (selective snap-bias + +0.5f shift). */
void nv9x_glide_draw_triangle(nv9x_glide_ctx_t *ctx,
                              const GrVertex *a,
                              const GrVertex *b,
                              const GrVertex *c);

/* Glide 3.0 vertex layout, native float guard-band draw, and queries. */
void  nv9x_glide3_vertex_layout(nv9x_glide_ctx_t *ctx, FxU32 param,
                                FxI32 offset, FxU32 mode);
void  nv9x_glide3_draw_vertex_array(nv9x_glide_ctx_t *ctx, FxU32 mode,
                                    FxU32 count, void *pointers);
void  nv9x_glide3_draw_vertex_array_contiguous(nv9x_glide_ctx_t *ctx, FxU32 mode,
                                               FxU32 count, void *vertex,
                                               FxU32 stride);
FxU32 nv9x_glide3_get(const nv9x_glide_ctx_t *ctx, FxU32 pname,
                      FxU32 plength, FxI32 *params);
const char *nv9x_glide3_get_string(const nv9x_glide_ctx_t *ctx, FxU32 pname);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_GLIDE_CORE_H */
