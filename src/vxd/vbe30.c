/* SPDX-License-Identifier: MIT */
/*
 * Synthetic VESA VBE 1.2 / 2.0 / 3.0 engine (INT 10h AX=4F00h..4F0Bh)
 * and relocatable 4F0Ah protected-mode interface dispatcher.
 *
 * Strictly zero calls to GPU VBIOS ROM (ops->real_vbios_int10).
 * Strictly integer-only (zero FP), zero malloc, stack frames <= 512 bytes.
 */

#include "vxd_platform.h"

#include <string.h>

typedef struct nv9x_vbe_mode_def {
    uint16_t mode_id;
    uint16_t width;
    uint16_t height;
    uint8_t  bpp;
    uint8_t  bytes_pp;
} nv9x_vbe_mode_def_t;

static const nv9x_vbe_mode_def_t g_vbe_modes[NV9X_VBE_MODE_COUNT] = {
    /* 320x200 */
    { 0x0120u,  320u,  200u,  8u, 1u },
    { 0x010Du,  320u,  200u, 15u, 2u },
    { 0x010Eu,  320u,  200u, 16u, 2u },
    { 0x010Fu,  320u,  200u, 24u, 3u },
    { 0x0121u,  320u,  200u, 32u, 4u },
    /* 320x240 */
    { 0x0122u,  320u,  240u,  8u, 1u },
    { 0x0123u,  320u,  240u, 15u, 2u },
    { 0x0124u,  320u,  240u, 16u, 2u },
    { 0x0125u,  320u,  240u, 24u, 3u },
    { 0x0126u,  320u,  240u, 32u, 4u },
    /* 320x400 */
    { 0x0127u,  320u,  400u,  8u, 1u },
    { 0x0128u,  320u,  400u, 15u, 2u },
    { 0x0129u,  320u,  400u, 16u, 2u },
    { 0x012Au,  320u,  400u, 24u, 3u },
    { 0x012Bu,  320u,  400u, 32u, 4u },
    /* 512x384 */
    { 0x012Cu,  512u,  384u,  8u, 1u },
    { 0x012Du,  512u,  384u, 15u, 2u },
    { 0x012Eu,  512u,  384u, 16u, 2u },
    { 0x012Fu,  512u,  384u, 24u, 3u },
    { 0x0134u,  512u,  384u, 32u, 4u },
    /* 640x400 */
    { 0x0100u,  640u,  400u,  8u, 1u },
    { 0x0130u,  640u,  400u, 15u, 2u },
    { 0x0131u,  640u,  400u, 16u, 2u },
    { 0x0132u,  640u,  400u, 24u, 3u },
    { 0x0133u,  640u,  400u, 32u, 4u },
    /* 640x480 */
    { 0x0101u,  640u,  480u,  8u, 1u },
    { 0x0110u,  640u,  480u, 15u, 2u },
    { 0x0111u,  640u,  480u, 16u, 2u },
    { 0x0112u,  640u,  480u, 24u, 3u },
    { 0x0140u,  640u,  480u, 32u, 4u },
    /* 800x600 */
    { 0x0103u,  800u,  600u,  8u, 1u },
    { 0x0113u,  800u,  600u, 15u, 2u },
    { 0x0114u,  800u,  600u, 16u, 2u },
    { 0x0115u,  800u,  600u, 24u, 3u },
    { 0x0141u,  800u,  600u, 32u, 4u },
    /* 1024x768 */
    { 0x0105u, 1024u,  768u,  8u, 1u },
    { 0x0116u, 1024u,  768u, 15u, 2u },
    { 0x0117u, 1024u,  768u, 16u, 2u },
    { 0x0118u, 1024u,  768u, 24u, 3u },
    { 0x0142u, 1024u,  768u, 32u, 4u },
    /* 1280x960 */
    { 0x0135u, 1280u,  960u,  8u, 1u },
    { 0x0136u, 1280u,  960u, 15u, 2u },
    { 0x0137u, 1280u,  960u, 16u, 2u },
    { 0x0138u, 1280u,  960u, 24u, 3u },
    { 0x0139u, 1280u,  960u, 32u, 4u },
    /* 1280x1024 */
    { 0x0107u, 1280u, 1024u,  8u, 1u },
    { 0x0119u, 1280u, 1024u, 15u, 2u },
    { 0x011Au, 1280u, 1024u, 16u, 2u },
    { 0x011Bu, 1280u, 1024u, 24u, 3u },
    { 0x0143u, 1280u, 1024u, 32u, 4u },
    /* 1600x1200 */
    { 0x013Au, 1600u, 1200u,  8u, 1u },
    { 0x013Bu, 1600u, 1200u, 15u, 2u },
    { 0x013Cu, 1600u, 1200u, 16u, 2u },
    { 0x013Du, 1600u, 1200u, 24u, 3u },
    { 0x013Eu, 1600u, 1200u, 32u, 4u }
};

static uint32_t vbe_vram_mb(const nv9x_device_t *dev)
{
    uint32_t mb = dev->cfg.vbe_vram_mb;

    if (mb < NV9X_VBE_VRAM_MIN_MB) {
        mb = NV9X_VBE_VRAM_MIN_MB;
    }
    if (mb > NV9X_VBE_VRAM_MAX_MB) {
        mb = NV9X_VBE_VRAM_MAX_MB;
    }
    return mb;
}

static uint32_t vbe_total_mem_64k(const nv9x_device_t *dev)
{
    return vbe_vram_mb(dev) * 16u;
}

static uint32_t vbe_vram_bytes(const nv9x_device_t *dev)
{
    return vbe_total_mem_64k(dev) * 65536u;
}

static uint32_t vbe_native_refresh_hz(const nv9x_device_t *dev)
{
    if (dev->disp != NULL) {
        const nv9x_disp_state_t *disp = (const nv9x_disp_state_t *)dev->disp;
        if (disp->native_refresh_hz > 0u) {
            return disp->native_refresh_hz;
        }
    }
    if (dev->active_refresh_hz > 0u) {
        return dev->active_refresh_hz;
    }
    return 60u;
}

static uint32_t vbe_compute_pixel_clock(uint32_t w, uint32_t h, uint32_t hz)
{
    uint32_t htotal = (w * 133u) / 100u;
    uint32_t vtotal = (h * 105u) / 100u;

    if (hz == 0u) {
        hz = 60u;
    }
    return htotal * vtotal * hz;
}

