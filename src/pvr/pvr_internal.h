/* SPDX-License-Identifier: MIT */
#ifndef NV9X_PVR_INTERNAL_H
#define NV9X_PVR_INTERNAL_H

/*
 * PowerVR Series 1 (PCX1/PCX2) SGL.DLL internal header & public ABI types.
 *
 * Original MIT implementation referencing public type/prototype definitions
 * from MIT-licensed Imagination Technologies powervr-graphics/PowerVR-Series1
 * Source/sgl.h (Revision 1.228, SGL_HEADER_VERSION "1.33") and Source/sgl_api.h.
 *
 * Targets Ampere SM86 (0xC797 / CE 0xC7B5) and Ada SM89 (0xC997 / CE 0xC7B5)
 * with zero WineD3D dependency and zero extra runtime DLL imports
 * (KERNEL32.dll + msvcrt.dll only on Win32).
 */

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"
#include "sm8x_ir.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32)
#define CALL_CONV __cdecl
#else
#define CALL_CONV
#endif

#define SGL_HEADER_VERSION      "1.33"
#define SGL_MAX_PATH            256
#define SGL_MAX_PLANES          100
#define SGL_MAX_VERTS           10000
#define SGL_MAX_FACES           10000
#define SGL_MAX_FACE_VERTS      4
#define SGL_MAX_ACTIVE_LIGHTS   8
#define SGL_MAX_SHADOW_LIGHTS   1
#define SGL_MAX_SPECULAR_LIGHTS 1
#define SGL_MAX_ACTIVE_POINTS   50

#define SGL_FIRST_ERROR         (-255)
#define SGL_FIRST_WARNING       (-100)

#define SGL_DEFAULT_LIST        (-1)
#define SGL_NULL_LIST           (-2)
#define SGL_NULL_TEXTURE        (-1)
#define SGL_ANON_OBJECT         (-1)
#define SGL_NULL_MATERIAL       SGL_NULL_LIST

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif

#define NEC_VENDOR_ID                   0x1033u
#define MIDAS3_PCI_BRIDGE_DEVICE_ID     0x001Fu
#define PCX1_DEVICE_ID                  0x002Au
#define PCX2_DEVICE_ID                  0x0046u

#define API_DEV_MAGIC_NUM               0x12345678u

#pragma pack(push, 1)

enum {
    sgl_no_err = 0,
    sgl_err_no_mem = SGL_FIRST_ERROR,
    sgl_err_no_name,
    sgl_err_bad_name,
    sgl_err_bad_parameter,
    sgl_err_cyclic_reference,
    sgl_err_list_too_deep,
    sgl_err_too_many_planes,
    sgl_err_no_convex,
    sgl_err_no_mesh,
    sgl_err_bad_index,
    sgl_err_failed_init,
    sgl_err_bad_device,
    sgl_err_texture_memory_full,
    sgl_err_colinear_plane_points,
    sgl_err_no_board_found,
    sgl_err_no_library_found,

    sgl_warn_colinear_face_points = SGL_FIRST_WARNING,
    sgl_warn_colinear_uvs,
    sgl_warn_large_uvs,
    sgl_warn_noncoplanar_quad
};

enum {
    sgl_err_ddraw_not_available = -1024,
    sgl_err_mode_already_defined,
    sgl_err_insufficient_surface_memory,
    sgl_err_graphics_not_capable,
    sgl_err_display_mode_not_supported,
    sgl_err_illegal_address,
    sgl_err_bad_hwnd,
    sgl_err_bad_ddraw_vblank,
    sgl_err_bad_ddraw_flip_status,
    sgl_err_bad_ddraw_flip,
    sgl_err_bad_ddraw_vblank_status,
    sgl_err_bad_ddraw_vblank_wait,
    sgl_err_bad_ddraw_restore,
    sgl_err_bad_ddraw_lock,
    sgl_err_bad_ddraw_unlock,
    sgl_err_bad_ddraw_bltfill,
    sgl_err_bad_ddraw_close,
    sgl_err_bad_ddraw_getcaps,
    sgl_err_bad_ddraw_cooperate,
    sgl_err_bad_ddraw_modechange,
    sgl_err_in_address_callback,
    sgl_err_graphics_locked_out,
    sgl_err_pixel_format_not_supported
};

typedef int      sgl_bool;
typedef float    sgl_vector[3];
typedef float    sgl_2d_vec[2];
typedef float    sgl_colour[3];
typedef int      sgl_name;

typedef int8_t   sgl_int8;
typedef uint8_t  sgl_uint8;
typedef int16_t  sgl_int16;
typedef uint16_t sgl_uint16;
typedef int32_t  sgl_int32;
typedef uint32_t sgl_uint32;
typedef unsigned int sgl_uint;

typedef enum {
    sgl_device_16bit = 0,
    sgl_device_24bit = 1
} sgl_device_colour_types;

typedef enum {
    SGL_STRING = 0,
    SGL_INT32  = 1
} SGLINIDATATYPE;

typedef struct tag_map_pixel {
    unsigned char red;
    unsigned char green;
    unsigned char blue;
    unsigned char alpha; /* 0 = opaque, 255 = transparent */
} sgl_map_pixel;

typedef struct {
    char           id[4]; /* "IMAP" */
    int            x_dim;
    int            y_dim;
    sgl_map_pixel *pixels;
} sgl_intermediate_map;

typedef struct {
    sgl_uint32 u32StructSize;
    sgl_uint16 free32_8bit;
    sgl_uint16 free64_8bit;
    sgl_uint16 free128_8bit;
    sgl_uint16 free256_8bit;
    sgl_uint16 free32_16bit;
    sgl_uint16 free64_16bit;
    sgl_uint16 free128_16bit;
    sgl_uint16 free256_16bit;
    sgl_uint16 free32_16bit_mipmap;
    sgl_uint16 free64_16bit_mipmap;
    sgl_uint16 free128_16bit_mipmap;
    sgl_uint16 free256_16bit_mipmap;
    sgl_uint32 u32OtherFreeMem;
    sgl_uint32 u32LargestOtherFreeMem;
} sgl_texture_mem_info;

typedef enum {
    sgl_map_16bit = 0,
    sgl_map_16bit_mm,
    sgl_map_8bit,
    sgl_map_trans16,
    sgl_map_trans16_mm
} sgl_map_types;

typedef enum {
    sgl_map_32x32 = 0,
    sgl_map_64x64,
    sgl_map_128x128,
    sgl_map_256x256
} sgl_map_sizes;

typedef enum {
    sgl_mipmap_generate_none = 0,
    sgl_mipmap_generate_2x2,
    sgl_mipmap_generate_4x4
} sgl_mipmap_generation_options;

typedef enum {
    sgl_smap_plane    = 1,
    sgl_smap_cylinder = 2,
    sgl_smap_sphere   = 3
} sgl_smap_types;

