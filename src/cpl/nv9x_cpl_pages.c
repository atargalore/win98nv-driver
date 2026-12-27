/* SPDX-License-Identifier: MIT */
/*
 * Pure-C shared property page builder, configuration schema table, gamma LUT
 * generator, and Apply/Restore logic shared identically by CPlApplet and
 * IShellPropSheetExt::AddPages.
 */

#include "nv9x_cpl.h"

#include <math.h>
#include <string.h>

typedef struct nv9x_cpl_tab_meta {
    uint32_t    index;
    uint32_t    dlg_id;
    const char *title;
    const char *section;
} nv9x_cpl_tab_meta_t;

typedef struct nv9x_cpl_field_meta {
    uint32_t    tab_index;
    const char *section;
    const char *key;
} nv9x_cpl_field_meta_t;

static const nv9x_cpl_tab_meta_t k_cpl_tabs[NV9X_CPL_PAGE_COUNT] = {
    { NV9X_CPL_PAGE_NV9X,     IDD_PAGE_NV9X,     "NV9X",     "Display"  },
    { NV9X_CPL_PAGE_DIRECT3D, IDD_PAGE_DIRECT3D, "Direct3D", "Direct3D" },
    { NV9X_CPL_PAGE_OPENGL,   IDD_PAGE_OPENGL,   "OpenGL",   "OpenGL"   },
    { NV9X_CPL_PAGE_3DFX,     IDD_PAGE_3DFX,     "3dfx",     "Glide"    },
    { NV9X_CPL_PAGE_POWERVR,  IDD_PAGE_POWERVR,  "PowerVR",  "PowerVR"  },
    { NV9X_CPL_PAGE_DOS,      IDD_PAGE_DOS,      "DOS",      "DOS"      }
};

static const nv9x_cpl_field_meta_t k_cpl_fields[] = {
    /* [Display] (9) */
    { NV9X_CPL_PAGE_NV9X, "Display", "ScaleAllModes" },
    { NV9X_CPL_PAGE_NV9X, "Display", "BrightnessMilli" },
    { NV9X_CPL_PAGE_NV9X, "Display", "ContrastMilli" },
    { NV9X_CPL_PAGE_NV9X, "Display", "GammaMilli" },
    { NV9X_CPL_PAGE_NV9X, "Display", "WarmDosUnload" },
    { NV9X_CPL_PAGE_NV9X, "Display", "SerialLog" },
    { NV9X_CPL_PAGE_NV9X, "Display", "BringupStage" },
    { NV9X_CPL_PAGE_NV9X, "Display", "EnableTrayIcon" },
    { NV9X_CPL_PAGE_NV9X, "Display", "DibEngine" },

    /* [Direct3D] (10) */
    { NV9X_CPL_PAGE_DIRECT3D, "Direct3D", "VSyncMode" },
    { NV9X_CPL_PAGE_DIRECT3D, "Direct3D", "MaxPendingFrames" },
    { NV9X_CPL_PAGE_DIRECT3D, "Direct3D", "EnableHwTnL" },
    { NV9X_CPL_PAGE_DIRECT3D, "Direct3D", "ReportedVramMB" },
    { NV9X_CPL_PAGE_DIRECT3D, "Direct3D", "Anisotropy" },
    { NV9X_CPL_PAGE_DIRECT3D, "Direct3D", "Trilinear" },
    { NV9X_CPL_PAGE_DIRECT3D, "Direct3D", "LodBiasQuarterSteps" },
    { NV9X_CPL_PAGE_DIRECT3D, "Direct3D", "EnableDxt" },
    { NV9X_CPL_PAGE_DIRECT3D, "Direct3D", "EnableWBuffer" },
    { NV9X_CPL_PAGE_DIRECT3D, "Direct3D", "AltTexelCenter" },

    /* [OpenGL] (7) */
    { NV9X_CPL_PAGE_OPENGL, "OpenGL", "VSyncMode" },
    { NV9X_CPL_PAGE_OPENGL, "OpenGL", "Anisotropy" },
    { NV9X_CPL_PAGE_OPENGL, "OpenGL", "TextureBitDepth" },
    { NV9X_CPL_PAGE_OPENGL, "OpenGL", "DepthPrecision" },
    { NV9X_CPL_PAGE_OPENGL, "OpenGL", "EnableS3tc" },
    { NV9X_CPL_PAGE_OPENGL, "OpenGL", "LimitExtensions4KB" },
    { NV9X_CPL_PAGE_OPENGL, "OpenGL", "MaxGlVersion" },

    /* [Glide] (9) */
    { NV9X_CPL_PAGE_3DFX, "Glide", "BoardType" },
    { NV9X_CPL_PAGE_3DFX, "Glide", "Voodoo2PixelCenterFix" },
    { NV9X_CPL_PAGE_3DFX, "Glide", "StripSnapBias" },
    { NV9X_CPL_PAGE_3DFX, "Glide", "InternalRes" },
    { NV9X_CPL_PAGE_3DFX, "Glide", "VSyncMode" },
    { NV9X_CPL_PAGE_3DFX, "Glide", "GammaMilli" },
    { NV9X_CPL_PAGE_3DFX, "Glide", "TexFilter" },
    { NV9X_CPL_PAGE_3DFX, "Glide", "EnableDither" },
    { NV9X_CPL_PAGE_3DFX, "Glide", "LfbMode" },

    /* [PowerVR] (11) */
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "FullRGBGouraud" },
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "HwProfile" },
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "SW_XRegionSize" },
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "SW_YRegionSize" },
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "AlphaSort" },
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "EnableShadowVolumes" },
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "TexFilter" },
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "ResScale" },
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "EnableFog" },
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "EnableDither" },
    { NV9X_CPL_PAGE_POWERVR, "PowerVR", "EnableCaptureHotkey" },

    /* [DOS] (7) */
    { NV9X_CPL_PAGE_DOS, "DOS", "DosScaling" },
    { NV9X_CPL_PAGE_DOS, "DOS", "DosFilter" },
    { NV9X_CPL_PAGE_DOS, "DOS", "VgaRetraceMode" },
    { NV9X_CPL_PAGE_DOS, "DOS", "VbeVramMB" },
    { NV9X_CPL_PAGE_DOS, "DOS", "EnableVbeLfb" },
    { NV9X_CPL_PAGE_DOS, "DOS", "EnableVbeAf" },
    { NV9X_CPL_PAGE_DOS, "DOS", "TextFont" }
};