static uint32_t vbe_bpp_to_dos_fmt(uint8_t bpp)
{
    switch (bpp) {
    case 8u:  return NV9X_DOS_FMT_INDEXED_8;
    case 15u: return NV9X_DOS_FMT_RGB555;
    case 16u: return NV9X_DOS_FMT_RGB565;
    case 24u: return NV9X_DOS_FMT_RGB888;
    case 32u: return NV9X_DOS_FMT_XRGB8888;
    default:  return NV9X_DOS_FMT_INDEXED_8;
    }
}

static const nv9x_vbe_mode_def_t *vbe_find_mode(uint16_t mode_id)
{
    uint32_t i;

    for (i = 0u; i < NV9X_VBE_MODE_COUNT; ++i) {
        if (g_vbe_modes[i].mode_id == mode_id) {
            return &g_vbe_modes[i];
        }
    }
    return NULL;
}

static void vbe_set_ax(nv9x_x86_regs_t *r, uint16_t code)
{
    r->eax = (r->eax & 0xFFFF0000u) | (uint32_t)code;
}

static uint32_t vbe_make_far_ptr(const nv9x_x86_regs_t *r, uint16_t off)
{
    uint32_t di = r->edi & 0xFFFFu;

    if (di + 0x0200u <= 0xFFFFu) {
        return ((uint32_t)r->es << 16) | ((di + (uint32_t)off) & 0xFFFFu);
    }
    return 0xC0000000u | (uint32_t)off;
}

static int vbe_present_if_fullscreen(nv9x_device_t *dev,
                                     nv9x_dos_state_t *dos)
{
    uint32_t dst_w;
    uint32_t dst_h;

    if (dos->in_dos_fullscreen == 0u ||
        dos->dos3d_ready == 0u || dev->gsp_ready == 0u) {
        return 0;
    }
    if (dos->cur_width == 0u || dos->cur_height == 0u) {
        return 0;
    }
    dst_w = (dev->active_width > 0u) ? dev->active_width : 1024u;
    dst_h = (dev->active_height > 0u) ? dev->active_height : 768u;
    return nv9x_dos3d_present_frame(dev, dos->cur_width, dos->cur_height,
                                    dos->cur_fmt, dst_w, dst_h);
}

static void vbe_copy_str(uint8_t *dst, const char *src, uint32_t max_bytes)
{
    uint32_t i = 0u;

    if (max_bytes == 0u) {
        return;
    }
    while (src[i] != '\0' && (i + 1u) < max_bytes) {
        dst[i] = (uint8_t)src[i];
        ++i;
    }
    dst[i] = 0u;
}

nv9x_vbe_state_t *nv9x_vbe_acquire(nv9x_device_t *dev)
{
    nv9x_dos_state_t *dos;
    nv9x_vbe_state_t *vbe;

    if (dev == NULL) {
        return NULL;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return NULL;
    }
    vbe = &dos->vbe;
    if (vbe->initialized == 0u) {
        memset(vbe, 0, sizeof(*vbe));
        vbe->dac_bits = 6u;
        vbe->native_refresh_hz = vbe_native_refresh_hz(dev);
        vbe->initialized = 1u;
    }
    dev->vbe = vbe;
    return vbe;
}

void nv9x_vbe_bind_buffer(nv9x_device_t *dev, void *buf, uint32_t len)
{
    nv9x_vbe_state_t *vbe = nv9x_vbe_acquire(dev);

    if (vbe == NULL) {
        return;
    }
    vbe->user_buf = buf;
    vbe->user_buf_len = (buf != NULL) ? len : 0u;
}

static int vbe_fn_4f00(nv9x_device_t *dev, nv9x_vbe_state_t *vbe,
                       nv9x_x86_regs_t *r)
{
    int is_vbe2 = 0;
    uint32_t i;
    uint32_t total_blocks = vbe_total_mem_64k(dev);
    uint8_t *raw;

    if (vbe->user_buf != NULL && vbe->user_buf_len >= 4u) {
        if (memcmp(vbe->user_buf, "VBE2", 4u) == 0) {
            is_vbe2 = 1;
        }
    } else if (memcmp(vbe->info_block.vbe_signature, "VBE2", 4u) == 0) {
        is_vbe2 = 1;
    }

    if (is_vbe2) {
        memset(&vbe->info_block, 0, sizeof(vbe->info_block));
    } else {
        memset(&vbe->info_block, 0, 256u);
    }

    vbe->info_block.vbe_signature[0] = 'V';
    vbe->info_block.vbe_signature[1] = 'E';
    vbe->info_block.vbe_signature[2] = 'S';
    vbe->info_block.vbe_signature[3] = 'A';
    vbe->info_block.vbe_version = NV9X_VBE_VERSION_30;
    vbe->info_block.capabilities = NV9X_VBE_CAP_DAC_SWITCHABLE;
    vbe->info_block.total_memory = (uint16_t)total_blocks;

    raw = (uint8_t *)&vbe->info_block;
    for (i = 0u; i < NV9X_VBE_MODE_COUNT; ++i) {
        uint16_t id = g_vbe_modes[i].mode_id;
        raw[NV9X_VBE_MODE_LIST_OFF + (i * 2u)] = (uint8_t)(id & 0xFFu);
        raw[NV9X_VBE_MODE_LIST_OFF + (i * 2u) + 1u] = (uint8_t)(id >> 8);
    }
    raw[NV9X_VBE_MODE_LIST_OFF + (NV9X_VBE_MODE_COUNT * 2u)] = 0xFFu;
    raw[NV9X_VBE_MODE_LIST_OFF + (NV9X_VBE_MODE_COUNT * 2u) + 1u] = 0xFFu;
    vbe->info_block.video_mode_ptr = vbe_make_far_ptr(r, NV9X_VBE_MODE_LIST_OFF);

    if (is_vbe2) {
        vbe->info_block.oem_software_rev = NV9X_VBE_VERSION_30;
        vbe_copy_str(&vbe->info_block.oem_data[0x00u], NV9X_VBE_OEM_STR, 32u);
        vbe_copy_str(&vbe->info_block.oem_data[0x20u], NV9X_VBE_VENDOR_STR, 16u);
        vbe_copy_str(&vbe->info_block.oem_data[0x30u], NV9X_VBE_OEM_STR, 32u);
        vbe_copy_str(&vbe->info_block.oem_data[0x50u], NV9X_VBE_PROD_REV_STR, 16u);
        vbe->info_block.oem_string_ptr =
            vbe_make_far_ptr(r, NV9X_VBE_OEM_DATA_OFF + 0x00u);
        vbe->info_block.oem_vendor_name_ptr =
            vbe_make_far_ptr(r, NV9X_VBE_OEM_DATA_OFF + 0x20u);
        vbe->info_block.oem_product_name_ptr =
            vbe_make_far_ptr(r, NV9X_VBE_OEM_DATA_OFF + 0x30u);
        vbe->info_block.oem_product_rev_ptr =
            vbe_make_far_ptr(r, NV9X_VBE_OEM_DATA_OFF + 0x50u);
    } else {
        vbe_copy_str(&raw[NV9X_VBE_V12_OEM_OFF], NV9X_VBE_OEM_STR, 32u);
        vbe->info_block.oem_string_ptr = vbe_make_far_ptr(r, NV9X_VBE_V12_OEM_OFF);
    }

    if (vbe->user_buf != NULL) {
        uint32_t copy_len = is_vbe2 ? 512u : 256u;
        if (vbe->user_buf_len < copy_len) {
            vbe_set_ax(r, NV9X_VBE_FAIL);
            return -EINVAL;
        }
        memcpy(vbe->user_buf, &vbe->info_block, (size_t)copy_len);
    }

    vbe_set_ax(r, NV9X_VBE_OK);
    return 0;
}