typedef enum {
    sgl_omap_obj_normal   = (1 << 2),
    sgl_omap_inter_normal = (2 << 2),
    sgl_omap_reflection   = (3 << 2),
    sgl_omap_transmission = (4 << 2)
} sgl_omap_types;

typedef enum {
    sgl_no_cull        = 0,
    sgl_cull_anticlock = 1,
    sgl_cull_clockwise = 2
} sgl_cull_mode;

typedef enum {
    sgl_dumplist_instances = 0x1
} sgl_dumplist_types;

typedef struct tag_collision_data {
    sgl_bool   collision;
    int        object_name;
    int        object_plane;
    sgl_vector normal;
    float      d;
    int        path_length;
    int        path[SGL_MAX_PATH];
} sgl_collision_data;

typedef enum {
    sgl_tf_point_sample = 0x0,
    sgl_tf_adapt_bilin  = 0x1,
    sgl_tf_bilinear     = 0x2
} sgl_texture_filter_type;

typedef struct {
    char *library;
    char *required_header;
} sgl_versions;

typedef struct {
    int        BytesPerPixel;
    sgl_uint32 RedMask;
    sgl_uint32 GreenMask;
    sgl_uint32 BlueMask;
    sgl_uint32 AlphaMask;
    sgl_uint32 RESERVED1;
    sgl_uint32 RESERVED2;
    sgl_uint32 RESERVED3;
    sgl_uint32 RESERVED4;
    sgl_bool   Alpha0IsOpaque;
} sgl_direct_pixformat_struct;

typedef enum {
    sgl_direct_src_use_pixformat = 0,
    sgl_direct_src_4444,
    sgl_direct_src_555,
    sgl_direct_src_1555,
    sgl_direct_src_555CK,
    sgl_direct_src_565,
    sgl_direct_src_565CK,
    sgl_direct_src_fast_palette_4444,
    sgl_direct_src_fast_palette_555
} sgl_direct_srctype;

typedef enum {
    SGLTT_GOURAUD           = 0x00000001u,
    SGLTT_TEXTURE           = 0x00000002u,
    SGLTT_HIGHLIGHT         = 0x00000004u,
    SGLTT_GLOBALTRANS       = 0x00000020u,
    SGLTT_WRAPU             = 0x00000040u,
    SGLTT_WRAPV             = 0x00000080u,
    SGLTT_VERTEXTRANS       = 0x00000200u,
    SGLTT_MIPMAPOFFSET      = 0x00000400u,
    SGLTT_FACESIND3DFORMAT  = 0x00000800u,
    SGLTT_USED3DSTRIPFLAGS  = 0x00001000u,
    SGLTT_DISABLEZBUFFER    = 0x00002000u,
    SGLTT_AVERAGECOLOUR     = 0x00004000u,
    SGLTT_VERTEXFOG         = 0x00008000u,
    SGLTT_TRANSBACKGROUND   = 0x00010000u,
    SGLTT_NEWPASSPERTRI     = 0x00020000u,
    SGLTT_OPAQUE            = 0x00040000u,
    SGLTT_BILINEAR          = 0x00080000u,
    SGLTT_NONPERSPTEX       = 0x00200000u,
    SGLTT_BOGUSINVZPROVIDED = 0x00400000u,
    SGLTT_DISABLEDITHERING  = 0x00800000u,
    SGLTT_SELECTTRANSSORT   = 0x08000000u,
    SGLTT_DEPTHBIAS         = 0x10000000u,
    SGLTT_DIRECT_EXTENSIONS = 0x40000000u,
    SGLTT_HAL_RESERVED      = 0x80000000u
} SGLTRIANGLETYPE;

typedef enum {
    NO_SHADOWS_OR_LIGHTVOLS = 0,
    ENABLE_SHADOWS          = 1,
    ENABLE_LIGHTVOLS        = 2
} SGLSHADOWTYPE;

typedef enum {
    ALWAYS_RENDER_ALL_REGIONS = 0,
    DONT_RENDER_EMPTY_REGIONS = 1
} SGLRENDERREGIONS;

typedef enum {
    NO_SORT   = 1,
    MINZ_SORT = 3
} SGLTRANSSORT;

typedef struct tagSGLCONTEXT {
    sgl_bool                 bFogOn;
    float                    fFogR, fFogG, fFogB;
    sgl_uint32               u32FogDensity;
    sgl_bool                 bCullBackfacing;
    sgl_uint32               u32Flags;
    int                      nTextureName;
    float                    RESERVED;
    sgl_bool                 bDoClipping;
    sgl_colour               cBackgroundColour;
    SGLSHADOWTYPE            eShadowLightVolMode;
    union {
        float      fShadowBrightness;
        sgl_uint32 u32LightVolColour;
    } u;
    sgl_bool                 bFlipU, bFlipV;
    sgl_bool                 bDoUVTimesInvW;
    int                      FirstXRegion, LastXRegion, FirstYRegion, LastYRegion;
    float                    invRegX, invRegY;
    sgl_uint32               u32GlobalTrans;
    sgl_int32                n32MipmapOffset;
    SGLRENDERREGIONS         RenderRegions;
    sgl_texture_filter_type  eFilterType;
    sgl_uint32               uLineWidth;
    float                    fBogusInvZ;
    sgl_uint32               u32Reserve1;
    SGLTRANSSORT             eTransSortMethod;
    sgl_uint32               uDepthBias;
    sgl_uint32               u32Reserve3[3];
} SGLCONTEXT, *PSGLCONTEXT;

typedef struct tagSGLVERTEX {
    float      fX;
    float      fY;
    float      fZ;
    float      fInvW;
    sgl_uint32 u32Colour;
    sgl_uint32 u32Specular;
    float      fUOverW;
    float      fVOverW;
} SGLVERTEX, *PSGLVERTEX;

NV9X_STATIC_ASSERT(sizeof(SGLVERTEX) == 32u, "SGLVERTEX must be 32 bytes");

typedef enum {
    IRC_RENDER_COMPLETE     = 0,
    IRC_RENDER_NOT_COMPLETE = 1,
    IRC_RENDER_TIMEOUT      = 2
} IRC_RESULT;

typedef struct {
    int      texture_name;
    long     user_id;
    sgl_bool loaded;
    sgl_bool needed;
    sgl_bool used_previous_render;
    int      approx_object_size;
} sgl_tex_callback_struct;

typedef void (CALL_CONV *sgl_tex_callback_func)(
    sgl_tex_callback_struct tex_data_array[],
    int num_used,
    long free_space);

typedef struct {
    char *required_sglwin32_header;
    char *sgl_vxd_rev;
    char *pci_bridge_vendor_id;
    char *pci_bridge_device_id;
    char *pci_bridge_rev;
    char *pci_bridge_irq;
    char *pci_bridge_io_base;
    char *tsp_rev;
    char *tsp_mem_size;
    char *isp_rev;
    char *mode;
    char *status;
    char *build_info;
} sgl_win_versions;

