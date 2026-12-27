/* SPDX-License-Identifier: MIT */
/*
 * MiniVDD virtual INT 10h, VGA I/O port, 4x64 KB Mode-X planar shadow,
 * 3DAh retrace virtualization (native NVDisplay / 70 Hz virtual timer),
 * and atomic DOS <-> Windows desktop focus switch.
 *
 * Strictly zero calls to GPU VBIOS ROM (ops->real_vbios_int10) for Text,
 * Mode 13h, Mode-X, DAC, and font services.
 * Strictly integer-only (zero FP), zero malloc, stack frames <= 512 bytes.
 */

#include "vxd_platform.h"

#include <string.h>

typedef struct nv9x_minivdd_callbacks {
    int     (*int10)(nv9x_device_t *dev, nv9x_x86_regs_t *r);
    uint8_t (*io_in)(nv9x_device_t *dev, uint16_t port);
    void    (*io_out)(nv9x_device_t *dev, uint16_t port, uint8_t val);
    int     (*focus_switch)(nv9x_device_t *dev, uint32_t vm_id, int to_dos);
} nv9x_minivdd_callbacks_t;

static nv9x_minivdd_callbacks_t g_minivdd_callbacks = {
    nv9x_minivdd_int10,
    nv9x_minivdd_io_in,
    nv9x_minivdd_io_out,
    nv9x_minivdd_focus_switch
};

static const uint8_t g_ega16_dac[16][3] = {
    {  0u,  0u,  0u }, {  0u,  0u, 42u }, {  0u, 42u,  0u }, {  0u, 42u, 42u },
    { 42u,  0u,  0u }, { 42u,  0u, 42u }, { 42u, 21u,  0u }, { 42u, 42u, 42u },
    { 21u, 21u, 21u }, { 21u, 21u, 63u }, { 21u, 63u, 21u }, { 21u, 63u, 63u },
    { 63u, 21u, 21u }, { 63u, 21u, 63u }, { 63u, 63u, 21u }, { 63u, 63u, 63u }
};

static void dos_load_default_dac(nv9x_dos_state_t *dos)
{
    uint32_t i;

    for (i = 0u; i < 16u; ++i) {
        dos->dac_lut[i][0] = g_ega16_dac[i][0];
        dos->dac_lut[i][1] = g_ega16_dac[i][1];
        dos->dac_lut[i][2] = g_ega16_dac[i][2];
    }
    /* Grayscale ramp 16..31. */
    for (i = 16u; i < 32u; ++i) {
        uint8_t v = (uint8_t)(((i - 16u) * 63u) / 15u);
        dos->dac_lut[i][0] = v;
        dos->dac_lut[i][1] = v;
        dos->dac_lut[i][2] = v;
    }
    /* 6x6x6 RGB cube 32..247 (deterministic integer table). */
    for (i = 32u; i < 248u; ++i) {
        uint32_t idx = i - 32u;
        uint32_t r = idx / 36u;
        uint32_t g = (idx / 6u) % 6u;
        uint32_t b = idx % 6u;
        dos->dac_lut[i][0] = (uint8_t)((r * 63u) / 5u);
        dos->dac_lut[i][1] = (uint8_t)((g * 63u) / 5u);
        dos->dac_lut[i][2] = (uint8_t)((b * 63u) / 5u);
    }
    for (i = 248u; i < 256u; ++i) {
        dos->dac_lut[i][0] = 0u;
        dos->dac_lut[i][1] = 0u;
        dos->dac_lut[i][2] = 0u;
    }
    dos->dac_dirty = 1u;
    dos->dac_generation += 1u;
}

static void dos_mark_page_dirty(nv9x_dos_state_t *dos, uint32_t plane,
                                uint32_t offset)
{
    uint32_t page = (offset >> 12) & 0x0Fu;

    dos->dirty_plane_mask |= (uint8_t)(1u << plane);
    dos->dirty_page_mask[plane] |= (uint16_t)(1u << page);
    dos->dirty_any = 1u;
}

static void dos_update_start_addr(nv9x_dos_state_t *dos)
{
    uint32_t start = ((uint32_t)dos->crtc[0x0Cu] << 8) |
                     (uint32_t)dos->crtc[0x0Du];

    dos->display_start_addr = start;
    if (dos->unchained != 0u) {
        dos->display_start_byte_off = start * 4u;
    } else {
        dos->display_start_byte_off = start;
    }
}

static void dos_clear_all_planes(nv9x_dos_state_t *dos)
{
    uint32_t p;

    memset(dos->planes, 0, sizeof(dos->planes));
    dos->dirty_plane_mask = 0x0Fu;
    for (p = 0u; p < NV9X_DOS_PLANE_COUNT; ++p) {
        dos->dirty_page_mask[p] = 0xFFFFu;
    }
    dos->dirty_any = 1u;
}

