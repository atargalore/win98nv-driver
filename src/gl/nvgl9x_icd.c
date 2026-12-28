/* SPDX-License-Identifier: MIT */
/*
 * Windows 98 SE OpenGL 1.5 / 2.1 WGL ICD Entry Layer (dist/nv9x/NVGL9X.DLL).
 *
 * Exports the 12 standard undecorated Drv* ICD entry points backed by
 * nv9x_gl_winsys_t (GA102 0xC797 / AD10x 0xC997 3D channels and 0xC7B5 CE
 * present copy). Imports only stock Win98 DLLs (KERNEL32.dll, msvcrt.dll).
 */

#include "nvgl9x_winsys.h"

#include <string.h>

typedef struct nv9x_gl_dc_map {
    uint8_t       in_use;
    nv9x_gl_hdc_t hdc;
    int           pixel_format;
} nv9x_gl_dc_map_t;

typedef struct nv9x_gl_context {
    uint8_t       in_use;
    uint8_t       pad[3];
    nv9x_gl_hdc_t hdc;
    int           pixel_format;
    int           layer_plane;
    uint32_t      shared_group;
    uint32_t      state_mask;
    int32_t       swap_interval;
} nv9x_gl_context_t;

static nv9x_gl_winsys_t    g_default_ws;
static nv9x_gl_winsys_t   *g_active_ws = NULL;
static nv9x_gl_context_t   g_contexts[NV9X_GL_MAX_CONTEXTS];
static nv9x_gl_dc_map_t    g_dc_maps[NV9X_GL_MAX_DCS];
static nv9x_gl_hrc_t       g_current_hrc = NULL;
static nv9x_gl_proctable_t g_proctable;

#if defined(_WIN32)
static HANDLE g_vxd_handle = INVALID_HANDLE_VALUE;

static int gl_win32_ioctl(void *user_ctx, uint32_t code,
                          const void *in_buf, uint32_t in_len,
                          void *out_buf, uint32_t out_len,
                          uint32_t *bytes_ret)
{
    HANDLE h = (HANDLE)user_ctx;
    DWORD ret = 0u;

    if (h == INVALID_HANDLE_VALUE || h == NULL) {
        return -1;
    }
    if (!DeviceIoControl(h, (DWORD)code, (LPVOID)in_buf, (DWORD)in_len,
                         (LPVOID)out_buf, (DWORD)out_len, &ret, NULL)) {
        return -1;
    }
    if (bytes_ret != NULL) {
        *bytes_ret = (uint32_t)ret;
    }
    return 0;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved)
{
    (void)hinst;
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) {
        if (g_active_ws == &g_default_ws && g_default_ws.initialized != 0u) {
            nv9x_gl_winsys_destroy(&g_default_ws);
        }
        if (g_vxd_handle != INVALID_HANDLE_VALUE) {
            CloseHandle(g_vxd_handle);
            g_vxd_handle = INVALID_HANDLE_VALUE;
        }
        g_active_ws = NULL;
    }
    return TRUE;
}
#endif

static nv9x_gl_winsys_t *gl_ensure_winsys(void)
{
    if (g_active_ws != NULL && g_active_ws->initialized != 0u) {
        return g_active_ws;
    }
    if (g_default_ws.initialized == 0u) {
        nv9x_config_t cfg;
        nv9x_config_init_defaults(&cfg);
#if defined(_WIN32)
        if (g_vxd_handle == INVALID_HANDLE_VALUE) {
            g_vxd_handle = CreateFileA(NV9X_VXD_DEVICE_NAME,
                                       GENERIC_READ | GENERIC_WRITE,
                                       0u, NULL, OPEN_EXISTING, 0u, NULL);
        }
        if (g_vxd_handle != INVALID_HANDLE_VALUE) {
            if (nv9x_gl_winsys_init(&g_default_ws, &cfg, 0u,
                                    gl_win32_ioctl, (void *)g_vxd_handle) == 0) {
                g_active_ws = &g_default_ws;
                return g_active_ws;
            }
            CloseHandle(g_vxd_handle);
            g_vxd_handle = INVALID_HANDLE_VALUE;
        }
#endif
        if (nv9x_gl_winsys_init(&g_default_ws, &cfg, NV9X_SM_ARCH_GA102,
                                NULL, NULL) != 0) {
            return NULL;
        }
    }
    g_active_ws = &g_default_ws;
    return g_active_ws;
}

