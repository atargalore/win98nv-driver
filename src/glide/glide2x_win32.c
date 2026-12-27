/* SPDX-License-Identifier: MIT */
/*
 * Windows 98 SE Glide 2.x DLL entry layer (dist/nv9x/GLIDE2X.DLL).
 * Authentic Dual-TMU Voodoo2 (SST-2) / Voodoo1 (SST-1) exports backed by
 * shared nv9x_glide_ctx_t and \\.\NV9X.VXD (NV9X_IOCTL_GLIDE_DISPATCH).
 */

#include "glide_core.h"

#include <string.h>

#if defined(_WIN32)
#include <windows.h>
#define GLIDE_API __stdcall
#else
#define GLIDE_API
#endif

static nv9x_glide_ctx_t g_g2_ctx;
#if defined(_WIN32)
static HANDLE g_g2_vxd = INVALID_HANDLE_VALUE;

static int g2_win32_ioctl(void *user_ctx, uint32_t code,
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

static void g2_load_registry_config(nv9x_config_t *cfg)
{
    /*
     * Optional registry override lookup is kept dependency-free from
     * ADVAPI32.DLL so GLIDE2X.DLL imports only KERNEL32.dll and msvcrt.dll.
     * Runtime overrides arrive via NV9X_IOCTL_GET_CAPS / shared config or
     * grGammaCorrectionValue.
     */
    (void)cfg;
}

BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved)
{
    (void)hinst;
    (void)reserved;
    if (reason == DLL_PROCESS_DETACH) {
        if (g_g2_ctx.initialized != 0u) {
            nv9x_glide_ctx_destroy(&g_g2_ctx);
        }
        if (g_g2_vxd != INVALID_HANDLE_VALUE) {
            CloseHandle(g_g2_vxd);
            g_g2_vxd = INVALID_HANDLE_VALUE;
        }
    }
    return TRUE;
}
#endif

void GLIDE_API grGlideInit(void)
{
    nv9x_config_t cfg;
    uint8_t sm_arch = NV9X_SM_ARCH_GA102;

    if (g_g2_ctx.initialized != 0u) {
        return;
    }
    nv9x_config_init_defaults(&cfg);
#if defined(_WIN32)
    g2_load_registry_config(&cfg);
    g_g2_vxd = CreateFileA(NV9X_VXD_DEVICE_NAME,
                           GENERIC_READ | GENERIC_WRITE,
                           0u, NULL, OPEN_EXISTING, 0u, NULL);
    if (g_g2_vxd != INVALID_HANDLE_VALUE) {
        nv9x_caps_t caps;
        DWORD ret = 0u;
        memset(&caps, 0, sizeof(caps));
        if (DeviceIoControl(g_g2_vxd, (DWORD)NV9X_IOCTL_GET_CAPS,
                            NULL, 0u, &caps, (DWORD)sizeof(caps), &ret, NULL) &&
            caps.abi_magic == NV9X_ABI_MAGIC &&
            (caps.sm_arch == NV9X_SM_ARCH_GA102 ||
             caps.sm_arch == NV9X_SM_ARCH_AD10X)) {
            sm_arch = caps.sm_arch;
        }
    }
#endif
    (void)nv9x_glide_ctx_init(&g_g2_ctx, &cfg, 2u, sm_arch);
#if defined(_WIN32)
    if (g_g2_vxd != INVALID_HANDLE_VALUE) {
        nv9x_glide_ctx_set_transport(&g_g2_ctx, g2_win32_ioctl, (void *)g_g2_vxd);
    }
#endif
}

void GLIDE_API grGlideShutdown(void)
{
    if (g_g2_ctx.initialized != 0u) {
        nv9x_glide_ctx_destroy(&g_g2_ctx);
    }
#if defined(_WIN32)
    if (g_g2_vxd != INVALID_HANDLE_VALUE) {
        CloseHandle(g_g2_vxd);
        g_g2_vxd = INVALID_HANDLE_VALUE;
    }
#endif
}

FxBool GLIDE_API grSstQueryHardware(GrHwConfiguration *hwconfig)
{
    if (g_g2_ctx.initialized == 0u) {
        grGlideInit();
    }
    return nv9x_glide_sst_query_hardware(&g_g2_ctx, hwconfig);
}

void GLIDE_API grSstSelect(int which_sst)
{
    g_g2_ctx.active_sst = (which_sst >= 0) ? (uint32_t)which_sst : 0u;
}

GrContext_t GLIDE_API grSstWinOpen(FxU32 hwnd,
                                   GrScreenResolution_t screen_resolution,
                                   GrScreenRefresh_t refresh_rate,
                                   GrColorFormat_t color_format,
                                   GrOriginLocation_t origin_location,
                                   int nColBuffers, int nAuxBuffers)
{
    (void)hwnd;
    if (g_g2_ctx.initialized == 0u) {
        grGlideInit();
    }
    return nv9x_glide_sst_win_open(&g_g2_ctx, screen_resolution, refresh_rate,
                                   color_format, origin_location,
                                   nColBuffers, nAuxBuffers);
}

