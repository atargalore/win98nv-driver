/* SPDX-License-Identifier: MIT */
/*
 * PCI device matrix and unified Ring-0-safe configuration implementation.
 * Zero floating-point operations and zero stdio dependencies so nv9x.vxd
 * links cleanly with small stack frames and no x87 state.
 */

#include "nv9x_config.h"
#include "nv9x_pci_ids.h"

#define NV9X_GA10X_ENTRY(dev_id, fam, name) \
    { \
        NV9X_PCI_VENDOR_NVIDIA, (dev_id), NV9X_SM_ARCH_GA10X, 0u, 0u, \
        NV9X_CLS_3D_AMPERE_B, NV9X_CLS_COMPUTE_AMPERE_B, \
        NV9X_CLS_DISP_GA102, NV9X_CLS_DISP_CORE_GA102, \
        NV9X_CLS_CE, NV9X_CLS_2D, NV9X_CLS_I2M, \
        NV9X_CLS_GPFIFO, NV9X_CLS_USERMODE, \
        NV9X_CLS_DISP_CAPS, NV9X_CLS_DISP_CURSOR, \
        NV9X_CLS_DISP_WIN_IMM, NV9X_CLS_DISP_WIN, \
        "ga1xx_gpu", (fam), (name) \
    }

#define NV9X_AD10X_ENTRY(dev_id, fam, name) \
    { \
        NV9X_PCI_VENDOR_NVIDIA, (dev_id), NV9X_SM_ARCH_AD10X, 1u, 0u, \
        NV9X_CLS_3D_ADA_A, NV9X_CLS_COMPUTE_ADA_A, \
        NV9X_CLS_DISP_AD102, NV9X_CLS_DISP_CORE_AD102, \
        NV9X_CLS_CE, NV9X_CLS_2D, NV9X_CLS_I2M, \
        NV9X_CLS_GPFIFO, NV9X_CLS_USERMODE, \
        NV9X_CLS_DISP_CAPS, NV9X_CLS_DISP_CURSOR, \
        NV9X_CLS_DISP_WIN_IMM, NV9X_CLS_DISP_WIN, \
        "ad10x_gpu", (fam), (name) \
    }