static void dos_present_current_if_ready(nv9x_device_t *dev,
                                         nv9x_dos_state_t *dos)
{
    uint32_t dst_w;
    uint32_t dst_h;

    if (dos->in_dos_fullscreen == 0u ||
        dos->dos3d_ready == 0u || dev->gsp_ready == 0u) {
        return;
    }
    if (dos->cur_width == 0u || dos->cur_height == 0u) {
        return;
    }
    dst_w = (dev->active_width > 0u) ? dev->active_width : 1024u;
    dst_h = (dev->active_height > 0u) ? dev->active_height : 768u;
    (void)nv9x_dos3d_present_frame(dev, dos->cur_width, dos->cur_height,
                                   dos->cur_fmt, dst_w, dst_h);
}

static void dos_apply_mode(nv9x_device_t *dev, nv9x_dos_state_t *dos,
                           uint8_t mode_raw)
{
    uint8_t mode = (uint8_t)(mode_raw & 0x7Fu);
    int no_clear = ((mode_raw & 0x80u) != 0u) ? 1 : 0;
    uint32_t i;

    dos->current_mode = mode;
    dos->active_page = 0u;
    dos->ac_flip_flop = 0u;
    dos->crtc[0x0Cu] = 0u;
    dos->crtc[0x0Du] = 0u;
    dos->display_start_addr = 0u;
    dos->display_start_byte_off = 0u;

    for (i = 0u; i < 8u; ++i) {
        dos->cursor_row[i] = 0u;
        dos->cursor_col[i] = 0u;
    }

    switch (mode) {
    case 0x00u:
    case 0x01u:
        dos->misc_out = 0x67u;
        dos->seq[0x02] = 0x03u;
        dos->seq[0x04] = 0x02u;
        dos->gc[0x04] = 0x00u;
        dos->gc[0x05] = 0x10u;
        dos->gc[0x06] = 0x0Eu;
        dos->unchained = 0u;
        dos->text_cols = 40u;
        dos->text_rows = 25u;
        dos->char_height = 16u;
        dos->cur_width = (dev->cfg.dos_text_font != 0u) ? 320u : 360u;
        dos->cur_height = 400u;
        dos->cur_bpp = 4u;
        dos->cur_fmt = NV9X_DOS_FMT_TEXT_4BPP;
        if (!no_clear) {
            for (i = 0u; i < NV9X_DOS_TEXT_MEM_SIZE; i += 2u) {
                dos->text_mem[i] = 0x20u;
                dos->text_mem[i + 1u] = 0x07u;
            }
        }
        break;

    case 0x02u:
    case 0x03u:
    case 0x07u:
        dos->misc_out = (mode == 0x07u) ? 0x66u : 0x67u;
        dos->seq[0x02] = 0x03u;
        dos->seq[0x04] = 0x02u;
        dos->gc[0x04] = 0x00u;
        dos->gc[0x05] = 0x10u;
        dos->gc[0x06] = (mode == 0x07u) ? 0x0Au : 0x0Eu;
        dos->crtc[0x0Au] = 0x0Du;
        dos->crtc[0x0Bu] = 0x0Eu;
        dos->unchained = 0u;
        dos->text_cols = 80u;
        dos->text_rows = 25u;
        dos->char_height = 16u;
        dos->cur_width = (dev->cfg.dos_text_font != 0u) ? 640u : 720u;
        dos->cur_height = 400u;
        dos->cur_bpp = 4u;
        dos->cur_fmt = NV9X_DOS_FMT_TEXT_4BPP;
        if (!no_clear) {
            for (i = 0u; i < NV9X_DOS_TEXT_MEM_SIZE; i += 2u) {
                dos->text_mem[i] = 0x20u;
                dos->text_mem[i + 1u] = 0x07u;
            }
        }
        break;

    case 0x0Du:
        dos->misc_out = 0x63u;
        dos->seq[0x02] = 0x0Fu;
        dos->seq[0x04] = 0x06u;
        dos->gc[0x05] = 0x00u;
        dos->gc[0x06] = 0x05u;
        dos->unchained = 1u;
        dos->cur_width = 320u;
        dos->cur_height = 200u;
        dos->cur_bpp = 4u;
        dos->cur_fmt = NV9X_DOS_FMT_MODEX_PLANAR;
        if (!no_clear) {
            dos_clear_all_planes(dos);
        }
        break;

    case 0x0Eu:
        dos->misc_out = 0x63u;
        dos->seq[0x02] = 0x0Fu;
        dos->seq[0x04] = 0x06u;
        dos->gc[0x05] = 0x00u;
        dos->gc[0x06] = 0x05u;
        dos->unchained = 1u;
        dos->cur_width = 640u;
        dos->cur_height = 200u;
        dos->cur_bpp = 4u;
        dos->cur_fmt = NV9X_DOS_FMT_MODEX_PLANAR;
        if (!no_clear) {
            dos_clear_all_planes(dos);
        }
        break;

    case 0x10u:
        dos->misc_out = 0xA3u;
        dos->seq[0x02] = 0x0Fu;
        dos->seq[0x04] = 0x06u;
        dos->gc[0x05] = 0x00u;
        dos->gc[0x06] = 0x05u;
        dos->unchained = 1u;
        dos->cur_width = 640u;
        dos->cur_height = 350u;
        dos->cur_bpp = 4u;
        dos->cur_fmt = NV9X_DOS_FMT_MODEX_PLANAR;
        if (!no_clear) {
            dos_clear_all_planes(dos);
        }
        break;

    case 0x12u:
        dos->misc_out = 0xE3u;
        dos->seq[0x02] = 0x0Fu;
        dos->seq[0x04] = 0x06u;
        dos->gc[0x05] = 0x00u;
        dos->gc[0x06] = 0x05u;
        dos->unchained = 1u;
        dos->cur_width = 640u;
        dos->cur_height = 480u;
        dos->cur_bpp = 4u;
        dos->cur_fmt = NV9X_DOS_FMT_MODEX_PLANAR;
        if (!no_clear) {
            dos_clear_all_planes(dos);
        }
        break;

    case 0x13u:
        dos->misc_out = 0x63u;
        dos->seq[0x02] = 0x0Fu;
        dos->seq[0x04] = 0x0Eu; /* Chain-4 enabled */
        dos->gc[0x04] = 0x00u;
        dos->gc[0x05] = 0x40u;
        dos->gc[0x06] = 0x05u;
        dos->crtc[0x09] = 0x41u;
        dos->crtc[0x12] = 0x8Fu;
        dos->unchained = 0u;
        dos->cur_width = 320u;
        dos->cur_height = 200u;
        dos->cur_bpp = 8u;
        dos->cur_fmt = NV9X_DOS_FMT_INDEXED_8;
        dos_load_default_dac(dos);
        if (!no_clear) {
            dos_clear_all_planes(dos);
        }
        break;

    default:
        break;
    }

    dos_present_current_if_ready(dev, dos);
}

