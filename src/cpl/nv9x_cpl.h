/* SPDX-License-Identifier: MIT */
#ifndef NV9X_CPL_H
#define NV9X_CPL_H

/* -------------------------------------------------------------------------
 * Shared resource IDs (safe for both C compiler and windres .rc compiler)
 * ------------------------------------------------------------------------- */
#define IDI_NV9X_CPL                100
#define IDS_CPL_NAME                101
#define IDS_CPL_INFO                102

#define IDD_PAGE_NV9X               200
#define IDD_PAGE_DIRECT3D           201
#define IDD_PAGE_OPENGL             202
#define IDD_PAGE_3DFX               203
#define IDD_PAGE_POWERVR            204
#define IDD_PAGE_DOS                205
#define IDD_BOOT_LOG                210

/* Common per-tab control IDs */
#define IDC_RESTORE_DEFAULTS        1000
#define IDC_BOOT_LOG_EDIT           1001

/* Tab 0: NV9X (Display) */
#define IDC_NV9X_BANNER             1100
#define IDC_NV9X_GPU_NAME           1101
#define IDC_NV9X_PCI_ID             1102
#define IDC_NV9X_VRAM_INFO          1103
#define IDC_NV9X_GSP_STATUS         1104
#define IDC_NV9X_MODE_INFO          1105
#define IDC_NV9X_SCALE_ALL          1106
#define IDC_NV9X_BRIGHTNESS         1107
#define IDC_NV9X_BRIGHTNESS_VAL     1108
#define IDC_NV9X_CONTRAST           1109
#define IDC_NV9X_CONTRAST_VAL       1110
#define IDC_NV9X_GAMMA              1111
#define IDC_NV9X_GAMMA_VAL          1112
#define IDC_NV9X_RESET_COLOR        1113
#define IDC_NV9X_WARM_DOS           1114
#define IDC_NV9X_SERIAL_LOG         1115
#define IDC_NV9X_BRINGUP_STAGE      1116
#define IDC_NV9X_TRAY_ICON          1117
#define IDC_NV9X_DIB_ENGINE         1118
#define IDC_NV9X_VIEW_LOG           1119

/* Tab 1: Direct3D */
#define IDC_D3D_VSYNC               1200
#define IDC_D3D_MAX_FRAMES          1201
#define IDC_D3D_HW_TNL              1202
#define IDC_D3D_VRAM_CAP            1203
#define IDC_D3D_ANISO               1204
#define IDC_D3D_TRILINEAR           1205
#define IDC_D3D_LOD_BIAS            1206
#define IDC_D3D_LOD_BIAS_VAL        1207
#define IDC_D3D_DXT                 1208
#define IDC_D3D_WBUFFER             1209
#define IDC_D3D_ALT_TEXEL           1210

/* Tab 2: OpenGL */
#define IDC_GL_VSYNC                1300
#define IDC_GL_ANISO                1301
#define IDC_GL_TEX_BPP              1302
#define IDC_GL_DEPTH_PREC           1303
#define IDC_GL_S3TC                 1304
#define IDC_GL_LIMIT_4KB            1305
#define IDC_GL_MAX_VER              1306

/* Tab 3: 3dfx (Glide) */
#define IDC_GLIDE_BOARD             1400
#define IDC_GLIDE_PIXEL_CENTER      1401
#define IDC_GLIDE_STRIP_BIAS        1402
#define IDC_GLIDE_RES               1403
#define IDC_GLIDE_VSYNC             1404
#define IDC_GLIDE_GAMMA             1405
#define IDC_GLIDE_GAMMA_VAL         1406
#define IDC_GLIDE_FILTER            1407
#define IDC_GLIDE_DITHER            1408
#define IDC_GLIDE_LFB_MODE          1409

/* Tab 4: PowerVR (SGL) */
#define IDC_PVR_GOURAUD             1500
#define IDC_PVR_PROFILE             1501
#define IDC_PVR_REGION              1502
#define IDC_PVR_ALPHA_SORT          1503
#define IDC_PVR_SHADOW_VOL          1504
#define IDC_PVR_FILTER              1505
#define IDC_PVR_RES_SCALE           1506
#define IDC_PVR_FOG                 1507
#define IDC_PVR_DITHER              1508
#define IDC_PVR_CAPTURE_KEY         1509

