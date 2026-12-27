/* SPDX-License-Identifier: MIT */
/*
 * NV9X OpenGL 1.5 / 2.1 WGL ICD & Mesa 24.3.x nvc0 Winsys Bridge.
 *
 * Targets GA102 (AMPERE_B 0xC797) and AD10x (ADA_A 0xC997) 3D channels and
 * AMPERE_DMA_COPY_B (0xC7B5, never 0xC8B5) present copy over \\.\NV9X.VXD.
 */
#ifndef NVGL9X_WINSYS_H
#define NVGL9X_WINSYS_H

#include <stddef.h>
#include <stdint.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#define NV9X_GL_API WINAPI
typedef HDC                      nv9x_gl_hdc_t;
typedef HGLRC                    nv9x_gl_hrc_t;
typedef PIXELFORMATDESCRIPTOR    nv9x_gl_pfd_t;
typedef PROC                     nv9x_gl_proc_t;
#else
#define NV9X_GL_API
typedef void                    *nv9x_gl_hdc_t;
typedef void                    *nv9x_gl_hrc_t;
typedef void (*nv9x_gl_proc_t)(void);

/* 40-byte Win32 PIXELFORMATDESCRIPTOR ABI mirror for host builds/tests. */
typedef struct nv9x_gl_pfd {
    uint16_t nSize;
    uint16_t nVersion;
    uint32_t dwFlags;
    uint8_t  iPixelType;
    uint8_t  cColorBits;
    uint8_t  cRedBits;
    uint8_t  cRedShift;
    uint8_t  cGreenBits;
    uint8_t  cGreenShift;
    uint8_t  cBlueBits;
    uint8_t  cBlueShift;
    uint8_t  cAlphaBits;
    uint8_t  cAlphaShift;
    uint8_t  cAccumBits;
    uint8_t  cAccumRedBits;
    uint8_t  cAccumGreenBits;
    uint8_t  cAccumBlueBits;
    uint8_t  cAccumAlphaBits;
    uint8_t  cDepthBits;
    uint8_t  cStencilBits;
    uint8_t  cAuxBuffers;
    uint8_t  iLayerType;
    uint8_t  bReserved;
    uint32_t dwLayerMask;
    uint32_t dwVisibleMask;
    uint32_t dwDamageMask;
} nv9x_gl_pfd_t;

#define PFD_DOUBLEBUFFER            0x00000001u
#define PFD_DRAW_TO_WINDOW          0x00000004u
#define PFD_SUPPORT_OPENGL          0x00000020u
#define PFD_TYPE_RGBA               0u
#define PFD_MAIN_PLANE              0u
#endif

#ifdef __cplusplus
extern "C" {
#endif

#define NV9X_GL_EXT_LIMIT_BYTES         4096u
#define NV9X_GL_EXT_BUF_CAP             8192u
#define NV9X_GL_VER_BUF_CAP             128u
#define NV9X_GL_PRESENT_PB_CAP          32u
#define NV9X_GL_MAX_CONTEXTS            16u
#define NV9X_GL_MAX_DCS                 16u
#define NV9X_GL_PROCTABLE_ENTRIES       336u
#define NV9X_GL_DEFAULT_GPU_VA_BASE     0x000100000000ULL

#define NV9X_GL_VER_STR_1_5             "1.5.0 NV9X"
#define NV9X_GL_VER_STR_2_1             "2.1.0 NV9X"
#define NV9X_GL_DEFAULT_MESA_VERSION    "4.6 (Compatibility Profile) Mesa 24.3.4 NV9X"

/* Standard OpenGL glGetString enums. */
#define NV9X_GL_VENDOR                  0x1F00u
#define NV9X_GL_RENDERER                0x1F01u
#define NV9X_GL_VERSION                 0x1F02u
#define NV9X_GL_EXTENSIONS              0x1F03u

#define NV9X_GL_WGL_EXTENSIONS          "WGL_ARB_extensions_string WGL_EXT_extensions_string WGL_EXT_swap_control"

#define NV9X_GL_CORE_EXTENSIONS \
    "GL_ARB_multitexture " \
    "GL_EXT_texture_compression_s3tc " \
    "GL_EXT_compiled_vertex_array " \
    "GL_EXT_texture_env_combine " \
    "GL_EXT_texture_filter_anisotropic " \
    "GL_ARB_texture_compression " \
    "GL_ARB_vertex_buffer_object " \
    "WGL_EXT_swap_control " \
    "GL_ARB_texture_env_combine " \
    "GL_ARB_texture_env_dot3 " \
    "GL_ARB_texture_cube_map " \
    "GL_EXT_fog_coord " \
    "GL_EXT_secondary_color " \
    "GL_EXT_stencil_wrap " \
    "GL_EXT_bgra " \
    "GL_EXT_abgr " \
    "GL_ARB_depth_texture " \
    "GL_ARB_shadow " \
    "GL_ARB_point_parameters " \
    "GL_ARB_point_sprite " \
    "GL_ARB_occlusion_query " \
    "GL_ARB_vertex_program " \
    "GL_ARB_fragment_program " \
    "GL_ARB_shader_objects " \
    "GL_ARB_vertex_shader " \
    "GL_ARB_fragment_shader " \
    "GL_ARB_shading_language_100"

/*
 * Verified hardware method offsets from NVIDIA/open-gpu-kernel-modules
 * clc7b5.h (AMPERE_DMA_COPY_B, class 0xC7B5 — never 0xC8B5).
 */
#define NV9X_GL_METH_SET_OBJECT         0x0000u
#define NV9X_GL_CE_METH_LAUNCH_DMA      0x0300u
#define NV9X_GL_CE_METH_OFFSET_IN_UPPER 0x0400u
#define NV9X_GL_CE_METH_OFFSET_IN_LOWER 0x0404u
#define NV9X_GL_CE_METH_OFFSET_OUT_UPPER 0x0408u
#define NV9X_GL_CE_METH_OFFSET_OUT_LOWER 0x040Cu
#define NV9X_GL_CE_METH_PITCH_IN        0x0410u
#define NV9X_GL_CE_METH_PITCH_OUT       0x0414u
#define NV9X_GL_CE_METH_LINE_LENGTH_IN  0x0418u
#define NV9X_GL_CE_METH_LINE_COUNT      0x041Cu

#define NV9X_GL_CE_LAUNCH_NON_PIPELINED (2u << 0)
#define NV9X_GL_CE_LAUNCH_FLUSH_ENABLE  (1u << 2)
#define NV9X_GL_CE_LAUNCH_SRC_PITCH     (1u << 7)
#define NV9X_GL_CE_LAUNCH_DST_PITCH     (1u << 8)
#define NV9X_GL_CE_LAUNCH_FLAGS         (NV9X_GL_CE_LAUNCH_NON_PIPELINED | \
                                         NV9X_GL_CE_LAUNCH_FLUSH_ENABLE | \
                                         NV9X_GL_CE_LAUNCH_SRC_PITCH | \
                                         NV9X_GL_CE_LAUNCH_DST_PITCH)

