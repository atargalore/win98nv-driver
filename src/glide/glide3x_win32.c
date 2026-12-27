/* SPDX-License-Identifier: MIT */
/*
 * Windows 98 SE Glide 3.0 DLL entry layer (dist/nv9x/GLIDE3X.DLL).
 * Native float guard-band vertex arrays (skips 3 << 18 / 3 << 22 bias
 * stripping), grVertexLayout, grGet, and grGetString.
 */

#include "glide_core.h"

#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#define GLIDE3_API __stdcall
#else
#define GLIDE3_API
#endif

static nv9x_glide_ctx_t g_g3_ctx;
#if defined(_WIN32)
static HANDLE g_g3_vxd = INVALID_HANDLE_VALUE;

static int g3_win32_ioctl(void *user_ctx, uint32_t code,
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
        if (g_g3_ctx.initialized != 0u) {
            nv9x_glide_ctx_destroy(&g_g3_ctx);
        }
        if (g_g3_vxd != INVALID_HANDLE_VALUE) {
            CloseHandle(g_g3_vxd);
            g_g3_vxd = INVALID_HANDLE_VALUE;
        }
    }
    return TRUE;
}
#endif

void GLIDE3_API grGlideInit(void)
{
    nv9x_config_t cfg;
    uint8_t sm_arch = NV9X_SM_ARCH_GA102;

    if (g_g3_ctx.initialized != 0u) {
        return;
    }
    nv9x_config_init_defaults(&cfg);
#if defined(_WIN32)
    g_g3_vxd = CreateFileA(NV9X_VXD_DEVICE_NAME,
                           GENERIC_READ | GENERIC_WRITE,
                           0u, NULL, OPEN_EXISTING, 0u, NULL);
    if (g_g3_vxd != INVALID_HANDLE_VALUE) {
        nv9x_caps_t caps;
        DWORD ret = 0u;
        memset(&caps, 0, sizeof(caps));
        if (DeviceIoControl(g_g3_vxd, (DWORD)NV9X_IOCTL_GET_CAPS,
                            NULL, 0u, &caps, (DWORD)sizeof(caps), &ret, NULL) &&
            caps.abi_magic == NV9X_ABI_MAGIC &&
            (caps.sm_arch == NV9X_SM_ARCH_GA102 ||
             caps.sm_arch == NV9X_SM_ARCH_AD10X)) {
            sm_arch = caps.sm_arch;
        }
    }
#endif
    (void)nv9x_glide_ctx_init(&g_g3_ctx, &cfg, 3u, sm_arch);
#if defined(_WIN32)
    if (g_g3_vxd != INVALID_HANDLE_VALUE) {
        nv9x_glide_ctx_set_transport(&g_g3_ctx, g3_win32_ioctl, (void *)g_g3_vxd);
    }
#endif
}

void GLIDE3_API grGlideShutdown(void)
{
    if (g_g3_ctx.initialized != 0u) {
        nv9x_glide_ctx_destroy(&g_g3_ctx);
    }
#if defined(_WIN32)
    if (g_g3_vxd != INVALID_HANDLE_VALUE) {
        CloseHandle(g_g3_vxd);
        g_g3_vxd = INVALID_HANDLE_VALUE;
    }
#endif
}

void GLIDE3_API grSstSelect(int which_sst)
{
    g_g3_ctx.active_sst = (which_sst >= 0) ? (uint32_t)which_sst : 0u;
}

GrContext_t GLIDE3_API grSstWinOpen(FxU32 hwnd,
                                    GrScreenResolution_t screen_resolution,
                                    GrScreenRefresh_t refresh_rate,
                                    GrColorFormat_t color_format,
                                    GrOriginLocation_t origin_location,
                                    int nColBuffers, int nAuxBuffers)
{
    (void)hwnd;
    if (g_g3_ctx.initialized == 0u) {
        grGlideInit();
    }
    return nv9x_glide_sst_win_open(&g_g3_ctx, screen_resolution, refresh_rate,
                                   color_format, origin_location,
                                   nColBuffers, nAuxBuffers);
}

FxBool GLIDE3_API grSstWinClose(GrContext_t context)
{
    (void)context;
    return nv9x_glide_sst_win_close(&g_g3_ctx);
}

void GLIDE3_API grBufferClear(GrColor_t color, GrAlpha_t alpha, FxU32 depth)
{
    nv9x_glide_buffer_clear(&g_g3_ctx, color, alpha, (FxU16)(depth & 0xFFFFu));
}

