/* SPDX-License-Identifier: MIT */
#ifndef NV9X_CONFIG_H
#define NV9X_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* VSync modes shared across Direct3D, OpenGL, and Glide. */
#define NV9X_VSYNC_APP              0u
#define NV9X_VSYNC_ON               1u
#define NV9X_VSYNC_OFF              2u

/* OpenGL max reported version clamp (cfg.max_gl_version). */
#define NV9X_GL_VER_2_1             0u
#define NV9X_GL_VER_1_5             1u
#define NV9X_GL_VER_FULL            2u

/* DOS fullscreen scaling modes (cfg.dos_scaling). */
#define NV9X_DOS_SCALE_ASPECT       0u
#define NV9X_DOS_SCALE_INTEGER      1u
#define NV9X_DOS_SCALE_STRETCH      2u

/* Glide board identities (cfg.glide_board_type). */
#define NV9X_GLIDE_BOARD_VOODOO2    0u
#define NV9X_GLIDE_BOARD_VOODOO1    1u

/*
 * Unified HKLM\Software\NV9X configuration schema.
 * Strictly integer fixed-point values — zero floating-point types or ops so
 * Ring-0 nv9x.vxd links cleanly without x87 state.
 */
typedef struct nv9x_config {
    /* [Display] */
    uint32_t scale_all_modes;
    uint32_t brightness_milli;      /* 500..1500, default 1000 */
    uint32_t contrast_milli;        /* 500..1500, default 1000 */
    uint32_t gamma_milli;           /* 500..2500, default 1000 */
    uint32_t warm_dos_unload;       /* 0..1, default 1 */
    uint32_t serial_log;            /* 0..1, default 0 */
    uint32_t bringup_stage;         /* 1..7, default 7 */
    uint32_t enable_tray_icon;      /* 0..1, default 0 */
    uint32_t dib_engine;            /* 0..1, default 1 */

    /* [Direct3D] */
    uint32_t d3d_vsync_mode;        /* 0..2, default 0 */
    uint32_t max_pending_frames;    /* 1..3, default 2 */
    uint32_t enable_hw_tnl;         /* 0..1, default 1 */
    uint32_t reported_vram_mb;      /* 64..512, default 256 */
    uint32_t d3d_anisotropy;        /* 0..16, default 0 */
    uint32_t d3d_trilinear;         /* 0..1, default 1 */
    int32_t  d3d_lod_bias_quarter_steps; /* -12..+12, default 0 */
    uint32_t d3d_enable_dxt;        /* 0..1, default 1 */
    uint32_t d3d_enable_wbuffer;    /* 0..1, default 1 */
    uint32_t d3d_alt_texel_center;  /* 0..1, default 0 */

    /* [OpenGL] */
    uint32_t gl_vsync_mode;         /* 0..2, default 0 */
    uint32_t gl_anisotropy;         /* 0..16, default 0 */
    uint32_t gl_texture_bit_depth;  /* 0=App, 16, 32 */
    uint32_t gl_depth_precision;    /* 0=Match, 1=Z16, 2=Z24S8 */
    uint32_t gl_enable_s3tc;        /* 0..1, default 1 */
    uint32_t limit_extensions_4kb;  /* 0..1, default 1 */
    uint32_t max_gl_version;        /* 0=2.1, 1=1.5, 2=Full */

    /* [Glide] */
    uint32_t glide_board_type;      /* 0=Voodoo2, 1=Voodoo1 */
    uint32_t voodoo2_pixel_center_fix; /* 0..1, default 1 */
    uint32_t strip_snap_bias;       /* 0..1, default 1 */
    uint32_t glide_internal_res;    /* 0..4, default 0 */
    uint32_t glide_vsync_mode;      /* 0..2, default 0 */
    uint32_t glide_gamma_milli;     /* 1000..2000, default 1300 */
    uint32_t glide_tex_filter;      /* 0=Bilinear, 1=Trilinear, 2=Point */
    uint32_t glide_enable_dither;   /* 0..1, default 1 */
    uint32_t glide_lfb_mode;        /* 0=FastWriteBAR1, 1=FullSync */

    /* [PowerVR] */
    uint32_t full_rgb_gouraud;      /* 0..1, default 0 */
    uint32_t pvr_hw_profile;        /* 0=PCX2, 1=PCX1 */
    uint32_t pvr_region_size;       /* X region size: 32 or 64, default 32 */
    uint32_t pvr_region_y_size;     /* Y region size: 32 or 64, default 32 */
    uint32_t pvr_alpha_sort;        /* 0=OrderAccurate, 1=FastAlpha */
    uint32_t pvr_enable_shadow_volumes; /* 0..1, default 1 */
    uint32_t pvr_tex_filter;        /* 0..3, default 0 */
    uint32_t pvr_res_scale;         /* 0..2, default 0 */
    uint32_t pvr_enable_fog;        /* 0..1, default 1 */
    uint32_t pvr_enable_dither;     /* 0..1, default 1 */
    uint32_t pvr_enable_capture_hotkey; /* 0..1, default 0 */

    /* [DOS] */
    uint32_t dos_scaling;           /* 0=aspect, 1=integer, 2=stretch */
    uint32_t dos_filter;            /* 0=nearest, 1=bilinear */
    uint32_t vga_retrace_mode;      /* 0=native, 1=70Hz */
    uint32_t vbe_vram_mb;           /* 8..32, default 32 */
    uint32_t enable_vbe_lfb;        /* 0..1, default 1 */
    uint32_t enable_vbe_af;         /* 0..1, default 1 */
    uint32_t dos_text_font;         /* 0=9x16, 1=8x16 */
} nv9x_config_t;

void   nv9x_config_init_defaults(nv9x_config_t *cfg);
int    nv9x_config_set_kv(nv9x_config_t *cfg, const char *section, const char *key, uint32_t value);
int    nv9x_config_get_kv(const nv9x_config_t *cfg, const char *section, const char *key, uint32_t *out_value);
size_t nv9x_config_format_sglhw_ini(const nv9x_config_t *cfg, char *buf, size_t cap);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_CONFIG_H */