static nv9x_gl_context_t *gl_lookup_ctx(nv9x_gl_hrc_t hglrc)
{
    uintptr_t raw = (uintptr_t)hglrc;
    size_t idx;

    if (raw == 0u || raw > NV9X_GL_MAX_CONTEXTS) {
        return NULL;
    }
    idx = (size_t)(raw - 1u);
    if (g_contexts[idx].in_use == 0u) {
        return NULL;
    }
    return &g_contexts[idx];
}

static int gl_get_dc_pixel_format(nv9x_gl_hdc_t hdc)
{
    size_t i;

    for (i = 0u; i < NV9X_GL_MAX_DCS; ++i) {
        if (g_dc_maps[i].in_use != 0u && g_dc_maps[i].hdc == hdc) {
            return g_dc_maps[i].pixel_format;
        }
    }
    return 1;
}

void nv9x_gl_icd_reset(void)
{
    memset(g_contexts, 0, sizeof(g_contexts));
    memset(g_dc_maps, 0, sizeof(g_dc_maps));
    memset(&g_proctable, 0, sizeof(g_proctable));
    g_proctable.cEntries = (int)NV9X_GL_PROCTABLE_ENTRIES;
    g_current_hrc = NULL;
    if (g_default_ws.initialized != 0u) {
        nv9x_gl_winsys_destroy(&g_default_ws);
    }
    g_active_ws = NULL;
}

void nv9x_gl_icd_bind_winsys(nv9x_gl_winsys_t *ws)
{
    g_active_ws = ws;
}

const nv9x_gl_winsys_t *nv9x_gl_icd_get_winsys(void)
{
    return g_active_ws;
}

const unsigned char *NV9X_GL_API nv9x_gl_get_string(unsigned int name)
{
    nv9x_gl_winsys_t *ws = gl_ensure_winsys();

    if (ws == NULL) {
        return NULL;
    }
    switch (name) {
    case NV9X_GL_VENDOR:
        return (const unsigned char *)"NV9X";
    case NV9X_GL_RENDERER:
        if (ws->sm_arch == NV9X_SM_ARCH_AD10X) {
            return (const unsigned char *)"GeForce RTX 40-Series (AD10x) Mesa nvc0";
        }
        return (const unsigned char *)"GeForce RTX 30-Series (GA10x) Mesa nvc0";
    case NV9X_GL_VERSION:
        return (const unsigned char *)nv9x_gl_winsys_get_version(ws);
    case NV9X_GL_EXTENSIONS:
        return (const unsigned char *)nv9x_gl_winsys_get_extensions(ws);
    default:
        return NULL;
    }
}

int NV9X_GL_API nv9x_wgl_swap_interval_ext(int interval)
{
    nv9x_gl_winsys_t *ws = gl_ensure_winsys();

    if (ws == NULL) {
        return 0;
    }
    if (nv9x_gl_winsys_set_swap_interval(ws, (int32_t)interval) != 0) {
        return 0;
    }
    if (g_current_hrc != NULL) {
        nv9x_gl_context_t *ctx = gl_lookup_ctx(g_current_hrc);
        if (ctx != NULL) {
            ctx->swap_interval = ws->swap_interval;
        }
    }
    return 1;
}

int NV9X_GL_API nv9x_wgl_get_swap_interval_ext(void)
{
    nv9x_gl_winsys_t *ws = gl_ensure_winsys();

    if (ws == NULL) {
        return 0;
    }
    return (int)nv9x_gl_winsys_get_swap_interval(ws);
}

const char *NV9X_GL_API nv9x_wgl_get_extensions_string_arb(nv9x_gl_hdc_t hdc)
{
    (void)hdc;
    return NV9X_GL_WGL_EXTENSIONS;
}

const char *NV9X_GL_API nv9x_wgl_get_extensions_string_ext(void)
{
    return NV9X_GL_WGL_EXTENSIONS;
}

nv9x_gl_hrc_t NV9X_GL_API DrvCreateLayerContext(nv9x_gl_hdc_t hdc,
                                                int iLayerPlane)
{
    nv9x_gl_winsys_t *ws;
    size_t i;

    if (hdc == NULL || iLayerPlane != 0) {
        return NULL;
    }
    ws = gl_ensure_winsys();
    if (ws == NULL) {
        return NULL;
    }

    for (i = 0u; i < NV9X_GL_MAX_CONTEXTS; ++i) {
        if (g_contexts[i].in_use == 0u) {
            g_contexts[i].in_use = 1u;
            g_contexts[i].hdc = hdc;
            g_contexts[i].pixel_format = gl_get_dc_pixel_format(hdc);
            g_contexts[i].layer_plane = iLayerPlane;
            g_contexts[i].shared_group = (uint32_t)(i + 1u);
            g_contexts[i].state_mask = 0u;
            g_contexts[i].swap_interval = ws->swap_interval;
            return (nv9x_gl_hrc_t)(uintptr_t)(i + 1u);
        }
    }
    return NULL;
}