typedef struct {
    void       *pDDObject;
    void       *p3DSurfaceObject;
    void       *p3DSurfaceMemory;
    sgl_uint16  wBitsPerPixel;
    sgl_uint32  dwStride;
    sgl_uint16  wWidth;
    sgl_uint16  wHeight;
} CALLBACK_SURFACE_PARAMS, *P_CALLBACK_SURFACE_PARAMS;

typedef struct {
    void       *pMem;
    sgl_uint16  wStride;
    sgl_uint8   bBitsPerPixel;
} CALLBACK_ADDRESS_PARAMS, *P_CALLBACK_ADDRESS_PARAMS;

typedef int (CALL_CONV *PROC_2D_CALLBACK)(P_CALLBACK_SURFACE_PARAMS);
typedef int (CALL_CONV *PROC_ADDRESS_CALLBACK)(P_CALLBACK_ADDRESS_PARAMS);
typedef int (CALL_CONV *PROC_END_OF_RENDER_CALLBACK)(void);

typedef enum {
    SGL_DeviceID   = 0,
    SGL_DllHandle  = 1,
    SGL_DeviceType = 2,
    SGL_LogicalDev = 3,
    SGL_TextureIF  = 4,
    SGL_APIDev     = 5
} SGL_Globals;

#pragma pack(pop)

/*
 * Upstream MIT powervr-graphics/PowerVR-Series1 Source/sgl.h wraps all public
 * structs (including CALLBACK_SURFACE_PARAMS, CALLBACK_ADDRESS_PARAMS,
 * sgl_intermediate_map, and sgl_tex_callback_struct) in `#pragma pack(1)`
 * (line 80) through `#pragma pack()` (line 987) for all non-MIDAS_ARCADE builds.
 */
NV9X_STATIC_ASSERT(
    offsetof(CALLBACK_SURFACE_PARAMS, dwStride) == (3u * sizeof(void *) + 2u),
    "CALLBACK_SURFACE_PARAMS.dwStride must be packed (offset 14 on Win32)");
NV9X_STATIC_ASSERT(
    sizeof(CALLBACK_SURFACE_PARAMS) == (3u * sizeof(void *) + 10u),
    "CALLBACK_SURFACE_PARAMS must be packed (22 bytes on Win32)");
NV9X_STATIC_ASSERT(
    offsetof(CALLBACK_ADDRESS_PARAMS, bBitsPerPixel) == (sizeof(void *) + 2u),
    "CALLBACK_ADDRESS_PARAMS.bBitsPerPixel must be packed (offset 6 on Win32)");
NV9X_STATIC_ASSERT(
    sizeof(CALLBACK_ADDRESS_PARAMS) == (sizeof(void *) + 3u),
    "CALLBACK_ADDRESS_PARAMS must be packed (7 bytes on Win32)");
NV9X_STATIC_ASSERT(
    offsetof(sgl_intermediate_map, pixels) == 12u,
    "sgl_intermediate_map.pixels must be at offset 12");
NV9X_STATIC_ASSERT(
    sizeof(sgl_intermediate_map) == (12u + sizeof(void *)),
    "sgl_intermediate_map must be packed (16 bytes on Win32)");
NV9X_STATIC_ASSERT(
    offsetof(sgl_tex_callback_struct, loaded) == (4u + sizeof(long)),
    "sgl_tex_callback_struct.loaded must be packed (offset 8 on Win32)");
NV9X_STATIC_ASSERT(
    sizeof(sgl_tex_callback_struct) == (20u + sizeof(long)),
    "sgl_tex_callback_struct must be packed (24 bytes on Win32)");

#define SGL_STATUS_RENDER_BUSY           1u
#define NV9X_PVR_STATUS_ERROR            0x80000000u /* busy bit 0 cleared */

/* NV9X PowerVR backend pass ordering (strictly 1..4). */
#define NV9X_PVR_PASS_ORDER_OPAQUE       0u
#define NV9X_PVR_PASS_ORDER_PUNCHTHROUGH 1u
#define NV9X_PVR_PASS_ORDER_TRANSLUCENT  2u
#define NV9X_PVR_PASS_ORDER_SHADOW_VOL   3u

/* Depth / stencil hardware encodings emitted on NV9X_SUBC_3D. */
#define NV9X_PVR_DEPTH_FMT_D32FS8        0x0000000Au /* D32_FLOAT_S8X24_UINT */
#define NV9X_PVR_CMP_NEVER               0u
#define NV9X_PVR_CMP_LESS                1u
#define NV9X_PVR_CMP_EQUAL               2u
#define NV9X_PVR_CMP_LEQUAL              3u
#define NV9X_PVR_CMP_GREATER             4u
#define NV9X_PVR_CMP_NOTEQUAL            5u
#define NV9X_PVR_CMP_GEQUAL              6u
#define NV9X_PVR_CMP_ALWAYS              7u

#define NV9X_PVR_STENCIL_KEEP            0u
#define NV9X_PVR_STENCIL_ZERO            1u
#define NV9X_PVR_STENCIL_REPLACE         2u
#define NV9X_PVR_STENCIL_INCR_WRAP       6u
#define NV9X_PVR_STENCIL_DECR_WRAP       7u