FxBool GLIDE_API grSstWinClose(void)
{
    return nv9x_glide_sst_win_close(&g_g2_ctx);
}

void GLIDE_API grBufferClear(GrColor_t color, GrAlpha_t alpha, FxU16 depth)
{
    nv9x_glide_buffer_clear(&g_g2_ctx, color, alpha, depth);
}

void GLIDE_API grBufferSwap(int swap_interval)
{
    nv9x_glide_buffer_swap(&g_g2_ctx, swap_interval);
}

void GLIDE_API grDrawTriangle(const GrVertex *a, const GrVertex *b,
                              const GrVertex *c)
{
    nv9x_glide_draw_triangle(&g_g2_ctx, a, b, c);
}

void GLIDE_API grColorCombine(GrCombineFunction_t function,
                              GrCombineFactor_t factor,
                              GrCombineLocal_t local,
                              GrCombineOther_t other,
                              FxBool invert)
{
    nv9x_glide_color_combine(&g_g2_ctx, function, factor, local, other, invert);
}

void GLIDE_API grAlphaCombine(GrCombineFunction_t function,
                              GrCombineFactor_t factor,
                              GrCombineLocal_t local,
                              GrCombineOther_t other,
                              FxBool invert)
{
    nv9x_glide_alpha_combine(&g_g2_ctx, function, factor, local, other, invert);
}

void GLIDE_API grTexCombine(GrChipID_t tmu,
                            GrCombineFunction_t rgb_function,
                            GrCombineFactor_t rgb_factor,
                            GrCombineFunction_t alpha_function,
                            GrCombineFactor_t alpha_factor,
                            FxBool rgb_invert,
                            FxBool alpha_invert)
{
    nv9x_glide_tex_combine(&g_g2_ctx, tmu, rgb_function, rgb_factor,
                           alpha_function, alpha_factor,
                           rgb_invert, alpha_invert, FXFALSE);
}

FxU32 GLIDE_API grTexCalcMemRequired(GrLOD_t small_lod, GrLOD_t large_lod,
                                     GrAspectRatio_t aspect,
                                     GrTextureFormat_t fmt)
{
    return nv9x_glide_tex_calc_mem_required(small_lod, large_lod, aspect, fmt);
}

void GLIDE_API grTexDownloadMipMap(GrChipID_t tmu, FxU32 startAddress,
                                   FxU32 evenOdd, GrTexInfo *info)
{
    nv9x_glide_tex_download_mipmap(&g_g2_ctx, tmu, startAddress, evenOdd, info);
}

void GLIDE_API grTexDownloadTable(GrChipID_t tmu, GrTexTable_t type, void *data)
{
    nv9x_glide_tex_download_table(&g_g2_ctx, tmu, type, data);
}

void GLIDE_API grTexSource(GrChipID_t tmu, FxU32 startAddress,
                           FxU32 evenOdd, GrTexInfo *info)
{
    nv9x_glide_tex_source(&g_g2_ctx, tmu, startAddress, evenOdd, info);
}

void GLIDE_API grFogMode(GrFogMode_t mode)
{
    nv9x_glide_fog_mode(&g_g2_ctx, mode);
}

void GLIDE_API grFogColorValue(GrColor_t fogcolor)
{
    nv9x_glide_fog_color_value(&g_g2_ctx, fogcolor);
}

void GLIDE_API grFogTable(const GrFog_t ft[GR_FOG_TABLE_SIZE])
{
    nv9x_glide_fog_table(&g_g2_ctx, ft);
}

void GLIDE_API grChromakeyMode(FxBool mode)
{
    nv9x_glide_chromakey_mode(&g_g2_ctx, mode);
}

void GLIDE_API grChromakeyValue(GrColor_t value)
{
    nv9x_glide_chromakey_value(&g_g2_ctx, value);
}

void GLIDE_API grAlphaTestFunction(GrCmpFnc_t function)
{
    nv9x_glide_alpha_test_function(&g_g2_ctx, function);
}

void GLIDE_API grAlphaTestReferenceValue(GrAlpha_t value)
{
    nv9x_glide_alpha_test_reference_value(&g_g2_ctx, value);
}

void GLIDE_API grGammaCorrectionValue(float value)
{
    nv9x_glide_gamma_correction_value(&g_g2_ctx, value);
}

FxBool GLIDE_API grLfbLock(GrLock_t type, GrBuffer_t buffer,
                           GrLfbWriteMode_t writeMode,
                           GrOriginLocation_t origin,
                           FxBool pixelPipeline, GrLfbInfo_t *info)
{
    return nv9x_glide_lfb_lock(&g_g2_ctx, type, buffer, writeMode,
                               origin, pixelPipeline, info);
}

FxBool GLIDE_API grLfbUnlock(GrLock_t type, GrBuffer_t buffer)
{
    return nv9x_glide_lfb_unlock(&g_g2_ctx, type, buffer);
}