static int vbe_fn_4f01(nv9x_device_t *dev, nv9x_vbe_state_t *vbe,
                       nv9x_x86_regs_t *r)
{
    uint16_t mode_id = (uint16_t)(r->ecx & NV9X_VBE_MODE_NUM_MASK);
    const nv9x_vbe_mode_def_t *m = vbe_find_mode(mode_id);
    nv9x_vbe_mode_info_t *mi = &vbe->mode_info;
    uint32_t pitch;
    uint32_t frame_bytes;
    uint32_t vram_bytes = vbe_vram_bytes(dev);
    uint32_t pages = 0u;
    uint32_t max_pclk;
    uint16_t attr;

    if (m == NULL) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -ENOENT;
    }

    memset(mi, 0, sizeof(*mi));
    attr = (uint16_t)(NV9X_VBE_MODE_ATTR_SUPPORTED |
                      NV9X_VBE_MODE_ATTR_OPT_INFO |
                      NV9X_VBE_MODE_ATTR_COLOR |
                      NV9X_VBE_MODE_ATTR_GRAPHICS |
                      NV9X_VBE_MODE_ATTR_TRIPLE_BUF);
    if (dev->cfg.enable_vbe_lfb != 0u) {
        attr |= (uint16_t)NV9X_VBE_MODE_ATTR_LFB;
    }

    pitch = (uint32_t)m->width * (uint32_t)m->bytes_pp;
    frame_bytes = pitch * (uint32_t)m->height;
    if (frame_bytes > 0u && vram_bytes >= frame_bytes) {
        pages = (vram_bytes / frame_bytes) - 1u;
        if (pages > 254u) {
            pages = 254u;
        }
    }

    mi->mode_attributes = attr;
    mi->win_a_attributes = 0x07u;
    mi->win_b_attributes = 0x00u;
    mi->win_granularity = 64u;
    mi->win_size = 64u;
    mi->win_a_segment = 0xA000u;
    mi->win_b_segment = 0x0000u;
    mi->win_func_ptr = 0u;
    mi->bytes_per_scan_line = (uint16_t)pitch;
    mi->x_resolution = m->width;
    mi->y_resolution = m->height;
    mi->x_char_size = 8u;
    mi->y_char_size = (m->height <= 240u) ? 8u : 16u;
    mi->number_of_planes = 1u;
    mi->bits_per_pixel = m->bpp;
    mi->number_of_banks = 1u;
    mi->memory_model = (m->bpp == 8u) ? 0x04u : 0x06u;
    mi->bank_size = 0u;
    mi->number_of_image_pages = (uint8_t)pages;
    mi->reserved1 = 1u;

    if (m->bpp == 15u) {
        mi->red_mask_size = 5u;   mi->red_field_position = 10u;
        mi->green_mask_size = 5u; mi->green_field_position = 5u;
        mi->blue_mask_size = 5u;  mi->blue_field_position = 0u;
        mi->rsvd_mask_size = 1u;  mi->rsvd_field_position = 15u;
    } else if (m->bpp == 16u) {
        mi->red_mask_size = 5u;   mi->red_field_position = 11u;
        mi->green_mask_size = 6u; mi->green_field_position = 5u;
        mi->blue_mask_size = 5u;  mi->blue_field_position = 0u;
    } else if (m->bpp == 24u) {
        mi->red_mask_size = 8u;   mi->red_field_position = 16u;
        mi->green_mask_size = 8u; mi->green_field_position = 8u;
        mi->blue_mask_size = 8u;  mi->blue_field_position = 0u;
    } else if (m->bpp == 32u) {
        mi->red_mask_size = 8u;   mi->red_field_position = 16u;
        mi->green_mask_size = 8u; mi->green_field_position = 8u;
        mi->blue_mask_size = 8u;  mi->blue_field_position = 0u;
        mi->rsvd_mask_size = 8u;  mi->rsvd_field_position = 24u;
    }

    if (dev->cfg.enable_vbe_lfb != 0u) {
        mi->phys_base_ptr = (uint32_t)(dev->bar1_phys + (uint64_t)NV9X_BAR1_DOS_OFF);
    } else {
        mi->phys_base_ptr = 0u;
    }

    mi->lin_bytes_per_scan_line = (uint16_t)pitch;
    mi->bnk_number_of_image_pages = (uint8_t)pages;
    mi->lin_number_of_image_pages = (uint8_t)pages;
    mi->lin_red_mask_size = mi->red_mask_size;
    mi->lin_red_field_position = mi->red_field_position;
    mi->lin_green_mask_size = mi->green_mask_size;
    mi->lin_green_field_position = mi->green_field_position;
    mi->lin_blue_mask_size = mi->blue_mask_size;
    mi->lin_blue_field_position = mi->blue_field_position;
    mi->lin_rsvd_mask_size = mi->rsvd_mask_size;
    mi->lin_rsvd_field_position = mi->rsvd_field_position;

    max_pclk = vbe_compute_pixel_clock(1600u, 1200u, vbe_native_refresh_hz(dev));
    if (max_pclk < 400000000u) {
        max_pclk = 400000000u;
    }
    mi->max_pixel_clock = max_pclk;

    if (vbe->user_buf != NULL) {
        if (vbe->user_buf_len < 256u) {
            vbe_set_ax(r, NV9X_VBE_FAIL);
            return -EINVAL;
        }
        memcpy(vbe->user_buf, mi, sizeof(*mi));
    }

    vbe_set_ax(r, NV9X_VBE_OK);
    return 0;
}