static uint32_t dos_text_cell_offset(const nv9x_dos_state_t *dos,
                                     uint8_t page, uint8_t row, uint8_t col)
{
    uint32_t page_stride = (uint32_t)dos->text_cols * (uint32_t)dos->text_rows * 2u;
    uint32_t eff_page = (uint32_t)(page & 0x07u);
    uint32_t off = (eff_page * page_stride) +
                   (((uint32_t)row * (uint32_t)dos->text_cols + (uint32_t)col) * 2u);

    if (off + 1u >= NV9X_DOS_TEXT_MEM_SIZE) {
        off = 0u;
    }
    return off;
}

static void dos_text_scroll_up(nv9x_dos_state_t *dos, uint8_t page, uint8_t attr)
{
    uint32_t row_bytes = (uint32_t)dos->text_cols * 2u;
    uint32_t page_off = (uint32_t)(page & 0x07u) * row_bytes * (uint32_t)dos->text_rows;
    uint32_t total = row_bytes * (uint32_t)dos->text_rows;
    uint32_t i;

    if (page_off + total > NV9X_DOS_TEXT_MEM_SIZE || row_bytes == 0u) {
        return;
    }
    for (i = 0u; i < (total - row_bytes); ++i) {
        dos->text_mem[page_off + i] = dos->text_mem[page_off + row_bytes + i];
    }
    for (i = 0u; i < row_bytes; i += 2u) {
        dos->text_mem[page_off + (total - row_bytes) + i] = 0x20u;
        dos->text_mem[page_off + (total - row_bytes) + i + 1u] = attr;
    }
}

static void dos_teletype_putc(nv9x_dos_state_t *dos, uint8_t page, uint8_t ch)
{
    uint8_t p = (uint8_t)(page & 0x07u);
    uint8_t row = dos->cursor_row[p];
    uint8_t col = dos->cursor_col[p];
    uint32_t off;

    if (ch == '\r') {
        col = 0u;
    } else if (ch == '\n') {
        row += 1u;
    } else if (ch == '\b') {
        if (col > 0u) {
            col -= 1u;
        }
    } else {
        off = dos_text_cell_offset(dos, p, row, col);
        dos->text_mem[off] = ch;
        col += 1u;
        if (col >= dos->text_cols) {
            col = 0u;
            row += 1u;
        }
    }
    if (row >= dos->text_rows) {
        dos_text_scroll_up(dos, p, 0x07u);
        row = (uint8_t)(dos->text_rows - 1u);
    }
    dos->cursor_row[p] = row;
    dos->cursor_col[p] = col;
}