/* Tab 5: DOS */
#define IDC_DOS_SCALING             1600
#define IDC_DOS_FILTER              1601
#define IDC_DOS_RETRACE             1602
#define IDC_DOS_VRAM_MB             1603
#define IDC_DOS_VBE_LFB             1604
#define IDC_DOS_VBE_AF              1605
#define IDC_DOS_FONT                1606

/* Page indices */
#define NV9X_CPL_PAGE_NV9X          0u
#define NV9X_CPL_PAGE_DIRECT3D      1u
#define NV9X_CPL_PAGE_OPENGL        2u
#define NV9X_CPL_PAGE_3DFX          3u
#define NV9X_CPL_PAGE_POWERVR       4u
#define NV9X_CPL_PAGE_DOS           5u
#define NV9X_CPL_PAGE_COUNT         6u

#define NV9X_CPL_NAME               "NV9X Graphics"
#define NV9X_CPL_INFO               "Configure NVIDIA RTX 3080 / RTX 40-Series Display, Direct3D, OpenGL, 3dfx, PowerVR, and DOS settings"
#define NV9X_CPL_INFO_SHORT         "Configure RTX 3080 / RTX 40xx, D3D, GL, 3dfx, PowerVR & DOS"
#define NV9X_CPL_REG_ROOT           "Software\\NV9X"

#ifndef RC_INVOKED

#include <stddef.h>
#include <stdint.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <cpl.h>
#include <commctrl.h>
#include <prsht.h>
#include <shlobj.h>
#define NV9X_CPL_CALLBACK           CALLBACK
#define NV9X_CPL_STDMETHODCALL      STDMETHODCALLTYPE
#else
#define NV9X_CPL_CALLBACK
#define NV9X_CPL_STDMETHODCALL

typedef void    *HWND;
typedef void    *HINSTANCE;
typedef void    *HICON;
typedef char    *LPSTR;
typedef unsigned int UINT;
typedef unsigned long DWORD;
typedef long     LONG;
typedef intptr_t LPARAM;
typedef intptr_t LONG_PTR;
typedef int32_t  HRESULT;
typedef void    *LPVOID;
typedef void    *LPITEMIDLIST;
typedef void    *IDataObject;
typedef void    *HKEY;

#ifndef CALLBACK
#define CALLBACK
#endif
#ifndef STDAPICALLTYPE
#define STDAPICALLTYPE
#endif

typedef struct nv9x_guid {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} NV9X_GUID;

typedef const NV9X_GUID *REFCLSID;
typedef const NV9X_GUID *REFIID;

#define CPL_INIT                    1u
#define CPL_GETCOUNT                2u
#define CPL_INQUIRE                 3u
#define CPL_SELECT                  4u
#define CPL_DBLCLK                  5u
#define CPL_STOP                    6u
#define CPL_EXIT                    7u
#define CPL_NEWINQUIRE              8u
#define CPL_STARTWPARMS             9u

typedef struct tagCPLINFO {
    int      idIcon;
    int      idName;
    int      idInfo;
    LONG_PTR lData;
} CPLINFO;

typedef struct tagNEWCPLINFOA {
    DWORD    dwSize;
    DWORD    dwFlags;
    DWORD    dwHelpContext;
    LONG_PTR lData;
    HICON    hIcon;
    char     szName[32];
    char     szInfo[64];
    char     szHelpFile[128];
} NEWCPLINFOA;

#define NV9X_S_OK                   ((HRESULT)0L)
#define NV9X_S_FALSE                ((HRESULT)1L)
#define NV9X_E_FAIL                 ((HRESULT)0x80004005L)
#define NV9X_E_NOTIMPL              ((HRESULT)0x80004001L)
#define NV9X_E_NOINTERFACE          ((HRESULT)0x80004002L)
#define NV9X_E_POINTER              ((HRESULT)0x80004003L)
#define NV9X_E_OUTOFMEMORY          ((HRESULT)0x8007000EL)
#define NV9X_CLASS_E_NOAGGREGATION  ((HRESULT)0x80040110L)
#define NV9X_CLASS_E_CLASSNOTAVAILABLE ((HRESULT)0x80040111L)