static void vbe_capture_snapshot(const nv9x_dos_state_t *dos,
                                 const nv9x_vbe_state_t *vbe,
                                 nv9x_vbe_saved_regs_t *out)
{
    out->mode = vbe->current_mode;
    out->bank_idx = vbe->bank_idx;
    out->cur_width = vbe->cur_width;
    out->cur_height = vbe->cur_height;
    out->cur_bpp = vbe->cur_bpp;
    out->bytes_per_pixel = vbe->bytes_per_pixel;
    out->pitch_bytes = vbe->bytes_per_scanline;
    out->pixels_per_scanline = vbe->pixels_per_scanline;
    out->max_scanlines = vbe->max_scanlines;
    out->start_x = vbe->display_start_x;
    out->start_y = vbe->display_start_y;
    out->start_byte_off = vbe->display_start_byte_off;
    out->dos_cur_width = dos->cur_width;
    out->dos_cur_height = dos->cur_height;
    out->dos_cur_bpp = dos->cur_bpp;
    out->dos_cur_fmt = dos->cur_fmt;
    out->dos_start_addr = dos->display_start_addr;
    out->dos_start_byte_off = dos->display_start_byte_off;
    out->dos_unchained = dos->unchained;
    out->lfb_active = vbe->lfb_active;
    out->dac_bits = vbe->dac_bits;
    out->valid = 1u;
}

static void vbe_restore_snapshot(nv9x_dos_state_t *dos,
                                 nv9x_vbe_state_t *vbe,
                                 const nv9x_vbe_saved_regs_t *in)
{
    vbe->current_mode = in->mode;
    vbe->bank_idx = in->bank_idx;
    vbe->bank_byte_off = (uint32_t)in->bank_idx * 65536u;
    vbe->cur_width = in->cur_width;
    vbe->cur_height = in->cur_height;
    vbe->cur_bpp = in->cur_bpp;
    vbe->bytes_per_pixel = in->bytes_per_pixel;
    vbe->bytes_per_scanline = in->pitch_bytes;
    vbe->pixels_per_scanline = in->pixels_per_scanline;
    vbe->max_scanlines = in->max_scanlines;
    vbe->display_start_x = in->start_x;
    vbe->display_start_y = in->start_y;
    vbe->display_start_byte_off = in->start_byte_off;
    vbe->lfb_active = in->lfb_active;
    vbe->dac_bits = in->dac_bits;

    dos->vbe_bank_idx = (uint32_t)in->bank_idx;
    dos->vbe_pitch_bytes = in->pitch_bytes;
    dos->cur_width = in->dos_cur_width;
    dos->cur_height = in->dos_cur_height;
    dos->cur_bpp = in->dos_cur_bpp;
    dos->cur_fmt = in->dos_cur_fmt;
    dos->display_start_addr = in->dos_start_addr;
    dos->display_start_byte_off = in->dos_start_byte_off;
    dos->unchained = in->dos_unchained;
}

static int vbe_fn_4f02(nv9x_device_t *dev, nv9x_dos_state_t *dos,
                       nv9x_vbe_state_t *vbe, nv9x_x86_regs_t *r)
{
    uint16_t bx = (uint16_t)(r->ebx & 0xFFFFu);
    uint16_t mode_id = (uint16_t)(bx & NV9X_VBE_MODE_NUM_MASK);
    int want_lfb = ((bx & NV9X_VBE_MODE_FLAG_LFB) != 0u) ? 1 : 0;
    int no_clear = ((bx & NV9X_VBE_MODE_FLAG_NO_CLEAR) != 0u) ? 1 : 0;
    const nv9x_vbe_mode_def_t *m;
    nv9x_vbe_saved_regs_t prev;
    uint32_t prev_sched;
    uint8_t prev_pending;
    uint8_t prev_occurred;
    uint32_t pitch;
    uint32_t vram_bytes;
    int rc;

    if (want_lfb && dev->cfg.enable_vbe_lfb == 0u) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -EPERM;
    }

    m = vbe_find_mode(mode_id);
    if (m == NULL) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -ENOENT;
    }

    pitch = (uint32_t)m->width * (uint32_t)m->bytes_pp;
    vram_bytes = vbe_vram_bytes(dev);
    if ((pitch * (uint32_t)m->height) > vram_bytes) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -ENOSPC;
    }

    /* Fail closed before clearing shadow planes if BAR1_DOS offset is invalid. */
    if (dos->in_dos_fullscreen != 0u && dos->dos3d_ready != 0u &&
        dev->gsp_ready != 0u && dev->bar1_lin != NULL) {
        uint64_t bar1_limit = (dev->bar1_size <= (uint64_t)NV9X_BAR1_SIZE)
                                  ? dev->bar1_size
                                  : (uint64_t)NV9X_BAR1_SIZE;
        uint64_t span = (uint64_t)(NV9X_DOS_PLANE_COUNT * NV9X_DOS_PLANE_SIZE);
        if ((uint64_t)dos->dos_bar1_off >= bar1_limit ||
            span > (bar1_limit - (uint64_t)dos->dos_bar1_off)) {
            vbe_set_ax(r, NV9X_VBE_FAIL);
            return -ERANGE;
        }
    }

    vbe_capture_snapshot(dos, vbe, &prev);
    prev_sched = vbe->scheduled_start_byte_off;
    prev_pending = vbe->flip_pending;
    prev_occurred = vbe->flip_occurred;

    vbe->current_mode = mode_id;
    vbe->lfb_active = (uint8_t)want_lfb;
    vbe->bank_idx = 0u;
    vbe->bank_byte_off = 0u;
    vbe->cur_width = (uint32_t)m->width;
    vbe->cur_height = (uint32_t)m->height;
    vbe->cur_bpp = (uint32_t)m->bpp;
    vbe->bytes_per_pixel = (uint32_t)m->bytes_pp;
    vbe->bytes_per_scanline = pitch;
    vbe->pixels_per_scanline = (uint32_t)m->width;
    vbe->max_scanlines = (pitch > 0u) ? (vram_bytes / pitch) : 0u;
    if (vbe->max_scanlines > 65535u) {
        vbe->max_scanlines = 65535u;
    }
    vbe->display_start_x = 0u;
    vbe->display_start_y = 0u;
    vbe->display_start_byte_off = 0u;
    vbe->scheduled_start_byte_off = 0u;
    vbe->flip_pending = 0u;
    vbe->flip_occurred = 0u;

    dos->vbe_bank_idx = 0u;
    dos->vbe_pitch_bytes = pitch;
    dos->unchained = 0u;
    dos->cur_width = (uint32_t)m->width;
    dos->cur_height = (uint32_t)m->height;
    dos->cur_bpp = (uint32_t)m->bpp;
    dos->cur_fmt = vbe_bpp_to_dos_fmt(m->bpp);
    dos->display_start_addr = 0u;
    dos->display_start_byte_off = 0u;

    if (!no_clear) {
        uint32_t p;
        memset(dos->planes, 0, sizeof(dos->planes));
        dos->dirty_plane_mask = 0x0Fu;
        for (p = 0u; p < NV9X_DOS_PLANE_COUNT; ++p) {
            dos->dirty_page_mask[p] = 0xFFFFu;
        }
        dos->dirty_any = 1u;
    }

    rc = vbe_present_if_fullscreen(dev, dos);
    if (rc != 0) {
        vbe_restore_snapshot(dos, vbe, &prev);
        vbe->scheduled_start_byte_off = prev_sched;
        vbe->flip_pending = prev_pending;
        vbe->flip_occurred = prev_occurred;
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return rc;
    }

    vbe_set_ax(r, NV9X_VBE_OK);
    return 0;
}