const nv9x_gpu_desc_t nv9x_pci_table[] = {
    /* Ampere GA102 Desktop (8 IDs) */
    NV9X_GA10X_ENTRY(0x2203u, "GA102", "NVIDIA GeForce RTX 3090 Ti"),
    NV9X_GA10X_ENTRY(0x2204u, "GA102", "NVIDIA GeForce RTX 3090"),
    NV9X_GA10X_ENTRY(0x2205u, "GA102", "NVIDIA GeForce RTX 3080 Ti 20GB"),
    NV9X_GA10X_ENTRY(0x2206u, "GA102", "NVIDIA GeForce RTX 3080 10GB"),
    NV9X_GA10X_ENTRY(0x2207u, "GA102", "NVIDIA GeForce RTX 3070 Ti (GA102)"),
    NV9X_GA10X_ENTRY(0x2208u, "GA102", "NVIDIA GeForce RTX 3080 Ti"),
    NV9X_GA10X_ENTRY(0x220Au, "GA102", "NVIDIA GeForce RTX 3080 12GB"),
    NV9X_GA10X_ENTRY(0x2216u, "GA102", "NVIDIA GeForce RTX 3080 LHR"),

    /* Ampere GA103 / GA103M (3 IDs: 1 desktop + 2 laptop) */
    NV9X_GA10X_ENTRY(0x2414u, "GA103", "NVIDIA GeForce RTX 3060 Ti (GA103)"),
    NV9X_GA10X_ENTRY(0x2420u, "GA103M", "NVIDIA GeForce RTX 3080 Ti Laptop GPU"),
    NV9X_GA10X_ENTRY(0x2460u, "GA103M", "NVIDIA GeForce RTX 3080 Ti Laptop GPU (Max-Q)"),

    /* Ampere GA104 / GA104M (18 IDs: 12 desktop + 6 laptop) */
    NV9X_GA10X_ENTRY(0x2482u, "GA104", "NVIDIA GeForce RTX 3070 Ti"),
    NV9X_GA10X_ENTRY(0x2484u, "GA104", "NVIDIA GeForce RTX 3070"),
    NV9X_GA10X_ENTRY(0x2486u, "GA104", "NVIDIA GeForce RTX 3060 Ti"),
    NV9X_GA10X_ENTRY(0x2487u, "GA104", "NVIDIA GeForce RTX 3060 (GA104)"),
    NV9X_GA10X_ENTRY(0x2488u, "GA104", "NVIDIA GeForce RTX 3070 LHR"),
    NV9X_GA10X_ENTRY(0x2489u, "GA104", "NVIDIA GeForce RTX 3060 Ti LHR"),
    NV9X_GA10X_ENTRY(0x248Cu, "GA104", "NVIDIA GeForce RTX 3070 Ti (248C)"),
    NV9X_GA10X_ENTRY(0x248Du, "GA104", "NVIDIA GeForce RTX 3070 (248D)"),
    NV9X_GA10X_ENTRY(0x248Eu, "GA104", "NVIDIA GeForce RTX 3060 Ti (248E)"),
    NV9X_GA10X_ENTRY(0x24C7u, "GA104", "NVIDIA GeForce RTX 3060 8GB (GA104)"),
    NV9X_GA10X_ENTRY(0x24C8u, "GA104", "NVIDIA GeForce RTX 3070 GDDR6X"),
    NV9X_GA10X_ENTRY(0x24C9u, "GA104", "NVIDIA GeForce RTX 3060 Ti GDDR6X"),
    NV9X_GA10X_ENTRY(0x249Cu, "GA104M", "NVIDIA GeForce RTX 3080 Laptop GPU"),
    NV9X_GA10X_ENTRY(0x249Du, "GA104M", "NVIDIA GeForce RTX 3070 Laptop GPU"),
    NV9X_GA10X_ENTRY(0x24A0u, "GA104M", "NVIDIA GeForce RTX 3070 Ti Laptop GPU"),
    NV9X_GA10X_ENTRY(0x24DCu, "GA104M", "NVIDIA GeForce RTX 3080 Laptop GPU (Max-Q)"),
    NV9X_GA10X_ENTRY(0x24DDu, "GA104M", "NVIDIA GeForce RTX 3070 Laptop GPU (Max-Q)"),
    NV9X_GA10X_ENTRY(0x24E0u, "GA104M", "NVIDIA GeForce RTX 3070 Ti Laptop GPU (Max-Q)"),

    /* Ampere GA106 / GA106M (13 IDs: 7 desktop + 6 laptop) */
    NV9X_GA10X_ENTRY(0x2501u, "GA106", "NVIDIA GeForce RTX 3060 (2501)"),
    NV9X_GA10X_ENTRY(0x2503u, "GA106", "NVIDIA GeForce RTX 3060"),
    NV9X_GA10X_ENTRY(0x2504u, "GA106", "NVIDIA GeForce RTX 3060 LHR"),
    NV9X_GA10X_ENTRY(0x2507u, "GA106", "NVIDIA GeForce RTX 3050 (GA106)"),
    NV9X_GA10X_ENTRY(0x2508u, "GA106", "NVIDIA GeForce RTX 3050 OEM (GA106)"),
    NV9X_GA10X_ENTRY(0x2509u, "GA106", "NVIDIA GeForce RTX 3060 12GB Rev. 2"),
    NV9X_GA10X_ENTRY(0x2544u, "GA106", "NVIDIA GeForce RTX 3060 (2544)"),
    NV9X_GA10X_ENTRY(0x2520u, "GA106M", "NVIDIA GeForce RTX 3060 Laptop GPU"),
    NV9X_GA10X_ENTRY(0x2521u, "GA106M", "NVIDIA GeForce RTX 3060 Laptop GPU (2521)"),
    NV9X_GA10X_ENTRY(0x2523u, "GA106M", "NVIDIA GeForce RTX 3050 Ti Laptop GPU (GA106M)"),
    NV9X_GA10X_ENTRY(0x2560u, "GA106M", "NVIDIA GeForce RTX 3060 Laptop GPU (Max-Q)"),
    NV9X_GA10X_ENTRY(0x2561u, "GA106M", "NVIDIA GeForce RTX 3060 Laptop GPU (Max-Q 2561)"),
    NV9X_GA10X_ENTRY(0x2563u, "GA106M", "NVIDIA GeForce RTX 3050 Ti Laptop GPU (GA106M Max-Q)"),

    /* Ampere GA107 / GA107M / GA107BM (12 IDs: 3 desktop + 9 laptop) */
    NV9X_GA10X_ENTRY(0x2582u, "GA107", "NVIDIA GeForce RTX 3050 8GB"),
    NV9X_GA10X_ENTRY(0x2583u, "GA107", "NVIDIA GeForce RTX 3050 4GB"),
    NV9X_GA10X_ENTRY(0x2584u, "GA107", "NVIDIA GeForce RTX 3050 6GB"),
    NV9X_GA10X_ENTRY(0x25A0u, "GA107M", "NVIDIA GeForce RTX 3050 Ti Laptop GPU"),
    NV9X_GA10X_ENTRY(0x25A2u, "GA107M", "NVIDIA GeForce RTX 3050 Laptop GPU"),
    NV9X_GA10X_ENTRY(0x25A5u, "GA107M", "NVIDIA GeForce RTX 3050 Laptop GPU (25A5)"),
    NV9X_GA10X_ENTRY(0x25ABu, "GA107M", "NVIDIA GeForce RTX 3050 4GB Laptop GPU"),
    NV9X_GA10X_ENTRY(0x25ACu, "GA107BM", "NVIDIA GeForce RTX 3050 6GB Laptop GPU"),
    NV9X_GA10X_ENTRY(0x25E0u, "GA107BM", "NVIDIA GeForce RTX 3050 Ti Laptop GPU (Max-Q)"),
    NV9X_GA10X_ENTRY(0x25E2u, "GA107BM", "NVIDIA GeForce RTX 3050 Laptop GPU (Max-Q)"),
    NV9X_GA10X_ENTRY(0x25E5u, "GA107BM", "NVIDIA GeForce RTX 3050 Laptop GPU (Max-Q 25E5)"),
    NV9X_GA10X_ENTRY(0x25ECu, "GA107BM", "NVIDIA GeForce RTX 3050 6GB Laptop GPU (Max-Q)"),

    /* Ada Lovelace AD102 Desktop (5 IDs) */
    NV9X_AD10X_ENTRY(0x2682u, "AD102", "NVIDIA GeForce RTX 4090 Ti"),
    NV9X_AD10X_ENTRY(0x2684u, "AD102", "NVIDIA GeForce RTX 4090"),
    NV9X_AD10X_ENTRY(0x2685u, "AD102", "NVIDIA GeForce RTX 4090 D"),
    NV9X_AD10X_ENTRY(0x2687u, "AD102", "NVIDIA GeForce RTX 4080 (AD102)"),
    NV9X_AD10X_ENTRY(0x2689u, "AD102", "NVIDIA GeForce RTX 4070 Ti SUPER (AD102)"),

    /* Ada Lovelace AD103 / AD103M (7 IDs: 5 desktop + 2 laptop) */
    NV9X_AD10X_ENTRY(0x2702u, "AD103", "NVIDIA GeForce RTX 4080 SUPER"),
    NV9X_AD10X_ENTRY(0x2703u, "AD103", "NVIDIA GeForce RTX 4080 SUPER (2703)"),
    NV9X_AD10X_ENTRY(0x2704u, "AD103", "NVIDIA GeForce RTX 4080"),
    NV9X_AD10X_ENTRY(0x2705u, "AD103", "NVIDIA GeForce RTX 4070 Ti SUPER"),
    NV9X_AD10X_ENTRY(0x2709u, "AD103", "NVIDIA GeForce RTX 4070 (AD103)"),
    NV9X_AD10X_ENTRY(0x2717u, "AD103M", "NVIDIA GeForce RTX 4090 Laptop GPU"),
    NV9X_AD10X_ENTRY(0x2757u, "AD103M", "NVIDIA GeForce RTX 4090 Laptop GPU (Max-Q)"),

    /* Ada Lovelace AD104 / AD104M (6 IDs: 4 desktop + 2 laptop) */
    NV9X_AD10X_ENTRY(0x2782u, "AD104", "NVIDIA GeForce RTX 4070 Ti"),
    NV9X_AD10X_ENTRY(0x2783u, "AD104", "NVIDIA GeForce RTX 4070 SUPER"),
    NV9X_AD10X_ENTRY(0x2786u, "AD104", "NVIDIA GeForce RTX 4070"),
    NV9X_AD10X_ENTRY(0x2788u, "AD104", "NVIDIA GeForce RTX 4060 Ti (AD104)"),
    NV9X_AD10X_ENTRY(0x27A0u, "AD104M", "NVIDIA GeForce RTX 4080 Laptop GPU"),
    NV9X_AD10X_ENTRY(0x27E0u, "AD104M", "NVIDIA GeForce RTX 4080 Laptop GPU (Max-Q)"),

    /* Ada Lovelace AD106 / AD106M (6 IDs: 3 desktop + 3 laptop) */
    NV9X_AD10X_ENTRY(0x2803u, "AD106", "NVIDIA GeForce RTX 4060 Ti 8GB"),
    NV9X_AD10X_ENTRY(0x2805u, "AD106", "NVIDIA GeForce RTX 4060 Ti 16GB"),
    NV9X_AD10X_ENTRY(0x2808u, "AD106", "NVIDIA GeForce RTX 4060 (AD106)"),
    NV9X_AD10X_ENTRY(0x2820u, "AD106M", "NVIDIA GeForce RTX 4070 Laptop GPU"),
    NV9X_AD10X_ENTRY(0x2822u, "AD106M", "NVIDIA GeForce RTX 3050 A Laptop GPU (AD106M)"),
    NV9X_AD10X_ENTRY(0x2860u, "AD106M", "NVIDIA GeForce RTX 4070 Laptop GPU (Max-Q)"),

    /* Ada Lovelace AD107 / AD107M (7 IDs: 1 desktop + 6 laptop) */
    NV9X_AD10X_ENTRY(0x2882u, "AD107", "NVIDIA GeForce RTX 4060"),
    NV9X_AD10X_ENTRY(0x28A0u, "AD107M", "NVIDIA GeForce RTX 4060 Laptop GPU"),
    NV9X_AD10X_ENTRY(0x28A1u, "AD107M", "NVIDIA GeForce RTX 4050 Laptop GPU"),
    NV9X_AD10X_ENTRY(0x28A3u, "AD107M", "NVIDIA GeForce RTX 3050 A Laptop GPU (AD107M)"),
    NV9X_AD10X_ENTRY(0x28E0u, "AD107M", "NVIDIA GeForce RTX 4060 Laptop GPU (Max-Q)"),
    NV9X_AD10X_ENTRY(0x28E1u, "AD107M", "NVIDIA GeForce RTX 4050 Laptop GPU (Max-Q)"),
    NV9X_AD10X_ENTRY(0x28E3u, "AD107M", "NVIDIA GeForce RTX 3050 A Laptop GPU (AD107M Max-Q)")
};

