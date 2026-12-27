/* SPDX-License-Identifier: MIT */
/*
 * PowerVR Series 1 (PCX1/PCX2) SGL.DLL public frontend.
 *
 * Implements all 142 authentic Matrox m3D 4.1.1.5 exported functions:
 *   - 140 uncommented public API_FN functions from MIT PowerVR-Series1
 *     Source/sgl.h (SGL_HEADER_VERSION "1.33")
 *   - SglSetGlobal (@7, Source/sgl.h)
 *   - sgl_register_api (@87, Source/sgl_api.h)
 */

#include "pvr_internal.h"

#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <windows.h>

static nv9x_pvr_ctx_t g_win32_pvr_ctx;
static HANDLE g_win32_vxd = INVALID_HANDLE_VALUE;

static int pvr_win32_ioctl(void *user_ctx, uint32_t code,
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
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        nv9x_config_t cfg;
        uint8_t sm_arch = NV9X_SM_ARCH_GA102;
        nv9x_config_init_defaults(&cfg);
        g_win32_vxd = CreateFileA(NV9X_VXD_DEVICE_NAME,
                                  GENERIC_READ | GENERIC_WRITE,
                                  0u, NULL, OPEN_EXISTING, 0u, NULL);
        if (g_win32_vxd != INVALID_HANDLE_VALUE) {
            nv9x_caps_t caps;
            DWORD ret = 0u;
            memset(&caps, 0, sizeof(caps));
            if (DeviceIoControl(g_win32_vxd, (DWORD)NV9X_IOCTL_GET_CAPS,
                                NULL, 0u, &caps, (DWORD)sizeof(caps), &ret, NULL) &&
                caps.abi_magic == NV9X_ABI_MAGIC &&
                (caps.sm_arch == NV9X_SM_ARCH_GA102 ||
                 caps.sm_arch == NV9X_SM_ARCH_AD10X)) {
                sm_arch = caps.sm_arch;
            }
        }
        if (nv9x_pvr_ctx_init(&g_win32_pvr_ctx, &cfg, sm_arch) == 0) {
            g_win32_pvr_ctx.globals[SGL_DllHandle] = (void *)hinst;
            if (g_win32_vxd != INVALID_HANDLE_VALUE) {
                nv9x_pvr_ctx_set_transport(&g_win32_pvr_ctx,
                                           pvr_win32_ioctl, g_win32_vxd);
            }
            nv9x_pvr_set_default_ctx(&g_win32_pvr_ctx);
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        if (g_win32_pvr_ctx.initialized != 0u) {
            nv9x_pvr_ctx_destroy(&g_win32_pvr_ctx);
        }
        if (g_win32_vxd != INVALID_HANDLE_VALUE) {
            CloseHandle(g_win32_vxd);
            g_win32_vxd = INVALID_HANDLE_VALUE;
        }
    }
    return TRUE;
}
#endif

static nv9x_pvr_ctx_t *pvr_ctx(void)
{
    nv9x_pvr_ctx_t *ctx = nv9x_pvr_get_default_ctx();
#if !defined(_WIN32)
    static nv9x_pvr_ctx_t s_fallback_ctx;
    if (ctx == NULL) {
        if (s_fallback_ctx.initialized == 0u) {
            nv9x_config_t cfg;
            nv9x_config_init_defaults(&cfg);
            if (nv9x_pvr_ctx_init(&s_fallback_ctx, &cfg, NV9X_SM_ARCH_GA102) != 0) {
                return NULL;
            }
        }
        ctx = &s_fallback_ctx;
    }
#endif
    return ctx;
}

static int pvr_map_size_to_dim(sgl_map_sizes sz)
{
    switch (sz) {
    case sgl_map_32x32:   return 32;
    case sgl_map_64x64:   return 64;
    case sgl_map_128x128: return 128;
    case sgl_map_256x256: return 256;
    default:              return 0;
    }
}

static uint32_t pvr_calc_tex_bytes(sgl_map_types mt, sgl_map_sizes ms)
{
    int dim = pvr_map_size_to_dim(ms);
    uint32_t bpp = (mt == sgl_map_8bit) ? 1u : 2u;
    uint32_t base;

    if (dim <= 0) {
        return 0u;
    }
    base = (uint32_t)dim * (uint32_t)dim * bpp;
    if (mt == sgl_map_16bit_mm || mt == sgl_map_trans16_mm) {
        base = base + (base / 3u) + 16u;
    }
    return base;
}

static uint32_t pvr_rd_le16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t pvr_rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static void pvr_vec_copy(sgl_vector dst, const sgl_vector src)
{
    if (dst == NULL) {
        return;
    }
    if (src != NULL) {
        dst[0] = src[0];
        dst[1] = src[1];
        dst[2] = src[2];
    } else {
        dst[0] = 0.0f;
        dst[1] = 0.0f;
        dst[2] = 0.0f;
    }
}

static void pvr_uv_copy(sgl_2d_vec dst, const sgl_2d_vec src)
{
    if (dst == NULL) {
        return;
    }
    if (src != NULL) {
        dst[0] = src[0];
        dst[1] = src[1];
    } else {
        dst[0] = 0.0f;
        dst[1] = 0.0f;
    }
}

static void pvr_col_copy(sgl_colour dst, const sgl_colour src)
{
    pvr_vec_copy(dst, src);
}

static int pvr_alloc_convex_slot(nv9x_pvr_ctx_t *ctx, sgl_bool gen_name,
                                 uint8_t hidden, uint8_t is_lv, uint8_t is_sv,
                                 int light_name)
{
    uint32_t i;
    (void)gen_name;
    for (i = 0u; i < NV9X_PVR_MAX_CONVEX; ++i) {
        if (ctx->convexes[i].used == 0u) {
            memset(&ctx->convexes[i], 0, sizeof(ctx->convexes[i]));
            ctx->convexes[i].used = 1u;
            ctx->convexes[i].hidden = hidden;
            ctx->convexes[i].is_light_vol = is_lv;
            ctx->convexes[i].is_shadow_vol = is_sv;
            ctx->convexes[i].light_name = light_name;
            ctx->cur_convex = (int)i;
            return (int)(i + 1u);
        }
    }
    nv9x_pvr_set_error(ctx, sgl_err_no_mem);
    return sgl_err_no_mem;
}

static int pvr_alloc_tex_slot(nv9x_pvr_ctx_t *ctx)
{
    uint32_t i;
    for (i = 0u; i < NV9X_PVR_MAX_TEXTURES; ++i) {
        if (ctx->textures[i].used == 0u) {
            memset(&ctx->textures[i], 0, sizeof(ctx->textures[i]));
            return (int)i;
        }
    }
    return -1;
}

static void pvr_free_tex_slot(nv9x_pvr_ctx_t *ctx, int idx)
{
    if (idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_TEXTURES) {
        return;
    }
    if (ctx->textures[idx].used != 0u) {
        if (ctx->tex_heap_used >= ctx->textures[idx].mem_bytes) {
            ctx->tex_heap_used -= ctx->textures[idx].mem_bytes;
        } else {
            ctx->tex_heap_used = 0u;
        }
        memset(&ctx->textures[idx], 0, sizeof(ctx->textures[idx]));
    }
}

/* =========================================================================
 * Windows / Thin-layer / Version / Error Routines
 * ========================================================================= */

sgl_win_versions * CALL_CONV sgl_get_win_versions(void)
{
    static sgl_win_versions wv;
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int is_pcx1 = (ctx != NULL && ctx->cfg.pvr_hw_profile == 1u);

    wv.required_sglwin32_header = SGL_HEADER_VERSION;
    wv.sgl_vxd_rev = "NV9X 1.0";
    wv.pci_bridge_vendor_id = "0x1033";
    wv.pci_bridge_device_id = is_pcx1 ? "0x002A" : "0x0046";
    wv.pci_bridge_rev = "0x01";
    wv.pci_bridge_irq = "0";
    wv.pci_bridge_io_base = "0x0000";
    wv.tsp_rev = is_pcx1 ? "PCX1" : "PCX2";
    wv.tsp_mem_size = "4MB";
    wv.isp_rev = is_pcx1 ? "PCX1" : "PCX2";
    wv.mode = (ctx != NULL && ctx->address_mode) ? "Address" : "DirectDraw";
    wv.status = "OK";
    wv.build_info = "NV9X PowerVR Series 1 SGL";
    return &wv;
}

sgl_versions * CALL_CONV sgl_get_versions(void)
{
    static sgl_versions v;
    v.library = "4.1.1.5-NV9X";
    v.required_header = SGL_HEADER_VERSION;
    return &v;
}

void CALL_CONV sgl_get_errors(int *earliest_error, int *most_recent_error)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL) {
        if (earliest_error != NULL) *earliest_error = sgl_err_failed_init;
        if (most_recent_error != NULL) *most_recent_error = sgl_err_failed_init;
        return;
    }
    if (earliest_error != NULL) *earliest_error = ctx->err_earliest;
    if (most_recent_error != NULL) *most_recent_error = ctx->err_latest;
    ctx->err_earliest = sgl_no_err;
    ctx->err_latest = sgl_no_err;
}

int CALL_CONV sgl_use_ddraw_mode(void *hWnd, PROC_2D_CALLBACK Proc2d)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    CALLBACK_SURFACE_PARAMS params;
    int rc;

    if (ctx == NULL) {
        return sgl_err_failed_init;
    }
    if (Proc2d == NULL) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return sgl_err_bad_parameter;
    }

    memset(&params, 0, sizeof(params));
    rc = Proc2d(&params);
    if (rc != sgl_no_err) {
        nv9x_pvr_set_error(ctx, rc);
        return rc;
    }

    ctx->ddraw_hwnd = hWnd;
    ctx->ddraw_callback = Proc2d;
    ctx->ddraw_surface = params;
    ctx->ddraw_mode = 1u;
    ctx->address_mode = 0u;
    if (params.wWidth > 0u) ctx->width = (uint32_t)params.wWidth;
    if (params.wHeight > 0u) ctx->height = (uint32_t)params.wHeight;
    if (params.wBitsPerPixel > 0u) ctx->bpp = (uint32_t)params.wBitsPerPixel;
    return sgl_no_err;
}

int CALL_CONV sgl_use_address_mode(PROC_ADDRESS_CALLBACK ProcNextAddress,
                                   sgl_uint32 **pStatus)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();

    if (ctx == NULL) {
        return sgl_err_failed_init;
    }
    if (ProcNextAddress == NULL) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return sgl_err_bad_parameter;
    }

    ctx->addr_callback = ProcNextAddress;
    ctx->address_mode = 1u;
    ctx->ddraw_mode = 0u;
    ctx->addr_status = 0u;
    ctx->addr_status_ptr = &ctx->addr_status;
    if (pStatus != NULL) {
        *pStatus = &ctx->addr_status;
    }
    return sgl_no_err;
}

int CALL_CONV sgl_use_eor_callback(PROC_END_OF_RENDER_CALLBACK ProcEOR)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL) {
        return sgl_err_failed_init;
    }
    ctx->eor_callback = ProcEOR;
    return sgl_no_err;
}

void CALL_CONV sgl_register_api(sgl_uint32 uMagicNum)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && uMagicNum == API_DEV_MAGIC_NUM) {
        ctx->globals[SGL_APIDev] = (void *)(uintptr_t)uMagicNum;
    }
}