int nv9x_minivdd_init(nv9x_device_t *dev)
{
    nv9x_dos_state_t *dos;
    int rc;

    if (dev == NULL || dev->ops == NULL) {
        return -EINVAL;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return -ENOSPC;
    }
    if (dos->minivdd_ready == 0u) {
        dos_load_default_dac(dos);
        dos_apply_mode(dev, dos, 0x03u);
        dos->minivdd_ready = 1u;
    }
    if (dos->vdd_registered == 0u && dev->ops->vdd_register != NULL) {
        rc = dev->ops->vdd_register(dev->ops->ctx, &g_minivdd_callbacks);
        if (rc != 0) {
            return rc;
        }
        dos->vdd_registered = 1u;
    }
    return 0;
}

int nv9x_minivdd_int10(nv9x_device_t *dev, nv9x_x86_regs_t *r)
{
    nv9x_dos_state_t *dos;
    uint16_t ax;
    uint8_t ah;
    uint8_t al;

    if (dev == NULL || r == NULL) {
        return -EINVAL;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return -ENOSPC;
    }

    ax = (uint16_t)(r->eax & 0xFFFFu);
    ah = (uint8_t)(ax >> 8);
    al = (uint8_t)(ax & 0xFFu);

    /* VESA VBE 4F00h..4F0Bh dispatch to vbe30.c. */
    if (ah == 0x4Fu) {
        return nv9x_vbe_dispatch(dev, r);
    }

    switch (ah) {
    case 0x00u: /* Set video mode (never invokes GPU VBIOS ROM). */
        dos_apply_mode(dev, dos, al);
        return 0;

    case 0x01u: /* Set cursor shape. */
        dos->crtc[0x0Au] = (uint8_t)((r->ecx >> 8) & 0x3Fu);
        dos->crtc[0x0Bu] = (uint8_t)(r->ecx & 0x1Fu);
        return 0;

    case 0x02u: { /* Set cursor position. */
        uint8_t page = (uint8_t)((r->ebx >> 8) & 0x07u);
        uint8_t row = (uint8_t)((r->edx >> 8) & 0xFFu);
        uint8_t col = (uint8_t)(r->edx & 0xFFu);
        uint16_t lin;
        if (row >= dos->text_rows) {
            row = (uint8_t)(dos->text_rows - 1u);
        }
        if (col >= dos->text_cols) {
            col = (uint8_t)(dos->text_cols - 1u);
        }
        dos->cursor_row[page] = row;
        dos->cursor_col[page] = col;
        lin = (uint16_t)((uint32_t)row * (uint32_t)dos->text_cols + (uint32_t)col);
        dos->crtc[0x0Eu] = (uint8_t)(lin >> 8);
        dos->crtc[0x0Fu] = (uint8_t)(lin & 0xFFu);
        return 0;
    }

    case 0x03u: { /* Get cursor position and shape. */
        uint8_t page = (uint8_t)((r->ebx >> 8) & 0x07u);
        r->ecx = (r->ecx & 0xFFFF0000u) |
                 ((uint32_t)dos->crtc[0x0Au] << 8) |
                 (uint32_t)dos->crtc[0x0Bu];
        r->edx = (r->edx & 0xFFFF0000u) |
                 ((uint32_t)dos->cursor_row[page] << 8) |
                 (uint32_t)dos->cursor_col[page];
        return 0;
    }

    case 0x05u: /* Select active display page. */
        dos->active_page = (uint8_t)(al & 0x07u);
        dos->display_start_addr = (uint32_t)dos->active_page *
                                  (uint32_t)dos->text_cols *
                                  (uint32_t)dos->text_rows;
        dos->display_start_byte_off = dos->display_start_addr * 2u;
        dos->crtc[0x0Cu] = (uint8_t)(dos->display_start_addr >> 8);
        dos->crtc[0x0Du] = (uint8_t)(dos->display_start_addr & 0xFFu);
        return 0;

    case 0x06u: /* Scroll active page up. */
    case 0x07u: /* Scroll active page down (minimal clear/scroll shadow). */
        if (al == 0u) {
            uint32_t i;
            uint8_t attr = (uint8_t)((r->ebx >> 8) & 0xFFu);
            for (i = 0u; i < NV9X_DOS_TEXT_MEM_SIZE; i += 2u) {
                dos->text_mem[i] = 0x20u;
                dos->text_mem[i + 1u] = attr;
            }
        } else if (ah == 0x06u) {
            dos_text_scroll_up(dos, dos->active_page,
                               (uint8_t)((r->ebx >> 8) & 0xFFu));
        }
        return 0;

    case 0x08u: { /* Read character and attribute at cursor. */
        uint8_t page = (uint8_t)((r->ebx >> 8) & 0x07u);
        uint32_t off = dos_text_cell_offset(dos, page,
                                            dos->cursor_row[page],
                                            dos->cursor_col[page]);
        r->eax = (r->eax & 0xFFFF0000u) |
                 ((uint32_t)dos->text_mem[off + 1u] << 8) |
                 (uint32_t)dos->text_mem[off];
        return 0;
    }

    case 0x09u: /* Write char and attribute at cursor. */
    case 0x0Au: { /* Write char only at cursor. */
        uint8_t page = (uint8_t)((r->ebx >> 8) & 0x07u);
        uint8_t attr = (uint8_t)(r->ebx & 0xFFu);
        uint32_t count = r->ecx & 0xFFFFu;
        uint32_t base = dos_text_cell_offset(dos, page,
                                             dos->cursor_row[page],
                                             dos->cursor_col[page]);
        uint32_t i;
        for (i = 0u; i < count && (base + (i * 2u) + 1u) < NV9X_DOS_TEXT_MEM_SIZE; ++i) {
            dos->text_mem[base + (i * 2u)] = al;
            if (ah == 0x09u) {
                dos->text_mem[base + (i * 2u) + 1u] = attr;
            }
        }
        return 0;
    }

    case 0x0Eu: /* Teletype output. */
        dos_teletype_putc(dos, (uint8_t)((r->ebx >> 8) & 0x07u), al);
        return 0;

    case 0x0Fu: /* Get current video mode. */
        r->eax = (r->eax & 0xFFFF0000u) |
                 ((uint32_t)dos->text_cols << 8) |
                 (uint32_t)dos->current_mode;
        r->ebx = (r->ebx & 0xFFFF00FFu) | ((uint32_t)dos->active_page << 8);
        return 0;

    case 0x10u: /* Palette / DAC registers. */
        switch (al) {
        case 0x00u: /* Set single palette reg. */
            if ((r->ebx & 0xFFu) < 16u) {
                dos->ac[r->ebx & 0x0Fu] = (uint8_t)((r->ebx >> 8) & 0x3Fu);
            }
            return 0;
        case 0x01u: /* Set overscan/border. */
            dos->ac[0x11u] = (uint8_t)((r->ebx >> 8) & 0x3Fu);
            return 0;
        case 0x07u: /* Read single palette reg. */
            if ((r->ebx & 0xFFu) < 16u) {
                r->ebx = (r->ebx & 0xFFFF00FFu) |
                         ((uint32_t)dos->ac[r->ebx & 0x0Fu] << 8);
            }
            return 0;
        case 0x10u: { /* Set individual DAC color register. */
            uint8_t idx = (uint8_t)(r->ebx & 0xFFu);
            dos->dac_lut[idx][0] = (uint8_t)((r->edx >> 8) & 0x3Fu);
            dos->dac_lut[idx][1] = (uint8_t)((r->ecx >> 8) & 0x3Fu);
            dos->dac_lut[idx][2] = (uint8_t)(r->ecx & 0x3Fu);
            dos->dac_dirty = 1u;
            dos->dac_generation += 1u;
            return 0;
        }
        case 0x12u: /* Set block of DAC regs (ES:DX not dereferenced in Ring-0 mock). */
        case 0x17u: /* Read block of DAC regs. */
            dos->dac_dirty = 1u;
            dos->dac_generation += 1u;
            return 0;
        case 0x15u: { /* Read individual DAC color register. */
            uint8_t idx = (uint8_t)(r->ebx & 0xFFu);
            r->edx = (r->edx & 0xFFFF00FFu) | ((uint32_t)dos->dac_lut[idx][0] << 8);
            r->ecx = (r->ecx & 0xFFFF0000u) |
                     ((uint32_t)dos->dac_lut[idx][1] << 8) |
                     (uint32_t)dos->dac_lut[idx][2];
            return 0;
        }
        case 0x1Au: /* Get/Set color page state. */
            if ((r->ebx & 0xFFu) != 0u) {
                r->ebx = (r->ebx & 0xFFFF0000u);
            }
            return 0;
        case 0x1Bu: { /* Sum color values to grayscale (integer-only). */
            uint32_t start = r->ebx & 0xFFu;
            uint32_t count = r->ecx & 0xFFFFu;
            uint32_t i;
            for (i = 0u; i < count && (start + i) < 256u; ++i) {
                uint32_t idx = start + i;
                uint32_t gray = ((uint32_t)dos->dac_lut[idx][0] * 30u +
                                 (uint32_t)dos->dac_lut[idx][1] * 59u +
                                 (uint32_t)dos->dac_lut[idx][2] * 11u) / 100u;
                if (gray > 63u) {
                    gray = 63u;
                }
                dos->dac_lut[idx][0] = (uint8_t)gray;
                dos->dac_lut[idx][1] = (uint8_t)gray;
                dos->dac_lut[idx][2] = (uint8_t)gray;
            }
            dos->dac_dirty = 1u;
            dos->dac_generation += 1u;
            return 0;
        }
        default:
            return 0;
        }

    case 0x11u: /* Character generator / ROM fonts (synthetic, zero VBIOS). */
        switch (al) {
        case 0x01u:
        case 0x11u:
            dos->char_height = 14u;
            dos->text_rows = 28u;
            dos->crtc[0x09] = 0x0Du;
            return 0;
        case 0x02u:
        case 0x12u:
            dos->char_height = 8u;
            dos->text_rows = 50u;
            dos->crtc[0x09] = 0x07u;
            return 0;
        case 0x04u:
        case 0x14u:
            dos->char_height = 16u;
            dos->text_rows = 25u;
            dos->crtc[0x09] = 0x0Fu;
            return 0;
        case 0x30u: {
            uint8_t bh = (uint8_t)((r->ebx >> 8) & 0xFFu);
            uint16_t h = 16u;
            if (bh == 0x02u) {
                h = 14u;
            } else if (bh == 0x03u || bh == 0x04u) {
                h = 8u;
            }
            r->ecx = (r->ecx & 0xFFFF0000u) | (uint32_t)h;
            r->edx = (r->edx & 0xFFFFFF00u) |
                     (uint32_t)((dos->text_rows > 0u) ? (dos->text_rows - 1u) : 24u);
            r->es = 0xC000u;
            r->edi = 0u;
            return 0;
        }
        default:
            return 0;
        }

    case 0x12u: /* Alternate function select. */
        if ((r->ebx & 0xFFu) == 0x10u) {
            r->ebx = (r->ebx & 0xFFFF0000u) | 0x0003u; /* Color, 256 KB VGA */
            r->ecx = (r->ecx & 0xFFFF0000u) | 0x0009u;
        } else if ((r->ebx & 0xFFu) == 0x30u || (r->ebx & 0xFFu) == 0x31u ||
                   (r->ebx & 0xFFu) == 0x32u || (r->ebx & 0xFFu) == 0x33u ||
                   (r->ebx & 0xFFu) == 0x34u || (r->ebx & 0xFFu) == 0x36u) {
            r->eax = (r->eax & 0xFFFFFF00u) | 0x12u;
        }
        return 0;

    case 0x13u: /* Write string (safe no-op without real-mode ES:BP deref). */
        return 0;

    case 0x1Au: /* Display Combination Code. */
        if (al == 0x00u) {
            r->eax = (r->eax & 0xFFFFFF00u) | 0x1Au;
            r->ebx = (r->ebx & 0xFFFF0000u) | 0x0008u; /* VGA color analog */
        } else if (al == 0x01u) {
            r->eax = (r->eax & 0xFFFFFF00u) | 0x1Au;
        }
        return 0;

    default:
        /* Synthetic stub: never invoke ops->real_vbios_int10 for standard VGA. */
        return 0;
    }
}

