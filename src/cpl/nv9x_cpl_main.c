/* SPDX-License-Identifier: MIT */
/*
 * Unified Windows 98 Control Panel Applet (CPlApplet) and Display Properties
 * Shell Extension (IShellExtInit + IShellPropSheetExt) for NV9X.CPL.
 * Pure C with zero MFC/ATL/ole32/libgcc dependencies.
 */

#include "nv9x_cpl.h"
#include "nv9x_pci_ids.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* -------------------------------------------------------------------------
 * Static GUID definitions (avoids linking ole32 / uuid)
 * ------------------------------------------------------------------------- */
#ifdef _WIN32
static const GUID k_clsid_nv9x_cpl = {
    0x7D90C001u, 0x4E56u, 0x3958u,
    { 0x98u, 0x53u, 0x45u, 0x47u, 0x46u, 0x58u, 0x30u, 0x31u }
};
static const GUID k_iid_iunknown = {
    0x00000000u, 0x0000u, 0x0000u,
    { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
static const GUID k_iid_iclass_factory = {
    0x00000001u, 0x0000u, 0x0000u,
    { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
static const GUID k_iid_ishell_ext_init = {
    0x000214E8u, 0x0000u, 0x0000u,
    { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
static const GUID k_iid_ishell_prop_sheet_ext = {
    0x000214E9u, 0x0000u, 0x0000u,
    { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
#define NV9X_CLSID_CPL              k_clsid_nv9x_cpl
#define NV9X_IID_IUnknown           k_iid_iunknown
#define NV9X_IID_IClassFactory      k_iid_iclass_factory
#define NV9X_IID_IShellExtInit      k_iid_ishell_ext_init
#define NV9X_IID_IShellPropSheetExt k_iid_ishell_prop_sheet_ext
#define NV9X_S_OK                   S_OK
#define NV9X_S_FALSE                S_FALSE
#define NV9X_E_FAIL                 E_FAIL
#define NV9X_E_NOTIMPL              E_NOTIMPL
#define NV9X_E_NOINTERFACE          E_NOINTERFACE
#define NV9X_E_POINTER              E_POINTER
#define NV9X_E_OUTOFMEMORY          E_OUTOFMEMORY
#define NV9X_CLASS_E_NOAGGREGATION  CLASS_E_NOAGGREGATION
#define NV9X_CLASS_E_CLASSNOTAVAILABLE CLASS_E_CLASSNOTAVAILABLE
#else
const NV9X_GUID NV9X_CLSID_CPL = {
    0x7D90C001u, 0x4E56u, 0x3958u,
    { 0x98u, 0x53u, 0x45u, 0x47u, 0x46u, 0x58u, 0x30u, 0x31u }
};
const NV9X_GUID NV9X_IID_IUnknown = {
    0x00000000u, 0x0000u, 0x0000u,
    { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
const NV9X_GUID NV9X_IID_IClassFactory = {
    0x00000001u, 0x0000u, 0x0000u,
    { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
const NV9X_GUID NV9X_IID_IShellExtInit = {
    0x000214E8u, 0x0000u, 0x0000u,
    { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
const NV9X_GUID NV9X_IID_IShellPropSheetExt = {
    0x000214E9u, 0x0000u, 0x0000u,
    { 0xC0u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x46u }
};
#endif

static int guid_equal(const void *a, const void *b)
{
    return (a != NULL && b != NULL && memcmp(a, b, 16u) == 0) ? 1 : 0;
}

/* -------------------------------------------------------------------------
 * Module globals & backend override
 * ------------------------------------------------------------------------- */
#ifdef _WIN32
static HINSTANCE g_hinst = NULL;
#endif
static long g_com_objects = 0L;
static long g_server_locks = 0L;
static int  g_cpl_initialized = 0;

static const nv9x_cpl_ops_t *g_ops_override = NULL;
static void                 *g_ops_override_ctx = NULL;

void nv9x_cpl_set_ops(const nv9x_cpl_ops_t *ops, void *ops_ctx)
{
    g_ops_override = ops;
    g_ops_override_ctx = ops_ctx;
}

#ifdef _WIN32
/* -------------------------------------------------------------------------
 * Win32 backend: Registry, \\.\NV9X.VXD, SGLHW.INI, C:\NV9XBOOT.LOG, UI
 * ------------------------------------------------------------------------- */
static void format_reg_path(char *out, size_t cap, const char *section)
{
    (void)snprintf(out, cap, "%s\\%s", NV9X_CPL_REG_ROOT, section);
}

static int win32_reg_read_dword(void *ctx, const char *section,
                                const char *key, uint32_t *out_val)
{
    char path[128];
    HKEY hkey = NULL;
    DWORD type = 0u;
    DWORD data = 0u;
    DWORD size = (DWORD)sizeof(data);
    LONG rc;

    (void)ctx;
    format_reg_path(path, sizeof(path), section);
    rc = RegOpenKeyExA(HKEY_LOCAL_MACHINE, path, 0u, KEY_READ, &hkey);
    if (rc != ERROR_SUCCESS) {
        return -1;
    }
    rc = RegQueryValueExA(hkey, key, NULL, &type, (LPBYTE)&data, &size);
    RegCloseKey(hkey);
    if (rc != ERROR_SUCCESS || type != REG_DWORD || size != sizeof(DWORD)) {
        return -1;
    }
    *out_val = (uint32_t)data;
    return 0;
}

static int win32_reg_write_dword(void *ctx, const char *section,
                                 const char *key, uint32_t val)
{
    char path[128];
    HKEY hkey = NULL;
    DWORD data = (DWORD)val;
    LONG rc;

    (void)ctx;
    format_reg_path(path, sizeof(path), section);
    rc = RegCreateKeyExA(HKEY_LOCAL_MACHINE, path, 0u, NULL,
                         REG_OPTION_NON_VOLATILE, KEY_WRITE,
                         NULL, &hkey, NULL);
    if (rc != ERROR_SUCCESS) {
        return -1;
    }
    rc = RegSetValueExA(hkey, key, 0u, REG_DWORD,
                        (const BYTE *)&data, (DWORD)sizeof(data));
    RegCloseKey(hkey);
    return (rc == ERROR_SUCCESS) ? 0 : -1;
}

static HANDLE win32_open_vxd(void)
{
    return CreateFileA(NV9X_VXD_DEVICE_NAME,
                       GENERIC_READ | GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE,
                       NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
}

static int win32_vxd_open_check(void *ctx)
{
    HANDLE h;

    (void)ctx;
    h = win32_open_vxd();
    if (h == INVALID_HANDLE_VALUE) {
        return 0;
    }
    CloseHandle(h);
    return 1;
}

static int win32_vxd_ioctl(void *ctx, uint32_t code,
                           const void *in_buf, uint32_t in_len,
                           void *out_buf, uint32_t out_len,
                           uint32_t *bytes_ret)
{
    HANDLE h;
    DWORD ret = 0u;
    BOOL ok;

    (void)ctx;
    h = win32_open_vxd();
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    ok = DeviceIoControl(h, (DWORD)code,
                         (LPVOID)in_buf, (DWORD)in_len,
                         out_buf, (DWORD)out_len,
                         &ret, NULL);
    CloseHandle(h);
    if (bytes_ret != NULL) {
        *bytes_ret = (uint32_t)ret;
    }
    return ok ? 0 : -1;
}

static int win32_write_sglhw_ini(void *ctx, const char *content, size_t len)
{
    char win_dir[MAX_PATH];
    char ini_path[MAX_PATH + 16];
    UINT n;
    HANDLE h;
    DWORD written = 0u;
    BOOL ok;

    (void)ctx;
    n = GetWindowsDirectoryA(win_dir, (UINT)sizeof(win_dir));
    if (n == 0u || n >= sizeof(win_dir)) {
        return -1;
    }
    (void)snprintf(ini_path, sizeof(ini_path), "%s\\SGLHW.INI", win_dir);
    h = CreateFileA(ini_path, GENERIC_WRITE, 0u, NULL,
                    CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        return -1;
    }
    ok = WriteFile(h, content, (DWORD)len, &written, NULL);
    CloseHandle(h);
    return (ok && written == (DWORD)len) ? 0 : -1;
}

static int win32_read_boot_log(void *ctx, char *buf, size_t cap, size_t *out_len)
{
    HANDLE h;
    DWORD nread = 0u;
    BOOL ok;

    (void)ctx;
    if (buf == NULL || cap == 0u) {
        return -1;
    }
    h = CreateFileA("C:\\NV9XBOOT.LOG", GENERIC_READ, FILE_SHARE_READ,
                    NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE) {
        (void)snprintf(buf, cap,
                       "C:\\NV9XBOOT.LOG not found.\r\n"
                       "Boot with nv9x.vxd installed to generate diagnostics.\r\n");
        if (out_len != NULL) {
            *out_len = strlen(buf);
        }
        return 0;
    }
    ok = ReadFile(h, buf, (DWORD)(cap - 1u), &nread, NULL);
    CloseHandle(h);
    if (!ok) {
        return -1;
    }
    buf[nread] = '\0';
    if (out_len != NULL) {
        *out_len = (size_t)nread;
    }
    return 0;
}

static void set_milli_label(HWND hwnd, int ctrl_id, uint32_t milli)
{
    char text[16];
    (void)snprintf(text, sizeof(text), "%u.%02u",
                   (unsigned)(milli / 1000u),
                   (unsigned)((milli % 1000u) / 10u));
    SetDlgItemTextA(hwnd, ctrl_id, text);
}

static void set_lod_label(HWND hwnd, int ctrl_id, int32_t qsteps)
{
    char text[16];
    int32_t abs_q = (qsteps < 0) ? -qsteps : qsteps;
    (void)snprintf(text, sizeof(text), "%s%d.%02d",
                   (qsteps < 0) ? "-" : "",
                   (int)(abs_q / 4),
                   (int)((abs_q % 4) * 25));
    SetDlgItemTextA(hwnd, ctrl_id, text);
}

static void combo_fill(HWND hwnd, int id, const char *const *items, int count, int sel)
{
    HWND cb = GetDlgItem(hwnd, id);
    int i;

    if (cb == NULL) {
        return;
    }
    SendMessageA(cb, CB_RESETCONTENT, 0, 0);
    for (i = 0; i < count; ++i) {
        SendMessageA(cb, CB_ADDSTRING, 0, (LPARAM)items[i]);
    }
    if (sel < 0 || sel >= count) {
        sel = 0;
    }
    SendMessageA(cb, CB_SETCURSEL, (WPARAM)sel, 0);
}

static int combo_sel(HWND hwnd, int id)
{
    LRESULT r = SendDlgItemMessageA(hwnd, id, CB_GETCURSEL, 0, 0);
    return (r == CB_ERR) ? 0 : (int)r;
}

static INT_PTR CALLBACK boot_log_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    (void)lp;
    if (msg == WM_INITDIALOG) {
        char *buf = (char *)malloc(32768u);
        if (buf != NULL) {
            size_t len = 0u;
            (void)win32_read_boot_log(NULL, buf, 32768u, &len);
            SetDlgItemTextA(hwnd, IDC_BOOT_LOG_EDIT, buf);
            free(buf);
        }
        return TRUE;
    }
    if (msg == WM_COMMAND && (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL)) {
        EndDialog(hwnd, LOWORD(wp));
        return TRUE;
    }
    return FALSE;
}

static void sync_page_to_ui(HWND hwnd, const nv9x_cpl_page_desc_t *desc)
{
    const nv9x_cpl_sheet_t *s = desc->sheet;
    const nv9x_config_t *cfg = &s->cfg;
    static const char *const k_vsync[] = { "App Controlled", "Always On", "Always Off" };
    static const char *const k_aniso[] = { "App", "2x", "4x", "8x", "16x" };

    switch (desc->index) {
    case NV9X_CPL_PAGE_NV9X: {
        static const char *const k_stages[] = { "1", "2", "3", "4", "5", "6", "7" };
        char line[128];
        if (s->offline_banner) {
            SetDlgItemTextA(hwnd, IDC_NV9X_BANNER,
                            "Offline / Safe Mode: \\\\.\\NV9X.VXD not loaded (settings still save).");
        } else {
            SetDlgItemTextA(hwnd, IDC_NV9X_BANNER,
                            "Active: \\\\.\\NV9X.VXD connected (live Apply enabled).");
        }
        if (s->caps_valid) {
            const nv9x_gpu_desc_t *gd = nv9x_lookup_pci_id(s->caps.pci_vendor,
                                                           s->caps.pci_device);
            (void)snprintf(line, sizeof(line), "GPU: %s (%s)",
                           gd ? gd->marketing_name : "NVIDIA RTX",
                           gd ? gd->family : "GA10x/AD10x");
            SetDlgItemTextA(hwnd, IDC_NV9X_GPU_NAME, line);
            (void)snprintf(line, sizeof(line), "PCI ID: %04X:%04X  3D: 0x%04X  CE: 0x%04X",
                           (unsigned)s->caps.pci_vendor,
                           (unsigned)s->caps.pci_device,
                           (unsigned)s->caps.cls_3d,
                           (unsigned)s->caps.cls_ce);
            SetDlgItemTextA(hwnd, IDC_NV9X_PCI_ID, line);
            (void)snprintf(line, sizeof(line), "VRAM: %u MB  BAR1: %u MB  PAT WC: %s",
                           (unsigned)(s->caps.vram_total_bytes / (1024ULL * 1024ULL)),
                           (unsigned)(s->caps.bar1_size / (1024u * 1024u)),
                           s->caps.pat_wc_active ? "ON" : "OFF");
            SetDlgItemTextA(hwnd, IDC_NV9X_VRAM_INFO, line);
            (void)snprintf(line, sizeof(line), "GSP-RM r570: %s",
                           s->caps.gsp_ready ? "READY" : "INACTIVE");
            SetDlgItemTextA(hwnd, IDC_NV9X_GSP_STATUS, line);
            (void)snprintf(line, sizeof(line), "%ux%ux%u@%u",
                           (unsigned)s->caps.active_width,
                           (unsigned)s->caps.active_height,
                           (unsigned)s->caps.active_bpp,
                           (unsigned)s->caps.active_refresh_hz);
            SetDlgItemTextA(hwnd, IDC_NV9X_MODE_INFO, line);
        } else {
            SetDlgItemTextA(hwnd, IDC_NV9X_GPU_NAME, "GPU: NVIDIA RTX 3080 / 40-Series (Offline)");
            SetDlgItemTextA(hwnd, IDC_NV9X_PCI_ID, "PCI ID: --");
            SetDlgItemTextA(hwnd, IDC_NV9X_VRAM_INFO, "VRAM / BAR1: 256 MB aperture");
            SetDlgItemTextA(hwnd, IDC_NV9X_GSP_STATUS, "GSP-RM r570: OFFLINE");
            SetDlgItemTextA(hwnd, IDC_NV9X_MODE_INFO, "Mode: --");
        }
        SendDlgItemMessageA(hwnd, IDC_NV9X_BRIGHTNESS, TBM_SETRANGE, TRUE, MAKELONG(500, 1500));
        SendDlgItemMessageA(hwnd, IDC_NV9X_BRIGHTNESS, TBM_SETPOS, TRUE, (LPARAM)cfg->brightness_milli);
        set_milli_label(hwnd, IDC_NV9X_BRIGHTNESS_VAL, cfg->brightness_milli);
        SendDlgItemMessageA(hwnd, IDC_NV9X_CONTRAST, TBM_SETRANGE, TRUE, MAKELONG(500, 1500));
        SendDlgItemMessageA(hwnd, IDC_NV9X_CONTRAST, TBM_SETPOS, TRUE, (LPARAM)cfg->contrast_milli);
        set_milli_label(hwnd, IDC_NV9X_CONTRAST_VAL, cfg->contrast_milli);
        SendDlgItemMessageA(hwnd, IDC_NV9X_GAMMA, TBM_SETRANGE, TRUE, MAKELONG(500, 2500));
        SendDlgItemMessageA(hwnd, IDC_NV9X_GAMMA, TBM_SETPOS, TRUE, (LPARAM)cfg->gamma_milli);
        set_milli_label(hwnd, IDC_NV9X_GAMMA_VAL, cfg->gamma_milli);
        CheckDlgButton(hwnd, IDC_NV9X_SCALE_ALL, cfg->scale_all_modes ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_NV9X_WARM_DOS, cfg->warm_dos_unload ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_NV9X_SERIAL_LOG, cfg->serial_log ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_NV9X_TRAY_ICON, cfg->enable_tray_icon ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_NV9X_DIB_ENGINE, cfg->dib_engine ? BST_CHECKED : BST_UNCHECKED);
        combo_fill(hwnd, IDC_NV9X_BRINGUP_STAGE, k_stages, 7,
                   (int)(cfg->bringup_stage >= 1u ? cfg->bringup_stage - 1u : 6u));
        break;
    }
    case NV9X_CPL_PAGE_DIRECT3D: {
        static const char *const k_frames[] = { "1", "2", "3" };
        static const char *const k_vram[] = { "64 MB", "128 MB", "256 MB", "512 MB" };
        int vram_idx = (cfg->reported_vram_mb <= 64u) ? 0 :
                       (cfg->reported_vram_mb <= 128u) ? 1 :
                       (cfg->reported_vram_mb <= 256u) ? 2 : 3;
        int aniso_idx = (cfg->d3d_anisotropy == 0u) ? 0 :
                        (cfg->d3d_anisotropy <= 2u) ? 1 :
                        (cfg->d3d_anisotropy <= 4u) ? 2 :
                        (cfg->d3d_anisotropy <= 8u) ? 3 : 4;
        combo_fill(hwnd, IDC_D3D_VSYNC, k_vsync, 3, (int)cfg->d3d_vsync_mode);
        combo_fill(hwnd, IDC_D3D_MAX_FRAMES, k_frames, 3,
                   (int)(cfg->max_pending_frames >= 1u ? cfg->max_pending_frames - 1u : 1u));
        combo_fill(hwnd, IDC_D3D_VRAM_CAP, k_vram, 4, vram_idx);
        combo_fill(hwnd, IDC_D3D_ANISO, k_aniso, 5, aniso_idx);
        SendDlgItemMessageA(hwnd, IDC_D3D_LOD_BIAS, TBM_SETRANGE, TRUE, MAKELONG(-12, 12));
        SendDlgItemMessageA(hwnd, IDC_D3D_LOD_BIAS, TBM_SETPOS, TRUE, (LPARAM)cfg->d3d_lod_bias_quarter_steps);
        set_lod_label(hwnd, IDC_D3D_LOD_BIAS_VAL, cfg->d3d_lod_bias_quarter_steps);
        CheckDlgButton(hwnd, IDC_D3D_HW_TNL, cfg->enable_hw_tnl ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_D3D_TRILINEAR, cfg->d3d_trilinear ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_D3D_DXT, cfg->d3d_enable_dxt ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_D3D_WBUFFER, cfg->d3d_enable_wbuffer ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_D3D_ALT_TEXEL, cfg->d3d_alt_texel_center ? BST_CHECKED : BST_UNCHECKED);
        break;
    }
    case NV9X_CPL_PAGE_OPENGL: {
        static const char *const k_bpp[] = { "App Controlled", "Force 16-bit", "Force 32-bit" };
        static const char *const k_depth[] = { "Match Desktop", "16-bit Z16", "32-bit Z24S8" };
        static const char *const k_ver[] = { "2.1 Compatibility", "1.5 Legacy", "Full Mesa nvc0" };
        int aniso_idx = (cfg->gl_anisotropy == 0u) ? 0 :
                        (cfg->gl_anisotropy <= 2u) ? 1 :
                        (cfg->gl_anisotropy <= 4u) ? 2 :
                        (cfg->gl_anisotropy <= 8u) ? 3 : 4;
        int bpp_idx = (cfg->gl_texture_bit_depth == 16u) ? 1 :
                      (cfg->gl_texture_bit_depth == 32u) ? 2 : 0;
        combo_fill(hwnd, IDC_GL_VSYNC, k_vsync, 3, (int)cfg->gl_vsync_mode);
        combo_fill(hwnd, IDC_GL_ANISO, k_aniso, 5, aniso_idx);
        combo_fill(hwnd, IDC_GL_TEX_BPP, k_bpp, 3, bpp_idx);
        combo_fill(hwnd, IDC_GL_DEPTH_PREC, k_depth, 3, (int)cfg->gl_depth_precision);
        combo_fill(hwnd, IDC_GL_MAX_VER, k_ver, 3, (int)cfg->max_gl_version);
        CheckDlgButton(hwnd, IDC_GL_S3TC, cfg->gl_enable_s3tc ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_GL_LIMIT_4KB, cfg->limit_extensions_4kb ? BST_CHECKED : BST_UNCHECKED);
        break;
    }
    case NV9X_CPL_PAGE_3DFX: {
        static const char *const k_boards[] = { "Voodoo2 Dual-TMU (12 MB)", "Voodoo1 Single-TMU (6 MB)" };
        static const char *const k_res[] = { "App Native", "2x Integer", "1024x768", "1280x960", "Desktop 4:3" };
        static const char *const k_flt[] = { "Bilinear", "Trilinear", "Point" };
        static const char *const k_lfb[] = { "Fast Write BAR1", "Full Synchronous Readback" };
        combo_fill(hwnd, IDC_GLIDE_BOARD, k_boards, 2, (int)cfg->glide_board_type);
        combo_fill(hwnd, IDC_GLIDE_RES, k_res, 5, (int)cfg->glide_internal_res);
        combo_fill(hwnd, IDC_GLIDE_VSYNC, k_vsync, 3, (int)cfg->glide_vsync_mode);
        combo_fill(hwnd, IDC_GLIDE_FILTER, k_flt, 3, (int)cfg->glide_tex_filter);
        combo_fill(hwnd, IDC_GLIDE_LFB_MODE, k_lfb, 2, (int)cfg->glide_lfb_mode);
        SendDlgItemMessageA(hwnd, IDC_GLIDE_GAMMA, TBM_SETRANGE, TRUE, MAKELONG(1000, 2000));
        SendDlgItemMessageA(hwnd, IDC_GLIDE_GAMMA, TBM_SETPOS, TRUE, (LPARAM)cfg->glide_gamma_milli);
        set_milli_label(hwnd, IDC_GLIDE_GAMMA_VAL, cfg->glide_gamma_milli);
        CheckDlgButton(hwnd, IDC_GLIDE_PIXEL_CENTER, cfg->voodoo2_pixel_center_fix ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_GLIDE_STRIP_BIAS, cfg->strip_snap_bias ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_GLIDE_DITHER, cfg->glide_enable_dither ? BST_CHECKED : BST_UNCHECKED);
        break;
    }
    case NV9X_CPL_PAGE_POWERVR: {
        static const char *const k_prof[] = { "PCX2 (4 MB)", "PCX1" };
        static const char *const k_reg[] = { "32x32", "64x32", "64x64" };
        static const char *const k_sort[] = { "Order-Accurate GPU Passes", "Fast Alpha" };
        static const char *const k_flt[] = { "App Controlled", "Force Bilinear", "Anisotropic 4x-16x", "Nearest" };
        static const char *const k_scale[] = { "1x Native", "2x", "Desktop 4:3" };
        int reg_idx = (cfg->pvr_region_size >= 64u)
                          ? ((cfg->pvr_region_y_size >= 64u) ? 2 : 1)
                          : 0;
        combo_fill(hwnd, IDC_PVR_PROFILE, k_prof, 2, (int)cfg->pvr_hw_profile);
        combo_fill(hwnd, IDC_PVR_REGION, k_reg, 3, reg_idx);
        combo_fill(hwnd, IDC_PVR_ALPHA_SORT, k_sort, 2, (int)cfg->pvr_alpha_sort);
        combo_fill(hwnd, IDC_PVR_FILTER, k_flt, 4, (int)cfg->pvr_tex_filter);
        combo_fill(hwnd, IDC_PVR_RES_SCALE, k_scale, 3, (int)cfg->pvr_res_scale);
        CheckDlgButton(hwnd, IDC_PVR_GOURAUD, cfg->full_rgb_gouraud ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_PVR_SHADOW_VOL, cfg->pvr_enable_shadow_volumes ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_PVR_FOG, cfg->pvr_enable_fog ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_PVR_DITHER, cfg->pvr_enable_dither ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_PVR_CAPTURE_KEY, cfg->pvr_enable_capture_hotkey ? BST_CHECKED : BST_UNCHECKED);
        break;
    }
    case NV9X_CPL_PAGE_DOS: {
        static const char *const k_scale[] = { "4:3 Aspect Pillarboxed", "Integer Crisp", "Stretch Fullscreen" };
        static const char *const k_flt[] = { "Sharp Nearest", "Bilinear" };
        static const char *const k_ret[] = { "Native Monitor VSync", "70 Hz Mode 13h Timer" };
        static const char *const k_vram[] = { "8 MB", "16 MB", "32 MB" };
        static const char *const k_font[] = { "9x16 Crisp", "8x16" };
        int vram_idx = (cfg->vbe_vram_mb <= 8u) ? 0 :
                       (cfg->vbe_vram_mb <= 16u) ? 1 : 2;
        combo_fill(hwnd, IDC_DOS_SCALING, k_scale, 3, (int)cfg->dos_scaling);
        combo_fill(hwnd, IDC_DOS_FILTER, k_flt, 2, (int)cfg->dos_filter);
        combo_fill(hwnd, IDC_DOS_RETRACE, k_ret, 2, (int)cfg->vga_retrace_mode);
        combo_fill(hwnd, IDC_DOS_VRAM_MB, k_vram, 3, vram_idx);
        combo_fill(hwnd, IDC_DOS_FONT, k_font, 2, (int)cfg->dos_text_font);
        CheckDlgButton(hwnd, IDC_DOS_VBE_LFB, cfg->enable_vbe_lfb ? BST_CHECKED : BST_UNCHECKED);
        CheckDlgButton(hwnd, IDC_DOS_VBE_AF, cfg->enable_vbe_af ? BST_CHECKED : BST_UNCHECKED);
        break;
    }
    default:
        break;
    }
}

static void read_page_from_ui(HWND hwnd, nv9x_cpl_page_desc_t *desc)
{
    nv9x_config_t *cfg = &desc->sheet->cfg;
    static const uint32_t k_aniso_vals[5] = { 0u, 2u, 4u, 8u, 16u };

    switch (desc->index) {
    case NV9X_CPL_PAGE_NV9X:
        cfg->brightness_milli = (uint32_t)SendDlgItemMessageA(hwnd, IDC_NV9X_BRIGHTNESS, TBM_GETPOS, 0, 0);
        cfg->contrast_milli = (uint32_t)SendDlgItemMessageA(hwnd, IDC_NV9X_CONTRAST, TBM_GETPOS, 0, 0);
        cfg->gamma_milli = (uint32_t)SendDlgItemMessageA(hwnd, IDC_NV9X_GAMMA, TBM_GETPOS, 0, 0);
        cfg->scale_all_modes = (IsDlgButtonChecked(hwnd, IDC_NV9X_SCALE_ALL) == BST_CHECKED) ? 1u : 0u;
        cfg->warm_dos_unload = (IsDlgButtonChecked(hwnd, IDC_NV9X_WARM_DOS) == BST_CHECKED) ? 1u : 0u;
        cfg->serial_log = (IsDlgButtonChecked(hwnd, IDC_NV9X_SERIAL_LOG) == BST_CHECKED) ? 1u : 0u;
        cfg->enable_tray_icon = (IsDlgButtonChecked(hwnd, IDC_NV9X_TRAY_ICON) == BST_CHECKED) ? 1u : 0u;
        cfg->dib_engine = (IsDlgButtonChecked(hwnd, IDC_NV9X_DIB_ENGINE) == BST_CHECKED) ? 1u : 0u;
        cfg->bringup_stage = (uint32_t)(combo_sel(hwnd, IDC_NV9X_BRINGUP_STAGE) + 1);
        break;
    case NV9X_CPL_PAGE_DIRECT3D: {
        static const uint32_t k_vram_vals[4] = { 64u, 128u, 256u, 512u };
        int v_idx = combo_sel(hwnd, IDC_D3D_VRAM_CAP);
        int a_idx = combo_sel(hwnd, IDC_D3D_ANISO);
        cfg->d3d_vsync_mode = (uint32_t)combo_sel(hwnd, IDC_D3D_VSYNC);
        cfg->max_pending_frames = (uint32_t)(combo_sel(hwnd, IDC_D3D_MAX_FRAMES) + 1);
        cfg->reported_vram_mb = k_vram_vals[(v_idx >= 0 && v_idx < 4) ? v_idx : 2];
        cfg->d3d_anisotropy = k_aniso_vals[(a_idx >= 0 && a_idx < 5) ? a_idx : 0];
        cfg->d3d_lod_bias_quarter_steps = (int32_t)SendDlgItemMessageA(hwnd, IDC_D3D_LOD_BIAS, TBM_GETPOS, 0, 0);
        cfg->enable_hw_tnl = (IsDlgButtonChecked(hwnd, IDC_D3D_HW_TNL) == BST_CHECKED) ? 1u : 0u;
        cfg->d3d_trilinear = (IsDlgButtonChecked(hwnd, IDC_D3D_TRILINEAR) == BST_CHECKED) ? 1u : 0u;
        cfg->d3d_enable_dxt = (IsDlgButtonChecked(hwnd, IDC_D3D_DXT) == BST_CHECKED) ? 1u : 0u;
        cfg->d3d_enable_wbuffer = (IsDlgButtonChecked(hwnd, IDC_D3D_WBUFFER) == BST_CHECKED) ? 1u : 0u;
        cfg->d3d_alt_texel_center = (IsDlgButtonChecked(hwnd, IDC_D3D_ALT_TEXEL) == BST_CHECKED) ? 1u : 0u;
        break;
    }
    case NV9X_CPL_PAGE_OPENGL: {
        int a_idx = combo_sel(hwnd, IDC_GL_ANISO);
        int b_idx = combo_sel(hwnd, IDC_GL_TEX_BPP);
        cfg->gl_vsync_mode = (uint32_t)combo_sel(hwnd, IDC_GL_VSYNC);
        cfg->gl_anisotropy = k_aniso_vals[(a_idx >= 0 && a_idx < 5) ? a_idx : 0];
        cfg->gl_texture_bit_depth = (b_idx == 1) ? 16u : (b_idx == 2) ? 32u : 0u;
        cfg->gl_depth_precision = (uint32_t)combo_sel(hwnd, IDC_GL_DEPTH_PREC);
        cfg->max_gl_version = (uint32_t)combo_sel(hwnd, IDC_GL_MAX_VER);
        cfg->gl_enable_s3tc = (IsDlgButtonChecked(hwnd, IDC_GL_S3TC) == BST_CHECKED) ? 1u : 0u;
        cfg->limit_extensions_4kb = (IsDlgButtonChecked(hwnd, IDC_GL_LIMIT_4KB) == BST_CHECKED) ? 1u : 0u;
        break;
    }
    case NV9X_CPL_PAGE_3DFX:
        cfg->glide_board_type = (uint32_t)combo_sel(hwnd, IDC_GLIDE_BOARD);
        cfg->glide_internal_res = (uint32_t)combo_sel(hwnd, IDC_GLIDE_RES);
        cfg->glide_vsync_mode = (uint32_t)combo_sel(hwnd, IDC_GLIDE_VSYNC);
        cfg->glide_tex_filter = (uint32_t)combo_sel(hwnd, IDC_GLIDE_FILTER);
        cfg->glide_lfb_mode = (uint32_t)combo_sel(hwnd, IDC_GLIDE_LFB_MODE);
        cfg->glide_gamma_milli = (uint32_t)SendDlgItemMessageA(hwnd, IDC_GLIDE_GAMMA, TBM_GETPOS, 0, 0);
        cfg->voodoo2_pixel_center_fix = (IsDlgButtonChecked(hwnd, IDC_GLIDE_PIXEL_CENTER) == BST_CHECKED) ? 1u : 0u;
        cfg->strip_snap_bias = (IsDlgButtonChecked(hwnd, IDC_GLIDE_STRIP_BIAS) == BST_CHECKED) ? 1u : 0u;
        cfg->glide_enable_dither = (IsDlgButtonChecked(hwnd, IDC_GLIDE_DITHER) == BST_CHECKED) ? 1u : 0u;
        break;
    case NV9X_CPL_PAGE_POWERVR: {
        int r_idx = combo_sel(hwnd, IDC_PVR_REGION);
        cfg->pvr_hw_profile = (uint32_t)combo_sel(hwnd, IDC_PVR_PROFILE);
        cfg->pvr_region_size = (r_idx >= 1) ? 64u : 32u;
        cfg->pvr_region_y_size = (r_idx == 2) ? 64u : 32u;
        cfg->pvr_alpha_sort = (uint32_t)combo_sel(hwnd, IDC_PVR_ALPHA_SORT);
        cfg->pvr_tex_filter = (uint32_t)combo_sel(hwnd, IDC_PVR_FILTER);
        cfg->pvr_res_scale = (uint32_t)combo_sel(hwnd, IDC_PVR_RES_SCALE);
        cfg->full_rgb_gouraud = (IsDlgButtonChecked(hwnd, IDC_PVR_GOURAUD) == BST_CHECKED) ? 1u : 0u;
        cfg->pvr_enable_shadow_volumes = (IsDlgButtonChecked(hwnd, IDC_PVR_SHADOW_VOL) == BST_CHECKED) ? 1u : 0u;
        cfg->pvr_enable_fog = (IsDlgButtonChecked(hwnd, IDC_PVR_FOG) == BST_CHECKED) ? 1u : 0u;
        cfg->pvr_enable_dither = (IsDlgButtonChecked(hwnd, IDC_PVR_DITHER) == BST_CHECKED) ? 1u : 0u;
        cfg->pvr_enable_capture_hotkey = (IsDlgButtonChecked(hwnd, IDC_PVR_CAPTURE_KEY) == BST_CHECKED) ? 1u : 0u;
        break;
    }
    case NV9X_CPL_PAGE_DOS: {
        static const uint32_t k_vbe_vals[3] = { 8u, 16u, 32u };
        int v_idx = combo_sel(hwnd, IDC_DOS_VRAM_MB);
        cfg->dos_scaling = (uint32_t)combo_sel(hwnd, IDC_DOS_SCALING);
        cfg->dos_filter = (uint32_t)combo_sel(hwnd, IDC_DOS_FILTER);
        cfg->vga_retrace_mode = (uint32_t)combo_sel(hwnd, IDC_DOS_RETRACE);
        cfg->vbe_vram_mb = k_vbe_vals[(v_idx >= 0 && v_idx < 3) ? v_idx : 2];
        cfg->dos_text_font = (uint32_t)combo_sel(hwnd, IDC_DOS_FONT);
        cfg->enable_vbe_lfb = (IsDlgButtonChecked(hwnd, IDC_DOS_VBE_LFB) == BST_CHECKED) ? 1u : 0u;
        cfg->enable_vbe_af = (IsDlgButtonChecked(hwnd, IDC_DOS_VBE_AF) == BST_CHECKED) ? 1u : 0u;
        break;
    }
    default:
        break;
    }
}

static INT_PTR CALLBACK nv9x_page_dlg_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    nv9x_cpl_page_desc_t *desc =
        (nv9x_cpl_page_desc_t *)(uintptr_t)GetWindowLongPtrA(hwnd, DWLP_USER);

    switch (msg) {
    case WM_INITDIALOG: {
        const PROPSHEETPAGEA *psp = (const PROPSHEETPAGEA *)lp;
        if (psp != NULL && psp->lParam != 0) {
            desc = (nv9x_cpl_page_desc_t *)(uintptr_t)psp->lParam;
            SetWindowLongPtrA(hwnd, DWLP_USER, (LONG_PTR)desc);
            sync_page_to_ui(hwnd, desc);
        }
        return TRUE;
    }
    case WM_HSCROLL:
        if (desc != NULL) {
            HWND src = (HWND)lp;
            if (src == GetDlgItem(hwnd, IDC_NV9X_BRIGHTNESS)) {
                set_milli_label(hwnd, IDC_NV9X_BRIGHTNESS_VAL,
                                (uint32_t)SendMessageA(src, TBM_GETPOS, 0, 0));
            } else if (src == GetDlgItem(hwnd, IDC_NV9X_CONTRAST)) {
                set_milli_label(hwnd, IDC_NV9X_CONTRAST_VAL,
                                (uint32_t)SendMessageA(src, TBM_GETPOS, 0, 0));
            } else if (src == GetDlgItem(hwnd, IDC_NV9X_GAMMA)) {
                set_milli_label(hwnd, IDC_NV9X_GAMMA_VAL,
                                (uint32_t)SendMessageA(src, TBM_GETPOS, 0, 0));
            } else if (src == GetDlgItem(hwnd, IDC_D3D_LOD_BIAS)) {
                set_lod_label(hwnd, IDC_D3D_LOD_BIAS_VAL,
                              (int32_t)SendMessageA(src, TBM_GETPOS, 0, 0));
            } else if (src == GetDlgItem(hwnd, IDC_GLIDE_GAMMA)) {
                set_milli_label(hwnd, IDC_GLIDE_GAMMA_VAL,
                                (uint32_t)SendMessageA(src, TBM_GETPOS, 0, 0));
            }
            PropSheet_Changed(GetParent(hwnd), hwnd);
        }
        return TRUE;
    case WM_COMMAND:
        if (desc != NULL) {
            WORD id = LOWORD(wp);
            WORD code = HIWORD(wp);
            if (id == IDC_RESTORE_DEFAULTS && code == BN_CLICKED) {
                nv9x_cpl_restore_tab_defaults(desc->sheet, desc->index);
                sync_page_to_ui(hwnd, desc);
                PropSheet_Changed(GetParent(hwnd), hwnd);
                return TRUE;
            }
            if (id == IDC_NV9X_RESET_COLOR && code == BN_CLICKED) {
                read_page_from_ui(hwnd, desc);
                desc->sheet->cfg.brightness_milli = 1000u;
                desc->sheet->cfg.contrast_milli = 1000u;
                desc->sheet->cfg.gamma_milli = 1000u;
                sync_page_to_ui(hwnd, desc);
                PropSheet_Changed(GetParent(hwnd), hwnd);
                return TRUE;
            }
            if (id == IDC_NV9X_VIEW_LOG && code == BN_CLICKED) {
                DialogBoxA(g_hinst, MAKEINTRESOURCEA(IDD_BOOT_LOG),
                           hwnd, boot_log_dlg_proc);
                return TRUE;
            }
            if (code == CBN_SELCHANGE || code == BN_CLICKED) {
                PropSheet_Changed(GetParent(hwnd), hwnd);
                return TRUE;
            }
        }
        break;
    case WM_NOTIFY:
        if (desc != NULL && lp != 0) {
            const NMHDR *hdr = (const NMHDR *)lp;
            if (hdr->code == PSN_APPLY) {
                read_page_from_ui(hwnd, desc);
                (void)nv9x_cpl_apply(desc->sheet);
                SetWindowLongPtrA(hwnd, DWLP_MSGRESULT, PSNRET_NOERROR);
                return TRUE;
            }
        }
        break;
    default:
        break;
    }
    return FALSE;
}

static void nv9x_sheet_release(nv9x_cpl_sheet_t *sheet, uintptr_t dedup_key)
{
    if (sheet != NULL && sheet->refcount > 0) {
        sheet->refcount -= 1;
        if (sheet->refcount == 0) {
            uint32_t holds_lock = sheet->holds_module_lock;
            sheet->holds_module_lock = 0u;
            nv9x_cpl_dedup_release(dedup_key);
            free(sheet);
            if (holds_lock != 0u) {
                (void)InterlockedDecrement(&g_com_objects);
            }
        }
    }
}

static UINT CALLBACK nv9x_page_release_cb(HWND hwnd, UINT msg, LPPROPSHEETPAGEA psp)
{
    (void)hwnd;
    if (msg == PSPCB_RELEASE && psp != NULL && psp->lParam != 0) {
        nv9x_cpl_page_desc_t *desc = (nv9x_cpl_page_desc_t *)(uintptr_t)psp->lParam;
        nv9x_sheet_release(desc->sheet, (uintptr_t)desc->hpage);
    }
    return 1u;
}

static HPROPSHEETPAGE win32_create_page(nv9x_cpl_page_desc_t *desc, int use_release_cb)
{
    PROPSHEETPAGEA psp;

    memset(&psp, 0, sizeof(psp));
    psp.dwSize = (DWORD)sizeof(psp);
    psp.dwFlags = PSP_USETITLE | (use_release_cb ? PSP_USECALLBACK : 0u);
    psp.hInstance = g_hinst;
    psp.pszTemplate = MAKEINTRESOURCEA(desc->dlg_id);
    psp.pszTitle = desc->title;
    psp.pfnDlgProc = nv9x_page_dlg_proc;
    psp.lParam = (LPARAM)(uintptr_t)desc;
    if (use_release_cb) {
        psp.pfnCallback = nv9x_page_release_cb;
    }
    return CreatePropertySheetPageA(&psp);
}

static int win32_open_property_sheet(void *ctx, nv9x_cpl_sheet_t *sheet)
{
    HPROPSHEETPAGE hpages[NV9X_CPL_PAGE_COUNT];
    PROPSHEETHEADERA psh;
    uint32_t i;
    INT_PTR rc;

    (void)ctx;
    InitCommonControls();

    for (i = 0u; i < sheet->page_count; ++i) {
        hpages[i] = win32_create_page(&sheet->pages[i], 0);
        if (hpages[i] == NULL) {
            while (i > 0u) {
                DestroyPropertySheetPage(hpages[--i]);
            }
            return -1;
        }
    }

    memset(&psh, 0, sizeof(psh));
    psh.dwSize = (DWORD)sizeof(psh);
    psh.dwFlags = PSH_USEICONID;
    psh.hwndParent = (HWND)ctx;
    psh.hInstance = g_hinst;
    psh.pszIcon = MAKEINTRESOURCEA(IDI_NV9X_CPL);
    psh.pszCaption = "NVIDIA GeForce RTX 3080 / RTX 40xx (NV9X) Properties";
    psh.nPages = sheet->page_count;
    psh.nStartPage = (sheet->initial_tab < sheet->page_count) ? sheet->initial_tab : 0u;
    psh.phpage = hpages;

    rc = PropertySheetA(&psh);
    return (rc >= 0) ? 0 : -1;
}

static const nv9x_cpl_ops_t g_win32_ops = {
    win32_reg_read_dword,
    win32_reg_write_dword,
    win32_vxd_open_check,
    win32_vxd_ioctl,
    win32_write_sglhw_ini,
    win32_read_boot_log,
    win32_open_property_sheet
};
#endif /* _WIN32 */

const nv9x_cpl_ops_t *nv9x_cpl_get_ops(void **out_ctx)
{
    if (g_ops_override != NULL) {
        if (out_ctx != NULL) {
            *out_ctx = g_ops_override_ctx;
        }
        return g_ops_override;
    }
#ifdef _WIN32
    if (out_ctx != NULL) {
        *out_ctx = NULL;
    }
    return &g_win32_ops;
#else
    if (out_ctx != NULL) {
        *out_ctx = NULL;
    }
    return NULL;
#endif
}

/* -------------------------------------------------------------------------
 * Control Panel Applet entry point: CPlApplet
 * ------------------------------------------------------------------------- */
static void open_standalone_sheet(HWND hwndCPl, uint32_t initial_tab)
{
    void *ctx = NULL;
    const nv9x_cpl_ops_t *ops = nv9x_cpl_get_ops(&ctx);
    nv9x_cpl_sheet_t sheet;

    nv9x_cpl_sheet_init(&sheet, ops, ctx);
    sheet.initial_tab = (initial_tab < NV9X_CPL_PAGE_COUNT) ? initial_tab : 0u;
    (void)nv9x_cpl_load_config(&sheet);
    (void)nv9x_cpl_probe_device(&sheet);
    (void)nv9x_cpl_build_pages(&sheet, NV9X_CPL_PAGE_COUNT);

    if (ops != NULL && ops->open_property_sheet != NULL) {
#ifdef _WIN32
        void *open_ctx = (ops == &g_win32_ops) ? (void *)hwndCPl : ctx;
#else
        void *open_ctx = ctx;
        (void)hwndCPl;
#endif
        (void)ops->open_property_sheet(open_ctx, &sheet);
    }
}

LONG CALLBACK CPlApplet(HWND hwndCPl, UINT uMsg, LPARAM lParam1, LPARAM lParam2)
{
    (void)lParam1;

    switch (uMsg) {
    case CPL_INIT:
        g_cpl_initialized = 1;
        return 1L;
    case CPL_GETCOUNT:
        return g_cpl_initialized ? 1L : 0L;
    case CPL_INQUIRE: {
        CPLINFO *info = (CPLINFO *)(uintptr_t)lParam2;
        if (info == NULL) {
            return 1L;
        }
        info->idIcon = IDI_NV9X_CPL;
        info->idName = IDS_CPL_NAME;
        info->idInfo = IDS_CPL_INFO;
        info->lData = 0;
        return 0L;
    }
    case CPL_NEWINQUIRE: {
        NEWCPLINFOA *ni = (NEWCPLINFOA *)(uintptr_t)lParam2;
        if (ni == NULL) {
            return 1L;
        }
        memset(ni, 0, sizeof(*ni));
        ni->dwSize = (DWORD)sizeof(*ni);
#ifdef _WIN32
        ni->hIcon = LoadIconA(g_hinst, MAKEINTRESOURCEA(IDI_NV9X_CPL));
#else
        ni->hIcon = (HICON)(uintptr_t)IDI_NV9X_CPL;
#endif
        strncpy(ni->szName, NV9X_CPL_NAME, sizeof(ni->szName) - 1u);
        strncpy(ni->szInfo, NV9X_CPL_INFO_SHORT, sizeof(ni->szInfo) - 1u);
        return 0L;
    }
    case CPL_DBLCLK:
        open_standalone_sheet(hwndCPl, NV9X_CPL_PAGE_NV9X);
        return 0L;
    case CPL_STARTWPARMS: {
        const char *parms = (const char *)(uintptr_t)lParam2;
        uint32_t tab = nv9x_cpl_parse_start_tab(parms);
        open_standalone_sheet(hwndCPl, tab);
        return 1L;
    }
    case CPL_STOP:
        return 0L;
    case CPL_EXIT:
        g_cpl_initialized = 0;
        return 0L;
    default:
        return 0L;
    }
}

/* -------------------------------------------------------------------------
 * Pure-C COM classes: IClassFactory + IShellExtInit + IShellPropSheetExt
 * ------------------------------------------------------------------------- */
typedef struct nv9x_shell_ext_obj {
#ifdef _WIN32
    IShellPropSheetExt prop_sheet_ext;
    IShellExtInit      shell_ext_init;
#else
    nv9x_com_prop_sheet_ext_t prop_sheet_ext;
    nv9x_com_shell_ext_init_t shell_ext_init;
#endif
    long               refcount;
} nv9x_shell_ext_obj_t;

typedef struct nv9x_class_factory_obj {
#ifdef _WIN32
    IClassFactory factory;
#else
    nv9x_com_class_factory_t factory;
#endif
    long          refcount;
} nv9x_class_factory_obj_t;

static nv9x_shell_ext_obj_t *shell_ext_from_init(void *p)
{
    return (nv9x_shell_ext_obj_t *)((char *)p -
                                    offsetof(nv9x_shell_ext_obj_t, shell_ext_init));
}

static long atom_inc(long *p)
{
#ifdef _WIN32
    return InterlockedIncrement(p);
#else
    *p += 1L;
    return *p;
#endif
}

static long atom_dec(long *p)
{
#ifdef _WIN32
    return InterlockedDecrement(p);
#else
    *p -= 1L;
    return *p;
#endif
}

/* --- IShellPropSheetExt methods --- */
static HRESULT NV9X_CPL_STDMETHODCALL pse_query_interface(
#ifdef _WIN32
    IShellPropSheetExt *self, REFIID riid, void **ppv
#else
    nv9x_com_prop_sheet_ext_t *self, REFIID riid, LPVOID *ppv
#endif
)
{
    nv9x_shell_ext_obj_t *obj = (nv9x_shell_ext_obj_t *)self;

    if (ppv == NULL) {
        return NV9X_E_POINTER;
    }
    *ppv = NULL;
    if (guid_equal(riid, &NV9X_IID_IUnknown) ||
        guid_equal(riid, &NV9X_IID_IShellPropSheetExt)) {
        *ppv = &obj->prop_sheet_ext;
    } else if (guid_equal(riid, &NV9X_IID_IShellExtInit)) {
        *ppv = &obj->shell_ext_init;
    } else {
        return NV9X_E_NOINTERFACE;
    }
    (void)atom_inc(&obj->refcount);
    return NV9X_S_OK;
}

static
#ifdef _WIN32
ULONG STDMETHODCALLTYPE
#else
unsigned long
#endif
pse_add_ref(
#ifdef _WIN32
    IShellPropSheetExt *self
#else
    nv9x_com_prop_sheet_ext_t *self
#endif
)
{
    nv9x_shell_ext_obj_t *obj = (nv9x_shell_ext_obj_t *)self;
    return (unsigned long)atom_inc(&obj->refcount);
}

static
#ifdef _WIN32
ULONG STDMETHODCALLTYPE
#else
unsigned long
#endif
pse_release(
#ifdef _WIN32
    IShellPropSheetExt *self
#else
    nv9x_com_prop_sheet_ext_t *self
#endif
)
{
    nv9x_shell_ext_obj_t *obj = (nv9x_shell_ext_obj_t *)self;
    long r = atom_dec(&obj->refcount);
    if (r == 0L) {
        free(obj);
        (void)atom_dec(&g_com_objects);
    }
    return (unsigned long)r;
}

static HRESULT NV9X_CPL_STDMETHODCALL pse_add_pages(
#ifdef _WIN32
    IShellPropSheetExt *self, LPFNADDPROPSHEETPAGE add_fn, LPARAM lparam
#else
    nv9x_com_prop_sheet_ext_t *self, nv9x_add_page_proc_t add_fn, long lparam
#endif
)
{
    void *ctx = NULL;
    const nv9x_cpl_ops_t *ops = nv9x_cpl_get_ops(&ctx);
    nv9x_cpl_sheet_t *sheet;
    uint32_t i;

    (void)self;
    if (add_fn == NULL) {
        return NV9X_E_POINTER;
    }

    /* Deduplicate dual HKR + Controls Folder\Display registrations. */
    if (!nv9x_cpl_dedup_claim((uintptr_t)lparam)) {
        return NV9X_S_OK;
    }

    sheet = (nv9x_cpl_sheet_t *)calloc(1u, sizeof(*sheet));
    if (sheet == NULL) {
        nv9x_cpl_dedup_release((uintptr_t)lparam);
        return NV9X_E_OUTOFMEMORY;
    }
    nv9x_cpl_sheet_init(sheet, ops, ctx);

    /* Guard: stay hidden inside desk.cpl when \\.\NV9X.VXD is absent. */
    if (nv9x_cpl_probe_device(sheet) == 0) {
        nv9x_cpl_dedup_release((uintptr_t)lparam);
        free(sheet);
        return NV9X_S_OK;
    }

    (void)nv9x_cpl_load_config(sheet);
    (void)nv9x_cpl_build_pages(sheet, NV9X_CPL_PAGE_COUNT);

#ifdef _WIN32
    if (ops == &g_win32_ops) {
        uint32_t added = 0u;
        sheet->refcount = 1; /* Guard ref prevents UAF if add_fn fails synchronously. */
        sheet->holds_module_lock = 0u;
        for (i = 0u; i < sheet->page_count; ++i) {
            HPROPSHEETPAGE hp;
            sheet->pages[i].hpage = (void *)(uintptr_t)lparam;
            hp = win32_create_page(&sheet->pages[i], 1);
            if (hp != NULL) {
                sheet->refcount += 1;
                if (!add_fn(hp, lparam)) {
                    DestroyPropertySheetPage(hp);
                } else {
                    added += 1u;
                }
            }
        }
        if (added > 0u) {
            /* Pin NV9X.CPL in memory while desk.cpl keeps property pages live. */
            sheet->holds_module_lock = 1u;
            (void)InterlockedIncrement(&g_com_objects);
        }
        nv9x_sheet_release(sheet, (uintptr_t)lparam);
        return NV9X_S_OK;
    }
#endif

    for (i = 0u; i < sheet->page_count; ++i) {
#ifdef _WIN32
        (void)add_fn((HPROPSHEETPAGE)(void *)&sheet->pages[i], lparam);
#else
        (void)add_fn(&sheet->pages[i], lparam);
#endif
    }
    /* Host-mock path has no PSPCB_RELEASE; keep dedup key claimed until reset. */
    free(sheet);
    return NV9X_S_OK;
}

static HRESULT NV9X_CPL_STDMETHODCALL pse_replace_page(
#ifdef _WIN32
    IShellPropSheetExt *self, UINT page_id, LPFNADDPROPSHEETPAGE replace_fn, LPARAM lparam
#else
    nv9x_com_prop_sheet_ext_t *self, UINT page_id, nv9x_add_page_proc_t replace_fn, long lparam
#endif
)
{
    (void)self;
    (void)page_id;
    (void)replace_fn;
    (void)lparam;
    return NV9X_E_NOTIMPL;
}

/* --- IShellExtInit methods --- */
static HRESULT NV9X_CPL_STDMETHODCALL sei_query_interface(
#ifdef _WIN32
    IShellExtInit *self, REFIID riid, void **ppv
#else
    nv9x_com_shell_ext_init_t *self, REFIID riid, LPVOID *ppv
#endif
)
{
    nv9x_shell_ext_obj_t *obj = shell_ext_from_init(self);
    return pse_query_interface(&obj->prop_sheet_ext, riid, ppv);
}

static
#ifdef _WIN32
ULONG STDMETHODCALLTYPE
#else
unsigned long
#endif
sei_add_ref(
#ifdef _WIN32
    IShellExtInit *self
#else
    nv9x_com_shell_ext_init_t *self
#endif
)
{
    nv9x_shell_ext_obj_t *obj = shell_ext_from_init(self);
    return pse_add_ref(&obj->prop_sheet_ext);
}

static
#ifdef _WIN32
ULONG STDMETHODCALLTYPE
#else
unsigned long
#endif
sei_release(
#ifdef _WIN32
    IShellExtInit *self
#else
    nv9x_com_shell_ext_init_t *self
#endif
)
{
    nv9x_shell_ext_obj_t *obj = shell_ext_from_init(self);
    return pse_release(&obj->prop_sheet_ext);
}

static HRESULT NV9X_CPL_STDMETHODCALL sei_initialize(
#ifdef _WIN32
    IShellExtInit *self, LPCITEMIDLIST pidl, IDataObject *pdtobj, HKEY hkey
#else
    nv9x_com_shell_ext_init_t *self, LPITEMIDLIST pidl, IDataObject *pdtobj, HKEY hkey
#endif
)
{
    (void)self;
    (void)pidl;
    (void)pdtobj;
    (void)hkey;
    return NV9X_S_OK;
}

#ifdef _WIN32
static IShellPropSheetExtVtbl k_pse_vtbl = {
    pse_query_interface,
    pse_add_ref,
    pse_release,
    pse_add_pages,
    pse_replace_page
};
static IShellExtInitVtbl k_sei_vtbl = {
    sei_query_interface,
    sei_add_ref,
    sei_release,
    sei_initialize
};
#else
static const nv9x_com_prop_sheet_ext_vtbl_t k_pse_vtbl = {
    pse_query_interface,
    pse_add_ref,
    pse_release,
    pse_add_pages,
    pse_replace_page
};
static const nv9x_com_shell_ext_init_vtbl_t k_sei_vtbl = {
    sei_query_interface,
    sei_add_ref,
    sei_release,
    sei_initialize
};
#endif

/* --- IClassFactory methods --- */
static HRESULT NV9X_CPL_STDMETHODCALL cf_query_interface(
#ifdef _WIN32
    IClassFactory *self, REFIID riid, void **ppv
#else
    nv9x_com_class_factory_t *self, REFIID riid, LPVOID *ppv
#endif
)
{
    nv9x_class_factory_obj_t *cf = (nv9x_class_factory_obj_t *)self;

    if (ppv == NULL) {
        return NV9X_E_POINTER;
    }
    *ppv = NULL;
    if (guid_equal(riid, &NV9X_IID_IUnknown) ||
        guid_equal(riid, &NV9X_IID_IClassFactory)) {
        *ppv = &cf->factory;
        (void)atom_inc(&cf->refcount);
        return NV9X_S_OK;
    }
    return NV9X_E_NOINTERFACE;
}

static
#ifdef _WIN32
ULONG STDMETHODCALLTYPE
#else
unsigned long
#endif
cf_add_ref(
#ifdef _WIN32
    IClassFactory *self
#else
    nv9x_com_class_factory_t *self
#endif
)
{
    nv9x_class_factory_obj_t *cf = (nv9x_class_factory_obj_t *)self;
    return (unsigned long)atom_inc(&cf->refcount);
}

static
#ifdef _WIN32
ULONG STDMETHODCALLTYPE
#else
unsigned long
#endif
cf_release(
#ifdef _WIN32
    IClassFactory *self
#else
    nv9x_com_class_factory_t *self
#endif
)
{
    nv9x_class_factory_obj_t *cf = (nv9x_class_factory_obj_t *)self;
    long r = atom_dec(&cf->refcount);
    if (r == 0L) {
        free(cf);
        (void)atom_dec(&g_com_objects);
    }
    return (unsigned long)r;
}

static HRESULT NV9X_CPL_STDMETHODCALL cf_create_instance(
#ifdef _WIN32
    IClassFactory *self, IUnknown *outer, REFIID riid, void **ppv
#else
    nv9x_com_class_factory_t *self, void *outer, REFIID riid, LPVOID *ppv
#endif
)
{
    nv9x_shell_ext_obj_t *obj;
    HRESULT hr;

    (void)self;
    if (ppv == NULL) {
        return NV9X_E_POINTER;
    }
    *ppv = NULL;
    if (outer != NULL) {
        return NV9X_CLASS_E_NOAGGREGATION;
    }

    obj = (nv9x_shell_ext_obj_t *)calloc(1u, sizeof(*obj));
    if (obj == NULL) {
        return NV9X_E_OUTOFMEMORY;
    }
    obj->prop_sheet_ext.lpVtbl = &k_pse_vtbl;
    obj->shell_ext_init.lpVtbl = &k_sei_vtbl;
    obj->refcount = 1L;
    (void)atom_inc(&g_com_objects);

    hr = pse_query_interface(&obj->prop_sheet_ext, riid, ppv);
    (void)pse_release(&obj->prop_sheet_ext);
    return hr;
}

static HRESULT NV9X_CPL_STDMETHODCALL cf_lock_server(
#ifdef _WIN32
    IClassFactory *self, BOOL lock
#else
    nv9x_com_class_factory_t *self, int lock
#endif
)
{
    (void)self;
    if (lock) {
        (void)atom_inc(&g_server_locks);
    } else if (g_server_locks > 0L) {
        (void)atom_dec(&g_server_locks);
    }
    return NV9X_S_OK;
}

#ifdef _WIN32
static IClassFactoryVtbl k_cf_vtbl = {
    cf_query_interface,
    cf_add_ref,
    cf_release,
    cf_create_instance,
    cf_lock_server
};
#else
static const nv9x_com_class_factory_vtbl_t k_cf_vtbl = {
    cf_query_interface,
    cf_add_ref,
    cf_release,
    cf_create_instance,
    cf_lock_server
};
#endif

/* -------------------------------------------------------------------------
 * Exported COM & rundll32 entry points
 * ------------------------------------------------------------------------- */
HRESULT STDAPICALLTYPE DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv)
{
    nv9x_class_factory_obj_t *cf;
    HRESULT hr;

    if (ppv == NULL) {
        return NV9X_E_POINTER;
    }
    *ppv = NULL;
    if (!guid_equal(rclsid, &NV9X_CLSID_CPL)) {
        return NV9X_CLASS_E_CLASSNOTAVAILABLE;
    }

    cf = (nv9x_class_factory_obj_t *)calloc(1u, sizeof(*cf));
    if (cf == NULL) {
        return NV9X_E_OUTOFMEMORY;
    }
    cf->factory.lpVtbl = &k_cf_vtbl;
    cf->refcount = 1L;
    (void)atom_inc(&g_com_objects);

    hr = cf_query_interface(&cf->factory, riid, ppv);
    (void)cf_release(&cf->factory);
    return hr;
}

HRESULT STDAPICALLTYPE DllCanUnloadNow(void)
{
    return (g_com_objects == 0L && g_server_locks == 0L) ? NV9X_S_OK : NV9X_S_FALSE;
}

#ifdef _WIN32
static LONG reg_set_default_str(HKEY root, const char *subkey, const char *val_name, const char *text)
{
    HKEY hk = NULL;
    LONG rc = RegCreateKeyExA(root, subkey, 0u, NULL,
                              REG_OPTION_NON_VOLATILE, KEY_WRITE,
                              NULL, &hk, NULL);
    if (rc != ERROR_SUCCESS) {
        return rc;
    }
    rc = RegSetValueExA(hk, val_name, 0u, REG_SZ,
                        (const BYTE *)text, (DWORD)(strlen(text) + 1u));
    RegCloseKey(hk);
    return rc;
}
#endif

HRESULT STDAPICALLTYPE DllRegisterServer(void)
{
#ifdef _WIN32
    char mod_path[MAX_PATH];
    const char *clsid_key = "CLSID\\" NV9X_CLSID_CPL_STR;
    const char *inproc_key = "CLSID\\" NV9X_CLSID_CPL_STR "\\InProcServer32";
    const char *handler_key =
        "Software\\Microsoft\\Windows\\CurrentVersion\\Controls Folder\\Display\\shellex\\PropertySheetHandlers\\NV9XPanels";

    if (GetModuleFileNameA(g_hinst, mod_path, (DWORD)sizeof(mod_path)) == 0u) {
        return NV9X_E_FAIL;
    }
    if (reg_set_default_str(HKEY_CLASSES_ROOT, clsid_key, NULL,
                            "NV9X Graphics Control Panel Extension") != ERROR_SUCCESS) {
        return NV9X_E_FAIL;
    }
    if (reg_set_default_str(HKEY_CLASSES_ROOT, inproc_key, NULL, mod_path) != ERROR_SUCCESS) {
        return NV9X_E_FAIL;
    }
    if (reg_set_default_str(HKEY_CLASSES_ROOT, inproc_key,
                            "ThreadingModel", "Apartment") != ERROR_SUCCESS) {
        return NV9X_E_FAIL;
    }
    if (reg_set_default_str(HKEY_LOCAL_MACHINE, handler_key, NULL,
                            NV9X_CLSID_CPL_STR) != ERROR_SUCCESS) {
        return NV9X_E_FAIL;
    }
#endif
    return NV9X_S_OK;
}

HRESULT STDAPICALLTYPE DllUnregisterServer(void)
{
#ifdef _WIN32
    (void)RegDeleteKeyA(
        HKEY_LOCAL_MACHINE,
        "Software\\Microsoft\\Windows\\CurrentVersion\\Controls Folder\\Display\\shellex\\PropertySheetHandlers\\NV9XPanels");
    (void)RegDeleteKeyA(HKEY_CLASSES_ROOT,
                        "CLSID\\" NV9X_CLSID_CPL_STR "\\InProcServer32");
    (void)RegDeleteKeyA(HKEY_CLASSES_ROOT,
                        "CLSID\\" NV9X_CLSID_CPL_STR);
#endif
    return NV9X_S_OK;
}

void CALLBACK Nv9xOpenControlPanel(HWND hwnd, HINSTANCE hinst, LPSTR cmdline, int show)
{
    (void)hinst;
    (void)show;
    if (CPlApplet(hwnd, CPL_INIT, 0, 0) != 0) {
        if (cmdline != NULL && cmdline[0] != '\0') {
            (void)CPlApplet(hwnd, CPL_STARTWPARMS, 0, (LPARAM)(uintptr_t)cmdline);
        } else {
            (void)CPlApplet(hwnd, CPL_DBLCLK, 0, 0);
        }
        (void)CPlApplet(hwnd, CPL_STOP, 0, 0);
        (void)CPlApplet(hwnd, CPL_EXIT, 0, 0);
    }
}

#ifdef _WIN32
BOOL WINAPI DllMain(HINSTANCE hinst, DWORD reason, LPVOID reserved)
{
    (void)reserved;
    if (reason == DLL_PROCESS_ATTACH) {
        g_hinst = hinst;
        DisableThreadLibraryCalls(hinst);
    }
    return TRUE;
}
#endif