void CALL_CONV SglSetGlobal(SGL_Globals eGlobal, void *pValue)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int slot = (int)eGlobal;
    if (ctx == NULL || slot < 0 || slot >= 6) {
        return;
    }
    ctx->globals[slot] = pValue;
}

/* =========================================================================
 * INI Helpers
 * ========================================================================= */

sgl_bool CALL_CONV sgl_get_ini_string(char *ReturnData, int ReturnSize,
                                      char *DefaultDataValue,
                                      char *Section, char *Entry)
{
    return nv9x_pvr_ini_get_string(pvr_ctx(), ReturnData, ReturnSize,
                                   DefaultDataValue, Section, Entry);
}

sgl_bool CALL_CONV sgl_get_ini_int(sgl_int32 *ReturnData,
                                   sgl_int32 DefaultDataValue,
                                   char *Section, char *Entry)
{
    return nv9x_pvr_ini_get_int(pvr_ctx(), ReturnData, DefaultDataValue,
                                Section, Entry);
}

/* =========================================================================
 * Device and Viewport Routines
 * ========================================================================= */

int CALL_CONV sgl_create_screen_device(int device_number, int x_dimension,
                                       int y_dimension,
                                       sgl_device_colour_types device_mode,
                                       sgl_bool double_buffer)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t i;

    if (ctx == NULL) {
        return sgl_err_failed_init;
    }
    if (x_dimension <= 0 || y_dimension <= 0) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return sgl_err_bad_parameter;
    }
    for (i = 0u; i < NV9X_PVR_MAX_DEVICES; ++i) {
        if (ctx->devices[i].used == 0u) {
            ctx->devices[i].used = 1u;
            ctx->devices[i].device_number = device_number;
            ctx->devices[i].x_dim = x_dimension;
            ctx->devices[i].y_dim = y_dimension;
            ctx->devices[i].mode = device_mode;
            ctx->devices[i].double_buffer = double_buffer;
            ctx->width = (uint32_t)x_dimension;
            ctx->height = (uint32_t)y_dimension;
            ctx->bpp = (device_mode == sgl_device_24bit) ? 24u : 16u;
            return (int)(i + 1u);
        }
    }
    nv9x_pvr_set_error(ctx, sgl_err_no_mem);
    return sgl_err_no_mem;
}

int CALL_CONV sgl_get_device(int device_name, int *device_number,
                             int *x_dimension, int *y_dimension,
                             sgl_device_colour_types *device_mode,
                             sgl_bool *double_buffer)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = device_name - 1;

    if (ctx == NULL) return sgl_err_failed_init;
    if (idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_DEVICES ||
        ctx->devices[idx].used == 0u) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_device);
        return sgl_err_bad_device;
    }
    if (device_number != NULL) *device_number = ctx->devices[idx].device_number;
    if (x_dimension != NULL) *x_dimension = ctx->devices[idx].x_dim;
    if (y_dimension != NULL) *y_dimension = ctx->devices[idx].y_dim;
    if (device_mode != NULL) *device_mode = ctx->devices[idx].mode;
    if (double_buffer != NULL) *double_buffer = ctx->devices[idx].double_buffer;
    return sgl_no_err;
}

void CALL_CONV sgl_delete_device(int device_name)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = device_name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_DEVICES) {
        memset(&ctx->devices[idx], 0, sizeof(ctx->devices[idx]));
    }
}

int CALL_CONV sgl_create_viewport(int parent_device, int left, int top,
                                  int right, int bottom, float cam_rect_left,
                                  float cam_rect_top, float cam_rect_right,
                                  float cam_rect_bottom)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t i;

    if (ctx == NULL) return sgl_err_failed_init;
    if (right <= left || bottom <= top) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return sgl_err_bad_parameter;
    }
    for (i = 0u; i < NV9X_PVR_MAX_VIEWPORTS; ++i) {
        if (ctx->viewports[i].used == 0u) {
            ctx->viewports[i].used = 1u;
            ctx->viewports[i].parent_device = parent_device;
            ctx->viewports[i].left = left;
            ctx->viewports[i].top = top;
            ctx->viewports[i].right = right;
            ctx->viewports[i].bottom = bottom;
            ctx->viewports[i].cam_left = cam_rect_left;
            ctx->viewports[i].cam_top = cam_rect_top;
            ctx->viewports[i].cam_right = cam_rect_right;
            ctx->viewports[i].cam_bottom = cam_rect_bottom;
            return (int)(i + 1u);
        }
    }
    nv9x_pvr_set_error(ctx, sgl_err_no_mem);
    return sgl_err_no_mem;
}

int CALL_CONV sgl_get_viewport(int viewport, int *left, int *top,
                               int *right, int *bottom, float *cam_rect_left,
                               float *cam_rect_top, float *cam_rect_right,
                               float *cam_rect_bottom)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = viewport - 1;
    if (ctx == NULL) return sgl_err_failed_init;
    if (idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_VIEWPORTS ||
        ctx->viewports[idx].used == 0u) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_name);
        return sgl_err_bad_name;
    }
    if (left != NULL) *left = ctx->viewports[idx].left;
    if (top != NULL) *top = ctx->viewports[idx].top;
    if (right != NULL) *right = ctx->viewports[idx].right;
    if (bottom != NULL) *bottom = ctx->viewports[idx].bottom;
    if (cam_rect_left != NULL) *cam_rect_left = ctx->viewports[idx].cam_left;
    if (cam_rect_top != NULL) *cam_rect_top = ctx->viewports[idx].cam_top;
    if (cam_rect_right != NULL) *cam_rect_right = ctx->viewports[idx].cam_right;
    if (cam_rect_bottom != NULL) *cam_rect_bottom = ctx->viewports[idx].cam_bottom;
    return sgl_no_err;
}

int CALL_CONV sgl_set_viewport(int viewport, int left, int top,
                               int right, int bottom, float cam_rect_left,
                               float cam_rect_top, float cam_rect_right,
                               float cam_rect_bottom)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = viewport - 1;
    if (ctx == NULL) return sgl_err_failed_init;
    if (idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_VIEWPORTS ||
        ctx->viewports[idx].used == 0u) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_name);
        return sgl_err_bad_name;
    }
    ctx->viewports[idx].left = left;
    ctx->viewports[idx].top = top;
    ctx->viewports[idx].right = right;
    ctx->viewports[idx].bottom = bottom;
    ctx->viewports[idx].cam_left = cam_rect_left;
    ctx->viewports[idx].cam_top = cam_rect_top;
    ctx->viewports[idx].cam_right = cam_rect_right;
    ctx->viewports[idx].cam_bottom = cam_rect_bottom;
    return sgl_no_err;
}

void CALL_CONV sgl_subtract_viewport(int viewport, int removed_viewport)
{
    (void)viewport;
    (void)removed_viewport;
}

void CALL_CONV sgl_delete_viewport(int viewport)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = viewport - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_VIEWPORTS) {
        memset(&ctx->viewports[idx], 0, sizeof(ctx->viewports[idx]));
    }
}

/* =========================================================================
 * List and Instance Routines
 * ========================================================================= */

int CALL_CONV sgl_create_list(sgl_bool generate_name, sgl_bool preserve_state,
                              sgl_bool separate_list)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t i;
    (void)generate_name;
    if (ctx == NULL) return sgl_err_failed_init;
    for (i = 0u; i < NV9X_PVR_MAX_LISTS; ++i) {
        if (ctx->lists[i].used == 0u) {
            memset(&ctx->lists[i], 0, sizeof(ctx->lists[i]));
            ctx->lists[i].used = 1u;
            ctx->lists[i].preserve_state = preserve_state;
            ctx->lists[i].separate_list = separate_list;
            ctx->lists[i].parent = ctx->cur_list;
            ctx->cur_list = (int)(i + 1u);
            return (int)(i + 1u);
        }
    }
    nv9x_pvr_set_error(ctx, sgl_err_no_mem);
    return sgl_err_no_mem;
}

void CALL_CONV sgl_to_parent(void)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx;
    if (ctx == NULL || ctx->cur_list <= 0) {
        return;
    }
    idx = ctx->cur_list - 1;
    if ((uint32_t)idx < NV9X_PVR_MAX_LISTS && ctx->lists[idx].used != 0u) {
        ctx->cur_list = ctx->lists[idx].parent;
    } else {
        ctx->cur_list = SGL_DEFAULT_LIST;
    }
}

void CALL_CONV sgl_modify_list(int list_name, sgl_bool clear_list)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = list_name - 1;
    if (ctx == NULL) return;
    if (list_name == SGL_DEFAULT_LIST) {
        ctx->cur_list = SGL_DEFAULT_LIST;
        return;
    }
    if (idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_LISTS &&
        ctx->lists[idx].used != 0u) {
        if (clear_list != 0) {
            ctx->lists[idx].mesh_count = 0;
            ctx->lists[idx].convex_count = 0;
        }
        ctx->cur_list = list_name;
    } else {
        nv9x_pvr_set_error(ctx, sgl_err_bad_name);
    }
}

void CALL_CONV sgl_delete_list(int list_name)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = list_name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_LISTS) {
        memset(&ctx->lists[idx], 0, sizeof(ctx->lists[idx]));
        if (ctx->cur_list == list_name) {
            ctx->cur_list = SGL_DEFAULT_LIST;
        }
    }
}

void CALL_CONV sgl_detach_list(int list_name)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = list_name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_LISTS &&
        ctx->lists[idx].used != 0u) {
        ctx->lists[idx].parent = SGL_NULL_LIST;
    }
}

void CALL_CONV sgl_attach_list(int list_name)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = list_name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_LISTS &&
        ctx->lists[idx].used != 0u) {
        ctx->lists[idx].parent = ctx->cur_list;
    }
}

void CALL_CONV sgl_set_ignore_list(int list_name, sgl_bool ignore)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = list_name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_LISTS &&
        ctx->lists[idx].used != 0u) {
        ctx->lists[idx].ignored = ignore;
    }
}

void CALL_CONV sgl_use_instance(int list_to_instance)
{
    (void)list_to_instance;
}

void CALL_CONV sgl_instance_substitutions(int num_subs, int *instance_params)
{
    (void)num_subs;
    (void)instance_params;
}

void CALL_CONV sgl_dump_list(int listname, FILE *outfile,
                             sgl_uint32 traverse_flags)
{
    (void)traverse_flags;
    if (outfile != NULL) {
        fprintf(outfile, "SGL List %d\n", listname);
    }
}

/* =========================================================================
 * Transformation Routines
 * ========================================================================= */

int CALL_CONV sgl_create_transform(sgl_bool generate_name)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t i;
    (void)generate_name;
    if (ctx == NULL) return sgl_err_failed_init;
    for (i = 0u; i < NV9X_PVR_MAX_TRANSFORMS; ++i) {
        if (ctx->transforms[i].used == 0u) {
            memset(&ctx->transforms[i], 0, sizeof(ctx->transforms[i]));
            ctx->transforms[i].used = 1u;
            ctx->transforms[i].sx = 1.0f;
            ctx->transforms[i].sy = 1.0f;
            ctx->transforms[i].sz = 1.0f;
            ctx->cur_transform = (int)i;
            return (int)(i + 1u);
        }
    }
    nv9x_pvr_set_error(ctx, sgl_err_no_mem);
    return sgl_err_no_mem;
}