/* NV9X PowerVR pushbuffer methods (emitted on NV9X_SUBC_3D). */
#define NV9X_PVR_METH_SET_OBJECT         0x0000u
#define NV9X_PVR_METH_RT_BIND_ZERO_COPY  0x0A00u
#define NV9X_PVR_METH_RT_ADDR_HI         0x0A04u
#define NV9X_PVR_METH_RT_STRIDE          0x0A08u
#define NV9X_PVR_METH_RT_DIM             0x0A0Cu
#define NV9X_PVR_METH_RT_BPP             0x0A10u
#define NV9X_PVR_METH_DEPTH_FORMAT       0x0A20u
#define NV9X_PVR_METH_DEPTH_FUNC         0x0A24u
#define NV9X_PVR_METH_DEPTH_CLEAR_VAL    0x0A28u
#define NV9X_PVR_METH_DEPTH_RANGE_MIN    0x0A2Cu
#define NV9X_PVR_METH_DEPTH_RANGE_MAX    0x0A30u
#define NV9X_PVR_METH_DEPTH_WRITE_EN     0x0A34u
#define NV9X_PVR_METH_CLEAR_COLOR_R      0x0A40u
#define NV9X_PVR_METH_CLEAR_COLOR_G      0x0A44u
#define NV9X_PVR_METH_CLEAR_COLOR_B      0x0A48u
#define NV9X_PVR_METH_FOG_STATE          0x0A50u
#define NV9X_PVR_METH_FOG_COLOR          0x0A54u
#define NV9X_PVR_METH_PASS_BEGIN         0x0A60u
#define NV9X_PVR_METH_BLEND_ENABLE       0x0A64u
#define NV9X_PVR_METH_ALPHA_TEST_ENABLE  0x0A68u
#define NV9X_PVR_METH_BIND_SHADER        0x0A70u
#define NV9X_PVR_METH_SHADER_HASH_LO     0x0A74u
#define NV9X_PVR_METH_SHADER_HASH_HI     0x0A78u
#define NV9X_PVR_METH_SHADER_MODE        0x0A7Cu
#define NV9X_PVR_METH_STENCIL_ENABLE     0x0A80u
#define NV9X_PVR_METH_STENCIL_TWOSIDED   0x0A84u
#define NV9X_PVR_METH_STENCIL_FRONT_FUNC 0x0A88u
#define NV9X_PVR_METH_STENCIL_FRONT_ZFAIL 0x0A8Cu
#define NV9X_PVR_METH_STENCIL_BACK_FUNC  0x0A90u
#define NV9X_PVR_METH_STENCIL_BACK_ZFAIL 0x0A94u
#define NV9X_PVR_METH_STENCIL_MASK       0x0A98u
#define NV9X_PVR_METH_SHADOW_RESOLVE     0x0A9Cu
#define NV9X_PVR_METH_CULL_ENABLE        0x0AA0u
#define NV9X_PVR_METH_BEGIN_DRAW         0x0AB0u
#define NV9X_PVR_METH_VERTEX_DATA        0x0AC0u
#define NV9X_PVR_METH_END_DRAW           0x0AF0u

/* AMPERE_DMA_COPY_B (0xC7B5) readback methods (emitted on NV9X_SUBC_CE). */
#define NV9X_PVR_METH_CE_SET_OBJECT      0x0000u
#define NV9X_PVR_METH_CE_SRC_ADDR_LO     0x0400u
#define NV9X_PVR_METH_CE_SRC_ADDR_HI     0x0404u
#define NV9X_PVR_METH_CE_DST_ADDR_LO     0x0408u
#define NV9X_PVR_METH_CE_DST_ADDR_HI     0x040Cu
#define NV9X_PVR_METH_CE_PITCH_OUT       0x0418u
#define NV9X_PVR_METH_CE_LINE_LENGTH     0x041Cu
#define NV9X_PVR_METH_CE_LINE_COUNT      0x0420u
#define NV9X_PVR_METH_CE_LAUNCH          0x0300u

#define NV9X_PVR_TEX_HEAP_BYTES          (4u * 1024u * 1024u)
#define NV9X_PVR_MAX_DEVICES             8u
#define NV9X_PVR_MAX_VIEWPORTS           16u
#define NV9X_PVR_MAX_CAMERAS             16u
#define NV9X_PVR_MAX_LISTS               64u
#define NV9X_PVR_MAX_TRANSFORMS          64u
#define NV9X_PVR_MAX_CONVEX              64u
#define NV9X_PVR_MAX_MESHES              64u
#define NV9X_PVR_MAX_MATERIALS           64u
#define NV9X_PVR_MAX_LIGHTS              32u
#define NV9X_PVR_MAX_TEXTURES            256u
#define NV9X_PVR_MAX_DETAILS             32u
#define NV9X_PVR_MAX_POINTS              64u
#define NV9X_PVR_MAX_PASS_LOG            64u
#define NV9X_PVR_MAX_BMP_TEX             64u
#define NV9X_PVR_INI_PATH_MAX            512u

typedef int (*nv9x_pvr_ioctl_fn)(void *user_ctx, uint32_t code,
                                 const void *in_buf, uint32_t in_len,
                                 void *out_buf, uint32_t out_len,
                                 uint32_t *bytes_ret);

typedef struct nv9x_pvr_batch {
    uint32_t   pass_order;       /* NV9X_PVR_PASS_ORDER_* */
    uint32_t   prim_type;        /* 0=tri, 1=point, 2=line */
    uint32_t   vert_offset;
    uint32_t   vert_count;
    uint32_t   seq_index;
    uint32_t   flags;            /* SGLTT_* */
    int        texture_name;
    uint8_t    fog_on;
    uint8_t    cull_backfacing;
    uint8_t    is_light_vol;
    uint8_t    bilinear;
    float      min_inv_w;
    float      centroid_inv_w;
    float      shadow_brightness;
    uint32_t   light_vol_colour;
    uint32_t   fog_colour_packed;
} nv9x_pvr_batch_t;

typedef struct nv9x_pvr_device {
    uint8_t                 used;
    int                     device_number;
    int                     x_dim;
    int                     y_dim;
    sgl_device_colour_types mode;
    sgl_bool                double_buffer;
} nv9x_pvr_device_t;

typedef struct nv9x_pvr_viewport {
    uint8_t used;
    int     parent_device;
    int     left, top, right, bottom;
    float   cam_left, cam_top, cam_right, cam_bottom;
} nv9x_pvr_viewport_t;

typedef struct nv9x_pvr_camera {
    uint8_t    used;
    float      zoom_factor;
    float      foreground;
    float      inv_background;
    sgl_colour fog_colour;
    float      fog_density;
    sgl_colour bg_colour;
} nv9x_pvr_camera_t;

typedef struct nv9x_pvr_list {
    uint8_t  used;
    sgl_bool preserve_state;
    sgl_bool separate_list;
    sgl_bool ignored;
    int      parent;
    int      mesh_count;
    int      convex_count;
} nv9x_pvr_list_t;

typedef struct nv9x_pvr_transform {
    uint8_t used;
    float   tx, ty, tz;
    float   sx, sy, sz;
    float   rx, ry, rz, rangle;
} nv9x_pvr_transform_t;

typedef struct nv9x_pvr_plane {
    sgl_vector p[3];
    sgl_vector n[3];
    sgl_2d_vec uv[3];
    sgl_bool   invisible;
    sgl_bool   shadow_limit;
} nv9x_pvr_plane_t;

typedef struct nv9x_pvr_convex {
    uint8_t           used;
    uint8_t           hidden;
    uint8_t           is_light_vol;
    uint8_t           is_shadow_vol;
    int               light_name;
    int               plane_count;
    nv9x_pvr_plane_t *planes;
} nv9x_pvr_convex_t;

typedef struct nv9x_pvr_mesh_vert {
    sgl_vector pos;
    sgl_vector normal;
    sgl_2d_vec uv;
} nv9x_pvr_mesh_vert_t;

typedef struct nv9x_pvr_mesh_face {
    int num_verts;
    int idx[SGL_MAX_FACE_VERTS];
} nv9x_pvr_mesh_face_t;

typedef struct nv9x_pvr_mesh {
    uint8_t               used;
    sgl_cull_mode         cull_mode;
    int                   vert_count;
    int                   vert_cap;
    nv9x_pvr_mesh_vert_t *verts;
    int                   face_count;
    int                   face_cap;
    nv9x_pvr_mesh_face_t *faces;
} nv9x_pvr_mesh_t;