typedef int (NV9X_CPL_CALLBACK *nv9x_add_page_proc_t)(void *hpage, long lparam);

/* Host-side binary-compatible pure-C COM interface layouts. */
typedef struct nv9x_com_class_factory nv9x_com_class_factory_t;
typedef struct nv9x_com_class_factory_vtbl {
    HRESULT (*QueryInterface)(nv9x_com_class_factory_t *self, REFIID riid, LPVOID *ppv);
    unsigned long (*AddRef)(nv9x_com_class_factory_t *self);
    unsigned long (*Release)(nv9x_com_class_factory_t *self);
    HRESULT (*CreateInstance)(nv9x_com_class_factory_t *self, void *outer, REFIID riid, LPVOID *ppv);
    HRESULT (*LockServer)(nv9x_com_class_factory_t *self, int lock);
} nv9x_com_class_factory_vtbl_t;
struct nv9x_com_class_factory {
    const nv9x_com_class_factory_vtbl_t *lpVtbl;
};

typedef struct nv9x_com_shell_ext_init nv9x_com_shell_ext_init_t;
typedef struct nv9x_com_shell_ext_init_vtbl {
    HRESULT (*QueryInterface)(nv9x_com_shell_ext_init_t *self, REFIID riid, LPVOID *ppv);
    unsigned long (*AddRef)(nv9x_com_shell_ext_init_t *self);
    unsigned long (*Release)(nv9x_com_shell_ext_init_t *self);
    HRESULT (*Initialize)(nv9x_com_shell_ext_init_t *self, LPITEMIDLIST pidl, IDataObject *pdtobj, HKEY hkey);
} nv9x_com_shell_ext_init_vtbl_t;
struct nv9x_com_shell_ext_init {
    const nv9x_com_shell_ext_init_vtbl_t *lpVtbl;
};

typedef struct nv9x_com_prop_sheet_ext nv9x_com_prop_sheet_ext_t;
typedef struct nv9x_com_prop_sheet_ext_vtbl {
    HRESULT (*QueryInterface)(nv9x_com_prop_sheet_ext_t *self, REFIID riid, LPVOID *ppv);
    unsigned long (*AddRef)(nv9x_com_prop_sheet_ext_t *self);
    unsigned long (*Release)(nv9x_com_prop_sheet_ext_t *self);
    HRESULT (*AddPages)(nv9x_com_prop_sheet_ext_t *self, nv9x_add_page_proc_t add_fn, long lparam);
    HRESULT (*ReplacePage)(nv9x_com_prop_sheet_ext_t *self, UINT page_id, nv9x_add_page_proc_t replace_fn, long lparam);
} nv9x_com_prop_sheet_ext_vtbl_t;
struct nv9x_com_prop_sheet_ext {
    const nv9x_com_prop_sheet_ext_vtbl_t *lpVtbl;
};

extern const NV9X_GUID NV9X_CLSID_CPL;
extern const NV9X_GUID NV9X_IID_IUnknown;
extern const NV9X_GUID NV9X_IID_IClassFactory;
extern const NV9X_GUID NV9X_IID_IShellExtInit;
extern const NV9X_GUID NV9X_IID_IShellPropSheetExt;

#endif /* _WIN32 */