void CALL_CONV sgl_modify_transform(int name, sgl_bool clear_transform)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx == NULL || idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_TRANSFORMS ||
        ctx->transforms[idx].used == 0u) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_name);
        return;
    }
    if (clear_transform != 0) {
        memset(&ctx->transforms[idx], 0, sizeof(ctx->transforms[idx]));
        ctx->transforms[idx].used = 1u;
        ctx->transforms[idx].sx = 1.0f;
        ctx->transforms[idx].sy = 1.0f;
        ctx->transforms[idx].sz = 1.0f;
    }
    ctx->cur_transform = idx;
}

void CALL_CONV sgl_translate(float x, float y, float z)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && ctx->cur_transform >= 0 &&
        (uint32_t)ctx->cur_transform < NV9X_PVR_MAX_TRANSFORMS) {
        ctx->transforms[ctx->cur_transform].tx += x;
        ctx->transforms[ctx->cur_transform].ty += y;
        ctx->transforms[ctx->cur_transform].tz += z;
    }
}

void CALL_CONV sgl_rotate(sgl_vector axis, float angle)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && axis != NULL && ctx->cur_transform >= 0 &&
        (uint32_t)ctx->cur_transform < NV9X_PVR_MAX_TRANSFORMS) {
        ctx->transforms[ctx->cur_transform].rx = axis[0];
        ctx->transforms[ctx->cur_transform].ry = axis[1];
        ctx->transforms[ctx->cur_transform].rz = axis[2];
        ctx->transforms[ctx->cur_transform].rangle += angle;
    }
}

void CALL_CONV sgl_scale(float x, float y, float z)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && ctx->cur_transform >= 0 &&
        (uint32_t)ctx->cur_transform < NV9X_PVR_MAX_TRANSFORMS) {
        ctx->transforms[ctx->cur_transform].sx *= x;
        ctx->transforms[ctx->cur_transform].sy *= y;
        ctx->transforms[ctx->cur_transform].sz *= z;
    }
}

/* =========================================================================
 * Convex / Light Volume / Plane Routines
 * ========================================================================= */

int CALL_CONV sgl_create_convex(sgl_bool generate_name)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    return (ctx != NULL) ? pvr_alloc_convex_slot(ctx, generate_name, 0u, 0u, 0u, -1)
                         : sgl_err_failed_init;
}

int CALL_CONV sgl_create_light_volume(const sgl_bool bGenerateName,
                                      const sgl_bool bLightVol,
                                      const int LightName)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    return (ctx != NULL)
        ? pvr_alloc_convex_slot(ctx, bGenerateName, 0u,
                                (bLightVol != 0) ? 1u : 0u,
                                (bLightVol != 0) ? 0u : 1u, LightName)
        : sgl_err_failed_init;
}

int CALL_CONV sgl_create_hidden_convex(sgl_bool bGenerateName)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    return (ctx != NULL) ? pvr_alloc_convex_slot(ctx, bGenerateName, 1u, 0u, 0u, -1)
                         : sgl_err_failed_init;
}

void CALL_CONV sgl_modify_convex(int name, sgl_bool clear)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx == NULL || idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_CONVEX ||
        ctx->convexes[idx].used == 0u) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_name);
        return;
    }
    if (clear != 0) {
        free(ctx->convexes[idx].planes);
        ctx->convexes[idx].planes = NULL;
        ctx->convexes[idx].plane_count = 0;
    }
    ctx->cur_convex = idx;
}

static int pvr_push_plane(nv9x_pvr_ctx_t *ctx, const nv9x_pvr_plane_t *pl)
{
    nv9x_pvr_convex_t *cv;
    nv9x_pvr_plane_t *np;

    if (ctx == NULL || ctx->cur_convex < 0 ||
        (uint32_t)ctx->cur_convex >= NV9X_PVR_MAX_CONVEX) {
        nv9x_pvr_set_error(ctx, sgl_err_no_convex);
        return sgl_err_no_convex;
    }
    cv = &ctx->convexes[ctx->cur_convex];
    if (cv->plane_count >= SGL_MAX_PLANES) {
        nv9x_pvr_set_error(ctx, sgl_err_too_many_planes);
        return sgl_err_too_many_planes;
    }
    np = (nv9x_pvr_plane_t *)realloc(
        cv->planes, (size_t)(cv->plane_count + 1) * sizeof(nv9x_pvr_plane_t));
    if (np == NULL) {
        nv9x_pvr_set_error(ctx, sgl_err_no_mem);
        return sgl_err_no_mem;
    }
    cv->planes = np;
    cv->planes[cv->plane_count++] = *pl;
    return sgl_no_err;
}

void CALL_CONV sgl_add_simple_plane(sgl_vector surface_point,
                                    sgl_vector normal, sgl_bool invisible)
{
    nv9x_pvr_plane_t pl;
    memset(&pl, 0, sizeof(pl));
    pvr_vec_copy(pl.p[0], surface_point);
    pvr_vec_copy(pl.n[0], normal);
    pl.invisible = invisible;
    (void)pvr_push_plane(pvr_ctx(), &pl);
}

void CALL_CONV sgl_add_shadow_limit_plane(sgl_vector surface_point,
                                          sgl_vector normal)
{
    nv9x_pvr_plane_t pl;
    memset(&pl, 0, sizeof(pl));
    pvr_vec_copy(pl.p[0], surface_point);
    pvr_vec_copy(pl.n[0], normal);
    pl.shadow_limit = TRUE;
    pl.invisible = TRUE;
    (void)pvr_push_plane(pvr_ctx(), &pl);
}

void CALL_CONV sgl_add_plane(sgl_vector surface_point, sgl_vector point2,
                             sgl_vector point3, sgl_bool invisible,
                             sgl_vector normal1, sgl_vector normal2,
                             sgl_vector normal3, sgl_2d_vec uv1,
                             sgl_2d_vec uv2, sgl_2d_vec uv3)
{
    nv9x_pvr_plane_t pl;
    memset(&pl, 0, sizeof(pl));
    pvr_vec_copy(pl.p[0], surface_point);
    pvr_vec_copy(pl.p[1], point2);
    pvr_vec_copy(pl.p[2], point3);
    pvr_vec_copy(pl.n[0], normal1);
    pvr_vec_copy(pl.n[1], normal2);
    pvr_vec_copy(pl.n[2], normal3);
    pvr_uv_copy(pl.uv[0], uv1);
    pvr_uv_copy(pl.uv[1], uv2);
    pvr_uv_copy(pl.uv[2], uv3);
    pl.invisible = invisible;
    (void)pvr_push_plane(pvr_ctx(), &pl);
}

void CALL_CONV sgl_set_simple_plane(int plane_index, sgl_vector surface_point,
                                    sgl_vector normal, sgl_bool invisible)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL || ctx->cur_convex < 0) return;
    if (plane_index < 0 || plane_index >= ctx->convexes[ctx->cur_convex].plane_count) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_index);
        return;
    }
    pvr_vec_copy(ctx->convexes[ctx->cur_convex].planes[plane_index].p[0], surface_point);
    pvr_vec_copy(ctx->convexes[ctx->cur_convex].planes[plane_index].n[0], normal);
    ctx->convexes[ctx->cur_convex].planes[plane_index].invisible = invisible;
}

void CALL_CONV sgl_set_plane(int plane_index, sgl_vector surface_point,
                             sgl_vector point2, sgl_vector point3,
                             sgl_bool invisible, sgl_vector normal1,
                             sgl_vector normal2, sgl_vector normal3,
                             sgl_2d_vec uv1, sgl_2d_vec uv2, sgl_2d_vec uv3)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    nv9x_pvr_plane_t *pl;
    if (ctx == NULL || ctx->cur_convex < 0) return;
    if (plane_index < 0 || plane_index >= ctx->convexes[ctx->cur_convex].plane_count) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_index);
        return;
    }
    pl = &ctx->convexes[ctx->cur_convex].planes[plane_index];
    pvr_vec_copy(pl->p[0], surface_point);
    pvr_vec_copy(pl->p[1], point2);
    pvr_vec_copy(pl->p[2], point3);
    pvr_vec_copy(pl->n[0], normal1);
    pvr_vec_copy(pl->n[1], normal2);
    pvr_vec_copy(pl->n[2], normal3);
    pvr_uv_copy(pl->uv[0], uv1);
    pvr_uv_copy(pl->uv[1], uv2);
    pvr_uv_copy(pl->uv[2], uv3);
    pl->invisible = invisible;
}

void CALL_CONV sgl_delete_plane(int plane_index)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    nv9x_pvr_convex_t *cv;
    if (ctx == NULL || ctx->cur_convex < 0) return;
    cv = &ctx->convexes[ctx->cur_convex];
    if (plane_index < 0 || plane_index >= cv->plane_count) return;
    if (plane_index < cv->plane_count - 1) {
        memmove(&cv->planes[plane_index], &cv->planes[plane_index + 1],
                (size_t)(cv->plane_count - 1 - plane_index) * sizeof(nv9x_pvr_plane_t));
    }
    cv->plane_count -= 1;
}

int CALL_CONV sgl_plane_count(void)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL || ctx->cur_convex < 0 ||
        (uint32_t)ctx->cur_convex >= NV9X_PVR_MAX_CONVEX) {
        return 0;
    }
    return ctx->convexes[ctx->cur_convex].plane_count;
}

/* =========================================================================
 * Mesh Routines
 * ========================================================================= */

int CALL_CONV sgl_create_mesh(sgl_bool generate_name)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t i;
    (void)generate_name;
    if (ctx == NULL) return sgl_err_failed_init;
    for (i = 0u; i < NV9X_PVR_MAX_MESHES; ++i) {
        if (ctx->meshes[i].used == 0u) {
            memset(&ctx->meshes[i], 0, sizeof(ctx->meshes[i]));
            ctx->meshes[i].used = 1u;
            ctx->meshes[i].cull_mode = sgl_no_cull;
            ctx->cur_mesh = (int)i;
            return (int)(i + 1u);
        }
    }
    nv9x_pvr_set_error(ctx, sgl_err_no_mem);
    return sgl_err_no_mem;
}

void CALL_CONV sgl_delete_mesh(int mesh_name)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = mesh_name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_MESHES) {
        free(ctx->meshes[idx].verts);
        free(ctx->meshes[idx].faces);
        memset(&ctx->meshes[idx], 0, sizeof(ctx->meshes[idx]));
        if (ctx->cur_mesh == idx) ctx->cur_mesh = -1;
    }
}

void CALL_CONV sgl_modify_mesh(int mesh_name, sgl_bool clear_mesh)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = mesh_name - 1;
    if (ctx == NULL || idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_MESHES ||
        ctx->meshes[idx].used == 0u) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_name);
        return;
    }
    if (clear_mesh != 0) {
        ctx->meshes[idx].vert_count = 0;
        ctx->meshes[idx].face_count = 0;
    }
    ctx->cur_mesh = idx;
}