typedef struct nv9x_pvr_material {
    uint8_t    used;
    sgl_bool   local;
    sgl_colour ambient;
    sgl_colour diffuse;
    sgl_colour specular;
    int        shininess;
    sgl_colour glow;
    float      opacity;
    int        texture_name;
    sgl_bool   flip_u;
    sgl_bool   flip_v;
    sgl_bool   eff_ambient;
    sgl_bool   eff_diffuse;
    sgl_bool   eff_specular;
    sgl_bool   eff_glow;
} nv9x_pvr_material_t;

typedef struct nv9x_pvr_light {
    uint8_t    used;
    int        type; /* 0=ambient, 1=parallel, 2=point */
    sgl_colour colour;
    sgl_vector direction;
    sgl_vector position;
    int        concentration;
    sgl_bool   relative;
    sgl_bool   on;
    sgl_bool   casts_shadows;
    sgl_bool   smooth_highlights;
} nv9x_pvr_light_t;

typedef struct nv9x_pvr_texture {
    uint8_t       used;
    uint8_t       cached;
    uint8_t       loaded;
    uint8_t       has_punchthrough;
    long          user_id;
    sgl_map_types map_type;
    sgl_map_sizes map_size;
    int           dim;
    uint32_t      mem_bytes;
} nv9x_pvr_texture_t;

typedef struct nv9x_pvr_detail {
    uint8_t    used;
    sgl_vector box1;
    sgl_vector box2;
    int        models[3];
    int        change_sizes[2];
} nv9x_pvr_detail_t;

typedef struct nv9x_pvr_point {
    uint8_t    used;
    sgl_vector offset;
    sgl_bool   collision_check;
} nv9x_pvr_point_t;

typedef struct nv9x_pvr_ctx {
    nv9x_config_t           cfg;
    uint8_t                 sm_arch;
    uint8_t                 initialized;
    uint8_t                 in_frame;
    uint8_t                 ddraw_mode;
    uint8_t                 address_mode;
    uint8_t                 ddraw_zero_copy_bound;
    uint8_t                 last_full_rgb_gouraud;
    uint8_t                 pad0;
    uint32_t                chan_handle;

    /* Error queue (earliest & most recent). */
    int                     err_earliest;
    int                     err_latest;

    /* INI override path (for deterministic host tests or custom install). */
    char                    ini_path[NV9X_PVR_INI_PATH_MAX];
    uint8_t                 has_ini_path;

    /* Active frame state. */
    SGLSHADOWTYPE           frame_shadow_mode;
    SGLTRANSSORT            trans_sort_mode;
    sgl_colour              bg_colour;
    sgl_bool                frame_fog_on;
    float                   frame_fog_r, frame_fog_g, frame_fog_b;
    uint32_t                frame_fog_density;
    uint32_t                width;
    uint32_t                height;
    uint32_t                bpp;
    uint32_t                region_x;
    uint32_t                region_y;

    /* Quality settings. */
    sgl_bool                qual_smooth;
    sgl_bool                qual_texturing;
    sgl_bool                qual_collision;
    sgl_bool                qual_collision_offscreen;
    sgl_bool                qual_shadows;
    sgl_bool                qual_fog;
    sgl_bool                qual_dither;
    sgl_texture_filter_type qual_tex_filter;
    sgl_bool                pseudo_multishadows;
    sgl_colour              pseudo_shadow_colour;

    /* Wrapping state. */
    sgl_smap_types          smap_type;
    float                   smap_su, smap_sv, smap_ou, smap_ov, smap_r;
    sgl_omap_types          omap_type;
    float                   omap_ri;

    /* DirectDraw / address-mode / EOR callbacks. */
    void                   *ddraw_hwnd;
    PROC_2D_CALLBACK        ddraw_callback;
    CALLBACK_SURFACE_PARAMS ddraw_surface;
    PROC_ADDRESS_CALLBACK   addr_callback;
    CALLBACK_ADDRESS_PARAMS addr_params;
    sgl_uint32              addr_status;
    sgl_uint32             *addr_status_ptr;
    PROC_END_OF_RENDER_CALLBACK eor_callback;

    /* Global process slots set via SglSetGlobal. */
    void                   *globals[6];

    /* Dynamic batch and vertex staging arrays. */
    nv9x_pvr_batch_t       *batches;
    uint32_t                batch_count;
    uint32_t                batch_cap;
    SGLVERTEX              *verts;
    uint32_t                vert_count;
    uint32_t                vert_cap;

    /* Dynamic pushbuffer storage. */
    nv9x_pb_t               pb;
    uint32_t               *pb_buf;
    uint32_t                pb_cap_dwords;

    /* Shader compiler cache & telemetry. */
    nv9x_shader_cache_t     shader_cache;
    uint64_t                last_shader_hash;
    uint32_t                frame_count;
    uint32_t                ce_readback_class;
    uint32_t                ce_readback_count;
    uint32_t                last_pass_count;
    float                   last_pass_invw_order[NV9X_PVR_MAX_PASS_LOG];

    /* Optional VxD IOCTL transport callback. */
    nv9x_pvr_ioctl_fn       ioctl_fn;
    void                   *ioctl_ctx;

    /* RNG state. */
    uint32_t                rng_state;

    /* Texture heap and callback. */
    uint32_t                tex_heap_total;
    uint32_t                tex_heap_used;
    sgl_tex_callback_func   tex_cb;
    sgl_tex_callback_struct *tex_cb_array;
    int                     tex_cb_size;

    /* Retained-mode object tables. */
    int                     cur_list;
    int                     cur_transform;
    int                     cur_convex;
    int                     cur_mesh;
    int                     cur_material;
    int                     next_name;
    nv9x_pvr_device_t       devices[NV9X_PVR_MAX_DEVICES];
    nv9x_pvr_viewport_t     viewports[NV9X_PVR_MAX_VIEWPORTS];
    nv9x_pvr_camera_t       cameras[NV9X_PVR_MAX_CAMERAS];
    nv9x_pvr_list_t         lists[NV9X_PVR_MAX_LISTS];
    nv9x_pvr_transform_t    transforms[NV9X_PVR_MAX_TRANSFORMS];
    nv9x_pvr_convex_t       convexes[NV9X_PVR_MAX_CONVEX];
    nv9x_pvr_mesh_t         meshes[NV9X_PVR_MAX_MESHES];
    nv9x_pvr_material_t     materials[NV9X_PVR_MAX_MATERIALS];
    nv9x_pvr_light_t        lights[NV9X_PVR_MAX_LIGHTS];
    nv9x_pvr_texture_t      textures[NV9X_PVR_MAX_TEXTURES];
    nv9x_pvr_detail_t       details[NV9X_PVR_MAX_DETAILS];
    nv9x_pvr_point_t        points[NV9X_PVR_MAX_POINTS];
    int                     bmp_tex_ids[NV9X_PVR_MAX_BMP_TEX];
    int                     bmp_tex_count;
} nv9x_pvr_ctx_t;