const size_t nv9x_pci_table_count =
    sizeof(nv9x_pci_table) / sizeof(nv9x_pci_table[0]);

const nv9x_gpu_desc_t *nv9x_lookup_pci_id(uint16_t vendor, uint16_t device)
{
    size_t i;

    if (vendor != NV9X_PCI_VENDOR_NVIDIA) {
        return NULL;
    }
    for (i = 0u; i < nv9x_pci_table_count; ++i) {
        if (nv9x_pci_table[i].vendor_id == vendor &&
            nv9x_pci_table[i].device_id == device) {
            return &nv9x_pci_table[i];
        }
    }
    return NULL;
}

static uint32_t nv9x_clamp_u32(uint32_t v, uint32_t lo, uint32_t hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static int32_t nv9x_clamp_i32(int32_t v, int32_t lo, int32_t hi)
{
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

static uint32_t nv9x_clamp_region_size(uint32_t v)
{
    return (v < 48u) ? 32u : 64u;
}

static char nv9x_ascii_lower(char c)
{
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static int nv9x_str_eq_ci(const char *a, const char *b)
{
    if (a == NULL || b == NULL) {
        return 0;
    }
    while (*a != '\0' && *b != '\0') {
        if (nv9x_ascii_lower(*a) != nv9x_ascii_lower(*b)) {
            return 0;
        }
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0') ? 1 : 0;
}

static void nv9x_buf_put_char(char *buf, size_t cap, size_t *pos, char ch)
{
    if (buf != NULL && cap > 0u && *pos + 1u < cap) {
        buf[*pos] = ch;
    }
    ++(*pos);
}

static void nv9x_buf_put_str(char *buf, size_t cap, size_t *pos, const char *s)
{
    while (*s != '\0') {
        nv9x_buf_put_char(buf, cap, pos, *s);
        ++s;
    }
}

static void nv9x_buf_put_u32(char *buf, size_t cap, size_t *pos, uint32_t val)
{
    char digits[10];
    size_t n = 0u;

    if (val == 0u) {
        nv9x_buf_put_char(buf, cap, pos, '0');
        return;
    }
    while (val > 0u && n < sizeof(digits)) {
        digits[n++] = (char)('0' + (val % 10u));
        val /= 10u;
    }
    while (n > 0u) {
        nv9x_buf_put_char(buf, cap, pos, digits[--n]);
    }
}

void nv9x_config_init_defaults(nv9x_config_t *cfg)
{
    if (cfg == NULL) {
        return;
    }

    /* [Display] */
    cfg->scale_all_modes = 0u;
    cfg->brightness_milli = 1000u;
    cfg->contrast_milli = 1000u;
    cfg->gamma_milli = 1000u;
    cfg->warm_dos_unload = 1u;
    cfg->serial_log = 0u;
    cfg->bringup_stage = 7u;
    cfg->enable_tray_icon = 0u;
    cfg->dib_engine = 1u;

    /* [Direct3D] */
    cfg->d3d_vsync_mode = NV9X_VSYNC_APP;
    cfg->max_pending_frames = 2u;
    cfg->enable_hw_tnl = 1u;
    cfg->reported_vram_mb = 256u;
    cfg->d3d_anisotropy = 0u;
    cfg->d3d_trilinear = 1u;
    cfg->d3d_lod_bias_quarter_steps = 0;
    cfg->d3d_enable_dxt = 1u;
    cfg->d3d_enable_wbuffer = 1u;
    cfg->d3d_alt_texel_center = 0u;

    /* [OpenGL] */
    cfg->gl_vsync_mode = NV9X_VSYNC_APP;
    cfg->gl_anisotropy = 0u;
    cfg->gl_texture_bit_depth = 0u;
    cfg->gl_depth_precision = 0u;
    cfg->gl_enable_s3tc = 1u;
    cfg->limit_extensions_4kb = 1u;
    cfg->max_gl_version = NV9X_GL_VER_2_1;

    /* [Glide] */
    cfg->glide_board_type = NV9X_GLIDE_BOARD_VOODOO2;
    cfg->voodoo2_pixel_center_fix = 1u;
    cfg->strip_snap_bias = 1u;
    cfg->glide_internal_res = 0u;
    cfg->glide_vsync_mode = NV9X_VSYNC_APP;
    cfg->glide_gamma_milli = 1300u;
    cfg->glide_tex_filter = 0u;
    cfg->glide_enable_dither = 1u;
    cfg->glide_lfb_mode = 0u;

    /* [PowerVR] */
    cfg->full_rgb_gouraud = 0u;
    cfg->pvr_hw_profile = 0u;
    cfg->pvr_region_size = 32u;
    cfg->pvr_region_y_size = 32u;
    cfg->pvr_alpha_sort = 0u;
    cfg->pvr_enable_shadow_volumes = 1u;
    cfg->pvr_tex_filter = 0u;
    cfg->pvr_res_scale = 0u;
    cfg->pvr_enable_fog = 1u;
    cfg->pvr_enable_dither = 1u;
    cfg->pvr_enable_capture_hotkey = 0u;

    /* [DOS] */
    cfg->dos_scaling = NV9X_DOS_SCALE_ASPECT;
    cfg->dos_filter = 0u;
    cfg->vga_retrace_mode = 0u;
    cfg->vbe_vram_mb = 32u;
    cfg->enable_vbe_lfb = 1u;
    cfg->enable_vbe_af = 1u;
    cfg->dos_text_font = 0u;
}

int nv9x_config_set_kv(nv9x_config_t *cfg, const char *section,
                       const char *key, uint32_t value)
{
    if (cfg == NULL || section == NULL || key == NULL) {
        return -2;
    }

    if (nv9x_str_eq_ci(section, "Display")) {
        if (nv9x_str_eq_ci(key, "ScaleAllModes")) {
            cfg->scale_all_modes = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "BrightnessMilli")) {
            cfg->brightness_milli = nv9x_clamp_u32(value, 500u, 1500u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "ContrastMilli")) {
            cfg->contrast_milli = nv9x_clamp_u32(value, 500u, 1500u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "GammaMilli")) {
            cfg->gamma_milli = nv9x_clamp_u32(value, 500u, 2500u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "WarmDosUnload")) {
            cfg->warm_dos_unload = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "SerialLog")) {
            cfg->serial_log = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "BringupStage")) {
            cfg->bringup_stage = nv9x_clamp_u32(value, 1u, 7u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableTrayIcon")) {
            cfg->enable_tray_icon = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "DibEngine")) {
            cfg->dib_engine = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        return -1;
    }

    if (nv9x_str_eq_ci(section, "Direct3D")) {
        if (nv9x_str_eq_ci(key, "VSyncMode")) {
            cfg->d3d_vsync_mode = nv9x_clamp_u32(value, 0u, 2u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "MaxPendingFrames")) {
            cfg->max_pending_frames = nv9x_clamp_u32(value, 1u, 3u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableHwTnL")) {
            cfg->enable_hw_tnl = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "ReportedVramMB")) {
            cfg->reported_vram_mb = nv9x_clamp_u32(value, 64u, 512u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "Anisotropy")) {
            cfg->d3d_anisotropy = nv9x_clamp_u32(value, 0u, 16u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "Trilinear")) {
            cfg->d3d_trilinear = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "LodBiasQuarterSteps")) {
            cfg->d3d_lod_bias_quarter_steps = nv9x_clamp_i32((int32_t)value, -12, 12);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableDxt")) {
            cfg->d3d_enable_dxt = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableWBuffer")) {
            cfg->d3d_enable_wbuffer = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "AltTexelCenter")) {
            cfg->d3d_alt_texel_center = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        return -1;
    }

    if (nv9x_str_eq_ci(section, "OpenGL")) {
        if (nv9x_str_eq_ci(key, "VSyncMode")) {
            cfg->gl_vsync_mode = nv9x_clamp_u32(value, 0u, 2u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "Anisotropy")) {
            cfg->gl_anisotropy = nv9x_clamp_u32(value, 0u, 16u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "TextureBitDepth")) {
            if (value == 16u || value == 32u) {
                cfg->gl_texture_bit_depth = value;
            } else {
                cfg->gl_texture_bit_depth = 0u;
            }
            return 0;
        }
        if (nv9x_str_eq_ci(key, "DepthPrecision")) {
            cfg->gl_depth_precision = nv9x_clamp_u32(value, 0u, 2u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableS3tc")) {
            cfg->gl_enable_s3tc = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "LimitExtensions4KB")) {
            cfg->limit_extensions_4kb = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "MaxGlVersion")) {
            cfg->max_gl_version = nv9x_clamp_u32(value, 0u, 2u);
            return 0;
        }
        return -1;
    }

    if (nv9x_str_eq_ci(section, "Glide")) {
        if (nv9x_str_eq_ci(key, "BoardType")) {
            cfg->glide_board_type = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "Voodoo2PixelCenterFix")) {
            cfg->voodoo2_pixel_center_fix = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "StripSnapBias")) {
            cfg->strip_snap_bias = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "InternalRes")) {
            cfg->glide_internal_res = nv9x_clamp_u32(value, 0u, 4u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "VSyncMode")) {
            cfg->glide_vsync_mode = nv9x_clamp_u32(value, 0u, 2u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "GammaMilli")) {
            cfg->glide_gamma_milli = nv9x_clamp_u32(value, 1000u, 2000u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "TexFilter")) {
            cfg->glide_tex_filter = nv9x_clamp_u32(value, 0u, 2u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableDither")) {
            cfg->glide_enable_dither = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "LfbMode")) {
            cfg->glide_lfb_mode = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        return -1;
    }

    if (nv9x_str_eq_ci(section, "PowerVR")) {
        if (nv9x_str_eq_ci(key, "FullRGBGouraud")) {
            cfg->full_rgb_gouraud = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "HwProfile")) {
            cfg->pvr_hw_profile = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "RegionSize")) {
            uint32_t sz = nv9x_clamp_region_size(value);
            cfg->pvr_region_size = sz;
            cfg->pvr_region_y_size = sz;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "SW_XRegionSize")) {
            cfg->pvr_region_size = nv9x_clamp_region_size(value);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "SW_YRegionSize")) {
            cfg->pvr_region_y_size = nv9x_clamp_region_size(value);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "AlphaSort")) {
            cfg->pvr_alpha_sort = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableShadowVolumes")) {
            cfg->pvr_enable_shadow_volumes = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "TexFilter")) {
            cfg->pvr_tex_filter = nv9x_clamp_u32(value, 0u, 3u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "ResScale")) {
            cfg->pvr_res_scale = nv9x_clamp_u32(value, 0u, 2u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableFog")) {
            cfg->pvr_enable_fog = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableDither")) {
            cfg->pvr_enable_dither = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableCaptureHotkey")) {
            cfg->pvr_enable_capture_hotkey = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        return -1;
    }

    if (nv9x_str_eq_ci(section, "DOS")) {
        if (nv9x_str_eq_ci(key, "DosScaling")) {
            cfg->dos_scaling = nv9x_clamp_u32(value, 0u, 2u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "DosFilter")) {
            cfg->dos_filter = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "VgaRetraceMode")) {
            cfg->vga_retrace_mode = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "VbeVramMB")) {
            cfg->vbe_vram_mb = nv9x_clamp_u32(value, 8u, 32u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableVbeLfb")) {
            cfg->enable_vbe_lfb = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableVbeAf")) {
            cfg->enable_vbe_af = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        if (nv9x_str_eq_ci(key, "TextFont")) {
            cfg->dos_text_font = nv9x_clamp_u32(value, 0u, 1u);
            return 0;
        }
        return -1;
    }

    return -1;
}