void CALL_CONV sgl_add_vertices(int num_to_add, sgl_vector *vertices,
                                sgl_vector *vertex_normals,
                                sgl_2d_vec *vertex_uvs)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    nv9x_pvr_mesh_t *m;
    int new_count;
    int i;

    if (ctx == NULL || ctx->cur_mesh < 0) {
        nv9x_pvr_set_error(ctx, sgl_err_no_mesh);
        return;
    }
    if (num_to_add <= 0 || vertices == NULL) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return;
    }
    m = &ctx->meshes[ctx->cur_mesh];
    if (num_to_add > SGL_MAX_VERTS - m->vert_count) {
        nv9x_pvr_set_error(ctx, sgl_err_no_mem);
        return;
    }
    new_count = m->vert_count + num_to_add;
    if (new_count > m->vert_cap) {
        int ncap = (m->vert_cap > 0) ? m->vert_cap : 16;
        nv9x_pvr_mesh_vert_t *nv;
        while (ncap < new_count) ncap *= 2;
        nv = (nv9x_pvr_mesh_vert_t *)realloc(
            m->verts, (size_t)ncap * sizeof(nv9x_pvr_mesh_vert_t));
        if (nv == NULL) {
            nv9x_pvr_set_error(ctx, sgl_err_no_mem);
            return;
        }
        m->verts = nv;
        m->vert_cap = ncap;
    }
    for (i = 0; i < num_to_add; ++i) {
        nv9x_pvr_mesh_vert_t *dst = &m->verts[m->vert_count + i];
        pvr_vec_copy(dst->pos, vertices[i]);
        pvr_vec_copy(dst->normal, (vertex_normals != NULL) ? vertex_normals[i] : NULL);
        pvr_uv_copy(dst->uv, (vertex_uvs != NULL) ? vertex_uvs[i] : NULL);
    }
    m->vert_count = new_count;
}

void CALL_CONV sgl_add_face(int num_face_points, int *vertex_ids)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    nv9x_pvr_mesh_t *m;
    int i;

    if (ctx == NULL || ctx->cur_mesh < 0) {
        nv9x_pvr_set_error(ctx, sgl_err_no_mesh);
        return;
    }
    if (num_face_points < 3 || num_face_points > SGL_MAX_FACE_VERTS ||
        vertex_ids == NULL) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return;
    }
    m = &ctx->meshes[ctx->cur_mesh];
    if (m->face_count >= SGL_MAX_FACES) {
        nv9x_pvr_set_error(ctx, sgl_err_no_mem);
        return;
    }
    if (m->face_count >= m->face_cap) {
        int ncap = (m->face_cap > 0) ? m->face_cap * 2 : 16;
        nv9x_pvr_mesh_face_t *nf = (nv9x_pvr_mesh_face_t *)realloc(
            m->faces, (size_t)ncap * sizeof(nv9x_pvr_mesh_face_t));
        if (nf == NULL) {
            nv9x_pvr_set_error(ctx, sgl_err_no_mem);
            return;
        }
        m->faces = nf;
        m->face_cap = ncap;
    }
    m->faces[m->face_count].num_verts = num_face_points;
    for (i = 0; i < num_face_points; ++i) {
        m->faces[m->face_count].idx[i] = vertex_ids[i];
    }
    m->face_count += 1;
}

void CALL_CONV sgl_set_cull_mode(sgl_cull_mode cull_mode)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && ctx->cur_mesh >= 0) {
        ctx->meshes[ctx->cur_mesh].cull_mode = cull_mode;
    }
}

int CALL_CONV sgl_num_vertices(void)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    return (ctx != NULL && ctx->cur_mesh >= 0)
        ? ctx->meshes[ctx->cur_mesh].vert_count : 0;
}

int CALL_CONV sgl_num_faces(void)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    return (ctx != NULL && ctx->cur_mesh >= 0)
        ? ctx->meshes[ctx->cur_mesh].face_count : 0;
}

int CALL_CONV sgl_num_face_vertices(int face)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL || ctx->cur_mesh < 0 || face < 0 ||
        face >= ctx->meshes[ctx->cur_mesh].face_count) {
        return 0;
    }
    return ctx->meshes[ctx->cur_mesh].faces[face].num_verts;
}

int CALL_CONV sgl_get_vertex(int vertex, sgl_vector position,
                             sgl_vector normal, sgl_2d_vec uv)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    nv9x_pvr_mesh_vert_t *v;
    if (ctx == NULL || ctx->cur_mesh < 0 || vertex < 0 ||
        vertex >= ctx->meshes[ctx->cur_mesh].vert_count) {
        return sgl_err_bad_index;
    }
    v = &ctx->meshes[ctx->cur_mesh].verts[vertex];
    if (position != NULL) pvr_vec_copy(position, v->pos);
    if (normal != NULL) pvr_vec_copy(normal, v->normal);
    if (uv != NULL) pvr_uv_copy(uv, v->uv);
    return sgl_no_err;
}

void CALL_CONV sgl_set_vertex(int vertex, sgl_vector position,
                              sgl_vector normal, sgl_2d_vec uv)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    nv9x_pvr_mesh_vert_t *v;
    if (ctx == NULL || ctx->cur_mesh < 0 || vertex < 0 ||
        vertex >= ctx->meshes[ctx->cur_mesh].vert_count) {
        return;
    }
    v = &ctx->meshes[ctx->cur_mesh].verts[vertex];
    if (position != NULL) pvr_vec_copy(v->pos, position);
    if (normal != NULL) pvr_vec_copy(v->normal, normal);
    if (uv != NULL) pvr_uv_copy(v->uv, uv);
}

int CALL_CONV sgl_get_face(int face, int *vertex_indices)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    nv9x_pvr_mesh_face_t *f;
    int i;
    if (ctx == NULL || ctx->cur_mesh < 0 || face < 0 ||
        face >= ctx->meshes[ctx->cur_mesh].face_count) {
        return sgl_err_bad_index;
    }
    f = &ctx->meshes[ctx->cur_mesh].faces[face];
    if (vertex_indices != NULL) {
        for (i = 0; i < f->num_verts; ++i) {
            vertex_indices[i] = f->idx[i];
        }
    }
    return f->num_verts;
}

void CALL_CONV sgl_set_face(int face, int num_vertices, int *vertex_indices)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    nv9x_pvr_mesh_face_t *f;
    int i;
    if (ctx == NULL || ctx->cur_mesh < 0 || face < 0 ||
        face >= ctx->meshes[ctx->cur_mesh].face_count ||
        num_vertices < 3 || num_vertices > SGL_MAX_FACE_VERTS ||
        vertex_indices == NULL) {
        return;
    }
    f = &ctx->meshes[ctx->cur_mesh].faces[face];
    f->num_verts = num_vertices;
    for (i = 0; i < num_vertices; ++i) {
        f->idx[i] = vertex_indices[i];
    }
}

void CALL_CONV sgl_delete_vertex(int vertex)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    nv9x_pvr_mesh_t *m;
    if (ctx == NULL || ctx->cur_mesh < 0) return;
    m = &ctx->meshes[ctx->cur_mesh];
    if (vertex < 0 || vertex >= m->vert_count) return;
    if (vertex < m->vert_count - 1) {
        memmove(&m->verts[vertex], &m->verts[vertex + 1],
                (size_t)(m->vert_count - 1 - vertex) * sizeof(nv9x_pvr_mesh_vert_t));
    }
    m->vert_count -= 1;
}

void CALL_CONV sgl_delete_face(int face)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    nv9x_pvr_mesh_t *m;
    if (ctx == NULL || ctx->cur_mesh < 0) return;
    m = &ctx->meshes[ctx->cur_mesh];
    if (face < 0 || face >= m->face_count) return;
    if (face < m->face_count - 1) {
        memmove(&m->faces[face], &m->faces[face + 1],
                (size_t)(m->face_count - 1 - face) * sizeof(nv9x_pvr_mesh_face_t));
    }
    m->face_count -= 1;
}

/* =========================================================================
 * Material Routines
 * ========================================================================= */

int CALL_CONV sgl_create_material(sgl_bool generate_name,
                                  sgl_bool param_is_local)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t i;
    (void)generate_name;
    if (ctx == NULL) return sgl_err_failed_init;
    for (i = 0u; i < NV9X_PVR_MAX_MATERIALS; ++i) {
        if (ctx->materials[i].used == 0u) {
            memset(&ctx->materials[i], 0, sizeof(ctx->materials[i]));
            ctx->materials[i].used = 1u;
            ctx->materials[i].local = param_is_local;
            ctx->materials[i].opacity = 1.0f;
            ctx->materials[i].texture_name = SGL_NULL_TEXTURE;
            ctx->cur_material = (int)i;
            return (int)(i + 1u);
        }
    }
    nv9x_pvr_set_error(ctx, sgl_err_no_mem);
    return sgl_err_no_mem;
}

void CALL_CONV sgl_use_material_instance(int instanced_material,
                                         sgl_bool param_is_local)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = instanced_material - 1;
    (void)param_is_local;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_MATERIALS &&
        ctx->materials[idx].used != 0u) {
        ctx->cur_material = idx;
    }
}

void CALL_CONV sgl_modify_material(int name, sgl_bool clear_material)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx == NULL || idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_MATERIALS ||
        ctx->materials[idx].used == 0u) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_name);
        return;
    }
    if (clear_material != 0) {
        memset(&ctx->materials[idx], 0, sizeof(ctx->materials[idx]));
        ctx->materials[idx].used = 1u;
        ctx->materials[idx].opacity = 1.0f;
        ctx->materials[idx].texture_name = SGL_NULL_TEXTURE;
    }
    ctx->cur_material = idx;
}

void CALL_CONV sgl_set_ambient(sgl_colour colour)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && ctx->cur_material >= 0) {
        pvr_col_copy(ctx->materials[ctx->cur_material].ambient, colour);
    }
}

void CALL_CONV sgl_set_diffuse(sgl_colour colour)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && ctx->cur_material >= 0) {
        pvr_col_copy(ctx->materials[ctx->cur_material].diffuse, colour);
    }
}

void CALL_CONV sgl_set_specular(sgl_colour colour, int shininess)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && ctx->cur_material >= 0) {
        pvr_col_copy(ctx->materials[ctx->cur_material].specular, colour);
        ctx->materials[ctx->cur_material].shininess = shininess;
    }
}

void CALL_CONV sgl_set_glow(sgl_colour colour)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && ctx->cur_material >= 0) {
        pvr_col_copy(ctx->materials[ctx->cur_material].glow, colour);
    }
}

void CALL_CONV sgl_set_opacity(float opacity)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && ctx->cur_material >= 0) {
        ctx->materials[ctx->cur_material].opacity = opacity;
    }
}

void CALL_CONV sgl_set_texture_map(int texture_name, sgl_bool flip_u,
                                   sgl_bool flip_v)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && ctx->cur_material >= 0) {
        ctx->materials[ctx->cur_material].texture_name = texture_name;
        ctx->materials[ctx->cur_material].flip_u = flip_u;
        ctx->materials[ctx->cur_material].flip_v = flip_v;
    }
}

void CALL_CONV sgl_set_texture_effect(sgl_bool affect_ambient,
                                      sgl_bool affect_diffuse,
                                      sgl_bool affect_specular,
                                      sgl_bool affect_glow)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL && ctx->cur_material >= 0) {
        ctx->materials[ctx->cur_material].eff_ambient = affect_ambient;
        ctx->materials[ctx->cur_material].eff_diffuse = affect_diffuse;
        ctx->materials[ctx->cur_material].eff_specular = affect_specular;
        ctx->materials[ctx->cur_material].eff_glow = affect_glow;
    }
}

/* =========================================================================
 * Texture Management & Wrapping Routines
 * ========================================================================= */