/* Backend & lifecycle API (used by sgl_frontend.c and unit tests). */
int  nv9x_pvr_ctx_init(nv9x_pvr_ctx_t *ctx, const nv9x_config_t *cfg,
                       uint8_t sm_arch);
void nv9x_pvr_ctx_destroy(nv9x_pvr_ctx_t *ctx);
void nv9x_pvr_ctx_set_transport(nv9x_pvr_ctx_t *ctx,
                                nv9x_pvr_ioctl_fn fn, void *user_ctx);
void nv9x_pvr_ctx_set_ini_path(nv9x_pvr_ctx_t *ctx, const char *path);
void nv9x_pvr_set_error(nv9x_pvr_ctx_t *ctx, int err);
void nv9x_pvr_begin_frame(nv9x_pvr_ctx_t *ctx, const SGLCONTEXT *sc);
int  nv9x_pvr_record_batch(nv9x_pvr_ctx_t *ctx, const SGLCONTEXT *sc,
                           uint32_t prim_type, const SGLVERTEX *verts,
                           uint32_t vert_count, int is_shadow_vol);
int  nv9x_pvr_submit_frame(nv9x_pvr_ctx_t *ctx);
int  nv9x_pvr_texture_has_punchthrough(const nv9x_pvr_ctx_t *ctx, int tex_name);

/* Default active context management. */
nv9x_pvr_ctx_t *nv9x_pvr_get_default_ctx(void);
void            nv9x_pvr_set_default_ctx(nv9x_pvr_ctx_t *ctx);

/* INI helpers (implemented in sgl_ini.c). */
sgl_bool nv9x_pvr_ini_get_string(const nv9x_pvr_ctx_t *ctx,
                                 char *return_data, int return_size,
                                 const char *default_val,
                                 const char *section, const char *entry);
sgl_bool nv9x_pvr_ini_get_int(const nv9x_pvr_ctx_t *ctx,
                              sgl_int32 *return_data,
                              sgl_int32 default_val,
                              const char *section, const char *entry);
size_t   nv9x_pvr_ini_format_default(const nv9x_config_t *cfg,
                                     char *buf, size_t cap);

/* Complete 142 Matrox m3D 4.1.1.5 exported SGL.DLL prototypes. */
sgl_intermediate_map CALL_CONV ConvertBMPtoSGL(char *filename, sgl_bool Translucent);
void CALL_CONV FreeAllBMPTextures(void);
void CALL_CONV FreeBMPTexture(int nTextureName);
void CALL_CONV FreeSglBinTextures(int noBMPTextures, int *BMPTextureIDs);
int CALL_CONV LoadBMPTexture(char *pszFilename, sgl_bool bTranslucent,
                             sgl_mipmap_generation_options generate_mipmap,
                             sgl_bool dither);
int CALL_CONV LoadSglBin(char *pszFileName, int *noMeshes, int **meshIDs,
                         int *noMaterials, int **materialIDs,
                         int *noBMPTextures, int **BMPTextureIDs);
void CALL_CONV SglSetGlobal(SGL_Globals eGlobal, void *pValue);
void CALL_CONV TexasWriteBMP(char *filename);
void CALL_CONV sgl_add_face(int num_face_points, int *vertex_ids);
void CALL_CONV sgl_add_plane(sgl_vector surface_point, sgl_vector point2,
                             sgl_vector point3, sgl_bool invisible,
                             sgl_vector normal1, sgl_vector normal2,
                             sgl_vector normal3, sgl_2d_vec uv1,
                             sgl_2d_vec uv2, sgl_2d_vec uv3);
void CALL_CONV sgl_add_shadow_limit_plane(sgl_vector surface_point,
                                          sgl_vector normal);
void CALL_CONV sgl_add_simple_plane(sgl_vector surface_point,
                                    sgl_vector normal, sgl_bool invisible);
void CALL_CONV sgl_add_vertices(int num_to_add, sgl_vector *vertices,
                                sgl_vector *vertex_normals,
                                sgl_2d_vec *vertex_uvs);
void CALL_CONV sgl_attach_list(int list_name);
int CALL_CONV sgl_create_ambient_light(sgl_bool generate_name,
                                       sgl_colour colour, sgl_bool relative);
int CALL_CONV sgl_create_cached_texture(long user_id);
int CALL_CONV sgl_create_camera(float zoom_factor, float foreground,
                                float inv_background);
int CALL_CONV sgl_create_convex(sgl_bool generate_name);
int CALL_CONV sgl_create_detail_levels(sgl_bool generate_name,
                                       sgl_vector box_corner1,
                                       sgl_vector box_corner2,
                                       int models[3], int change_sizes[2]);
int CALL_CONV sgl_create_extruded_poly(int numpoints, float point_list[][2],
                                       float depth, sgl_bool bName,
                                       sgl_bool bSmoothShade,
                                       sgl_bool bTexture);
int CALL_CONV sgl_create_hidden_convex(sgl_bool bGenerateName);
int CALL_CONV sgl_create_light_volume(const sgl_bool bGenerateName,
                                      const sgl_bool bLightVol,
                                      const int LightName);
int CALL_CONV sgl_create_list(sgl_bool generate_name, sgl_bool preserve_state,
                              sgl_bool separate_list);
int CALL_CONV sgl_create_material(sgl_bool generate_name,
                                  sgl_bool param_is_local);
int CALL_CONV sgl_create_mesh(sgl_bool generate_name);
int CALL_CONV sgl_create_parallel_light(sgl_bool generate_name,
                                        sgl_colour colour,
                                        sgl_vector direction,
                                        sgl_bool casts_shadows,
                                        sgl_bool smooth_highlights);
int CALL_CONV sgl_create_point(sgl_vector offset, sgl_bool collision_check);
int CALL_CONV sgl_create_point_light(sgl_bool generate_name,
                                     sgl_colour colour, sgl_vector direction,
                                     sgl_vector position, int concentration,
                                     sgl_bool casts_shadows,
                                     sgl_bool smooth_highlights);
int CALL_CONV sgl_create_prism(float height, float radius, int num_sides,
                               sgl_bool bName, sgl_bool bSmoothShade,
                               sgl_bool bTexture);
int CALL_CONV sgl_create_screen_device(int device_number, int x_dimension,
                                       int y_dimension,
                                       sgl_device_colour_types device_mode,
                                       sgl_bool double_buffer);
int CALL_CONV sgl_create_rectprism(float x, float y, float z, sgl_bool bName,
                                   sgl_bool bTexture);