nv9x_gl_hrc_t NV9X_GL_API DrvCreateContext(nv9x_gl_hdc_t hdc)
{
    return DrvCreateLayerContext(hdc, 0);
}

int NV9X_GL_API DrvDeleteContext(nv9x_gl_hrc_t hglrc)
{
    nv9x_gl_context_t *ctx = gl_lookup_ctx(hglrc);

    if (ctx == NULL) {
        return 0;
    }
    if (g_current_hrc == hglrc) {
        g_current_hrc = NULL;
    }
    memset(ctx, 0, sizeof(*ctx));
    return 1;
}

nv9x_gl_proctable_t *NV9X_GL_API DrvSetContext(
    nv9x_gl_hdc_t hdc, nv9x_gl_hrc_t hglrc,
    nv9x_gl_setproctable_fn pfnSetProcTable)
{
    nv9x_gl_context_t *ctx = gl_lookup_ctx(hglrc);

    if (hdc == NULL || ctx == NULL) {
        return NULL;
    }
    if (gl_ensure_winsys() == NULL) {
        return NULL;
    }

    ctx->hdc = hdc;
    g_current_hrc = hglrc;
    g_proctable.cEntries = (int)NV9X_GL_PROCTABLE_ENTRIES;
    /*
     * Mesa 24.3.x stw_icd.c populates the full 336-entry GLCLTPROCTABLE when
     * linked via scripts/build_mesa_nvc0.sh.
     */
    if (pfnSetProcTable != NULL) {
        pfnSetProcTable(&g_proctable);
    }
    return &g_proctable;
}

int NV9X_GL_API DrvReleaseContext(nv9x_gl_hrc_t hglrc)
{
    if (hglrc != NULL && gl_lookup_ctx(hglrc) == NULL) {
        return 0;
    }
    if (hglrc == NULL || g_current_hrc == hglrc) {
        g_current_hrc = NULL;
    }
    return 1;
}

int NV9X_GL_API DrvCopyContext(nv9x_gl_hrc_t hrcSrc, nv9x_gl_hrc_t hrcDst,
                               unsigned int fuMask)
{
    nv9x_gl_context_t *src = gl_lookup_ctx(hrcSrc);
    nv9x_gl_context_t *dst = gl_lookup_ctx(hrcDst);

    if (src == NULL || dst == NULL) {
        return 0;
    }
    dst->state_mask = (dst->state_mask & ~fuMask) | (src->state_mask & fuMask);
    dst->swap_interval = src->swap_interval;
    return 1;
}

int NV9X_GL_API DrvShareLists(nv9x_gl_hrc_t hglrc1, nv9x_gl_hrc_t hglrc2)
{
    nv9x_gl_context_t *c1 = gl_lookup_ctx(hglrc1);
    nv9x_gl_context_t *c2 = gl_lookup_ctx(hglrc2);

    if (c1 == NULL || c2 == NULL) {
        return 0;
    }
    c2->shared_group = c1->shared_group;
    return 1;
}

int NV9X_GL_API DrvDescribePixelFormat(nv9x_gl_hdc_t hdc, int iPixelFormat,
                                       unsigned int nBytes, nv9x_gl_pfd_t *ppfd)
{
    static const int k_num_formats = 3;
    (void)hdc;

    if (ppfd == NULL) {
        return k_num_formats;
    }
    if (iPixelFormat < 1 || iPixelFormat > k_num_formats) {
        return 0;
    }
    if (nBytes < (unsigned int)sizeof(*ppfd)) {
        return 0;
    }

    memset(ppfd, 0, sizeof(*ppfd));
    ppfd->nSize = (uint16_t)sizeof(*ppfd);
    ppfd->nVersion = 1u;
    ppfd->dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
    ppfd->iPixelType = PFD_TYPE_RGBA;
    ppfd->iLayerType = PFD_MAIN_PLANE;

    if (iPixelFormat == 1) {
        /* 32bpp RGBA + Z24S8 */
        ppfd->cColorBits = 32u;
        ppfd->cRedBits = 8u;   ppfd->cRedShift = 16u;
        ppfd->cGreenBits = 8u; ppfd->cGreenShift = 8u;
        ppfd->cBlueBits = 8u;  ppfd->cBlueShift = 0u;
        ppfd->cAlphaBits = 8u; ppfd->cAlphaShift = 24u;
        ppfd->cDepthBits = 24u;
        ppfd->cStencilBits = 8u;
    } else if (iPixelFormat == 2) {
        /* 32bpp RGBA + Z16 */
        ppfd->cColorBits = 32u;
        ppfd->cRedBits = 8u;   ppfd->cRedShift = 16u;
        ppfd->cGreenBits = 8u; ppfd->cGreenShift = 8u;
        ppfd->cBlueBits = 8u;  ppfd->cBlueShift = 0u;
        ppfd->cAlphaBits = 8u; ppfd->cAlphaShift = 24u;
        ppfd->cDepthBits = 16u;
        ppfd->cStencilBits = 0u;
    } else {
        /* 16bpp RGB565 + Z16 */
        ppfd->cColorBits = 16u;
        ppfd->cRedBits = 5u;   ppfd->cRedShift = 11u;
        ppfd->cGreenBits = 6u; ppfd->cGreenShift = 5u;
        ppfd->cBlueBits = 5u;  ppfd->cBlueShift = 0u;
        ppfd->cAlphaBits = 0u; ppfd->cAlphaShift = 0u;
        ppfd->cDepthBits = 16u;
        ppfd->cStencilBits = 0u;
    }
    return k_num_formats;
}