int CALL_CONV sgl_create_texture(sgl_map_types map_type, sgl_map_sizes map_size,
                                 sgl_mipmap_generation_options generate_mipmap,
                                 sgl_bool dither,
                                 const sgl_intermediate_map *pixel_data,
                                 const sgl_intermediate_map *filtered_maps[])
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t bytes;
    int idx;
    (void)generate_mipmap;
    (void)dither;
    (void)pixel_data;
    (void)filtered_maps;

    if (ctx == NULL) return sgl_err_failed_init;
    bytes = pvr_calc_tex_bytes(map_type, map_size);
    if (bytes == 0u) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return sgl_err_bad_parameter;
    }
    if (bytes > ctx->tex_heap_total - ctx->tex_heap_used) {
        nv9x_pvr_set_error(ctx, sgl_err_texture_memory_full);
        return sgl_err_texture_memory_full;
    }
    idx = pvr_alloc_tex_slot(ctx);
    if (idx < 0) {
        nv9x_pvr_set_error(ctx, sgl_err_texture_memory_full);
        return sgl_err_texture_memory_full;
    }
    ctx->textures[idx].used = 1u;
    ctx->textures[idx].loaded = 1u;
    ctx->textures[idx].has_punchthrough =
        (map_type == sgl_map_trans16 || map_type == sgl_map_trans16_mm) ? 1u : 0u;
    ctx->textures[idx].map_type = map_type;
    ctx->textures[idx].map_size = map_size;
    ctx->textures[idx].dim = pvr_map_size_to_dim(map_size);
    ctx->textures[idx].mem_bytes = bytes;
    ctx->tex_heap_used += bytes;
    return idx + 1;
}

int CALL_CONV sgl_create_cached_texture(long user_id)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx;
    if (ctx == NULL) return sgl_err_failed_init;
    idx = pvr_alloc_tex_slot(ctx);
    if (idx < 0) {
        nv9x_pvr_set_error(ctx, sgl_err_texture_memory_full);
        return sgl_err_texture_memory_full;
    }
    ctx->textures[idx].used = 1u;
    ctx->textures[idx].cached = 1u;
    ctx->textures[idx].loaded = 0u;
    ctx->textures[idx].user_id = user_id;
    return idx + 1;
}

void CALL_CONV sgl_load_cached_texture(int name, sgl_map_types map_type,
                                       sgl_map_sizes map_size,
                                       sgl_mipmap_generation_options generate_mipmap,
                                       sgl_bool dither,
                                       const sgl_intermediate_map *pixel_data,
                                       const sgl_intermediate_map *filtered_maps[],
                                       sgl_bool overide_prepocessed_type)
{
    (void)overide_prepocessed_type;
    (void)sgl_set_texture_extended(name, map_type, map_size, generate_mipmap,
                                   dither, pixel_data, filtered_maps);
}

int CALL_CONV sgl_preprocess_texture(sgl_map_types map_type,
                                     sgl_map_sizes map_size,
                                     sgl_mipmap_generation_options generate_mipmap,
                                     sgl_bool dither,
                                     const sgl_intermediate_map *src_pixel_data,
                                     const sgl_intermediate_map *filtered_maps[],
                                     sgl_intermediate_map *processed_map)
{
    int dim;
    size_t count;
    (void)map_type;
    (void)generate_mipmap;
    (void)dither;
    (void)filtered_maps;

    if (src_pixel_data == NULL || processed_map == NULL) {
        return sgl_err_bad_parameter;
    }
    dim = pvr_map_size_to_dim(map_size);
    if (dim <= 0) {
        return sgl_err_bad_parameter;
    }
    count = (size_t)dim * (size_t)dim;
    processed_map->pixels = (sgl_map_pixel *)calloc(count, sizeof(sgl_map_pixel));
    if (processed_map->pixels == NULL) {
        return sgl_err_no_mem;
    }
    memcpy(processed_map->id, "IMAP", 4u);
    processed_map->x_dim = dim;
    processed_map->y_dim = dim;
    if (src_pixel_data->pixels != NULL && src_pixel_data->x_dim > 0 &&
        src_pixel_data->y_dim > 0) {
        size_t src_count = (size_t)src_pixel_data->x_dim * (size_t)src_pixel_data->y_dim;
        size_t copy_n = (src_count < count) ? src_count : count;
        memcpy(processed_map->pixels, src_pixel_data->pixels,
               copy_n * sizeof(sgl_map_pixel));
    }
    return sgl_no_err;
}

void CALL_CONV sgl_free_pixels(sgl_intermediate_map *imap)
{
    if (imap != NULL) {
        free(imap->pixels);
        imap->pixels = NULL;
        imap->x_dim = 0;
        imap->y_dim = 0;
    }
}

void CALL_CONV sgl_unload_cached_texture(int name)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx == NULL || idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_TEXTURES) return;
    if (ctx->textures[idx].used != 0u) {
        if (ctx->tex_heap_used >= ctx->textures[idx].mem_bytes) {
            ctx->tex_heap_used -= ctx->textures[idx].mem_bytes;
        } else {
            ctx->tex_heap_used = 0u;
        }
        ctx->textures[idx].mem_bytes = 0u;
        ctx->textures[idx].loaded = 0u;
    }
}

void CALL_CONV sgl_register_texture_callback(sgl_tex_callback_func func,
                                             sgl_tex_callback_struct tex_data_array[],
                                             int array_size)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL) return;
    ctx->tex_cb = func;
    ctx->tex_cb_array = tex_data_array;
    ctx->tex_cb_size = array_size;
}

long CALL_CONV sgl_texture_size(sgl_intermediate_map *texture_map)
{
    if (texture_map == NULL || texture_map->x_dim <= 0 || texture_map->y_dim <= 0) {
        return 0L;
    }
    return (long)texture_map->x_dim * (long)texture_map->y_dim *
           (long)sizeof(sgl_map_pixel);
}

void CALL_CONV sgl_set_texture(int texture_name,
                               sgl_mipmap_generation_options generate_mipmap,
                               sgl_bool dither,
                               const sgl_intermediate_map *pixel_data,
                               const sgl_intermediate_map *filtered_maps[])
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = texture_name - 1;
    if (ctx == NULL || idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_TEXTURES ||
        ctx->textures[idx].used == 0u) {
        return;
    }
    (void)sgl_set_texture_extended(texture_name, ctx->textures[idx].map_type,
                                   ctx->textures[idx].map_size, generate_mipmap,
                                   dither, pixel_data, filtered_maps);
}

void CALL_CONV sgl_direct_set_texture(int TextureName, int MapLevel,
                                      sgl_map_types NewMapType,
                                      sgl_direct_srctype EnumSrcType,
                                      int SrcX, int SrcY,
                                      const void *pPixelData,
                                      sgl_uint32 StrideInUINT32,
                                      const sgl_direct_pixformat_struct *pPixFormat,
                                      sgl_bool UseChromaKey,
                                      sgl_uint32 ChromaColourOrIndex,
                                      const void *Palette)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = TextureName - 1;
    (void)MapLevel;
    (void)SrcX;
    (void)SrcY;
    (void)pPixelData;
    (void)StrideInUINT32;
    (void)pPixFormat;
    (void)ChromaColourOrIndex;
    (void)Palette;

    if (ctx == NULL || idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_TEXTURES ||
        ctx->textures[idx].used == 0u) {
        return;
    }
    ctx->textures[idx].map_type = NewMapType;
    ctx->textures[idx].loaded = 1u;
    ctx->textures[idx].has_punchthrough =
        (NewMapType == sgl_map_trans16 || NewMapType == sgl_map_trans16_mm ||
         UseChromaKey != 0 ||
         EnumSrcType == sgl_direct_src_555CK ||
         EnumSrcType == sgl_direct_src_565CK ||
         EnumSrcType == sgl_direct_src_1555 ||
         EnumSrcType == sgl_direct_src_4444) ? 1u : 0u;
}

int CALL_CONV sgl_set_texture_extended(int texture_name,
                                       sgl_map_types new_map_type,
                                       sgl_map_sizes new_map_size,
                                       sgl_mipmap_generation_options generate_mipmap,
                                       sgl_bool dither,
                                       const sgl_intermediate_map *pixel_data,
                                       const sgl_intermediate_map *filtered_maps[])
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = texture_name - 1;
    uint32_t new_bytes;
    uint32_t old_bytes;
    (void)generate_mipmap;
    (void)dither;
    (void)pixel_data;
    (void)filtered_maps;

    if (ctx == NULL) return sgl_err_failed_init;
    if (idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_TEXTURES ||
        ctx->textures[idx].used == 0u) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_name);
        return sgl_err_bad_name;
    }
    new_bytes = pvr_calc_tex_bytes(new_map_type, new_map_size);
    if (new_bytes == 0u) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return sgl_err_bad_parameter;
    }
    old_bytes = ctx->textures[idx].mem_bytes;
    if (new_bytes > old_bytes &&
        (new_bytes - old_bytes) > (ctx->tex_heap_total - ctx->tex_heap_used)) {
        nv9x_pvr_set_error(ctx, sgl_err_texture_memory_full);
        return sgl_err_texture_memory_full;
    }
    ctx->tex_heap_used = ctx->tex_heap_used - old_bytes + new_bytes;
    ctx->textures[idx].map_type = new_map_type;
    ctx->textures[idx].map_size = new_map_size;
    ctx->textures[idx].dim = pvr_map_size_to_dim(new_map_size);
    ctx->textures[idx].mem_bytes = new_bytes;
    ctx->textures[idx].loaded = 1u;
    ctx->textures[idx].has_punchthrough =
        (new_map_type == sgl_map_trans16 ||
         new_map_type == sgl_map_trans16_mm) ? 1u : 0u;
    return sgl_no_err;
}

void CALL_CONV sgl_delete_texture(int texture_name)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL) {
        pvr_free_tex_slot(ctx, texture_name - 1);
    }
}

void CALL_CONV sgl_delete_all_textures(void)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t i;
    if (ctx == NULL) return;
    for (i = 0u; i < NV9X_PVR_MAX_TEXTURES; ++i) {
        pvr_free_tex_slot(ctx, (int)i);
    }
}

unsigned long CALL_CONV sgl_get_free_texture_mem(void)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL || ctx->tex_heap_used >= ctx->tex_heap_total) {
        return 0UL;
    }
    return (unsigned long)(ctx->tex_heap_total - ctx->tex_heap_used);
}

void CALL_CONV sgl_get_free_texture_mem_info(sgl_texture_mem_info *info)
{
    sgl_uint32 free_bytes;
    if (info == NULL) return;
    free_bytes = (sgl_uint32)sgl_get_free_texture_mem();
    if (info->u32StructSize == 0u ||
        info->u32StructSize >= (sgl_uint32)sizeof(*info)) {
        info->free32_8bit = (sgl_uint16)(free_bytes / (32u * 32u));
        info->free64_8bit = (sgl_uint16)(free_bytes / (64u * 64u));
        info->free128_8bit = (sgl_uint16)(free_bytes / (128u * 128u));
        info->free256_8bit = (sgl_uint16)(free_bytes / (256u * 256u));
        info->free32_16bit = (sgl_uint16)(free_bytes / (32u * 32u * 2u));
        info->free64_16bit = (sgl_uint16)(free_bytes / (64u * 64u * 2u));
        info->free128_16bit = (sgl_uint16)(free_bytes / (128u * 128u * 2u));
        info->free256_16bit = (sgl_uint16)(free_bytes / (256u * 256u * 2u));
        info->free32_16bit_mipmap = (sgl_uint16)(free_bytes / 2736u);
        info->free64_16bit_mipmap = (sgl_uint16)(free_bytes / 10944u);
        info->free128_16bit_mipmap = (sgl_uint16)(free_bytes / 43776u);
        info->free256_16bit_mipmap = (sgl_uint16)(free_bytes / 175104u);
        info->u32OtherFreeMem = free_bytes;
        info->u32LargestOtherFreeMem = free_bytes;
    }
}