int CALL_CONV sgl_create_sphere(int sph_type, float radius, int num_sides,
                                sgl_bool bName, sgl_bool bSmoothShade,
                                sgl_bool bTexture);
int CALL_CONV sgl_create_texture(sgl_map_types map_type, sgl_map_sizes map_size,
                                 sgl_mipmap_generation_options generate_mipmap,
                                 sgl_bool dither,
                                 const sgl_intermediate_map *pixel_data,
                                 const sgl_intermediate_map *filtered_maps[]);
int CALL_CONV sgl_create_transform(sgl_bool generate_name);
int CALL_CONV sgl_create_viewport(int parent_device, int left, int top,
                                  int right, int bottom, float cam_rect_left,
                                  float cam_rect_top, float cam_rect_right,
                                  float cam_rect_bottom);
void CALL_CONV sgl_delete_all_textures(void);
void CALL_CONV sgl_delete_device(int device_name);
void CALL_CONV sgl_delete_face(int face);
void CALL_CONV sgl_delete_list(int list_name);
void CALL_CONV sgl_delete_mesh(int mesh_name);
void CALL_CONV sgl_delete_plane(int plane_index);
void CALL_CONV sgl_delete_texture(int texture_name);
void CALL_CONV sgl_delete_vertex(int vertex);
void CALL_CONV sgl_delete_viewport(int viewport);
void CALL_CONV sgl_detach_list(int list_name);
void CALL_CONV sgl_direct_set_texture(int TextureName, int MapLevel,
                                      sgl_map_types NewMapType,
                                      sgl_direct_srctype EnumSrcType,
                                      int SrcX, int SrcY,
                                      const void *pPixelData,
                                      sgl_uint32 StrideInUINT32,
                                      const sgl_direct_pixformat_struct *pPixFormat,
                                      sgl_bool UseChromaKey,
                                      sgl_uint32 ChromaColourOrIndex,
                                      const void *Palette);
void CALL_CONV sgl_dump_list(int listname, FILE *outfile,
                             sgl_uint32 traverse_flags);
void CALL_CONV sgl_free_pixels(sgl_intermediate_map *imap);
int CALL_CONV sgl_get_camera(int name, float *zoom_factor, float *foreground,
                             float *inv_background);
int CALL_CONV sgl_get_detail_levels(int name, sgl_vector box_corner1,
                                    sgl_vector box_corner2, int models[3],
                                    int change_sizes[2]);
int CALL_CONV sgl_get_device(int device_name, int *device_number,
                             int *x_dimension, int *y_dimension,
                             sgl_device_colour_types *device_mode,
                             sgl_bool *double_buffer);
void CALL_CONV sgl_get_errors(int *earliest_error, int *most_recent_error);
int CALL_CONV sgl_get_face(int face, int *vertex_indices);
unsigned long CALL_CONV sgl_get_free_texture_mem(void);
void CALL_CONV sgl_get_free_texture_mem_info(sgl_texture_mem_info *info);
sgl_bool CALL_CONV sgl_get_ini_int(sgl_int32 *ReturnData,
                                   sgl_int32 DefaultDataValue,
                                   char *Section, char *Entry);
sgl_bool CALL_CONV sgl_get_ini_string(char *ReturnData, int ReturnSize,
                                      char *DefaultDataValue,
                                      char *Section, char *Entry);
sgl_versions * CALL_CONV sgl_get_versions(void);
int CALL_CONV sgl_get_vertex(int vertex, sgl_vector position,
                             sgl_vector normal, sgl_2d_vec uv);
int CALL_CONV sgl_get_viewport(int viewport, int *left, int *top,
                               int *right, int *bottom, float *cam_rect_left,
                               float *cam_rect_top, float *cam_rect_right,
                               float *cam_rect_bottom);
sgl_win_versions * CALL_CONV sgl_get_win_versions(void);
void CALL_CONV sgl_instance_substitutions(int num_subs, int *instance_params);
void CALL_CONV sgl_load_cached_texture(int name, sgl_map_types map_type,
                                       sgl_map_sizes map_size,
                                       sgl_mipmap_generation_options generate_mipmap,
                                       sgl_bool dither,
                                       const sgl_intermediate_map *pixel_data,
                                       const sgl_intermediate_map *filtered_maps[],
                                       sgl_bool overide_prepocessed_type);
void CALL_CONV sgl_modify_convex(int name, sgl_bool clear);
void CALL_CONV sgl_modify_list(int list_name, sgl_bool clear_list);
void CALL_CONV sgl_modify_material(int name, sgl_bool clear_material);
void CALL_CONV sgl_modify_mesh(int mesh_name, sgl_bool clear_mesh);
void CALL_CONV sgl_modify_transform(int name, sgl_bool clear_transform);
void CALL_CONV sgl_new_translucent(void);
int CALL_CONV sgl_num_face_vertices(int face);
int CALL_CONV sgl_num_faces(void);
int CALL_CONV sgl_num_vertices(void);
int CALL_CONV sgl_plane_count(void);
void CALL_CONV sgl_position_light(int name);
void CALL_CONV sgl_position_point(int name);
int CALL_CONV sgl_preprocess_texture(sgl_map_types map_type,
                                     sgl_map_sizes map_size,
                                     sgl_mipmap_generation_options generate_mipmap,
                                     sgl_bool dither,
                                     const sgl_intermediate_map *src_pixel_data,
                                     const sgl_intermediate_map *filtered_maps[],
                                     sgl_intermediate_map *processed_map);
void CALL_CONV sgl_pseudo_multishadows(sgl_bool enable, sgl_colour colour);
void CALL_CONV sgl_qual_collision_detection(const sgl_bool enable,
                                            const sgl_bool enable_offscreen);
void CALL_CONV sgl_qual_dither(const sgl_bool enable);
void CALL_CONV sgl_qual_fog(const sgl_bool enable);
void CALL_CONV sgl_qual_generate_shadows(const sgl_bool enable);
void CALL_CONV sgl_qual_smooth_shading(const sgl_bool enable);
void CALL_CONV sgl_qual_texture_filter(const sgl_texture_filter_type type);
void CALL_CONV sgl_qual_texturing(const sgl_bool enable);
int CALL_CONV sgl_query_point(int name, sgl_vector point_pos,
                              sgl_collision_data *collision_data);
long CALL_CONV sgl_rand(void);
void CALL_CONV sgl_register_api(sgl_uint32 uMagicNum);
void CALL_CONV sgl_register_texture_callback(sgl_tex_callback_func func,
                                             sgl_tex_callback_struct tex_data_array[],
                                             int array_size);
void CALL_CONV sgl_render(const int viewport_or_device,
                          const int camera_or_list,
                          const sgl_bool swap_buffers);
int CALL_CONV sgl_revolve_polygon(int nNoPoints, float pt[][2], int nNoSects,
                                  sgl_bool bClosed, sgl_bool nYAxis,
                                  int bSmoothShade, sgl_bool bTexture);