#define NV9X_CPL_FIELD_COUNT (sizeof(k_cpl_fields) / sizeof(k_cpl_fields[0]))

#define NV9X_DEDUP_SLOTS 16u
static uintptr_t g_dedup_keys[NV9X_DEDUP_SLOTS];
static uint8_t   g_dedup_used[NV9X_DEDUP_SLOTS];

static char ascii_lower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int str_eq_ci(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return 0;
    }
    while (*a != '\0' && *b != '\0') {
        if (ascii_lower(*a) != ascii_lower(*b)) {
            return 0;
        }
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

const char *nv9x_cpl_tab_title(uint32_t tab_index)
{
    if (tab_index >= NV9X_CPL_PAGE_COUNT) {
        return NULL;
    }
    return k_cpl_tabs[tab_index].title;
}

const char *nv9x_cpl_tab_section(uint32_t tab_index)
{
    if (tab_index >= NV9X_CPL_PAGE_COUNT) {
        return NULL;
    }
    return k_cpl_tabs[tab_index].section;
}

uint32_t nv9x_cpl_parse_start_tab(const char *parms)
{
    char token[32];
    size_t len = 0u;
    size_t i;
    int all_digits = 1;
    uint32_t num = 0u;

    if (parms == NULL) {
        return NV9X_CPL_PAGE_NV9X;
    }

    while (*parms == ' ' || *parms == '\t' || *parms == ',' || *parms == '"') {
        ++parms;
    }
    while (*parms != '\0' && *parms != ' ' && *parms != '\t' &&
           *parms != ',' && *parms != '"' && len + 1u < sizeof(token)) {
        token[len++] = *parms++;
    }
    token[len] = '\0';

    if (len == 0u) {
        return NV9X_CPL_PAGE_NV9X;
    }

    for (i = 0u; i < len; ++i) {
        if (token[i] < '0' || token[i] > '9') {
            all_digits = 0;
            break;
        }
        if (num < 1000u) {
            num = num * 10u + (uint32_t)(token[i] - '0');
        }
    }
    if (all_digits) {
        return (num < NV9X_CPL_PAGE_COUNT) ? num : NV9X_CPL_PAGE_NV9X;
    }

    if (str_eq_ci(token, "NV9X") || str_eq_ci(token, "Display")) {
        return NV9X_CPL_PAGE_NV9X;
    }
    if (str_eq_ci(token, "Direct3D") || str_eq_ci(token, "D3D")) {
        return NV9X_CPL_PAGE_DIRECT3D;
    }
    if (str_eq_ci(token, "OpenGL") || str_eq_ci(token, "GL")) {
        return NV9X_CPL_PAGE_OPENGL;
    }
    if (str_eq_ci(token, "3dfx") || str_eq_ci(token, "Glide")) {
        return NV9X_CPL_PAGE_3DFX;
    }
    if (str_eq_ci(token, "PowerVR") || str_eq_ci(token, "PVR") ||
        str_eq_ci(token, "SGL")) {
        return NV9X_CPL_PAGE_POWERVR;
    }
    if (str_eq_ci(token, "DOS") || str_eq_ci(token, "VBE")) {
        return NV9X_CPL_PAGE_DOS;
    }
    return NV9X_CPL_PAGE_NV9X;
}

void nv9x_cpl_sheet_init(nv9x_cpl_sheet_t *sheet,
                         const nv9x_cpl_ops_t *ops, void *ops_ctx)
{
    if (sheet == NULL) {
        return;
    }
    memset(sheet, 0, sizeof(*sheet));
    nv9x_config_init_defaults(&sheet->cfg);
    sheet->ops = ops;
    sheet->ops_ctx = ops_ctx;
    (void)nv9x_config_format_sglhw_ini(&sheet->cfg, sheet->sglhw_ini_buf,
                                       sizeof(sheet->sglhw_ini_buf));
}

int nv9x_cpl_build_pages(nv9x_cpl_sheet_t *sheet, uint32_t max_pages)
{
    uint32_t count = NV9X_CPL_PAGE_COUNT;
    uint32_t i;

    if (sheet == NULL) {
        return -1;
    }
    if (max_pages < count) {
        count = max_pages;
    }
    for (i = 0u; i < count; ++i) {
        sheet->pages[i].index = k_cpl_tabs[i].index;
        sheet->pages[i].dlg_id = k_cpl_tabs[i].dlg_id;
        sheet->pages[i].title = k_cpl_tabs[i].title;
        sheet->pages[i].section = k_cpl_tabs[i].section;
        sheet->pages[i].hpage = &sheet->pages[i];
        sheet->pages[i].sheet = sheet;
    }
    sheet->page_count = count;
    return (int)count;
}

int nv9x_cpl_probe_device(nv9x_cpl_sheet_t *sheet)
{
    uint32_t bytes_ret = 0u;

    if (sheet == NULL) {
        return 0;
    }
    sheet->vxd_present = 0u;
    sheet->caps_valid = 0u;
    sheet->offline_banner = 1u;

    if (sheet->ops == NULL || sheet->ops->vxd_open_check == NULL) {
        return 0;
    }
    if (sheet->ops->vxd_open_check(sheet->ops_ctx) == 0) {
        return 0;
    }

    sheet->vxd_present = 1u;
    sheet->offline_banner = 0u;

    if (sheet->ops->vxd_ioctl != NULL) {
        nv9x_caps_t caps;
        memset(&caps, 0, sizeof(caps));
        if (sheet->ops->vxd_ioctl(sheet->ops_ctx, NV9X_IOCTL_GET_CAPS,
                                  NULL, 0u,
                                  &caps, (uint32_t)sizeof(caps),
                                  &bytes_ret) == 0 &&
            bytes_ret >= (uint32_t)sizeof(caps) &&
            caps.abi_magic == NV9X_ABI_MAGIC) {
            sheet->caps = caps;
            sheet->caps_valid = 1u;
            sheet->last_config_gen = caps.config_gen;
        }
    }
    return 1;
}

int nv9x_cpl_load_config(nv9x_cpl_sheet_t *sheet)
{
    size_t i;
    int have_rx = 0;

    if (sheet == NULL) {
        return -1;
    }
    nv9x_config_init_defaults(&sheet->cfg);

    if (sheet->ops != NULL && sheet->ops->reg_read_dword != NULL) {
        for (i = 0u; i < NV9X_CPL_FIELD_COUNT; ++i) {
            uint32_t val = 0u;
            if (sheet->ops->reg_read_dword(sheet->ops_ctx,
                                           k_cpl_fields[i].section,
                                           k_cpl_fields[i].key,
                                           &val) == 0) {
                (void)nv9x_config_set_kv(&sheet->cfg,
                                         k_cpl_fields[i].section,
                                         k_cpl_fields[i].key,
                                         val);
                if (str_eq_ci(k_cpl_fields[i].section, "PowerVR") &&
                    str_eq_ci(k_cpl_fields[i].key, "SW_XRegionSize")) {
                    have_rx = 1;
                }
            }
        }
        if (!have_rx) {
            uint32_t reg_sz = 0u;
            if (sheet->ops->reg_read_dword(sheet->ops_ctx, "PowerVR",
                                           "RegionSize", &reg_sz) == 0) {
                (void)nv9x_config_set_kv(&sheet->cfg, "PowerVR",
                                         "RegionSize", reg_sz);
            }
        }
    }

    (void)nv9x_config_format_sglhw_ini(&sheet->cfg, sheet->sglhw_ini_buf,
                                       sizeof(sheet->sglhw_ini_buf));
    return 0;
}

int nv9x_cpl_save_config(const nv9x_cpl_sheet_t *sheet)
{
    size_t i;

    if (sheet == NULL) {
        return -1;
    }
    if (sheet->ops == NULL || sheet->ops->reg_write_dword == NULL) {
        return 0;
    }

    /* Write legacy RegionSize first so SW_XRegionSize/SW_YRegionSize override it
     * during sequential registry replay (preserving asymmetric 64x32 tiles). */
    if (sheet->ops->reg_write_dword(sheet->ops_ctx, "PowerVR",
                                    "RegionSize",
                                    sheet->cfg.pvr_region_size) != 0) {
        return -1;
    }

    for (i = 0u; i < NV9X_CPL_FIELD_COUNT; ++i) {
        uint32_t val = 0u;
        if (nv9x_config_get_kv(&sheet->cfg,
                               k_cpl_fields[i].section,
                               k_cpl_fields[i].key,
                               &val) == 0) {
            if (sheet->ops->reg_write_dword(sheet->ops_ctx,
                                            k_cpl_fields[i].section,
                                            k_cpl_fields[i].key,
                                            val) != 0) {
                return -1;
            }
        }
    }
    return 0;
}

void nv9x_cpl_restore_tab_defaults(nv9x_cpl_sheet_t *sheet, uint32_t tab_index)
{
    nv9x_config_t def;
    size_t i;

    if (sheet == NULL || tab_index >= NV9X_CPL_PAGE_COUNT) {
        return;
    }
    nv9x_config_init_defaults(&def);

    for (i = 0u; i < NV9X_CPL_FIELD_COUNT; ++i) {
        if (k_cpl_fields[i].tab_index == tab_index) {
            uint32_t val = 0u;
            if (nv9x_config_get_kv(&def,
                                   k_cpl_fields[i].section,
                                   k_cpl_fields[i].key,
                                   &val) == 0) {
                (void)nv9x_config_set_kv(&sheet->cfg,
                                         k_cpl_fields[i].section,
                                         k_cpl_fields[i].key,
                                         val);
            }
        }
    }

    if (tab_index == NV9X_CPL_PAGE_POWERVR) {
        (void)nv9x_config_format_sglhw_ini(&sheet->cfg, sheet->sglhw_ini_buf,
                                           sizeof(sheet->sglhw_ini_buf));
    }
    sheet->dirty_mask |= (1u << tab_index);
}

void nv9x_cpl_compute_gamma_lut(uint32_t brightness_milli,
                                uint32_t contrast_milli,
                                uint32_t gamma_milli,
                                nv9x_gamma_lut_t *out_lut)
{
    double b;
    double c;
    double inv_g;
    uint32_t i;

    if (out_lut == NULL) {
        return;
    }
    if (brightness_milli < 500u) {
        brightness_milli = 500u;
    } else if (brightness_milli > 1500u) {
        brightness_milli = 1500u;
    }
    if (contrast_milli < 500u) {
        contrast_milli = 500u;
    } else if (contrast_milli > 1500u) {
        contrast_milli = 1500u;
    }
    if (gamma_milli < 500u) {
        gamma_milli = 500u;
    } else if (gamma_milli > 2500u) {
        gamma_milli = 2500u;
    }

    b = ((double)brightness_milli - 1000.0) / 1000.0;
    c = (double)contrast_milli / 1000.0;
    inv_g = 1000.0 / (double)gamma_milli;

    for (i = 0u; i < NV9X_GAMMA_ENTRIES; ++i) {
        double x = (double)i / 255.0;
        double y = (x <= 0.0) ? 0.0 : pow(x, inv_g);
        uint16_t v;

        y = (y - 0.5) * c + 0.5 + b;
        if (y < 0.0) {
            y = 0.0;
        } else if (y > 1.0) {
            y = 1.0;
        }
        v = (uint16_t)(y * 65535.0 + 0.5);
        out_lut->red[i] = v;
        out_lut->green[i] = v;
        out_lut->blue[i] = v;
    }
}

int nv9x_cpl_apply(nv9x_cpl_sheet_t *sheet)
{
    size_t ini_len;
    uint32_t new_gen = 0u;
    uint32_t bytes_ret = 0u;

    if (sheet == NULL) {
        return -1;
    }

    /* 1. Persist all HKLM\Software\NV9X\* settings. */
    if (nv9x_cpl_save_config(sheet) != 0) {
        return -1;
    }

    /* 2. Regenerate and write C:\WINDOWS\SGLHW.INI for PowerVR games. */
    ini_len = nv9x_config_format_sglhw_ini(&sheet->cfg, sheet->sglhw_ini_buf,
                                           sizeof(sheet->sglhw_ini_buf));
    if (sheet->ops != NULL && sheet->ops->write_sglhw_ini != NULL) {
        if (sheet->ops->write_sglhw_ini(sheet->ops_ctx,
                                        sheet->sglhw_ini_buf, ini_len) != 0) {
            return -1;
        }
    }

    /* 3. Compute hardware gamma LUT (always cached for inspection). */
    nv9x_cpl_compute_gamma_lut(sheet->cfg.brightness_milli,
                               sheet->cfg.contrast_milli,
                               sheet->cfg.gamma_milli,
                               &sheet->last_gamma_lut);

    /* 4. Check live VxD presence; allow offline registry/INI saves cleanly. */
    if (nv9x_cpl_probe_device(sheet) == 0) {
        sheet->dirty_mask = 0u;
        return 0;
    }

    /* 5. Push live gamma LUT and reload config generation counter. */
    if (sheet->ops != NULL && sheet->ops->vxd_ioctl != NULL) {
        if (sheet->ops->vxd_ioctl(sheet->ops_ctx, NV9X_IOCTL_SET_GAMMA_LUT,
                                  &sheet->last_gamma_lut,
                                  (uint32_t)sizeof(sheet->last_gamma_lut),
                                  NULL, 0u, &bytes_ret) != 0) {
            return -1;
        }
        bytes_ret = 0u;
        if (sheet->ops->vxd_ioctl(sheet->ops_ctx, NV9X_IOCTL_RELOAD_CONFIG,
                                  NULL, 0u,
                                  &new_gen, (uint32_t)sizeof(new_gen),
                                  &bytes_ret) != 0) {
            return -1;
        }
        if (bytes_ret >= (uint32_t)sizeof(uint32_t)) {
            sheet->last_config_gen = new_gen;
        }
    }

    sheet->dirty_mask = 0u;
    return 0;
}

int nv9x_cpl_dedup_claim(uintptr_t sheet_key)
{
    size_t i;
    size_t free_slot = NV9X_DEDUP_SLOTS;

    if (sheet_key == 0u) {
        return 1;
    }
    for (i = 0u; i < NV9X_DEDUP_SLOTS; ++i) {
        if (g_dedup_used[i] && g_dedup_keys[i] == sheet_key) {
            return 0;
        }
        if (!g_dedup_used[i] && free_slot == NV9X_DEDUP_SLOTS) {
            free_slot = i;
        }
    }
    if (free_slot < NV9X_DEDUP_SLOTS) {
        g_dedup_keys[free_slot] = sheet_key;
        g_dedup_used[free_slot] = 1u;
    }
    return 1;
}

void nv9x_cpl_dedup_release(uintptr_t sheet_key)
{
    size_t i;

    if (sheet_key == 0u) {
        return;
    }
    for (i = 0u; i < NV9X_DEDUP_SLOTS; ++i) {
        if (g_dedup_used[i] && g_dedup_keys[i] == sheet_key) {
            g_dedup_used[i] = 0u;
            g_dedup_keys[i] = 0u;
            return;
        }
    }
}

void nv9x_cpl_reset_sheet_dedup(void)
{
    memset(g_dedup_keys, 0, sizeof(g_dedup_keys));
    memset(g_dedup_used, 0, sizeof(g_dedup_used));
}