static int vbe_fn_4f03(const nv9x_vbe_state_t *vbe, nv9x_x86_regs_t *r)
{
    uint16_t bx = vbe->current_mode;

    if (vbe->lfb_active != 0u) {
        bx |= (uint16_t)NV9X_VBE_MODE_FLAG_LFB;
    }
    r->ebx = (r->ebx & 0xFFFF0000u) | (uint32_t)bx;
    vbe_set_ax(r, NV9X_VBE_OK);
    return 0;
}

static int vbe_fn_4f04(nv9x_dos_state_t *dos, nv9x_vbe_state_t *vbe,
                       nv9x_x86_regs_t *r)
{
    uint8_t sub = (uint8_t)(r->edx & 0xFFu);

    if (sub == 0x00u) {
        /* 8 x 64-byte blocks = 512 bytes. */
        r->ebx = (r->ebx & 0xFFFF0000u) | 8u;
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    }
    if (sub == 0x01u) {
        vbe_capture_snapshot(dos, vbe, &vbe->saved_state);
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    }
    if (sub == 0x02u) {
        if (vbe->saved_state.valid != 0u) {
            vbe_restore_snapshot(dos, vbe, &vbe->saved_state);
        }
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    }
    vbe_set_ax(r, NV9X_VBE_FAIL);
    return -EINVAL;
}

static int vbe_fn_4f05(nv9x_device_t *dev, nv9x_dos_state_t *dos,
                       nv9x_vbe_state_t *vbe, nv9x_x86_regs_t *r)
{
    uint8_t bh = (uint8_t)((r->ebx >> 8) & 0xFFu);
    uint8_t bl = (uint8_t)(r->ebx & 0xFFu);
    uint32_t max_banks = vbe_total_mem_64k(dev);

    if (bl != 0x00u) {
        /* Only Window A (00h) is supported. */
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -EINVAL;
    }
    if (bh == 0x00u) {
        uint16_t bank = (uint16_t)(r->edx & 0xFFFFu);
        if ((uint32_t)bank >= max_banks) {
            vbe_set_ax(r, NV9X_VBE_FAIL);
            return -ERANGE;
        }
        vbe->bank_idx = bank;
        vbe->bank_byte_off = (uint32_t)bank * 65536u;
        dos->vbe_bank_idx = (uint32_t)bank;
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    }
    if (bh == 0x01u) {
        r->edx = (r->edx & 0xFFFF0000u) | (uint32_t)vbe->bank_idx;
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    }
    vbe_set_ax(r, NV9X_VBE_FAIL);
    return -EINVAL;
}