void CALL_CONV sgl_set_smap(sgl_smap_types smap_type, float su, float sv,
                            float ou, float ov, float r)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL) return;
    ctx->smap_type = smap_type;
    ctx->smap_su = su;
    ctx->smap_sv = sv;
    ctx->smap_ou = ou;
    ctx->smap_ov = ov;
    ctx->smap_r = r;
}

void CALL_CONV sgl_set_omap(sgl_omap_types omap_type, float refractive_index)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL) return;
    ctx->omap_type = omap_type;
    ctx->omap_ri = refractive_index;
}

/* =========================================================================
 * Light Routines
 * ========================================================================= */

static int pvr_alloc_light(nv9x_pvr_ctx_t *ctx, int type)
{
    uint32_t i;
    for (i = 0u; i < NV9X_PVR_MAX_LIGHTS; ++i) {
        if (ctx->lights[i].used == 0u) {
            memset(&ctx->lights[i], 0, sizeof(ctx->lights[i]));
            ctx->lights[i].used = 1u;
            ctx->lights[i].type = type;
            ctx->lights[i].on = TRUE;
            return (int)(i + 1u);
        }
    }
    nv9x_pvr_set_error(ctx, sgl_err_no_mem);
    return sgl_err_no_mem;
}

int CALL_CONV sgl_create_ambient_light(sgl_bool generate_name,
                                       sgl_colour colour, sgl_bool relative)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int name;
    (void)generate_name;
    if (ctx == NULL) return sgl_err_failed_init;
    name = pvr_alloc_light(ctx, 0);
    if (name > 0) {
        pvr_col_copy(ctx->lights[name - 1].colour, colour);
        ctx->lights[name - 1].relative = relative;
    }
    return name;
}

int CALL_CONV sgl_create_parallel_light(sgl_bool generate_name,
                                        sgl_colour colour,
                                        sgl_vector direction,
                                        sgl_bool casts_shadows,
                                        sgl_bool smooth_highlights)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int name;
    (void)generate_name;
    if (ctx == NULL) return sgl_err_failed_init;
    name = pvr_alloc_light(ctx, 1);
    if (name > 0) {
        pvr_col_copy(ctx->lights[name - 1].colour, colour);
        pvr_vec_copy(ctx->lights[name - 1].direction, direction);
        ctx->lights[name - 1].casts_shadows = casts_shadows;
        ctx->lights[name - 1].smooth_highlights = smooth_highlights;
    }
    return name;
}

int CALL_CONV sgl_create_point_light(sgl_bool generate_name,
                                     sgl_colour colour, sgl_vector direction,
                                     sgl_vector position, int concentration,
                                     sgl_bool casts_shadows,
                                     sgl_bool smooth_highlights)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int name;
    (void)generate_name;
    if (ctx == NULL) return sgl_err_failed_init;
    name = pvr_alloc_light(ctx, 2);
    if (name > 0) {
        pvr_col_copy(ctx->lights[name - 1].colour, colour);
        pvr_vec_copy(ctx->lights[name - 1].direction, direction);
        pvr_vec_copy(ctx->lights[name - 1].position, position);
        ctx->lights[name - 1].concentration = concentration;
        ctx->lights[name - 1].casts_shadows = casts_shadows;
        ctx->lights[name - 1].smooth_highlights = smooth_highlights;
    }
    return name;
}

void CALL_CONV sgl_position_light(int name)
{
    (void)name;
}

void CALL_CONV sgl_switch_light(int name, sgl_bool on,
                                sgl_bool casts_shadows,
                                sgl_bool smooth_highlights)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_LIGHTS &&
        ctx->lights[idx].used != 0u) {
        ctx->lights[idx].on = on;
        ctx->lights[idx].casts_shadows = casts_shadows;
        ctx->lights[idx].smooth_highlights = smooth_highlights;
    }
}

void CALL_CONV sgl_set_ambient_light(int name, sgl_colour colour,
                                     sgl_bool relative)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_LIGHTS &&
        ctx->lights[idx].used != 0u) {
        pvr_col_copy(ctx->lights[idx].colour, colour);
        ctx->lights[idx].relative = relative;
    }
}

void CALL_CONV sgl_set_parallel_light(int name, sgl_colour colour,
                                      sgl_vector direction,
                                      sgl_bool casts_shadows,
                                      sgl_bool smooth_highlights)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_LIGHTS &&
        ctx->lights[idx].used != 0u) {
        pvr_col_copy(ctx->lights[idx].colour, colour);
        pvr_vec_copy(ctx->lights[idx].direction, direction);
        ctx->lights[idx].casts_shadows = casts_shadows;
        ctx->lights[idx].smooth_highlights = smooth_highlights;
    }
}

void CALL_CONV sgl_set_point_light(int name, sgl_colour colour,
                                   sgl_vector direction, sgl_vector position,
                                   int concentration, sgl_bool casts_shadows,
                                   sgl_bool smooth_highlights)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_LIGHTS &&
        ctx->lights[idx].used != 0u) {
        pvr_col_copy(ctx->lights[idx].colour, colour);
        pvr_vec_copy(ctx->lights[idx].direction, direction);
        pvr_vec_copy(ctx->lights[idx].position, position);
        ctx->lights[idx].concentration = concentration;
        ctx->lights[idx].casts_shadows = casts_shadows;
        ctx->lights[idx].smooth_highlights = smooth_highlights;
    }
}

void CALL_CONV sgl_pseudo_multishadows(sgl_bool enable, sgl_colour colour)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL) return;
    ctx->pseudo_multishadows = enable;
    pvr_col_copy(ctx->pseudo_shadow_colour, colour);
}

/* =========================================================================
 * Camera & Retained-Mode Render Routines
 * ========================================================================= */

int CALL_CONV sgl_create_camera(float zoom_factor, float foreground,
                                float inv_background)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t i;
    if (ctx == NULL) return sgl_err_failed_init;
    for (i = 0u; i < NV9X_PVR_MAX_CAMERAS; ++i) {
        if (ctx->cameras[i].used == 0u) {
            memset(&ctx->cameras[i], 0, sizeof(ctx->cameras[i]));
            ctx->cameras[i].used = 1u;
            ctx->cameras[i].zoom_factor = zoom_factor;
            ctx->cameras[i].foreground = foreground;
            ctx->cameras[i].inv_background = inv_background;
            return (int)(i + 1u);
        }
    }
    nv9x_pvr_set_error(ctx, sgl_err_no_mem);
    return sgl_err_no_mem;
}

int CALL_CONV sgl_get_camera(int name, float *zoom_factor, float *foreground,
                             float *inv_background)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx == NULL || idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_CAMERAS ||
        ctx->cameras[idx].used == 0u) {
        return sgl_err_bad_name;
    }
    if (zoom_factor != NULL) *zoom_factor = ctx->cameras[idx].zoom_factor;
    if (foreground != NULL) *foreground = ctx->cameras[idx].foreground;
    if (inv_background != NULL) *inv_background = ctx->cameras[idx].inv_background;
    return sgl_no_err;
}

void CALL_CONV sgl_set_camera(int name, float zoom_factor, float foreground,
                              float inv_background)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_CAMERAS &&
        ctx->cameras[idx].used != 0u) {
        ctx->cameras[idx].zoom_factor = zoom_factor;
        ctx->cameras[idx].foreground = foreground;
        ctx->cameras[idx].inv_background = inv_background;
    }
}

void CALL_CONV sgl_render(const int viewport_or_device,
                          const int camera_or_list,
                          const sgl_bool swap_buffers)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    SGLCONTEXT sc;
    uint32_t i;
    (void)viewport_or_device;
    (void)swap_buffers;

    if (ctx == NULL) return;
    memset(&sc, 0, sizeof(sc));
    if (camera_or_list > 0 && (uint32_t)(camera_or_list - 1) < NV9X_PVR_MAX_CAMERAS &&
        ctx->cameras[camera_or_list - 1].used != 0u) {
        pvr_col_copy(sc.cBackgroundColour, ctx->cameras[camera_or_list - 1].bg_colour);
    }
    nv9x_pvr_begin_frame(ctx, &sc);

    /* Emit active meshes. */
    for (i = 0u; i < NV9X_PVR_MAX_MESHES; ++i) {
        const nv9x_pvr_mesh_t *m = &ctx->meshes[i];
        int f;
        if (m->used == 0u || m->verts == NULL || m->faces == NULL) continue;
        sc.u32Flags = SGLTT_GOURAUD;
        sc.bCullBackfacing = (m->cull_mode != sgl_no_cull) ? TRUE : FALSE;
        for (f = 0; f < m->face_count; ++f) {
            const nv9x_pvr_mesh_face_t *mf = &m->faces[f];
            SGLVERTEX tv[6];
            int k;
            if (mf->num_verts < 3) continue;
            if (mf->idx[0] < 0 || mf->idx[0] >= m->vert_count ||
                mf->idx[1] < 0 || mf->idx[1] >= m->vert_count ||
                mf->idx[2] < 0 || mf->idx[2] >= m->vert_count) {
                continue;
            }
            for (k = 0; k < 3; ++k) {
                const nv9x_pvr_mesh_vert_t *mv = &m->verts[mf->idx[k]];
                memset(&tv[k], 0, sizeof(tv[k]));
                tv[k].fX = mv->pos[0];
                tv[k].fY = mv->pos[1];
                tv[k].fZ = mv->pos[2];
                tv[k].fInvW = (mv->pos[2] > 0.0f) ? (1.0f / mv->pos[2]) : 1.0f;
                tv[k].u32Colour = 0xFFFFFFFFu;
                tv[k].fUOverW = mv->uv[0];
                tv[k].fVOverW = mv->uv[1];
            }
            if (mf->num_verts == 4 &&
                mf->idx[3] >= 0 && mf->idx[3] < m->vert_count) {
                const nv9x_pvr_mesh_vert_t *mv3 = &m->verts[mf->idx[3]];
                tv[3] = tv[0];
                tv[4] = tv[2];
                memset(&tv[5], 0, sizeof(tv[5]));
                tv[5].fX = mv3->pos[0];
                tv[5].fY = mv3->pos[1];
                tv[5].fZ = mv3->pos[2];
                tv[5].fInvW = (mv3->pos[2] > 0.0f) ? (1.0f / mv3->pos[2]) : 1.0f;
                tv[5].u32Colour = 0xFFFFFFFFu;
                tv[5].fUOverW = mv3->uv[0];
                tv[5].fVOverW = mv3->uv[1];
                (void)nv9x_pvr_record_batch(ctx, &sc, 0u, tv, 6u, 0);
            } else {
                (void)nv9x_pvr_record_batch(ctx, &sc, 0u, tv, 3u, 0);
            }
        }
    }

    /* Emit retained-mode light/shadow volumes and visible convex geometry. */
    for (i = 0u; i < NV9X_PVR_MAX_CONVEX; ++i) {
        const nv9x_pvr_convex_t *cv = &ctx->convexes[i];
        int is_vol = 0;
        int p;
        if (cv->used == 0u || cv->hidden != 0u || cv->planes == NULL) continue;
        if (cv->is_light_vol != 0u) {
            sc.eShadowLightVolMode = ENABLE_LIGHTVOLS;
            sc.u.u32LightVolColour = 0x00FFFFFFu;
            is_vol = 1;
        } else if (cv->is_shadow_vol != 0u) {
            sc.eShadowLightVolMode = ENABLE_SHADOWS;
            sc.u.fShadowBrightness = 0.5f;
            is_vol = 1;
        } else {
            sc.eShadowLightVolMode = NO_SHADOWS_OR_LIGHTVOLS;
            is_vol = 0;
        }
        for (p = 0; p < cv->plane_count; ++p) {
            const nv9x_pvr_plane_t *pl = &cv->planes[p];
            SGLVERTEX tv[3];
            int k;
            if (pl->invisible != 0) continue;
            for (k = 0; k < 3; ++k) {
                memset(&tv[k], 0, sizeof(tv[k]));
                tv[k].fX = pl->p[k][0];
                tv[k].fY = pl->p[k][1];
                tv[k].fZ = pl->p[k][2];
                tv[k].fInvW = 0.5f;
                tv[k].u32Colour = 0xFFFFFFFFu;
            }
            (void)nv9x_pvr_record_batch(ctx, &sc, 0u, tv, 3u, is_vol);
        }
    }

    (void)nv9x_pvr_submit_frame(ctx);
}

