/* SPDX-License-Identifier: MIT */
/*
 * DOS 32-bit DPMI Glide 2.x overlay (dist/nv9x/GLIDE2X.OVL) built with
 * Open Watcom wcc386 (-3s -s -zl -wx -fpc) as a 32-bit LE library module
 * compatible with DOS/4GW, DOS/32A, PMODE/W, and CauseWay loaders.
 */

#include "glide_core.h"

#if defined(__WATCOMC__)
#define GLIDE_DOS_CALL __cdecl
#else
#define GLIDE_DOS_CALL
#endif

static nv9x_glide_ctx_t g_dos_glide_ctx;

void GLIDE_DOS_CALL grGlideInit(void)
{
    nv9x_config_t cfg;

    if (g_dos_glide_ctx.initialized != 0u) {
        return;
    }
    nv9x_config_init_defaults(&cfg);
    (void)nv9x_glide_ctx_init(&g_dos_glide_ctx, &cfg, 2u, NV9X_SM_ARCH_GA102);
}

void GLIDE_DOS_CALL grGlideShutdown(void)
{
    if (g_dos_glide_ctx.initialized != 0u) {
        nv9x_glide_ctx_destroy(&g_dos_glide_ctx);
    }
}

FxBool GLIDE_DOS_CALL grSstQueryHardware(GrHwConfiguration *hwconfig)
{
    if (g_dos_glide_ctx.initialized == 0u) {
        grGlideInit();
    }
    return nv9x_glide_sst_query_hardware(&g_dos_glide_ctx, hwconfig);
}

void GLIDE_DOS_CALL grSstSelect(int which_sst)
{
    g_dos_glide_ctx.active_sst = (which_sst >= 0) ? (uint32_t)which_sst : 0u;
}

GrContext_t GLIDE_DOS_CALL grSstWinOpen(FxU32 hwnd,
                                        GrScreenResolution_t screen_resolution,
                                        GrScreenRefresh_t refresh_rate,
                                        GrColorFormat_t color_format,
                                        GrOriginLocation_t origin_location,
                                        int nColBuffers, int nAuxBuffers)
{
    (void)hwnd;
    if (g_dos_glide_ctx.initialized == 0u) {
        grGlideInit();
    }
    return nv9x_glide_sst_win_open(&g_dos_glide_ctx, screen_resolution,
                                   refresh_rate, color_format, origin_location,
                                   nColBuffers, nAuxBuffers);
}

FxBool GLIDE_DOS_CALL grSstWinClose(void)
{
    return nv9x_glide_sst_win_close(&g_dos_glide_ctx);
}

void GLIDE_DOS_CALL grBufferClear(GrColor_t color, GrAlpha_t alpha, FxU16 depth)
{
    nv9x_glide_buffer_clear(&g_dos_glide_ctx, color, alpha, depth);
}

void GLIDE_DOS_CALL grBufferSwap(int swap_interval)
{
    nv9x_glide_buffer_swap(&g_dos_glide_ctx, swap_interval);
}

void GLIDE_DOS_CALL grDrawTriangle(const GrVertex *a, const GrVertex *b,
                                   const GrVertex *c)
{
    nv9x_glide_draw_triangle(&g_dos_glide_ctx, a, b, c);
}

void GLIDE_DOS_CALL grColorCombine(GrCombineFunction_t function,
                                   GrCombineFactor_t factor,
                                   GrCombineLocal_t local,
                                   GrCombineOther_t other,
                                   FxBool invert)
{
    nv9x_glide_color_combine(&g_dos_glide_ctx, function, factor,
                             local, other, invert);
}

void GLIDE_DOS_CALL grAlphaCombine(GrCombineFunction_t function,
                                   GrCombineFactor_t factor,
                                   GrCombineLocal_t local,
                                   GrCombineOther_t other,
                                   FxBool invert)
{
    nv9x_glide_alpha_combine(&g_dos_glide_ctx, function, factor,
                             local, other, invert);
}

void GLIDE_DOS_CALL grTexCombine(GrChipID_t tmu,
                                 GrCombineFunction_t rgb_function,
                                 GrCombineFactor_t rgb_factor,
                                 GrCombineFunction_t alpha_function,
                                 GrCombineFactor_t alpha_factor,
                                 FxBool rgb_invert,
                                 FxBool alpha_invert)
{
    nv9x_glide_tex_combine(&g_dos_glide_ctx, tmu, rgb_function, rgb_factor,
                           alpha_function, alpha_factor,
                           rgb_invert, alpha_invert, FXFALSE);
}

void GLIDE_DOS_CALL grTexDownloadMipMap(GrChipID_t tmu, FxU32 startAddress,
                                        FxU32 evenOdd, GrTexInfo *info)
{
    nv9x_glide_tex_download_mipmap(&g_dos_glide_ctx, tmu, startAddress,
                                   evenOdd, info);
}

void GLIDE_DOS_CALL grTexDownloadTable(GrChipID_t tmu, GrTexTable_t type,
                                       void *data)
{
    nv9x_glide_tex_download_table(&g_dos_glide_ctx, tmu, type, data);
}

void GLIDE_DOS_CALL grTexSource(GrChipID_t tmu, FxU32 startAddress,
                                FxU32 evenOdd, GrTexInfo *info)
{
    nv9x_glide_tex_source(&g_dos_glide_ctx, tmu, startAddress, evenOdd, info);
}

void GLIDE_DOS_CALL grFogMode(GrFogMode_t mode)
{
    nv9x_glide_fog_mode(&g_dos_glide_ctx, mode);
}

void GLIDE_DOS_CALL grFogColorValue(GrColor_t fogcolor)
{
    nv9x_glide_fog_color_value(&g_dos_glide_ctx, fogcolor);
}

void GLIDE_DOS_CALL grFogTable(const GrFog_t ft[GR_FOG_TABLE_SIZE])
{
    nv9x_glide_fog_table(&g_dos_glide_ctx, ft);
}

void GLIDE_DOS_CALL grChromakeyMode(FxBool mode)
{
    nv9x_glide_chromakey_mode(&g_dos_glide_ctx, mode);
}

void GLIDE_DOS_CALL grChromakeyValue(GrColor_t value)
{
    nv9x_glide_chromakey_value(&g_dos_glide_ctx, value);
}

void GLIDE_DOS_CALL grGammaCorrectionValue(float value)
{
    nv9x_glide_gamma_correction_value(&g_dos_glide_ctx, value);
}

FxBool GLIDE_DOS_CALL grLfbLock(GrLock_t type, GrBuffer_t buffer,
                                GrLfbWriteMode_t writeMode,
                                GrOriginLocation_t origin,
                                FxBool pixelPipeline, GrLfbInfo_t *info)
{
    return nv9x_glide_lfb_lock(&g_dos_glide_ctx, type, buffer, writeMode,
                               origin, pixelPipeline, info);
}

FxBool GLIDE_DOS_CALL grLfbUnlock(GrLock_t type, GrBuffer_t buffer)
{
    return nv9x_glide_lfb_unlock(&g_dos_glide_ctx, type, buffer);
}

int GLIDE_DOS_CALL _LibMain(unsigned reason)
{
    if (reason == 0u && g_dos_glide_ctx.initialized != 0u) {
        nv9x_glide_ctx_destroy(&g_dos_glide_ctx);
    }
    return 1;
}