uint8_t nv9x_minivdd_io_in(nv9x_device_t *dev, uint16_t port)
{
    nv9x_dos_state_t *dos;

    if (dev == NULL) {
        return 0xFFu;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return 0xFFu;
    }

    switch (port) {
    case 0x03C1u:
        if (dos->ac_idx < 24u) {
            return dos->ac[dos->ac_idx];
        }
        return 0u;

    case 0x03C4u:
        return dos->seq_idx;

    case 0x03C5u:
        if (dos->seq_idx < 8u) {
            return dos->seq[dos->seq_idx];
        }
        return 0u;

    case 0x03C7u:
        return dos->dac_state;

    case 0x03C8u:
        return dos->dac_wr_idx;

    case 0x03C9u: {
        uint8_t val = dos->dac_lut[dos->dac_rd_idx][dos->dac_rd_comp];
        dos->dac_rd_comp += 1u;
        if (dos->dac_rd_comp >= 3u) {
            dos->dac_rd_comp = 0u;
            dos->dac_rd_idx = (uint8_t)(dos->dac_rd_idx + 1u);
        }
        return val;
    }

    case 0x03CCu:
        return dos->misc_out;

    case 0x03CEu:
        return dos->gc_idx;

    case 0x03CFu:
        if (dos->gc_idx < 16u) {
            return dos->gc[dos->gc_idx];
        }
        return 0u;

    case 0x03B4u:
    case 0x03D4u:
        return dos->crtc_idx;

    case 0x03B5u:
    case 0x03D5u:
        if (dos->crtc_idx < 32u) {
            return dos->crtc[dos->crtc_idx];
        }
        return 0u;

    case 0x03BAu:
    case 0x03DAu: {
        uint32_t in_vblank = 0u;
        uint32_t in_hsync;
        uint8_t status;

        /* Reading 3DAh resets the Attribute Controller flip-flop to index mode. */
        dos->ac_flip_flop = 0u;

        if (dev->cfg.vga_retrace_mode == 0u) {
            uint32_t line = nv9x_disp_get_scanline(dev);
            uint32_t vactive = 1440u;
            if (dev->disp != NULL) {
                const nv9x_disp_state_t *disp = (const nv9x_disp_state_t *)dev->disp;
                if (disp->phys_height > 0u) {
                    vactive = disp->phys_height;
                }
            } else if (dev->active_height > 0u) {
                vactive = dev->active_height;
            }
            in_vblank = (line >= vactive) ? 1u : 0u;
        } else {
            uint64_t now_ms;
            uint32_t phase_milli;
            if (dev->ops != NULL && dev->ops->now_ms != NULL) {
                now_ms = dev->ops->now_ms(dev->ops->ctx);
            } else {
                now_ms = dos->virtual_tick_ms;
                dos->virtual_tick_ms += 1ULL;
            }
            /* Deterministic integer 70 Hz phase in [0..999] with zero FP drift. */
            phase_milli = (uint32_t)((now_ms * 70ULL) % 1000ULL);
            in_vblank = (phase_milli >= NV9X_DOS_VBLANK_THRESHOLD_MILLI) ? 1u : 0u;
        }

        dos->hsync_phase ^= 1u;
        in_hsync = (in_vblank != 0u) ? 1u : (uint32_t)dos->hsync_phase;
        status = (uint8_t)((in_vblank != 0u ? 0x08u : 0x00u) |
                           (in_hsync != 0u ? 0x01u : 0x00u));
        dos->last_retrace_status = status;
        return status;
    }

    case NV9X_VBE_IO_PORT_INDEX:
    case NV9X_VBE_IO_PORT_DATA:
        return nv9x_vbe_io_in(dev, port);

    default:
        return 0xFFu;
    }
}