/* Matches nv9x_vxd_ioctl signature (DeviceIoControl wrapper on Win32). */
typedef int (*nv9x_gl_ioctl_fn)(void *user_ctx, uint32_t code,
                                const void *in_buf, uint32_t in_len,
                                void *out_buf, uint32_t out_len,
                                uint32_t *bytes_ret);

typedef struct nv9x_gl_bo {
    uint32_t handle;
    uint32_t heap;
    uint64_t size;
    uint32_t align;
    uint32_t flags;
    uint64_t gpu_va;
    uint64_t vram_off;
    void    *cpu_ptr;
    uint8_t  mapped;
    uint8_t  pad[7];
} nv9x_gl_bo_t;

typedef struct nv9x_gl_winsys {
    nv9x_gl_ioctl_fn ioctl_fn;
    void            *ioctl_ctx;
    nv9x_config_t    cfg;
    uint8_t          sm_arch;
    uint8_t          initialized;
    uint8_t          has_caps;
    uint8_t          pad0;
    uint32_t         cls_3d;      /* 0xC797 (GA102) or 0xC997 (AD10x) */
    uint32_t         cls_ce;      /* 0xC7B5 (AMPERE_DMA_COPY_B) */
    uint32_t         chan_handle;
    uint64_t         last_fence;
    uint64_t         last_bo_gpu_va;
    uint32_t         last_bo_handle;
    uint32_t         last_submit_dwords;
    uint32_t         submit_count;
    uint32_t         bo_alloc_count;
    uint32_t         swap_count;
    int32_t          swap_interval;
    uint32_t         fb_width;
    uint32_t         fb_height;
    uint32_t         fb_bpp;
    uint32_t         fb_pitch;
    uint64_t         back_gpu_va;
    uint64_t         front_gpu_va;
    uint32_t         last_present_cls;
    uint32_t         last_present_dwords;
    uint32_t         last_present_pb[NV9X_GL_PRESENT_PB_CAP];
    uint32_t         ext_buf_len;
    char             gl_version_str[NV9X_GL_VER_BUF_CAP];
    char             gl_ext_buf[NV9X_GL_EXT_BUF_CAP];
} nv9x_gl_winsys_t;

typedef struct nv9x_gl_proctable {
    int            cEntries;
    nv9x_gl_proc_t glDispatchTable[NV9X_GL_PROCTABLE_ENTRIES];
} nv9x_gl_proctable_t;

typedef void (NV9X_GL_API *nv9x_gl_setproctable_fn)(const nv9x_gl_proctable_t *table);

/* Extension limiter & version clamp helpers. */
size_t      nv9x_gl_format_extensions(const char *full_ext, int limit_4kb,
                                      char *out, size_t out_cap);
const char *nv9x_gl_select_version_string(const nv9x_config_t *cfg,
                                          const char *mesa_full_version);

/* Mesa 24.3.x nvc0 winsys bridge. */
int         nv9x_gl_winsys_init(nv9x_gl_winsys_t *ws, const nv9x_config_t *cfg,
                                uint8_t sm_arch, nv9x_gl_ioctl_fn ioctl_fn,
                                void *ioctl_ctx);