static int vbe_fn_4f06(nv9x_device_t *dev, nv9x_dos_state_t *dos,
                       nv9x_vbe_state_t *vbe, nv9x_x86_regs_t *r)
{
    uint8_t bl = (uint8_t)(r->ebx & 0xFFu);
    uint32_t bpp_bytes = vbe->bytes_per_pixel;
    uint32_t vram_bytes = vbe_vram_bytes(dev);
    uint32_t max_pitch = 32768u;
    uint32_t min_pitch;
    uint32_t new_pitch;
    uint32_t max_lines;

    if (bpp_bytes == 0u || vbe->cur_width == 0u) {
        vbe_set_ax(r, NV9X_VBE_INVALID_MODE);
        return -EINVAL;
    }
    min_pitch = vbe->cur_width * bpp_bytes;

    if (bl == 0x00u) {
        uint32_t req_px = r->ecx & 0xFFFFu;
        if (req_px > (max_pitch / bpp_bytes)) {
            vbe_set_ax(r, NV9X_VBE_UNSUPPORTED);
            return -ERANGE;
        }
        new_pitch = req_px * bpp_bytes;
        if (new_pitch < min_pitch) {
            new_pitch = min_pitch;
        }
        vbe->bytes_per_scanline = new_pitch;
        vbe->pixels_per_scanline = new_pitch / bpp_bytes;
        dos->vbe_pitch_bytes = new_pitch;
    } else if (bl == 0x02u) {
        uint32_t req_bytes = r->ecx & 0xFFFFu;
        if (req_bytes > max_pitch) {
            vbe_set_ax(r, NV9X_VBE_UNSUPPORTED);
            return -ERANGE;
        }
        new_pitch = ((req_bytes + bpp_bytes - 1u) / bpp_bytes) * bpp_bytes;
        if (new_pitch < min_pitch) {
            new_pitch = min_pitch;
        }
        vbe->bytes_per_scanline = new_pitch;
        vbe->pixels_per_scanline = new_pitch / bpp_bytes;
        dos->vbe_pitch_bytes = new_pitch;
    } else if (bl == 0x03u) {
        uint32_t max_px = max_pitch / bpp_bytes;
        max_lines = (vbe->bytes_per_scanline > 0u)
                        ? (vram_bytes / vbe->bytes_per_scanline)
                        : 0u;
        if (max_lines > 65535u) {
            max_lines = 65535u;
        }
        r->ebx = (r->ebx & 0xFFFF0000u) | (max_px * bpp_bytes);
        r->ecx = (r->ecx & 0xFFFF0000u) | max_px;
        r->edx = (r->edx & 0xFFFF0000u) | max_lines;
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    } else if (bl != 0x01u) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -EINVAL;
    }

    max_lines = (vbe->bytes_per_scanline > 0u)
                    ? (vram_bytes / vbe->bytes_per_scanline)
                    : 0u;
    if (max_lines > 65535u) {
        max_lines = 65535u;
    }
    vbe->max_scanlines = max_lines;
    r->ebx = (r->ebx & 0xFFFF0000u) | (vbe->bytes_per_scanline & 0xFFFFu);
    r->ecx = (r->ecx & 0xFFFF0000u) | (vbe->pixels_per_scanline & 0xFFFFu);
    r->edx = (r->edx & 0xFFFF0000u) | (max_lines & 0xFFFFu);
    vbe_set_ax(r, NV9X_VBE_OK);
    return 0;
}

static int vbe_fn_4f07(nv9x_device_t *dev, nv9x_dos_state_t *dos,
                       nv9x_vbe_state_t *vbe, nv9x_x86_regs_t *r)
{
    uint8_t bl = (uint8_t)(r->ebx & 0xFFu);
    uint32_t vram_bytes = vbe_vram_bytes(dev);
    uint32_t pitch = vbe->bytes_per_scanline;
    uint32_t bpp_bytes = vbe->bytes_per_pixel;
    int rc;

    if (pitch == 0u || bpp_bytes == 0u) {
        vbe_set_ax(r, NV9X_VBE_INVALID_MODE);
        return -EINVAL;
    }

    if (bl == 0x01u) {
        r->ebx = (r->ebx & 0xFFFF00FFu);
        r->ecx = (r->ecx & 0xFFFF0000u) | (vbe->display_start_x & 0xFFFFu);
        r->edx = (r->edx & 0xFFFF0000u) | (vbe->display_start_y & 0xFFFFu);
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    }

    if (bl == 0x04u) {
        r->ecx = (r->ecx & 0xFFFF0000u) | (vbe->flip_pending ? 0u : 1u);
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    }

    if (bl == 0x00u || bl == 0x80u) {
        uint32_t x = r->ecx & 0xFFFFu;
        uint32_t y = r->edx & 0xFFFFu;
        uint64_t off64 = ((uint64_t)y * (uint64_t)pitch) +
                         ((uint64_t)x * (uint64_t)bpp_bytes);
        uint32_t old_dos_start;

        if (off64 >= (uint64_t)vram_bytes) {
            vbe_set_ax(r, NV9X_VBE_FAIL);
            return -ERANGE;
        }
        old_dos_start = dos->display_start_byte_off;
        dos->display_start_byte_off = (uint32_t)off64;
        rc = vbe_present_if_fullscreen(dev, dos);
        if (rc != 0) {
            dos->display_start_byte_off = old_dos_start;
            vbe_set_ax(r, NV9X_VBE_FAIL);
            return rc;
        }
        vbe->display_start_x = x;
        vbe->display_start_y = y;
        vbe->display_start_byte_off = (uint32_t)off64;
        vbe->flip_pending = 0u;
        vbe->flip_occurred = 1u;
        dos->page_flip_count += 1u;
        if (bl == 0x80u) {
            vbe->vsync_flip_count += 1u;
        }
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    }

    if (bl == 0x02u || bl == 0x82u) {
        uint32_t byte_off = r->ecx;
        int is_live_fullscreen;
        uint32_t old_dos_start;

        if (byte_off >= vram_bytes) {
            vbe_set_ax(r, NV9X_VBE_FAIL);
            return -ERANGE;
        }
        is_live_fullscreen = (dos->in_dos_fullscreen != 0u &&
                              dos->dos3d_ready != 0u &&
                              dev->gsp_ready != 0u) ? 1 : 0;
        if (is_live_fullscreen) {
            old_dos_start = dos->display_start_byte_off;
            dos->display_start_byte_off = byte_off;
            rc = vbe_present_if_fullscreen(dev, dos);
            if (rc != 0) {
                dos->display_start_byte_off = old_dos_start;
                vbe_set_ax(r, NV9X_VBE_FAIL);
                return rc;
            }
            vbe->flip_pending = 0u;
            vbe->flip_occurred = 1u;
        } else {
            dos->display_start_byte_off = byte_off;
            vbe->flip_pending = 1u;
            vbe->flip_occurred = 0u;
        }
        vbe->scheduled_start_byte_off = byte_off;
        vbe->display_start_byte_off = byte_off;
        vbe->display_start_y = byte_off / pitch;
        vbe->display_start_x = (byte_off % pitch) / bpp_bytes;
        dos->page_flip_count += 1u;
        if (bl == 0x82u) {
            vbe->vsync_flip_count += 1u;
        }
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    }

    vbe_set_ax(r, NV9X_VBE_FAIL);
    return -EINVAL;
}