/* =========================================================================
 * Level of Detail, Collision, Fog & Background Routines
 * ========================================================================= */

int CALL_CONV sgl_create_detail_levels(sgl_bool generate_name,
                                       sgl_vector box_corner1,
                                       sgl_vector box_corner2,
                                       int models[3], int change_sizes[2])
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t i;
    (void)generate_name;
    if (ctx == NULL) return sgl_err_failed_init;
    for (i = 0u; i < NV9X_PVR_MAX_DETAILS; ++i) {
        if (ctx->details[i].used == 0u) {
            ctx->details[i].used = 1u;
            pvr_vec_copy(ctx->details[i].box1, box_corner1);
            pvr_vec_copy(ctx->details[i].box2, box_corner2);
            if (models != NULL) memcpy(ctx->details[i].models, models, 3u * sizeof(int));
            if (change_sizes != NULL) memcpy(ctx->details[i].change_sizes, change_sizes, 2u * sizeof(int));
            return (int)(i + 1u);
        }
    }
    return sgl_err_no_mem;
}

int CALL_CONV sgl_get_detail_levels(int name, sgl_vector box_corner1,
                                    sgl_vector box_corner2, int models[3],
                                    int change_sizes[2])
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx == NULL || idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_DETAILS ||
        ctx->details[idx].used == 0u) {
        return sgl_err_bad_name;
    }
    if (box_corner1 != NULL) pvr_vec_copy(box_corner1, ctx->details[idx].box1);
    if (box_corner2 != NULL) pvr_vec_copy(box_corner2, ctx->details[idx].box2);
    if (models != NULL) memcpy(models, ctx->details[idx].models, 3u * sizeof(int));
    if (change_sizes != NULL) memcpy(change_sizes, ctx->details[idx].change_sizes, 2u * sizeof(int));
    return sgl_no_err;
}

void CALL_CONV sgl_set_detail_levels(int name, sgl_vector box_corner1,
                                     sgl_vector box_corner2, int models[3],
                                     int change_sizes[2])
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_DETAILS &&
        ctx->details[idx].used != 0u) {
        if (box_corner1 != NULL) pvr_vec_copy(ctx->details[idx].box1, box_corner1);
        if (box_corner2 != NULL) pvr_vec_copy(ctx->details[idx].box2, box_corner2);
        if (models != NULL) memcpy(ctx->details[idx].models, models, 3u * sizeof(int));
        if (change_sizes != NULL) memcpy(ctx->details[idx].change_sizes, change_sizes, 2u * sizeof(int));
    }
}

int CALL_CONV sgl_create_point(sgl_vector offset, sgl_bool collision_check)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    uint32_t i;
    if (ctx == NULL) return sgl_err_failed_init;
    for (i = 0u; i < NV9X_PVR_MAX_POINTS; ++i) {
        if (ctx->points[i].used == 0u) {
            ctx->points[i].used = 1u;
            pvr_vec_copy(ctx->points[i].offset, offset);
            ctx->points[i].collision_check = collision_check;
            return (int)(i + 1u);
        }
    }
    return sgl_err_no_mem;
}

void CALL_CONV sgl_set_point(int point_name, sgl_vector offset,
                             sgl_bool collision_check)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = point_name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_POINTS &&
        ctx->points[idx].used != 0u) {
        if (offset != NULL) pvr_vec_copy(ctx->points[idx].offset, offset);
        ctx->points[idx].collision_check = collision_check;
    }
}

void CALL_CONV sgl_switch_point(int name, sgl_bool enable_check)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_POINTS &&
        ctx->points[idx].used != 0u) {
        ctx->points[idx].collision_check = enable_check;
    }
}

void CALL_CONV sgl_position_point(int name)
{
    (void)name;
}

int CALL_CONV sgl_query_point(int name, sgl_vector point_pos,
                              sgl_collision_data *collision_data)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = name - 1;
    if (ctx == NULL || idx < 0 || (uint32_t)idx >= NV9X_PVR_MAX_POINTS ||
        ctx->points[idx].used == 0u) {
        return sgl_err_bad_name;
    }
    if (point_pos != NULL) pvr_vec_copy(point_pos, ctx->points[idx].offset);
    if (collision_data != NULL) {
        memset(collision_data, 0, sizeof(*collision_data));
        collision_data->collision = FALSE;
    }
    return sgl_no_err;
}

void CALL_CONV sgl_set_fog(int camera_name, sgl_colour fog_colour,
                           float fog_density)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = camera_name - 1;
    if (ctx != NULL && idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_CAMERAS &&
        ctx->cameras[idx].used != 0u) {
        pvr_col_copy(ctx->cameras[idx].fog_colour, fog_colour);
        ctx->cameras[idx].fog_density = fog_density;
    }
}

void CALL_CONV sgl_set_background_colour(int camera_name, sgl_colour colour)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int idx = camera_name - 1;
    if (ctx == NULL) return;
    pvr_col_copy(ctx->bg_colour, colour);
    if (idx >= 0 && (uint32_t)idx < NV9X_PVR_MAX_CAMERAS &&
        ctx->cameras[idx].used != 0u) {
        pvr_col_copy(ctx->cameras[idx].bg_colour, colour);
    }
}

/* =========================================================================
 * Primitive Object Helpers, Translucency, Quality & RNG
 * ========================================================================= */

int CALL_CONV sgl_create_rectprism(float x, float y, float z, sgl_bool bName,
                                   sgl_bool bTexture)
{
    (void)x; (void)y; (void)z; (void)bTexture;
    return sgl_create_convex(bName);
}

int CALL_CONV sgl_create_prism(float height, float radius, int num_sides,
                               sgl_bool bName, sgl_bool bSmoothShade,
                               sgl_bool bTexture)
{
    (void)height; (void)radius; (void)num_sides;
    (void)bSmoothShade; (void)bTexture;
    return sgl_create_convex(bName);
}

int CALL_CONV sgl_create_sphere(int sph_type, float radius, int num_sides,
                                sgl_bool bName, sgl_bool bSmoothShade,
                                sgl_bool bTexture)
{
    (void)sph_type; (void)radius; (void)num_sides;
    (void)bSmoothShade; (void)bTexture;
    return sgl_create_convex(bName);
}

int CALL_CONV sgl_create_extruded_poly(int numpoints, float point_list[][2],
                                       float depth, sgl_bool bName,
                                       sgl_bool bSmoothShade,
                                       sgl_bool bTexture)
{
    (void)numpoints; (void)point_list; (void)depth;
    (void)bSmoothShade; (void)bTexture;
    return sgl_create_convex(bName);
}

int CALL_CONV sgl_revolve_polygon(int nNoPoints, float pt[][2], int nNoSects,
                                  sgl_bool bClosed, sgl_bool nYAxis,
                                  int bSmoothShade, sgl_bool bTexture)
{
    (void)nNoPoints; (void)pt; (void)nNoSects; (void)bClosed;
    (void)nYAxis; (void)bSmoothShade; (void)bTexture;
    return sgl_create_convex(TRUE);
}

void CALL_CONV sgl_new_translucent(void)
{
    /* Handled automatically by per-batch translucency pass sorting. */
}

void CALL_CONV sgl_qual_smooth_shading(const sgl_bool enable)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL) ctx->qual_smooth = enable;
}

void CALL_CONV sgl_qual_texturing(const sgl_bool enable)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL) ctx->qual_texturing = enable;
}

void CALL_CONV sgl_qual_collision_detection(const sgl_bool enable,
                                            const sgl_bool enable_offscreen)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL) {
        ctx->qual_collision = enable;
        ctx->qual_collision_offscreen = enable_offscreen;
    }
}

void CALL_CONV sgl_qual_generate_shadows(const sgl_bool enable)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL) ctx->qual_shadows = enable;
}

void CALL_CONV sgl_qual_fog(const sgl_bool enable)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL) ctx->qual_fog = enable;
}

void CALL_CONV sgl_qual_texture_filter(const sgl_texture_filter_type type)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL) ctx->qual_tex_filter = type;
}

void CALL_CONV sgl_qual_dither(const sgl_bool enable)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL) ctx->qual_dither = enable;
}

long CALL_CONV sgl_rand(void)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL) return 0L;
    ctx->rng_state = ctx->rng_state * 1103515245u + 12345u;
    return (long)((ctx->rng_state >> 16) & 0x7FFFu);
}

void CALL_CONV sgl_srand(unsigned long Seed)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx != NULL) {
        ctx->rng_state = (uint32_t)Seed;
    }
}

/* =========================================================================
 * BMP / SGLB Auxiliary Helpers
 * ========================================================================= */

void CALL_CONV TexasWriteBMP(char *filename)
{
    (void)filename;
}

sgl_intermediate_map CALL_CONV ConvertBMPtoSGL(char *filename,
                                               sgl_bool Translucent)
{
    sgl_intermediate_map out;
    FILE *fp;
    uint8_t hdr[54];
    uint32_t data_off;
    int32_t w;
    int32_t h;
    uint32_t bpp;
    uint32_t compression;
    uint32_t abs_h;
    uint32_t row_bytes;
    uint8_t *row_buf;
    int y;
    int x;

    memset(&out, 0, sizeof(out));
    if (filename == NULL || filename[0] == '\0') {
        return out;
    }
    fp = fopen(filename, "rb");
    if (fp == NULL) {
        return out;
    }
    if (fread(hdr, 1u, sizeof(hdr), fp) != sizeof(hdr) ||
        hdr[0] != 'B' || hdr[1] != 'M') {
        fclose(fp);
        return out;
    }

    data_off = pvr_rd_le32(hdr + 10);
    w = (int32_t)pvr_rd_le32(hdr + 18);
    h = (int32_t)pvr_rd_le32(hdr + 22);
    bpp = pvr_rd_le16(hdr + 28);
    compression = pvr_rd_le32(hdr + 30);

    if (w <= 0 || w > 1024 || h == 0 || h < -1024 || h > 1024 ||
        compression != 0u || bpp != 24u) {
        fclose(fp);
        return out;
    }

    abs_h = (uint32_t)((h < 0) ? -h : h);
    row_bytes = (((uint32_t)w * 3u) + 3u) & ~3u;
    out.pixels = (sgl_map_pixel *)calloc((size_t)w * (size_t)abs_h,
                                         sizeof(sgl_map_pixel));
    row_buf = (uint8_t *)malloc((size_t)row_bytes);
    if (out.pixels == NULL || row_buf == NULL) {
        free(out.pixels);
        free(row_buf);
        memset(&out, 0, sizeof(out));
        fclose(fp);
        return out;
    }

    if (fseek(fp, (long)data_off, SEEK_SET) != 0) {
        free(out.pixels);
        free(row_buf);
        memset(&out, 0, sizeof(out));
        fclose(fp);
        return out;
    }

    for (y = 0; y < (int)abs_h; ++y) {
        int dst_y = (h > 0) ? ((int)abs_h - 1 - y) : y;
        if (fread(row_buf, 1u, (size_t)row_bytes, fp) != (size_t)row_bytes) {
            break;
        }
        for (x = 0; x < (int)w; ++x) {
            sgl_map_pixel *px = &out.pixels[dst_y * (int)w + x];
            px->blue = row_buf[x * 3];
            px->green = row_buf[x * 3 + 1];
            px->red = row_buf[x * 3 + 2];
            px->alpha = (Translucent != 0 &&
                         px->red == 0u && px->green == 0u && px->blue == 0u)
                ? 255u : 0u;
        }
    }

    free(row_buf);
    fclose(fp);
    memcpy(out.id, "IMAP", 4u);
    out.x_dim = (int)w;
    out.y_dim = (int)abs_h;
    return out;
}