int nv9x_config_get_kv(const nv9x_config_t *cfg, const char *section,
                       const char *key, uint32_t *out_value)
{
    if (cfg == NULL || section == NULL || key == NULL || out_value == NULL) {
        return -2;
    }

    if (nv9x_str_eq_ci(section, "Display")) {
        if (nv9x_str_eq_ci(key, "ScaleAllModes")) {
            *out_value = cfg->scale_all_modes;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "BrightnessMilli")) {
            *out_value = cfg->brightness_milli;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "ContrastMilli")) {
            *out_value = cfg->contrast_milli;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "GammaMilli")) {
            *out_value = cfg->gamma_milli;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "WarmDosUnload")) {
            *out_value = cfg->warm_dos_unload;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "SerialLog")) {
            *out_value = cfg->serial_log;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "BringupStage")) {
            *out_value = cfg->bringup_stage;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableTrayIcon")) {
            *out_value = cfg->enable_tray_icon;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "DibEngine")) {
            *out_value = cfg->dib_engine;
            return 0;
        }
        return -1;
    }

    if (nv9x_str_eq_ci(section, "Direct3D")) {
        if (nv9x_str_eq_ci(key, "VSyncMode")) {
            *out_value = cfg->d3d_vsync_mode;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "MaxPendingFrames")) {
            *out_value = cfg->max_pending_frames;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableHwTnL")) {
            *out_value = cfg->enable_hw_tnl;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "ReportedVramMB")) {
            *out_value = cfg->reported_vram_mb;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "Anisotropy")) {
            *out_value = cfg->d3d_anisotropy;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "Trilinear")) {
            *out_value = cfg->d3d_trilinear;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "LodBiasQuarterSteps")) {
            *out_value = (uint32_t)cfg->d3d_lod_bias_quarter_steps;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableDxt")) {
            *out_value = cfg->d3d_enable_dxt;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableWBuffer")) {
            *out_value = cfg->d3d_enable_wbuffer;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "AltTexelCenter")) {
            *out_value = cfg->d3d_alt_texel_center;
            return 0;
        }
        return -1;
    }

    if (nv9x_str_eq_ci(section, "OpenGL")) {
        if (nv9x_str_eq_ci(key, "VSyncMode")) {
            *out_value = cfg->gl_vsync_mode;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "Anisotropy")) {
            *out_value = cfg->gl_anisotropy;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "TextureBitDepth")) {
            *out_value = cfg->gl_texture_bit_depth;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "DepthPrecision")) {
            *out_value = cfg->gl_depth_precision;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableS3tc")) {
            *out_value = cfg->gl_enable_s3tc;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "LimitExtensions4KB")) {
            *out_value = cfg->limit_extensions_4kb;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "MaxGlVersion")) {
            *out_value = cfg->max_gl_version;
            return 0;
        }
        return -1;
    }

    if (nv9x_str_eq_ci(section, "Glide")) {
        if (nv9x_str_eq_ci(key, "BoardType")) {
            *out_value = cfg->glide_board_type;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "Voodoo2PixelCenterFix")) {
            *out_value = cfg->voodoo2_pixel_center_fix;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "StripSnapBias")) {
            *out_value = cfg->strip_snap_bias;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "InternalRes")) {
            *out_value = cfg->glide_internal_res;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "VSyncMode")) {
            *out_value = cfg->glide_vsync_mode;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "GammaMilli")) {
            *out_value = cfg->glide_gamma_milli;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "TexFilter")) {
            *out_value = cfg->glide_tex_filter;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableDither")) {
            *out_value = cfg->glide_enable_dither;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "LfbMode")) {
            *out_value = cfg->glide_lfb_mode;
            return 0;
        }
        return -1;
    }

    if (nv9x_str_eq_ci(section, "PowerVR")) {
        if (nv9x_str_eq_ci(key, "FullRGBGouraud")) {
            *out_value = cfg->full_rgb_gouraud;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "HwProfile")) {
            *out_value = cfg->pvr_hw_profile;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "RegionSize") || nv9x_str_eq_ci(key, "SW_XRegionSize")) {
            *out_value = cfg->pvr_region_size;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "SW_YRegionSize")) {
            *out_value = cfg->pvr_region_y_size;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "AlphaSort")) {
            *out_value = cfg->pvr_alpha_sort;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableShadowVolumes")) {
            *out_value = cfg->pvr_enable_shadow_volumes;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "TexFilter")) {
            *out_value = cfg->pvr_tex_filter;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "ResScale")) {
            *out_value = cfg->pvr_res_scale;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableFog")) {
            *out_value = cfg->pvr_enable_fog;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableDither")) {
            *out_value = cfg->pvr_enable_dither;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableCaptureHotkey")) {
            *out_value = cfg->pvr_enable_capture_hotkey;
            return 0;
        }
        return -1;
    }

    if (nv9x_str_eq_ci(section, "DOS")) {
        if (nv9x_str_eq_ci(key, "DosScaling")) {
            *out_value = cfg->dos_scaling;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "DosFilter")) {
            *out_value = cfg->dos_filter;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "VgaRetraceMode")) {
            *out_value = cfg->vga_retrace_mode;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "VbeVramMB")) {
            *out_value = cfg->vbe_vram_mb;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableVbeLfb")) {
            *out_value = cfg->enable_vbe_lfb;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "EnableVbeAf")) {
            *out_value = cfg->enable_vbe_af;
            return 0;
        }
        if (nv9x_str_eq_ci(key, "TextFont")) {
            *out_value = cfg->dos_text_font;
            return 0;
        }
        return -1;
    }

    return -1;
}

size_t nv9x_config_format_sglhw_ini(const nv9x_config_t *cfg, char *buf, size_t cap)
{
    uint32_t rx = 32u;
    uint32_t ry = 32u;
    size_t pos = 0u;

    if (cfg != NULL) {
        if (cfg->pvr_region_size != 0u) {
            rx = nv9x_clamp_region_size(cfg->pvr_region_size);
        }
        if (cfg->pvr_region_y_size != 0u) {
            ry = nv9x_clamp_region_size(cfg->pvr_region_y_size);
        } else {
            ry = rx;
        }
    }

    nv9x_buf_put_str(buf, cap, &pos, "[Default]\r\nSW_XRegionSize=");
    nv9x_buf_put_u32(buf, cap, &pos, rx);
    nv9x_buf_put_str(buf, cap, &pos, "\r\nSW_YRegionSize=");
    nv9x_buf_put_u32(buf, cap, &pos, ry);
    nv9x_buf_put_str(buf, cap, &pos, "\r\n");

    if (buf != NULL && cap > 0u) {
        if (pos < cap) {
            buf[pos] = '\0';
        } else {
            buf[cap - 1u] = '\0';
        }
    }
    return pos;
}