static int vbe_fn_4f08(nv9x_dos_state_t *dos, nv9x_vbe_state_t *vbe,
                       nv9x_x86_regs_t *r)
{
    uint8_t bl = (uint8_t)(r->ebx & 0xFFu);
    uint8_t bh = (uint8_t)((r->ebx >> 8) & 0xFFu);
    uint32_t i;
    uint32_t c;

    if (bl == 0x00u) {
        if (bh != 6u && bh != 8u) {
            vbe_set_ax(r, NV9X_VBE_FAIL);
            return -EINVAL;
        }
        if (bh != vbe->dac_bits) {
            for (i = 0u; i < 256u; ++i) {
                for (c = 0u; c < 3u; ++c) {
                    uint8_t v = vbe->palette_buf[i][c];
                    if (bh == 8u) {
                        vbe->palette_buf[i][c] = (uint8_t)((v << 2) | (v >> 4));
                    } else {
                        vbe->palette_buf[i][c] = (uint8_t)(v >> 2);
                    }
                }
            }
            vbe->dac_bits = bh;
            dos->dac_dirty = 1u;
            dos->dac_generation += 1u;
        }
    } else if (bl != 0x01u) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -EINVAL;
    }

    r->ebx = (r->ebx & 0xFFFF00FFu) | ((uint32_t)vbe->dac_bits << 8);
    vbe_set_ax(r, NV9X_VBE_OK);
    return 0;
}

static int vbe_fn_4f09(nv9x_dos_state_t *dos, nv9x_vbe_state_t *vbe,
                       nv9x_x86_regs_t *r)
{
    uint8_t bl = (uint8_t)(r->ebx & 0xFFu);
    uint32_t count = r->ecx & 0xFFFFu;
    uint32_t first = r->edx & 0xFFFFu;
    uint32_t bytes_needed = count * 4u;
    uint32_t i;

    if (bl == 0x02u || bl == 0x03u) {
        vbe_set_ax(r, NV9X_VBE_UNSUPPORTED);
        return -ENOSYS;
    }
    if (bl != 0x00u && bl != 0x01u && bl != 0x80u) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -EINVAL;
    }
    if ((first + count) > 256u) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -ERANGE;
    }

    if (bl == 0x01u) {
        if (vbe->user_buf != NULL && count > 0u) {
            if (vbe->user_buf_len < bytes_needed) {
                vbe_set_ax(r, NV9X_VBE_FAIL);
                return -EINVAL;
            }
            memcpy(vbe->user_buf, &vbe->palette_buf[first][0], (size_t)bytes_needed);
        }
        vbe_set_ax(r, NV9X_VBE_OK);
        return 0;
    }

    if (vbe->user_buf != NULL && count > 0u) {
        if (vbe->user_buf_len < bytes_needed) {
            vbe_set_ax(r, NV9X_VBE_FAIL);
            return -EINVAL;
        }
        memcpy(&vbe->palette_buf[first][0], vbe->user_buf, (size_t)bytes_needed);
    }

    for (i = 0u; i < count; ++i) {
        uint32_t idx = first + i;
        uint8_t b = vbe->palette_buf[idx][0];
        uint8_t g = vbe->palette_buf[idx][1];
        uint8_t red = vbe->palette_buf[idx][2];

        if (vbe->dac_bits == 6u) {
            b &= 0x3Fu;
            g &= 0x3Fu;
            red &= 0x3Fu;
            vbe->palette_buf[idx][0] = b;
            vbe->palette_buf[idx][1] = g;
            vbe->palette_buf[idx][2] = red;
            dos->dac_lut[idx][0] = red;
            dos->dac_lut[idx][1] = g;
            dos->dac_lut[idx][2] = b;
        } else {
            dos->dac_lut[idx][0] = (uint8_t)(red >> 2);
            dos->dac_lut[idx][1] = (uint8_t)(g >> 2);
            dos->dac_lut[idx][2] = (uint8_t)(b >> 2);
        }
        vbe->palette_buf[idx][3] = 0u;
    }

    if (bl == 0x80u) {
        vbe->vsync_pal_count += 1u;
    }
    dos->dac_dirty = 1u;
    dos->dac_generation += 1u;
    vbe_set_ax(r, NV9X_VBE_OK);
    return 0;
}

static int vbe_fn_4f0a(nv9x_vbe_state_t *vbe, nv9x_x86_regs_t *r)
{
    uint8_t bl = (uint8_t)(r->ebx & 0xFFu);
    uint32_t sz = nv9x_vbe_pm_table_size;

    if (bl != 0x00u) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -EINVAL;
    }
    if (sz == 0u || sz > (uint32_t)sizeof(vbe->pm_table_buf)) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -ENOSPC;
    }

    memcpy(vbe->pm_table_buf, nv9x_vbe_pm_table_blob, (size_t)sz);
    vbe->pm_table_len = sz;
    if (vbe->user_buf != NULL) {
        if (vbe->user_buf_len < sz) {
            vbe_set_ax(r, NV9X_VBE_FAIL);
            return -EINVAL;
        }
        memcpy(vbe->user_buf, nv9x_vbe_pm_table_blob, (size_t)sz);
    }

    r->es = 0xC000u;
    r->edi = 0x0000u;
    r->ecx = (r->ecx & 0xFFFF0000u) | (sz & 0xFFFFu);
    vbe_set_ax(r, NV9X_VBE_OK);
    return 0;
}

static int vbe_fn_4f0b(nv9x_device_t *dev, nv9x_vbe_state_t *vbe,
                       nv9x_x86_regs_t *r)
{
    uint8_t bl = (uint8_t)(r->ebx & 0xFFu);
    uint16_t mode_id = (uint16_t)(r->edx & NV9X_VBE_MODE_NUM_MASK);
    const nv9x_vbe_mode_def_t *m = vbe_find_mode(mode_id);
    uint32_t hz;
    uint32_t pclk;

    if (bl != 0x00u) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -EINVAL;
    }
    if (m == NULL) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -ENOENT;
    }

    hz = vbe_native_refresh_hz(dev);
    pclk = vbe_compute_pixel_clock((uint32_t)m->width, (uint32_t)m->height, hz);
    vbe->native_refresh_hz = hz;
    vbe->last_pixel_clock_hz = pclk;

    r->ecx = pclk;
    vbe_set_ax(r, NV9X_VBE_OK);
    return 0;
}