int NV9X_GL_API DrvSetPixelFormat(nv9x_gl_hdc_t hdc, int iPixelFormat)
{
    size_t i;
    size_t free_idx = NV9X_GL_MAX_DCS;

    if (hdc == NULL || iPixelFormat < 1 || iPixelFormat > 3) {
        return 0;
    }
    for (i = 0u; i < NV9X_GL_MAX_DCS; ++i) {
        if (g_dc_maps[i].in_use != 0u && g_dc_maps[i].hdc == hdc) {
            g_dc_maps[i].pixel_format = iPixelFormat;
            return 1;
        }
        if (free_idx == NV9X_GL_MAX_DCS && g_dc_maps[i].in_use == 0u) {
            free_idx = i;
        }
    }
    if (free_idx == NV9X_GL_MAX_DCS) {
        return 0;
    }
    g_dc_maps[free_idx].in_use = 1u;
    g_dc_maps[free_idx].hdc = hdc;
    g_dc_maps[free_idx].pixel_format = iPixelFormat;
    return 1;
}

int NV9X_GL_API DrvSwapBuffers(nv9x_gl_hdc_t hdc)
{
    nv9x_gl_winsys_t *ws;
    uint64_t src_va;
    uint64_t dst_va;

    if (hdc == NULL) {
        return 0;
    }
    ws = gl_ensure_winsys();
    if (ws == NULL) {
        return 0;
    }
    src_va = (ws->back_gpu_va != 0ULL)
        ? ws->back_gpu_va : (NV9X_GL_DEFAULT_GPU_VA_BASE + NV9X_BAR1_FLIP_OFF);
    dst_va = (ws->front_gpu_va != 0ULL)
        ? ws->front_gpu_va : (NV9X_GL_DEFAULT_GPU_VA_BASE + NV9X_BAR1_SCANOUT_OFF);

    return (nv9x_gl_winsys_present_copy(ws, src_va, dst_va,
                                        ws->fb_width, ws->fb_height,
                                        ws->fb_pitch, ws->fb_bpp) == 0) ? 1 : 0;
}

nv9x_gl_proc_t NV9X_GL_API DrvGetProcAddress(const char *lpszProc)
{
    if (lpszProc == NULL || lpszProc[0] == '\0') {
        return NULL;
    }
    if (strcmp(lpszProc, "wglSwapIntervalEXT") == 0) {
        return (nv9x_gl_proc_t)(uintptr_t)&nv9x_wgl_swap_interval_ext;
    }
    if (strcmp(lpszProc, "wglGetSwapIntervalEXT") == 0) {
        return (nv9x_gl_proc_t)(uintptr_t)&nv9x_wgl_get_swap_interval_ext;
    }
    if (strcmp(lpszProc, "wglGetExtensionsStringARB") == 0) {
        return (nv9x_gl_proc_t)(uintptr_t)&nv9x_wgl_get_extensions_string_arb;
    }
    if (strcmp(lpszProc, "wglGetExtensionsStringEXT") == 0) {
        return (nv9x_gl_proc_t)(uintptr_t)&nv9x_wgl_get_extensions_string_ext;
    }
    if (strcmp(lpszProc, "glGetString") == 0) {
        return (nv9x_gl_proc_t)(uintptr_t)&nv9x_gl_get_string;
    }
    return NULL;
}

int NV9X_GL_API DrvValidateVersion(unsigned long ulVersion)
{
    if (ulVersion != 1ul && ulVersion != 2ul) {
        return 0;
    }
    return (gl_ensure_winsys() != NULL) ? 1 : 0;
}