void nv9x_minivdd_io_out(nv9x_device_t *dev, uint16_t port, uint8_t val)
{
    nv9x_dos_state_t *dos;

    if (dev == NULL) {
        return;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return;
    }

    switch (port) {
    case NV9X_VBE_IO_PORT_INDEX:
    case NV9X_VBE_IO_PORT_DATA:
        nv9x_vbe_io_out(dev, port, val);
        break;

    case 0x03C0u:
        if (dos->ac_flip_flop == 0u) {
            dos->ac_idx = (uint8_t)(val & 0x1Fu);
            dos->ac_flip_flop = 1u;
        } else {
            if (dos->ac_idx < 24u) {
                dos->ac[dos->ac_idx] = val;
            }
            dos->ac_flip_flop = 0u;
        }
        break;

    case 0x03C2u:
        dos->misc_out = val;
        break;

    case 0x03C4u:
        dos->seq_idx = val;
        break;

    case 0x03C5u:
        if (dos->seq_idx < 8u) {
            dos->seq[dos->seq_idx] = val;
            if (dos->seq_idx == 0x04u) {
                /* Bit 3 (0x08) clear disables Chain-4 -> unchained planar Mode-X. */
                dos->unchained = ((val & 0x08u) == 0u) ? 1u : 0u;
                if (dos->current_mode == 0x13u) {
                    dos->cur_fmt = (dos->unchained != 0u)
                                       ? NV9X_DOS_FMT_MODEX_PLANAR
                                       : NV9X_DOS_FMT_INDEXED_8;
                }
                dos_update_start_addr(dos);
            }
        }
        break;

    case 0x03C7u:
        dos->dac_rd_idx = val;
        dos->dac_rd_comp = 0u;
        dos->dac_state = 0x03u;
        break;

    case 0x03C8u:
        dos->dac_wr_idx = val;
        dos->dac_wr_comp = 0u;
        dos->dac_state = 0x00u;
        break;

    case 0x03C9u:
        dos->dac_lut[dos->dac_wr_idx][dos->dac_wr_comp] = (uint8_t)(val & 0x3Fu);
        dos->dac_wr_comp += 1u;
        if (dos->dac_wr_comp >= 3u) {
            dos->dac_wr_comp = 0u;
            dos->dac_wr_idx = (uint8_t)(dos->dac_wr_idx + 1u);
        }
        dos->dac_dirty = 1u;
        dos->dac_generation += 1u;
        break;

    case 0x03CEu:
        dos->gc_idx = val;
        break;

    case 0x03CFu:
        if (dos->gc_idx < 16u) {
            dos->gc[dos->gc_idx] = val;
        }
        break;

    case 0x03B4u:
    case 0x03D4u:
        dos->crtc_idx = val;
        break;

    case 0x03B5u:
    case 0x03D5u:
        if (dos->crtc_idx < 32u) {
            uint8_t idx = dos->crtc_idx;
            uint32_t old_start = dos->display_start_addr;

            dos->crtc[idx] = val;
            if (idx == 0x12u && dos->current_mode == 0x13u &&
                dos->unchained != 0u) {
                /* 480 scanlines doubled (0xDF) selects square-pixel 320x240 Mode-X. */
                dos->cur_height = (val == 0xDFu) ? 240u : 200u;
                dos->cur_fmt = NV9X_DOS_FMT_MODEX_PLANAR;
            } else if (idx == 0x0Cu || idx == 0x0Du) {
                dos_update_start_addr(dos);
                if (dos->display_start_addr != old_start) {
                    dos->page_flip_count += 1u;
                }
                if (dos->display_start_addr != old_start || dos->dirty_any != 0u) {
                    dos_present_current_if_ready(dev, dos);
                }
            }
        }
        break;

    default:
        break;
    }
}