int nv9x_vbe_dispatch(nv9x_device_t *dev, nv9x_x86_regs_t *r)
{
    nv9x_dos_state_t *dos;
    nv9x_vbe_state_t *vbe;
    uint16_t ax;

    if (dev == NULL || r == NULL) {
        return -EINVAL;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -ENOSPC;
    }
    vbe = nv9x_vbe_acquire(dev);
    if (vbe == NULL) {
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -ENOSPC;
    }

    ax = (uint16_t)(r->eax & 0xFFFFu);
    switch (ax) {
    case 0x4F00u: return vbe_fn_4f00(dev, vbe, r);
    case 0x4F01u: return vbe_fn_4f01(dev, vbe, r);
    case 0x4F02u: return vbe_fn_4f02(dev, dos, vbe, r);
    case 0x4F03u: return vbe_fn_4f03(vbe, r);
    case 0x4F04u: return vbe_fn_4f04(dos, vbe, r);
    case 0x4F05u: return vbe_fn_4f05(dev, dos, vbe, r);
    case 0x4F06u: return vbe_fn_4f06(dev, dos, vbe, r);
    case 0x4F07u: return vbe_fn_4f07(dev, dos, vbe, r);
    case 0x4F08u: return vbe_fn_4f08(dos, vbe, r);
    case 0x4F09u: return vbe_fn_4f09(dos, vbe, r);
    case 0x4F0Au: return vbe_fn_4f0a(vbe, r);
    case 0x4F0Bu: return vbe_fn_4f0b(dev, vbe, r);
    default:
        vbe_set_ax(r, NV9X_VBE_FAIL);
        return -ENOSYS;
    }
}

uint8_t nv9x_vbe_io_in(nv9x_device_t *dev, uint16_t port)
{
    nv9x_vbe_state_t *vbe;

    if (dev == NULL) {
        return 0xFFu;
    }
    vbe = nv9x_vbe_acquire(dev);
    if (vbe == NULL) {
        return 0xFFu;
    }
    if (port == NV9X_VBE_IO_PORT_INDEX) {
        return vbe->io_index;
    }
    if (port != NV9X_VBE_IO_PORT_DATA) {
        return 0xFFu;
    }

    switch (vbe->io_index) {
    case NV9X_VBE_IO_INDEX_BANK_LO:
        return vbe->io_bank_lo_latch;
    case NV9X_VBE_IO_INDEX_BANK_HI:
        return (uint8_t)((vbe->bank_idx >> 8) & 0xFFu);
    case NV9X_VBE_IO_INDEX_START_B0:
        return vbe->io_start_latch[0];
    case NV9X_VBE_IO_INDEX_START_B1:
        return vbe->io_start_latch[1];
    case NV9X_VBE_IO_INDEX_START_B2:
        return vbe->io_start_latch[2];
    case NV9X_VBE_IO_INDEX_START_B3:
        return vbe->io_start_latch[3];
    case NV9X_VBE_IO_INDEX_START_COMMIT:
        return vbe->io_start_commit_flags;
    default:
        return 0u;
    }
}

void nv9x_vbe_io_out(nv9x_device_t *dev, uint16_t port, uint8_t val)
{
    nv9x_dos_state_t *dos;
    nv9x_vbe_state_t *vbe;

    if (dev == NULL) {
        return;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return;
    }
    vbe = nv9x_vbe_acquire(dev);
    if (vbe == NULL) {
        return;
    }
    if (port == NV9X_VBE_IO_PORT_INDEX) {
        vbe->io_index = val;
        return;
    }
    if (port != NV9X_VBE_IO_PORT_DATA) {
        return;
    }

    switch (vbe->io_index) {
    case NV9X_VBE_IO_INDEX_BANK_LO:
        vbe->io_bank_lo_latch = val;
        break;
    case NV9X_VBE_IO_INDEX_BANK_HI: {
        uint16_t bank = (uint16_t)(((uint16_t)val << 8) |
                                   (uint16_t)vbe->io_bank_lo_latch);
        if ((uint32_t)bank < vbe_total_mem_64k(dev)) {
            vbe->bank_idx = bank;
            vbe->bank_byte_off = (uint32_t)bank * 65536u;
            dos->vbe_bank_idx = (uint32_t)bank;
        }
        break;
    }
    case NV9X_VBE_IO_INDEX_START_B0:
        vbe->io_start_latch[0] = val;
        break;
    case NV9X_VBE_IO_INDEX_START_B1:
        vbe->io_start_latch[1] = val;
        break;
    case NV9X_VBE_IO_INDEX_START_B2:
        vbe->io_start_latch[2] = val;
        break;
    case NV9X_VBE_IO_INDEX_START_B3:
        vbe->io_start_latch[3] = val;
        break;
    case NV9X_VBE_IO_INDEX_START_COMMIT: {
        uint32_t start = ((uint32_t)vbe->io_start_latch[0]) |
                         ((uint32_t)vbe->io_start_latch[1] << 8) |
                         ((uint32_t)vbe->io_start_latch[2] << 16) |
                         ((uint32_t)vbe->io_start_latch[3] << 24);
        uint32_t old_dos_start;
        int rc;

        if (start >= vbe_vram_bytes(dev)) {
            break;
        }
        old_dos_start = dos->display_start_byte_off;
        dos->display_start_byte_off = start;
        rc = vbe_present_if_fullscreen(dev, dos);
        if (rc != 0) {
            dos->display_start_byte_off = old_dos_start;
            break;
        }
        vbe->io_start_commit_flags = val;
        vbe->display_start_byte_off = start;
        if (vbe->bytes_per_scanline > 0u && vbe->bytes_per_pixel > 0u) {
            vbe->display_start_y = start / vbe->bytes_per_scanline;
            vbe->display_start_x = (start % vbe->bytes_per_scanline) /
                                   vbe->bytes_per_pixel;
        }
        dos->display_start_addr = start;
        dos->crtc[0x0Cu] = (uint8_t)((start >> 8) & 0xFFu);
        dos->crtc[0x0Du] = (uint8_t)(start & 0xFFu);
        vbe->flip_pending = 0u;
        vbe->flip_occurred = 1u;
        dos->page_flip_count += 1u;
        if ((val & 0x80u) != 0u) {
            vbe->vsync_flip_count += 1u;
        }
        break;
    }
    default:
        break;
    }
}
