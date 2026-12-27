/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_drv.h"
#include "nv9x_pci_ids.h"
#include "nv9x_mock_hw.h"
#include "vxd_platform.h"

#ifndef NV9X_SOURCE_DIR
#define NV9X_SOURCE_DIR "."
#endif

static uint32_t rd_le16(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static uint8_t *read_entire_file(const char *path, size_t *out_size)
{
    FILE *fp = fopen(path, "rb");
    long sz;
    uint8_t *buf;

    if (fp == NULL) {
        return NULL;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    sz = ftell(fp);
    if (sz <= 0) {
        fclose(fp);
        return NULL;
    }
    rewind(fp);
    buf = (uint8_t *)malloc((size_t)sz + 1u);
    if (buf == NULL) {
        fclose(fp);
        return NULL;
    }
    if (fread(buf, 1u, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    buf[sz] = '\0';
    fclose(fp);
    if (out_size != NULL) {
        *out_size = (size_t)sz;
    }
    return buf;
}

static void wr_le16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static void wr_le64(uint8_t *p, uint64_t v)
{
    wr_le32(p, (uint32_t)(v & 0xFFFFFFFFULL));
    wr_le32(p + 4, (uint32_t)(v >> 32));
}

static void wr_shdr64(uint8_t *sh, uint32_t name_off, uint32_t type,
                      uint64_t offset, uint64_t size)
{
    memset(sh, 0, 64u);
    wr_le32(sh + 0x00, name_off);
    wr_le32(sh + 0x04, type);
    wr_le64(sh + 0x18, offset);
    wr_le64(sh + 0x20, size);
}

static uint8_t *build_synthetic_gsp_fw(size_t *out_size)
{
    static const char shstrtab[] =
        "\0.shstrtab\0.fwversion\0.fwsignature_ga10x\0.fwimage\0";
    const char *ver_str = "570.144.00";
    const size_t shstr_off = 64u;
    const size_t shstr_sz = sizeof(shstrtab);
    const size_t ver_off = (shstr_off + shstr_sz + 15u) & ~15u;
    const size_t ver_sz = strlen(ver_str) + 1u;
    const size_t sig_off = (ver_off + ver_sz + 15u) & ~15u;
    const size_t sig_sz = 384u;
    const size_t img_off = (sig_off + sig_sz + 4095u) & ~4095u;
    const size_t img_sz = 16384u;
    const size_t shoff = (img_off + img_sz + 15u) & ~15u;
    const uint16_t shnum = 5u;
    const size_t total = shoff + ((size_t)shnum * 64u);
    uint8_t *buf = (uint8_t *)calloc(1u, total);

    assert(buf != NULL);
    /* ELF64 little-endian header */
    buf[0] = 0x7Fu; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
    buf[4] = 2u; buf[5] = 1u; buf[6] = 1u;
    wr_le16(buf + 0x10, 2u); /* ET_EXEC */
    wr_le16(buf + 0x12, 243u); /* EM_RISCV */
    wr_le32(buf + 0x14, 1u); /* EV_CURRENT */
    wr_le64(buf + 0x28, (uint64_t)shoff);
    wr_le16(buf + 0x34, 64u); /* e_ehsize */
    wr_le16(buf + 0x3A, 64u); /* e_shentsize */
    wr_le16(buf + 0x3C, shnum);
    wr_le16(buf + 0x3E, 1u); /* e_shstrndx = .shstrtab */

    memcpy(buf + shstr_off, shstrtab, shstr_sz);
    memcpy(buf + ver_off, ver_str, ver_sz);
    memset(buf + sig_off, 0x5A, sig_sz);
    memset(buf + img_off, 0xA5, img_sz);

    wr_shdr64(buf + shoff + 0u * 64u, 0u, 0u, 0u, 0u);
    wr_shdr64(buf + shoff + 1u * 64u, 1u, 3u, shstr_off, shstr_sz);
    wr_shdr64(buf + shoff + 2u * 64u, 11u, 1u, ver_off, ver_sz);
    wr_shdr64(buf + shoff + 3u * 64u, 22u, 1u, sig_off, sig_sz);
    wr_shdr64(buf + shoff + 4u * 64u, 41u, 1u, img_off, img_sz);

    *out_size = total;
    return buf;
}

static nv9x_mock_hw_t *setup_booted_device(nv9x_device_t *dev, uint8_t **out_fw)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)calloc(1u, sizeof(*hw));
    size_t fw_size = 0u;
    uint8_t *fw = build_synthetic_gsp_fw(&fw_size);

    assert(hw != NULL);
    assert(fw != NULL);
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    assert(nv9x_mock_hw_register_file(hw, NV9X_GSP_DEFAULT_FW_PATH,
                                      fw, (uint64_t)fw_size) == 0);
    nv9x_vxd_init_device(dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(dev, NV9X_STAGE_GSP_BOOT) == 0);
    *out_fw = fw;
    return hw;
}

static void test_modeset_buffering_and_scanout_budget(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = setup_booted_device(&dev, &fw);
    nv9x_mode_info_t mode;
    uint32_t bytes_ret = 0u;

    /* 2560x1440x32 -> double-buffered (buffer_count == 2), total <= 32 MB */
    assert(nv9x_disp_probe_and_modeset(&dev, 2560u, 1440u, 32u, 60u) == 0);
    assert(nv9x_disp_get_mode(&dev, &mode) == 0);
    assert(mode.width == 2560u && mode.height == 1440u && mode.bpp == 32u);
    assert(mode.buffer_count == 2u);
    assert((uint64_t)mode.pitch_bytes * mode.height * mode.buffer_count +
               NV9X_DISP_CURSOR_BYTES <= NV9X_BAR1_SCANOUT_SIZE);

    /* 3840x2160x32 -> single-buffered (buffer_count == 1), scanout + 64x64 cursor <= 32 MB */
    assert(nv9x_disp_probe_and_modeset(&dev, 3840u, 2160u, 32u, 60u) == 0);
    assert(nv9x_vxd_ioctl(&dev, 1u, NV9X_IOCTL_MODE_GET,
                          NULL, 0u, &mode, (uint32_t)sizeof(mode), &bytes_ret) == 0);
    assert(bytes_ret == sizeof(mode));
    assert(mode.width == 3840u && mode.height == 2160u && mode.bpp == 32u);
    assert(mode.buffer_count == 1u);
    assert((uint64_t)mode.pitch_bytes * mode.height * mode.buffer_count +
               NV9X_DISP_CURSOR_BYTES <= NV9X_BAR1_SCANOUT_SIZE);

    /* Stage 6 init reaches NV9X_STAGE_DISPLAY cleanly */
    assert(nv9x_vxd_init_to_stage(&dev, NV9X_STAGE_DISPLAY) == 0);
    assert(dev.init_stage == NV9X_STAGE_DISPLAY);

    nv9x_vxd_system_exit(&dev);
    free(fw);
    free(hw);
}

static void test_clut_24bpp_and_scale_all_modes(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = setup_booted_device(&dev, &fw);
    nv9x_disp_state_t *disp;
    nv9x_mode_info_t mode;
    nv9x_mode_info_t modes[NV9X_DISP_MAX_MODES];
    uint32_t bytes_ret = 0u;
    uint32_t native_w;
    uint32_t native_h;
    uint32_t native_hz;

    assert(nv9x_vxd_init_to_stage(&dev, NV9X_STAGE_DISPLAY) == 0);
    disp = (nv9x_disp_state_t *)dev.disp;
    assert(disp != NULL);
    native_w = disp->native_width;
    native_h = disp->native_height;
    native_hz = disp->native_refresh_hz;
    assert(native_w >= 1024u && native_h >= 768u);

    /* 8bpp (P8) allocates 32bpp scanout and sets NV9X_MODE_FLAG_CLUT_CONV */
    assert(nv9x_disp_probe_and_modeset(&dev, 1024u, 768u, 8u, 60u) == 0);
    assert(nv9x_disp_get_mode(&dev, &mode) == 0);
    assert((mode.flags & NV9X_MODE_FLAG_CLUT_CONV) != 0u);
    assert(disp->active_scanout_bpp == 32u);
    assert(mode.pitch_bytes >= 1024u * 4u);

    /* Packed 24bpp allocates 32bpp scanout and sets NV9X_MODE_FLAG_CLUT_CONV */
    assert(nv9x_disp_probe_and_modeset(&dev, 1280u, 1024u, 24u, 60u) == 0);
    assert(nv9x_disp_get_mode(&dev, &mode) == 0);
    assert((mode.flags & NV9X_MODE_FLAG_CLUT_CONV) != 0u);
    assert(disp->active_scanout_bpp == 32u);
    assert(mode.pitch_bytes >= 1280u * 4u);

    /* ScaleAllModes=1 preserves physical native panel timing while updating virtual desktop */
    dev.cfg.scale_all_modes = 1u;
    assert(nv9x_disp_probe_and_modeset(&dev, 800u, 600u, 32u, 75u) == 0);
    assert(nv9x_disp_get_mode(&dev, &mode) == 0);
    assert((mode.flags & NV9X_MODE_FLAG_SCALED) != 0u);
    assert(dev.active_width == 800u && dev.active_height == 600u);
    assert(dev.active_bpp == 32u && dev.active_refresh_hz == 75u);
    assert(disp->phys_width == native_w);
    assert(disp->phys_height == native_h);
    assert(disp->phys_refresh_hz == native_hz);

    /* MODE_LIST returns curated modes via IOCTL */
    assert(nv9x_vxd_ioctl(&dev, 1u, NV9X_IOCTL_MODE_LIST,
                          NULL, 0u, modes, (uint32_t)sizeof(modes),
                          &bytes_ret) == 0);
    assert(bytes_ret >= (uint32_t)sizeof(nv9x_mode_info_t) * 8u);

    nv9x_vxd_system_exit(&dev);
    free(fw);
    free(hw);
}

static void test_cursor_gamma_scanline_and_vblank(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = setup_booted_device(&dev, &fw);
    nv9x_disp_state_t *disp;
    uint32_t *cursor_img = (uint32_t *)calloc(NV9X_CURSOR_DIM * NV9X_CURSOR_DIM,
                                              sizeof(uint32_t));
    nv9x_gamma_lut_t lut;
    nv9x_cursor_req_t creq;
    uint32_t scanline = 0u;
    uint32_t bytes_ret = 0u;
    uint32_t i;

    assert(cursor_img != NULL);
    assert(nv9x_vxd_init_to_stage(&dev, NV9X_STAGE_DISPLAY) == 0);
    disp = (nv9x_disp_state_t *)dev.disp;
    assert(disp != NULL);

    for (i = 0u; i < NV9X_CURSOR_DIM * NV9X_CURSOR_DIM; ++i) {
        cursor_img[i] = 0xFF00AA55u ^ i;
    }

    /* Cursor targets 0xC67A (GA102_DISP_CURSOR) and writes 16 KB pixels to BAR1 */
    assert(nv9x_disp_set_cursor(&dev, 120, 240, cursor_img, 1) == 0);
    assert(disp->last_cursor_class == NV9X_CLS_DISP_CURSOR);
    assert(hw->last_rm_ctrl_hclass == NV9X_CLS_DISP_CURSOR);
    assert(hw->last_rm_ctrl_cmd == NV9X_DISP_CTRL_SET_CURSOR);
    assert(disp->cursor_x == 120 && disp->cursor_y == 240);
    assert(disp->cursor_visible == 1u);
    assert(disp->cursor_bar1_synced == 1u);
    assert(disp->cursor_argb[17] == (0xFF00AA55u ^ 17u));
    assert(hw->bar1_write_count == 1u);
    assert(hw->bar1_last_write_off == disp->cursor_vram_off);
    assert(hw->bar1_last_write_len == NV9X_DISP_CURSOR_BYTES);
    assert(memcmp(hw->bar1_cursor_shadow, cursor_img, NV9X_DISP_CURSOR_BYTES) == 0);

    /* Moving already-uploaded cursor (argb64 == NULL) does not rewrite BAR1 */
    assert(nv9x_disp_set_cursor(&dev, 150, 260, NULL, 1) == 0);
    assert(disp->cursor_x == 150 && disp->cursor_y == 260);
    assert(hw->bar1_write_count == 1u);

    /* Verify CURSOR_SET IOCTL dispatch updates BAR1 pixels */
    cursor_img[42] = 0xDEADBEEFu;
    memset(&creq, 0, sizeof(creq));
    creq.x = 300;
    creq.y = 400;
    creq.visible = 1u;
    creq.argb64_user_ptr = (uint64_t)(uintptr_t)cursor_img;
    assert(nv9x_vxd_ioctl(&dev, 1u, NV9X_IOCTL_CURSOR_SET,
                          &creq, (uint32_t)sizeof(creq), NULL, 0u, &bytes_ret) == 0);
    assert(disp->cursor_x == 300 && disp->cursor_y == 400);
    assert(disp->last_cursor_class == 0xC67Au);
    assert(hw->bar1_write_count == 2u);
    assert(memcmp(hw->bar1_cursor_shadow, cursor_img, NV9X_DISP_CURSOR_BYTES) == 0);

    /* Direct bar1_lin memcpy path (bar1_write == NULL) + out-of-range -ERANGE check */
    {
        uint8_t *real_bar1 = (uint8_t *)calloc(1u, NV9X_BAR1_SCANOUT_SIZE);
        void *saved_bar1_lin = dev.bar1_lin;
        uint64_t saved_bar1_size = dev.bar1_size;
        nv9x_vxd_ops_t direct_ops = hw->ops;
        const nv9x_vxd_ops_t *saved_ops = dev.ops;

        assert(real_bar1 != NULL);
        direct_ops.bar1_write = NULL;
        dev.ops = &direct_ops;
        dev.bar1_lin = real_bar1;
        dev.bar1_size = NV9X_BAR1_SCANOUT_SIZE;

        cursor_img[0] = 0xCAFEB0B0u;
        assert(nv9x_disp_set_cursor(&dev, 10, 20, cursor_img, 1) == 0);
        assert(memcmp(real_bar1 + disp->cursor_vram_off, cursor_img,
                      NV9X_DISP_CURSOR_BYTES) == 0);

        /* Truncated bar1_size fails closed with -ERANGE without overwriting cursor */
        dev.bar1_size = (uint64_t)disp->cursor_vram_off + 4096ULL;
        cursor_img[0] = 0x11223344u;
        assert(nv9x_disp_set_cursor(&dev, 10, 20, cursor_img, 1) == -ERANGE);
        assert(rd_le32(real_bar1 + disp->cursor_vram_off) == 0xCAFEB0B0u);
        assert(disp->cursor_argb[0] == 0xCAFEB0B0u);

        dev.ops = saved_ops;
        dev.bar1_lin = saved_bar1_lin;
        dev.bar1_size = saved_bar1_size;
        free(real_bar1);
    }

    /* Gamma LUT uploads 256x16-bit RGB entries */
    for (i = 0u; i < NV9X_GAMMA_ENTRIES; ++i) {
        lut.red[i] = (uint16_t)(i * 257u);
        lut.green[i] = (uint16_t)((255u - i) * 257u);
        lut.blue[i] = (uint16_t)((i * 128u) & 0xFFFFu);
    }
    assert(nv9x_disp_set_gamma_lut(&dev, &lut) == 0);
    assert(disp->gamma_valid == 1u);
    assert(hw->last_rm_ctrl_cmd == NV9X_DISP_CTRL_SET_GAMMA_LUT);
    assert(memcmp(&disp->gamma_lut, &lut, sizeof(lut)) == 0);

    /* Gamma LUT rejects NULL and out-of-range sentinel pointers */
    assert(nv9x_disp_set_gamma_lut(&dev, NULL) < 0);
    assert(nv9x_disp_set_gamma_lut(&dev, (const nv9x_gamma_lut_t *)(uintptr_t)0x1000u) < 0);
    assert(nv9x_disp_set_gamma_lut(&dev, (const nv9x_gamma_lut_t *)(uintptr_t)(-(intptr_t)16)) < 0);

    /* Gamma LUT IOCTL dispatch */
    lut.red[10] = 0x1234u;
    assert(nv9x_vxd_ioctl(&dev, 1u, NV9X_IOCTL_SET_GAMMA_LUT,
                          &lut, (uint32_t)sizeof(lut), NULL, 0u, &bytes_ret) == 0);
    assert(disp->gamma_lut.red[10] == 0x1234u);
    assert(nv9x_vxd_ioctl(&dev, 1u, NV9X_IOCTL_SET_GAMMA_LUT,
                          NULL, 0u, NULL, 0u, &bytes_ret) < 0);

    /* Scanline and WAIT_VBLANK IOCTLs */
    assert(nv9x_vxd_ioctl(&dev, 1u, NV9X_IOCTL_GET_SCANLINE,
                          NULL, 0u, &scanline, (uint32_t)sizeof(scanline),
                          &bytes_ret) == 0);
    assert(bytes_ret == sizeof(uint32_t));
    assert(nv9x_vxd_ioctl(&dev, 1u, NV9X_IOCTL_WAIT_VBLANK,
                          NULL, 0u, NULL, 0u, &bytes_ret) == 0);

    nv9x_vxd_system_exit(&dev);
    free(cursor_img);
    free(fw);
    free(hw);
}

typedef struct drv_mock_state {
    uint32_t hw_calls;
    uint32_t dib_calls;
    uint32_t last_op;
    uint32_t last_rop3;
    uint32_t last_color;
} drv_mock_state_t;

static int mock_drv_blit2d(void *user_ctx, const nv9x_blit2d_req_t *req)
{
    drv_mock_state_t *st = (drv_mock_state_t *)user_ctx;
    st->hw_calls += 1u;
    st->last_op = req->op_flags & NV9X_BLIT_OP_ROP_MASK;
    st->last_color = req->rop_or_color;
    return 0;
}

static int mock_drv_dibeng(void *user_ctx, uint32_t rop3,
                           uint32_t dst_x, uint32_t dst_y,
                           uint32_t width, uint32_t height,
                           uint32_t color)
{
    drv_mock_state_t *st = (drv_mock_state_t *)user_ctx;
    (void)dst_x;
    (void)dst_y;
    (void)width;
    (void)height;
    st->dib_calls += 1u;
    st->last_rop3 = rop3;
    st->last_color = color;
    return 0;
}

static void test_drv16_command_wrapper(void)
{
    drv_mock_state_t st;
    nv9x_drv_ctx_t drv;

    memset(&st, 0, sizeof(st));
    nv9x_drv_ctx_init(&drv, &st, mock_drv_blit2d, mock_drv_dibeng);
    assert(drv.hw_2d_class == NV9X_CLS_2D);

    /* PATCOPY accelerates via 0x902D */
    assert(nv9x_drv_bitblt_dispatch(&drv, NV9X_ROP3_PATCOPY, 0u, 1u,
                                    0u, 0u, 10u, 20u, 100u, 50u,
                                    4096u, 4096u, 0xFF112233u) == NV9X_DRV_BITBLT_HW_0x902D);
    assert(st.hw_calls == 1u && st.dib_calls == 0u);
    assert(st.last_op == NV9X_BLIT_OP_PATCOPY);
    assert(st.last_color == 0xFF112233u);

    /* SRCCOPY accelerates via 0x902D */
    assert(nv9x_drv_bitblt_dispatch(&drv, NV9X_ROP3_SRCCOPY, 1u, 1u,
                                    0u, 0u, 64u, 64u, 128u, 128u,
                                    4096u, 4096u, 0u) == NV9X_DRV_BITBLT_HW_0x902D);
    assert(st.hw_calls == 2u && st.dib_calls == 0u);
    assert(st.last_op == NV9X_BLIT_OP_SRCCOPY);

    /* Unsupported ROP delegates cleanly to DIBENG fallback */
    assert(nv9x_drv_bitblt_dispatch(&drv, NV9X_ROP3_SRCINVERT, 1u, 1u,
                                    0u, 0u, 0u, 0u, 32u, 32u,
                                    4096u, 4096u, 0u) == NV9X_DRV_BITBLT_DIBENG);
    assert(st.hw_calls == 2u && st.dib_calls == 1u);
    assert(st.last_rop3 == NV9X_ROP3_SRCINVERT);

    assert(nv9x_drv_bitblt_dispatch(&drv, NV9X_ROP3_NOTSRCCOPY, 1u, 1u,
                                    0u, 0u, 0u, 0u, 32u, 32u,
                                    4096u, 4096u, 0u) == NV9X_DRV_BITBLT_DIBENG);
    assert(st.hw_calls == 2u && st.dib_calls == 2u);
    assert(drv.hw_blits == 2u && drv.dib_fallbacks == 2u);
}

static int find_ddb_in_image(const uint8_t *buf, size_t size,
                             uint16_t expected_id, const char *expected_name8)
{
    size_t i;
    /* VxD DDB layout: +4=SDK_Ver(0x0400), +6=DevID(0x7D90), +12="NV9X    " */
    for (i = 0u; i + 20u <= size; ++i) {
        if (rd_le16(buf + i + 6u) == expected_id &&
            memcmp(buf + i + 12u, expected_name8, 8u) == 0 &&
            rd_le16(buf + i + 4u) >= 0x0300u) {
            return 1;
        }
    }
    return 0;
}

static int ne_table_contains_name(const uint8_t *buf, size_t table_off,
                                  size_t table_size, size_t file_size,
                                  const char *name)
{
    size_t pos = table_off;
    size_t target_len = strlen(name);

    while (pos < file_size && (pos - table_off) < table_size) {
        uint8_t nlen = buf[pos];
        if (nlen == 0u) {
            break;
        }
        if (pos + 1u + nlen + 2u > file_size) {
            break;
        }
        if (nlen == target_len && memcmp(buf + pos + 1u, name, nlen) == 0) {
            return 1;
        }
        pos += 1u + nlen + 2u;
    }
    return 0;
}

static void test_vxd_and_drv16_binary_headers(void)
{
    char vxd_path[512];
    char drv_path[512];
    size_t vxd_sz = 0u;
    size_t drv_sz = 0u;
    uint8_t *vxd;
    uint8_t *drv;
    uint32_t le_off;
    uint32_t ne_off;
    uint32_t res_off;
    uint32_t ent_off;
    uint32_t nres_off;
    uint32_t nres_sz;
    static const char *const required_exports[] = {
        "ENABLE",
        "DISABLE",
        "BITBLT",
        "CONTROL",
        "SETCURSOR",
        "MOVECURSOR",
        "ENUMDFONTS",
        "GETDRIVERINFO"
    };
    size_t i;

    snprintf(vxd_path, sizeof(vxd_path), "%s/dist/nv9x/NV9X.VXD", NV9X_SOURCE_DIR);
    snprintf(drv_path, sizeof(drv_path), "%s/dist/nv9x/NV9X.DRV", NV9X_SOURCE_DIR);

    vxd = read_entire_file(vxd_path, &vxd_sz);
    assert(vxd != NULL && vxd_sz > 256u);
    assert(vxd[0] == 'M' && vxd[1] == 'Z');
    le_off = rd_le32(vxd + 0x3Cu);
    assert(le_off + 4u <= vxd_sz);
    assert(vxd[le_off] == 'L' && vxd[le_off + 1u] == 'E');
    assert(find_ddb_in_image(vxd, vxd_sz, (uint16_t)NV9X_VXD_ID, "NV9X    ") == 1);
    free(vxd);

    drv = read_entire_file(drv_path, &drv_sz);
    assert(drv != NULL && drv_sz > 256u);
    assert(drv[0] == 'M' && drv[1] == 'Z');
    ne_off = rd_le32(drv + 0x3Cu);
    assert(ne_off + 0x40u <= drv_sz);
    assert(drv[ne_off] == 'N' && drv[ne_off + 1u] == 'E');
    res_off = ne_off + rd_le16(drv + ne_off + 0x26u);
    ent_off = ne_off + rd_le16(drv + ne_off + 0x04u);
    nres_off = rd_le32(drv + ne_off + 0x2Cu);
    nres_sz = rd_le16(drv + ne_off + 0x20u);

    for (i = 0u; i < sizeof(required_exports) / sizeof(required_exports[0]); ++i) {
        int found = ne_table_contains_name(drv, res_off,
                                           (ent_off > res_off) ? (ent_off - res_off) : (drv_sz - res_off),
                                           drv_sz, required_exports[i]);
        if (!found && nres_off > 0u && nres_sz > 0u) {
            found = ne_table_contains_name(drv, nres_off, nres_sz,
                                           drv_sz, required_exports[i]);
        }
        assert(found == 1);
    }
    free(drv);
}

static void test_nv9x_inf_contents(void)
{
    char inf_path[512];
    size_t inf_sz = 0u;
    uint8_t *inf_bytes;
    const char *inf;
    size_t i;
    static const char *const required_keys[] = {
        "HKLM,\"Software\\NV9X\\Display\"",
        "HKLM,\"Software\\NV9X\\Direct3D\"",
        "HKLM,\"Software\\NV9X\\OpenGL\"",
        "HKLM,\"Software\\NV9X\\Glide\"",
        "HKLM,\"Software\\NV9X\\PowerVR\"",
        "HKLM,\"Software\\NV9X\\DOS\""
    };
    static const char *const required_files[] = {
        "NV9X.VXD",
        "NV9X.DRV",
        "NVDD32.DLL",
        "NVGL9X.DLL",
        "SGL.DLL",
        "SGLHW.INI",
        "VBEAF.DRV",
        "GLIDE2X.OVL",
        "GLIDE2X.DLL",
        "GLIDE3X.DLL",
        "NV9X.CPL",
        "NV9X.INF",
        "INSTALL.BAT"
    };

    snprintf(inf_path, sizeof(inf_path), "%s/inf/nv9x.inf", NV9X_SOURCE_DIR);
    inf_bytes = read_entire_file(inf_path, &inf_sz);
    assert(inf_bytes != NULL && inf_sz > 256u);
    inf = (const char *)inf_bytes;

    /* All 22 10DE PCI IDs */
    assert(nv9x_pci_table_count == 22u);
    for (i = 0u; i < nv9x_pci_table_count; ++i) {
        char token[64];
        snprintf(token, sizeof(token), "PCI\\VEN_10DE&DEV_%04X",
                 (unsigned)nv9x_pci_table[i].device_id);
        assert(strstr(inf, token) != NULL);
    }

    /* All 6 HKLM\Software\NV9X\* keys */
    for (i = 0u; i < sizeof(required_keys) / sizeof(required_keys[0]); ++i) {
        assert(strstr(inf, required_keys[i]) != NULL);
    }

    /* All 13 release files */
    for (i = 0u; i < sizeof(required_files) / sizeof(required_files[0]); ++i) {
        assert(strstr(inf, required_files[i]) != NULL);
    }

    /* Dual shell extension registration and CLSID -> %11%\nv9x.cpl */
    assert(strstr(inf, "HKCR,\"CLSID\\{7D90C001-4E56-3958-9853-454746583031}\\InProcServer32\",,,\"%11%\\nv9x.cpl\"") != NULL);
    assert(strstr(inf, "HKR,\"shellex\\PropertySheetHandlers\\NV9XPanels\",,,\"{7D90C001-4E56-3958-9853-454746583031}\"") != NULL);
    assert(strstr(inf, "HKLM,\"Software\\Microsoft\\Windows\\CurrentVersion\\Controls Folder\\Display\\shellex\\PropertySheetHandlers\\NV9XPanels\",,,\"{7D90C001-4E56-3958-9853-454746583031}\"") != NULL);

    free(inf_bytes);
}

int main(void)
{
    test_modeset_buffering_and_scanout_budget();
    test_clut_24bpp_and_scale_all_modes();
    test_cursor_gamma_scanline_and_vblank();
    test_drv16_command_wrapper();
    test_vxd_and_drv16_binary_headers();
    test_nv9x_inf_contents();
    printf("PASS: test_m1_nvdisplay_and_drv16\n");
    return 0;
}