void nv9x_minivdd_vga_write8(nv9x_device_t *dev, uint32_t offset, uint8_t val)
{
    nv9x_dos_state_t *dos;
    uint32_t off;

    if (dev == NULL) {
        return;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return;
    }

    if (offset >= 0xB8000u && offset < 0xB8000u + NV9X_DOS_TEXT_MEM_SIZE) {
        dos->text_mem[offset - 0xB8000u] = val;
        return;
    }
    if (offset >= 0xA0000u && offset < 0xA0000u + NV9X_DOS_PLANE_SIZE) {
        off = offset - 0xA0000u;
    } else if (offset < NV9X_DOS_PLANE_SIZE) {
        off = offset;
    } else {
        return;
    }

    if (dos->unchained != 0u) {
        uint8_t map_mask = (uint8_t)(dos->seq[0x02] & 0x0Fu);
        uint32_t p;
        for (p = 0u; p < NV9X_DOS_PLANE_COUNT; ++p) {
            if ((map_mask & (1u << p)) != 0u) {
                dos->planes[p][off] = val;
                dos_mark_page_dirty(dos, p, off);
            }
        }
    } else {
        /* Chain-4 Mode 13h distributes 64 KB linearly across 4x16 KB slots. */
        uint32_t p = off & 3u;
        uint32_t p_off = off >> 2;
        dos->planes[p][p_off] = val;
        dos_mark_page_dirty(dos, p, p_off);
    }
}