void        nv9x_gl_winsys_destroy(nv9x_gl_winsys_t *ws);
void        nv9x_gl_winsys_refresh_config(nv9x_gl_winsys_t *ws,
                                          const nv9x_config_t *cfg);
int         nv9x_gl_winsys_bo_new(nv9x_gl_winsys_t *ws, uint32_t heap,
                                  uint64_t size, uint32_t align, uint32_t flags,
                                  nv9x_gl_bo_t *out_bo);
int         nv9x_gl_winsys_bo_map(nv9x_gl_winsys_t *ws, nv9x_gl_bo_t *bo,
                                  uint32_t flags, void **out_ptr);
int         nv9x_gl_winsys_bo_unmap(nv9x_gl_winsys_t *ws, nv9x_gl_bo_t *bo);
int         nv9x_gl_winsys_bo_free(nv9x_gl_winsys_t *ws, nv9x_gl_bo_t *bo);
int         nv9x_gl_winsys_pushbuf_submit(nv9x_gl_winsys_t *ws,
                                          uint32_t bo_handle,
                                          uint32_t cmd_offset,
                                          const uint32_t *words,
                                          uint32_t num_dwords,
                                          uint32_t flags,
                                          uint64_t *out_fence);
int         nv9x_gl_winsys_wait_fence(nv9x_gl_winsys_t *ws, uint64_t fence,
                                      uint32_t timeout_ms);
int         nv9x_gl_winsys_present_copy(nv9x_gl_winsys_t *ws,
                                        uint64_t src_gpu_va,
                                        uint64_t dst_gpu_va,
                                        uint32_t width, uint32_t height,
                                        uint32_t pitch_bytes, uint32_t bpp);
int         nv9x_gl_winsys_set_swap_interval(nv9x_gl_winsys_t *ws,
                                             int32_t interval);
int32_t     nv9x_gl_winsys_get_swap_interval(const nv9x_gl_winsys_t *ws);
const char *nv9x_gl_winsys_get_version(const nv9x_gl_winsys_t *ws);
const char *nv9x_gl_winsys_get_extensions(const nv9x_gl_winsys_t *ws);

/* ICD host-test binding & WGL extension helpers. */
void                    nv9x_gl_icd_reset(void);
void                    nv9x_gl_icd_bind_winsys(nv9x_gl_winsys_t *ws);
const nv9x_gl_winsys_t *nv9x_gl_icd_get_winsys(void);
const unsigned char    *NV9X_GL_API nv9x_gl_get_string(unsigned int name);
int                     NV9X_GL_API nv9x_wgl_swap_interval_ext(int interval);
int                     NV9X_GL_API nv9x_wgl_get_swap_interval_ext(void);
const char             *NV9X_GL_API nv9x_wgl_get_extensions_string_arb(nv9x_gl_hdc_t hdc);
const char             *NV9X_GL_API nv9x_wgl_get_extensions_string_ext(void);

/* 12 standard Windows WGL ICD exports (exported undecorated via nvgl9x.def). */
nv9x_gl_hrc_t        NV9X_GL_API DrvCreateContext(nv9x_gl_hdc_t hdc);
nv9x_gl_hrc_t        NV9X_GL_API DrvCreateLayerContext(nv9x_gl_hdc_t hdc,
                                                       int iLayerPlane);
int                  NV9X_GL_API DrvDeleteContext(nv9x_gl_hrc_t hglrc);
nv9x_gl_proctable_t *NV9X_GL_API DrvSetContext(nv9x_gl_hdc_t hdc,
                                               nv9x_gl_hrc_t hglrc,
                                               nv9x_gl_setproctable_fn pfnSetProcTable);
int                  NV9X_GL_API DrvReleaseContext(nv9x_gl_hrc_t hglrc);
int                  NV9X_GL_API DrvCopyContext(nv9x_gl_hrc_t hrcSrc,
                                                nv9x_gl_hrc_t hrcDst,
                                                unsigned int fuMask);
int                  NV9X_GL_API DrvShareLists(nv9x_gl_hrc_t hglrc1,
                                               nv9x_gl_hrc_t hglrc2);
int                  NV9X_GL_API DrvSetPixelFormat(nv9x_gl_hdc_t hdc,
                                                   int iPixelFormat);
int                  NV9X_GL_API DrvDescribePixelFormat(nv9x_gl_hdc_t hdc,
                                                        int iPixelFormat,
                                                        unsigned int nBytes,
                                                        nv9x_gl_pfd_t *ppfd);
int                  NV9X_GL_API DrvSwapBuffers(nv9x_gl_hdc_t hdc);
nv9x_gl_proc_t       NV9X_GL_API DrvGetProcAddress(const char *lpszProc);
int                  NV9X_GL_API DrvValidateVersion(unsigned long ulVersion);

#ifdef __cplusplus
}
#endif

#endif /* NVGL9X_WINSYS_H */