void CALL_CONV sgl_rotate(sgl_vector axis, float angle);
void CALL_CONV sgl_scale(float x, float y, float z);
void CALL_CONV sgl_set_ambient(sgl_colour colour);
void CALL_CONV sgl_set_ambient_light(int name, sgl_colour colour,
                                     sgl_bool relative);
void CALL_CONV sgl_set_background_colour(int camera_name, sgl_colour colour);
void CALL_CONV sgl_set_camera(int name, float zoom_factor, float foreground,
                              float inv_background);
void CALL_CONV sgl_set_cull_mode(sgl_cull_mode cull_mode);
void CALL_CONV sgl_set_detail_levels(int name, sgl_vector box_corner1,
                                     sgl_vector box_corner2, int models[3],
                                     int change_sizes[2]);
void CALL_CONV sgl_set_diffuse(sgl_colour colour);
void CALL_CONV sgl_set_face(int face, int num_vertices, int *vertex_indices);
void CALL_CONV sgl_set_fog(int camera_name, sgl_colour fog_colour,
                           float fog_density);
void CALL_CONV sgl_set_glow(sgl_colour colour);
void CALL_CONV sgl_set_ignore_list(int list_name, sgl_bool ignore);
void CALL_CONV sgl_set_omap(sgl_omap_types omap_type, float refractive_index);
void CALL_CONV sgl_set_opacity(float opacity);
void CALL_CONV sgl_set_parallel_light(int name, sgl_colour colour,
                                      sgl_vector direction,
                                      sgl_bool casts_shadows,
                                      sgl_bool smooth_highlights);
void CALL_CONV sgl_set_plane(int plane_index, sgl_vector surface_point,
                             sgl_vector point2, sgl_vector point3,
                             sgl_bool invisible, sgl_vector normal1,
                             sgl_vector normal2, sgl_vector normal3,
                             sgl_2d_vec uv1, sgl_2d_vec uv2, sgl_2d_vec uv3);
void CALL_CONV sgl_set_point(int point_name, sgl_vector offset,
                             sgl_bool collision_check);
void CALL_CONV sgl_set_point_light(int name, sgl_colour colour,
                                   sgl_vector direction, sgl_vector position,
                                   int concentration, sgl_bool casts_shadows,
                                   sgl_bool smooth_highlights);
void CALL_CONV sgl_set_simple_plane(int plane_index, sgl_vector surface_point,
                                    sgl_vector normal, sgl_bool invisible);
void CALL_CONV sgl_set_smap(sgl_smap_types smap_type, float su, float sv,
                            float ou, float ov, float r);
void CALL_CONV sgl_set_specular(sgl_colour colour, int shininess);
void CALL_CONV sgl_set_texture(int texture_name,
                               sgl_mipmap_generation_options generate_mipmap,
                               sgl_bool dither,
                               const sgl_intermediate_map *pixel_data,
                               const sgl_intermediate_map *filtered_maps[]);
void CALL_CONV sgl_set_texture_effect(sgl_bool affect_ambient,
                                      sgl_bool affect_diffuse,
                                      sgl_bool affect_specular,
                                      sgl_bool affect_glow);
int CALL_CONV sgl_set_texture_extended(int texture_name,
                                       sgl_map_types new_map_type,
                                       sgl_map_sizes new_map_size,
                                       sgl_mipmap_generation_options generate_mipmap,
                                       sgl_bool dither,
                                       const sgl_intermediate_map *pixel_data,
                                       const sgl_intermediate_map *filtered_maps[]);
void CALL_CONV sgl_set_texture_map(int texture_name, sgl_bool flip_u,
                                   sgl_bool flip_v);
void CALL_CONV sgl_set_vertex(int vertex, sgl_vector position,
                              sgl_vector normal, sgl_2d_vec uv);
int CALL_CONV sgl_set_viewport(int viewport, int left, int top,
                               int right, int bottom, float cam_rect_left,
                               float cam_rect_top, float cam_rect_right,
                               float cam_rect_bottom);
void CALL_CONV sgl_srand(unsigned long Seed);
void CALL_CONV sgl_subtract_viewport(int viewport, int removed_viewport);
void CALL_CONV sgl_switch_light(int name, sgl_bool on,
                                sgl_bool casts_shadows,
                                sgl_bool smooth_highlights);
void CALL_CONV sgl_switch_point(int name, sgl_bool enable_check);
long CALL_CONV sgl_texture_size(sgl_intermediate_map *texture_map);
void CALL_CONV sgl_to_parent(void);
void CALL_CONV sgl_translate(float x, float y, float z);
void CALL_CONV sgl_unload_cached_texture(int name);
int CALL_CONV sgl_use_address_mode(PROC_ADDRESS_CALLBACK ProcNextAddress,
                                   sgl_uint32 **pStatus);
int CALL_CONV sgl_use_ddraw_mode(void *hWnd, PROC_2D_CALLBACK Proc2d);
int CALL_CONV sgl_use_eor_callback(PROC_END_OF_RENDER_CALLBACK ProcEOR);
void CALL_CONV sgl_use_instance(int list_to_instance);
void CALL_CONV sgl_use_material_instance(int instanced_material,
                                         sgl_bool param_is_local);
IRC_RESULT CALL_CONV sgltri_isrendercomplete(PSGLCONTEXT pContext,
                                             sgl_uint32 u32Timeout);
void CALL_CONV sgltri_lines(PSGLCONTEXT pContext, int nLines,
                            sgl_uint16 pLines[][2], PSGLVERTEX pVertices);
void CALL_CONV sgltri_points(PSGLCONTEXT pContext, int nNumPoints,
                             PSGLVERTEX pVertices);
void CALL_CONV sgltri_quads(PSGLCONTEXT pContext, int nNumFaces,
                            int pFaces[][4], PSGLVERTEX pVertices);
void CALL_CONV sgltri_render(PSGLCONTEXT pContext);
sgl_bool CALL_CONV sgltri_renderstrip(PSGLCONTEXT pContext, int nStrip,
                                      int nXExtent[2]);
void CALL_CONV sgltri_rerender(PSGLCONTEXT pContext);
void CALL_CONV sgltri_shadow(PSGLCONTEXT pContext, int nNumFaces,
                             int pFaces[][3], PSGLVERTEX pVertices,
                             float fBoundingBox[2][2]);
void CALL_CONV sgltri_sprites(PSGLCONTEXT pContext, int nSprites,
                              sgl_uint16 pSprites[][2], PSGLVERTEX pVertices);
void CALL_CONV sgltri_startofframe(PSGLCONTEXT pContext);
void CALL_CONV sgltri_triangles(PSGLCONTEXT pContext, int nNumFaces,
                                int pFaces[][3], PSGLVERTEX pVertices);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_PVR_INTERNAL_H */