uint8_t nv9x_minivdd_vga_read8(nv9x_device_t *dev, uint32_t offset)
{
    nv9x_dos_state_t *dos;
    uint32_t off;

    if (dev == NULL) {
        return 0xFFu;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return 0xFFu;
    }

    if (offset >= 0xB8000u && offset < 0xB8000u + NV9X_DOS_TEXT_MEM_SIZE) {
        return dos->text_mem[offset - 0xB8000u];
    }
    if (offset >= 0xA0000u && offset < 0xA0000u + NV9X_DOS_PLANE_SIZE) {
        off = offset - 0xA0000u;
    } else if (offset < NV9X_DOS_PLANE_SIZE) {
        off = offset;
    } else {
        return 0xFFu;
    }

    if (dos->unchained != 0u) {
        uint32_t read_plane = (uint32_t)(dos->gc[0x04] & 0x03u);
        return dos->planes[read_plane][off];
    }
    return dos->planes[off & 3u][off >> 2];
}

int nv9x_minivdd_focus_switch(nv9x_device_t *dev, uint32_t vm_id,
                              int to_dos_fullscreen)
{
    nv9x_dos_state_t *dos;
    int rc;

    if (dev == NULL) {
        return -EINVAL;
    }
    dos = nv9x_dos_acquire(dev);
    if (dos == NULL) {
        return -ENOSPC;
    }

    dos->focus_switch_count += 1u;

    if (to_dos_fullscreen != 0) {
        dos->active_vm_id = vm_id;
        dos->in_dos_fullscreen = 1u;
        dos->active_scanout_off = dos->dos_bar1_off;
        dos_present_current_if_ready(dev, dos);
        return 0;
    }

    /* Restore desktop scanout 0x00000000 atomically; preserve BAR1_DOS shadow. */
    dos->in_dos_fullscreen = 0u;
    dos->active_scanout_off = NV9X_BAR1_SCANOUT_OFF;

    if (dev->disp != NULL) {
        const nv9x_disp_state_t *disp = (const nv9x_disp_state_t *)dev->disp;
        if (disp->active_mode.width > 0u && disp->active_mode.height > 0u) {
            rc = nv9x_disp_probe_and_modeset(dev,
                                             disp->active_mode.width,
                                             disp->active_mode.height,
                                             disp->active_mode.bpp,
                                             disp->active_mode.refresh_hz);
            if (rc != 0) {
                return rc;
            }
        }
        if (disp->cursor_uploaded != 0u) {
            rc = nv9x_disp_set_cursor(dev, disp->cursor_x, disp->cursor_y,
                                      NULL, (disp->cursor_visible != 0u) ? 1 : 0);
            if (rc != 0) {
                return rc;
            }
        }
        if (disp->gamma_valid != 0u) {
            /* Copy out via scratch to avoid overlapping memcpy in set_gamma_lut. */
            memcpy(&dos->gamma_restore_scratch, &disp->gamma_lut,
                   sizeof(dos->gamma_restore_scratch));
            rc = nv9x_disp_set_gamma_lut(dev, &dos->gamma_restore_scratch);
            if (rc != 0) {
                return rc;
            }
        }
    }

    dos->desktop_restored_count += 1u;
    return 0;
}