int CALL_CONV LoadBMPTexture(char *pszFilename, sgl_bool bTranslucent,
                             sgl_mipmap_generation_options generate_mipmap,
                             sgl_bool dither)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    sgl_intermediate_map imap;
    sgl_map_sizes msz = sgl_map_256x256;
    sgl_map_types mt;
    int tex;

    if (ctx == NULL) return sgl_err_failed_init;
    imap = ConvertBMPtoSGL(pszFilename, bTranslucent);
    if (imap.pixels == NULL) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return sgl_err_bad_parameter;
    }
    if (imap.x_dim <= 32 && imap.y_dim <= 32) msz = sgl_map_32x32;
    else if (imap.x_dim <= 64 && imap.y_dim <= 64) msz = sgl_map_64x64;
    else if (imap.x_dim <= 128 && imap.y_dim <= 128) msz = sgl_map_128x128;

    mt = (bTranslucent != 0)
        ? ((generate_mipmap != sgl_mipmap_generate_none) ? sgl_map_trans16_mm : sgl_map_trans16)
        : ((generate_mipmap != sgl_mipmap_generate_none) ? sgl_map_16bit_mm : sgl_map_16bit);

    tex = sgl_create_texture(mt, msz, generate_mipmap, dither, &imap, NULL);
    sgl_free_pixels(&imap);
    if (tex > 0 && (uint32_t)ctx->bmp_tex_count < NV9X_PVR_MAX_BMP_TEX) {
        ctx->bmp_tex_ids[ctx->bmp_tex_count++] = tex;
    }
    return tex;
}

void CALL_CONV FreeBMPTexture(int nTextureName)
{
    sgl_delete_texture(nTextureName);
}

void CALL_CONV FreeAllBMPTextures(void)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int i;
    if (ctx == NULL) return;
    for (i = 0; i < ctx->bmp_tex_count; ++i) {
        sgl_delete_texture(ctx->bmp_tex_ids[i]);
    }
    ctx->bmp_tex_count = 0;
}

int CALL_CONV LoadSglBin(char *pszFileName, int *noMeshes, int **meshIDs,
                         int *noMaterials, int **materialIDs,
                         int *noBMPTextures, int **BMPTextureIDs)
{
    (void)pszFileName;
    if (noMeshes != NULL) *noMeshes = 0;
    if (meshIDs != NULL) *meshIDs = NULL;
    if (noMaterials != NULL) *noMaterials = 0;
    if (materialIDs != NULL) *materialIDs = NULL;
    if (noBMPTextures != NULL) *noBMPTextures = 0;
    if (BMPTextureIDs != NULL) *BMPTextureIDs = NULL;
    return sgl_err_bad_parameter;
}

void CALL_CONV FreeSglBinTextures(int noBMPTextures, int *BMPTextureIDs)
{
    int i;
    if (BMPTextureIDs == NULL || noBMPTextures <= 0) return;
    for (i = 0; i < noBMPTextures; ++i) {
        sgl_delete_texture(BMPTextureIDs[i]);
    }
}

/* =========================================================================
 * PowerSGL Direct (sgltri_*) Routines
 * ========================================================================= */

void CALL_CONV sgltri_startofframe(PSGLCONTEXT pContext)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL) return;
    nv9x_pvr_begin_frame(ctx, pContext);
}

void CALL_CONV sgltri_triangles(PSGLCONTEXT pContext, int nNumFaces,
                                int pFaces[][3], PSGLVERTEX pVertices)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int i;

    if (ctx == NULL) return;
    if (pContext == NULL || nNumFaces < 0 ||
        (nNumFaces > 0 && (pFaces == NULL || pVertices == NULL))) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return;
    }
    if (nNumFaces == 0) return;

    for (i = 0; i < nNumFaces; ++i) {
        SGLVERTEX tv[3];
        if (pFaces[i][0] < 0 || pFaces[i][1] < 0 || pFaces[i][2] < 0) {
            nv9x_pvr_set_error(ctx, sgl_err_bad_index);
            return;
        }
        tv[0] = pVertices[pFaces[i][0]];
        tv[1] = pVertices[pFaces[i][1]];
        tv[2] = pVertices[pFaces[i][2]];
        if (nv9x_pvr_record_batch(ctx, pContext, 0u, tv, 3u, 0) != 0) {
            return;
        }
    }
}

void CALL_CONV sgltri_quads(PSGLCONTEXT pContext, int nNumFaces,
                            int pFaces[][4], PSGLVERTEX pVertices)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int i;

    if (ctx == NULL) return;
    if (pContext == NULL || nNumFaces < 0 ||
        (nNumFaces > 0 && (pFaces == NULL || pVertices == NULL))) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return;
    }
    for (i = 0; i < nNumFaces; ++i) {
        SGLVERTEX tv[6];
        if (pFaces[i][0] < 0 || pFaces[i][1] < 0 ||
            pFaces[i][2] < 0 || pFaces[i][3] < 0) {
            nv9x_pvr_set_error(ctx, sgl_err_bad_index);
            return;
        }
        tv[0] = pVertices[pFaces[i][0]];
        tv[1] = pVertices[pFaces[i][1]];
        tv[2] = pVertices[pFaces[i][2]];
        tv[3] = pVertices[pFaces[i][0]];
        tv[4] = pVertices[pFaces[i][2]];
        tv[5] = pVertices[pFaces[i][3]];
        if (nv9x_pvr_record_batch(ctx, pContext, 0u, tv, 6u, 0) != 0) {
            return;
        }
    }
}

void CALL_CONV sgltri_points(PSGLCONTEXT pContext, int nNumPoints,
                             PSGLVERTEX pVertices)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    if (ctx == NULL) return;
    if (pContext == NULL || nNumPoints < 0 ||
        (nNumPoints > 0 && pVertices == NULL)) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return;
    }
    if (nNumPoints > 0) {
        (void)nv9x_pvr_record_batch(ctx, pContext, 1u, pVertices,
                                    (uint32_t)nNumPoints, 0);
    }
}

void CALL_CONV sgltri_lines(PSGLCONTEXT pContext, int nLines,
                            sgl_uint16 pLines[][2], PSGLVERTEX pVertices)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int i;

    if (ctx == NULL) return;
    if (pContext == NULL || nLines < 0 ||
        (nLines > 0 && (pLines == NULL || pVertices == NULL))) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return;
    }
    for (i = 0; i < nLines; ++i) {
        SGLVERTEX lv[2];
        lv[0] = pVertices[pLines[i][0]];
        lv[1] = pVertices[pLines[i][1]];
        if (nv9x_pvr_record_batch(ctx, pContext, 2u, lv, 2u, 0) != 0) {
            return;
        }
    }
}

void CALL_CONV sgltri_sprites(PSGLCONTEXT pContext, int nSprites,
                              sgl_uint16 pSprites[][2], PSGLVERTEX pVertices)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int i;

    if (ctx == NULL) return;
    if (pContext == NULL || nSprites < 0 ||
        (nSprites > 0 && (pSprites == NULL || pVertices == NULL))) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return;
    }
    for (i = 0; i < nSprites; ++i) {
        const SGLVERTEX *v0 = &pVertices[pSprites[i][0]];
        const SGLVERTEX *v1 = &pVertices[pSprites[i][1]];
        SGLVERTEX tv[6];
        /*
         * Per sgl.h: constant Z-depth rectangle defined by two opposite corners;
         * v0 supplies colour/specular/depth and v1 supplies opposite X/Y/U/V.
         */
        tv[0] = *v0;
        tv[1] = *v0; tv[1].fX = v1->fX; tv[1].fUOverW = v1->fUOverW;
        tv[2] = *v0; tv[2].fX = v1->fX; tv[2].fY = v1->fY;
                     tv[2].fUOverW = v1->fUOverW; tv[2].fVOverW = v1->fVOverW;
        tv[3] = tv[0];
        tv[4] = tv[2];
        tv[5] = *v0; tv[5].fY = v1->fY; tv[5].fVOverW = v1->fVOverW;
        if (nv9x_pvr_record_batch(ctx, pContext, 0u, tv, 6u, 0) != 0) {
            return;
        }
    }
}

void CALL_CONV sgltri_shadow(PSGLCONTEXT pContext, int nNumFaces,
                             int pFaces[][3], PSGLVERTEX pVertices,
                             float fBoundingBox[2][2])
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    int i;
    (void)fBoundingBox;

    if (ctx == NULL) return;
    if (pContext == NULL || nNumFaces < 0 ||
        (nNumFaces > 0 && (pFaces == NULL || pVertices == NULL))) {
        nv9x_pvr_set_error(ctx, sgl_err_bad_parameter);
        return;
    }
    if (pContext->eShadowLightVolMode == NO_SHADOWS_OR_LIGHTVOLS) {
        return;
    }
    for (i = 0; i < nNumFaces; ++i) {
        SGLVERTEX tv[3];
        if (pFaces[i][0] < 0 || pFaces[i][1] < 0 || pFaces[i][2] < 0) {
            nv9x_pvr_set_error(ctx, sgl_err_bad_index);
            return;
        }
        tv[0] = pVertices[pFaces[i][0]];
        tv[1] = pVertices[pFaces[i][1]];
        tv[2] = pVertices[pFaces[i][2]];
        if (nv9x_pvr_record_batch(ctx, pContext, 0u, tv, 3u, 1) != 0) {
            return;
        }
    }
}

void CALL_CONV sgltri_render(PSGLCONTEXT pContext)
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    (void)pContext;
    if (ctx == NULL) return;
    (void)nv9x_pvr_submit_frame(ctx);
}

sgl_bool CALL_CONV sgltri_renderstrip(PSGLCONTEXT pContext, int nStrip,
                                      int nXExtent[2])
{
    nv9x_pvr_ctx_t *ctx = pvr_ctx();
    (void)pContext;
    (void)nStrip;
    if (ctx == NULL || nXExtent == NULL) {
        return FALSE;
    }
    return (nv9x_pvr_submit_frame(ctx) == 0) ? TRUE : FALSE;
}

void CALL_CONV sgltri_rerender(PSGLCONTEXT pContext)
{
    (void)pContext;
}

IRC_RESULT CALL_CONV sgltri_isrendercomplete(PSGLCONTEXT pContext,
                                             sgl_uint32 u32Timeout)
{
    (void)pContext;
    (void)u32Timeout;
    return IRC_RENDER_COMPLETE;
}