#ifdef __cplusplus
extern "C" {
#endif

struct nv9x_cpl_sheet;

typedef struct nv9x_cpl_ops {
    int (*reg_read_dword)(void *ctx, const char *section, const char *key, uint32_t *out_val);
    int (*reg_write_dword)(void *ctx, const char *section, const char *key, uint32_t val);
    int (*vxd_open_check)(void *ctx);
    int (*vxd_ioctl)(void *ctx, uint32_t code,
                     const void *in_buf, uint32_t in_len,
                     void *out_buf, uint32_t out_len,
                     uint32_t *bytes_ret);
    int (*write_sglhw_ini)(void *ctx, const char *content, size_t len);
    int (*read_boot_log)(void *ctx, char *buf, size_t cap, size_t *out_len);
    int (*open_property_sheet)(void *ctx, struct nv9x_cpl_sheet *sheet);
} nv9x_cpl_ops_t;

typedef struct nv9x_cpl_page_desc {
    uint32_t               index;
    uint32_t               dlg_id;
    const char            *title;
    const char            *section;
    void                  *hpage;
    struct nv9x_cpl_sheet *sheet;
} nv9x_cpl_page_desc_t;

typedef struct nv9x_cpl_sheet {
    nv9x_config_t         cfg;
    nv9x_caps_t           caps;
    uint32_t              caps_valid;
    uint32_t              vxd_present;
    uint32_t              offline_banner;
    uint32_t              initial_tab;
    uint32_t              pages_added;
    uint32_t              page_count;
    uint32_t              last_config_gen;
    uint32_t              dirty_mask;
    nv9x_gamma_lut_t      last_gamma_lut;
    char                  sglhw_ini_buf[256];
    nv9x_cpl_page_desc_t  pages[NV9X_CPL_PAGE_COUNT];
    const nv9x_cpl_ops_t *ops;
    void                 *ops_ctx;
    int                   refcount;
    uint32_t              holds_module_lock;
} nv9x_cpl_sheet_t;

/* Pure-C shared page & configuration logic (nv9x_cpl_pages.c). */
const char *nv9x_cpl_tab_title(uint32_t tab_index);
const char *nv9x_cpl_tab_section(uint32_t tab_index);
uint32_t    nv9x_cpl_parse_start_tab(const char *parms);

void nv9x_cpl_sheet_init(nv9x_cpl_sheet_t *sheet,
                         const nv9x_cpl_ops_t *ops, void *ops_ctx);
int  nv9x_cpl_build_pages(nv9x_cpl_sheet_t *sheet, uint32_t max_pages);
int  nv9x_cpl_probe_device(nv9x_cpl_sheet_t *sheet);
int  nv9x_cpl_load_config(nv9x_cpl_sheet_t *sheet);
int  nv9x_cpl_save_config(const nv9x_cpl_sheet_t *sheet);
void nv9x_cpl_restore_tab_defaults(nv9x_cpl_sheet_t *sheet, uint32_t tab_index);
void nv9x_cpl_compute_gamma_lut(uint32_t brightness_milli,
                                uint32_t contrast_milli,
                                uint32_t gamma_milli,
                                nv9x_gamma_lut_t *out_lut);
int  nv9x_cpl_apply(nv9x_cpl_sheet_t *sheet);

/* Sheet deduplication tracker (shared across dual HKLM/HKR AddPages calls). */
int  nv9x_cpl_dedup_claim(uintptr_t sheet_key);
void nv9x_cpl_dedup_release(uintptr_t sheet_key);
void nv9x_cpl_reset_sheet_dedup(void);

/* Backend override hook (used by host unit tests; Win32 uses built-in ops). */
void nv9x_cpl_set_ops(const nv9x_cpl_ops_t *ops, void *ops_ctx);
const nv9x_cpl_ops_t *nv9x_cpl_get_ops(void **out_ctx);

/* Public DLL/.CPL entry points (exported undecorated via nv9x_cpl.def). */
LONG CALLBACK CPlApplet(HWND hwndCPl, UINT uMsg, LPARAM lParam1, LPARAM lParam2);
HRESULT STDAPICALLTYPE DllGetClassObject(REFCLSID rclsid, REFIID riid, LPVOID *ppv);
HRESULT STDAPICALLTYPE DllCanUnloadNow(void);
HRESULT STDAPICALLTYPE DllRegisterServer(void);
HRESULT STDAPICALLTYPE DllUnregisterServer(void);
void CALLBACK Nv9xOpenControlPanel(HWND hwnd, HINSTANCE hinst, LPSTR cmdline, int show);

#ifdef __cplusplus
}
#endif

#endif /* RC_INVOKED */

#endif /* NV9X_CPL_H */