void GLIDE3_API grBufferSwap(FxU32 swap_interval)
{
    nv9x_glide_buffer_swap(&g_g3_ctx, (int)swap_interval);
}

void GLIDE3_API grColorCombine(GrCombineFunction_t function,
                               GrCombineFactor_t factor,
                               GrCombineLocal_t local,
                               GrCombineOther_t other,
                               FxBool invert)
{
    nv9x_glide_color_combine(&g_g3_ctx, function, factor, local, other, invert);
}

void GLIDE3_API grAlphaCombine(GrCombineFunction_t function,
                               GrCombineFactor_t factor,
                               GrCombineLocal_t local,
                               GrCombineOther_t other,
                               FxBool invert)
{
    nv9x_glide_alpha_combine(&g_g3_ctx, function, factor, local, other, invert);
}

void GLIDE3_API grTexCombine(GrChipID_t tmu,
                             GrCombineFunction_t rgb_function,
                             GrCombineFactor_t rgb_factor,
                             GrCombineFunction_t alpha_function,
                             GrCombineFactor_t alpha_factor,
                             FxBool rgb_invert,
                             FxBool alpha_invert)
{
    nv9x_glide_tex_combine(&g_g3_ctx, tmu, rgb_function, rgb_factor,
                           alpha_function, alpha_factor,
                           rgb_invert, alpha_invert, FXFALSE);
}

void GLIDE3_API grTexDownloadMipMap(GrChipID_t tmu, FxU32 startAddress,
                                    FxU32 evenOdd, GrTexInfo *info)
{
    nv9x_glide_tex_download_mipmap(&g_g3_ctx, tmu, startAddress, evenOdd, info);
}

void GLIDE3_API grTexDownloadTable(GrTexTable_t type, void *data)
{
    nv9x_glide_tex_download_table(&g_g3_ctx, GR_TMU0, type, data);
}

void GLIDE3_API grTexSource(GrChipID_t tmu, FxU32 startAddress,
                            FxU32 evenOdd, GrTexInfo *info)
{
    nv9x_glide_tex_source(&g_g3_ctx, tmu, startAddress, evenOdd, info);
}

void GLIDE3_API grFogMode(GrFogMode_t mode)
{
    nv9x_glide_fog_mode(&g_g3_ctx, mode);
}

void GLIDE3_API grFogColorValue(GrColor_t fogcolor)
{
    nv9x_glide_fog_color_value(&g_g3_ctx, fogcolor);
}

void GLIDE3_API grFogTable(const GrFog_t ft[GR_FOG_TABLE_SIZE])
{
    nv9x_glide_fog_table(&g_g3_ctx, ft);
}

void GLIDE3_API grGammaCorrectionValue(float value)
{
    nv9x_glide_gamma_correction_value(&g_g3_ctx, value);
}

FxBool GLIDE3_API grLfbLock(GrLock_t type, GrBuffer_t buffer,
                            GrLfbWriteMode_t writeMode,
                            GrOriginLocation_t origin,
                            FxBool pixelPipeline, GrLfbInfo_t *info)
{
    return nv9x_glide_lfb_lock(&g_g3_ctx, type, buffer, writeMode,
                               origin, pixelPipeline, info);
}

FxBool GLIDE3_API grLfbUnlock(GrLock_t type, GrBuffer_t buffer)
{
    return nv9x_glide_lfb_unlock(&g_g3_ctx, type, buffer);
}

void GLIDE3_API grVertexLayout(FxU32 param, FxI32 offset, FxU32 mode)
{
    nv9x_glide3_vertex_layout(&g_g3_ctx, param, offset, mode);
}

void GLIDE3_API grDrawVertexArray(FxU32 mode, FxU32 count, void *pointers)
{
    nv9x_glide3_draw_vertex_array(&g_g3_ctx, mode, count, pointers);
}

void GLIDE3_API grDrawVertexArrayContiguous(FxU32 mode, FxU32 count,
                                            void *vertex, FxU32 stride)
{
    nv9x_glide3_draw_vertex_array_contiguous(&g_g3_ctx, mode, count,
                                             vertex, stride);
}

FxU32 GLIDE3_API grGet(FxU32 pname, FxU32 plength, FxI32 *params)
{
    if (g_g3_ctx.initialized == 0u) {
        grGlideInit();
    }
    return nv9x_glide3_get(&g_g3_ctx, pname, plength, params);
}

const char * GLIDE3_API grGetString(FxU32 pname)
{
    if (g_g3_ctx.initialized == 0u) {
        grGlideInit();
    }
    return nv9x_glide3_get_string(&g_g3_ctx, pname);
}
