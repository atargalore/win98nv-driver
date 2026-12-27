/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"
#include "nv9x_mock_hw.h"
#include "vxd_platform.h"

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
    buf[0] = 0x7Fu; buf[1] = 'E'; buf[2] = 'L'; buf[3] = 'F';
    buf[4] = 2u; buf[5] = 1u; buf[6] = 1u;
    wr_le16(buf + 16, 2u);
    wr_le16(buf + 18, 62u);
    wr_le32(buf + 20, 1u);
    wr_le64(buf + 40, (uint64_t)shoff);
    wr_le16(buf + 52, 64u);
    wr_le16(buf + 58, 64u);
    wr_le16(buf + 60, shnum);
    wr_le16(buf + 62, 1u);

    memcpy(buf + shstr_off, shstrtab, shstr_sz);
    memcpy(buf + ver_off, ver_str, ver_sz);
    memset(buf + sig_off, 0x5Au, sig_sz);
    memset(buf + img_off, 0xA5u, img_sz);

    wr_shdr64(buf + shoff + (1u * 64u), 1u,  3u, (uint64_t)shstr_off, (uint64_t)shstr_sz);
    wr_shdr64(buf + shoff + (2u * 64u), 11u, 1u, (uint64_t)ver_off,   (uint64_t)ver_sz);
    wr_shdr64(buf + shoff + (3u * 64u), 22u, 1u, (uint64_t)sig_off,   (uint64_t)sig_sz);
    wr_shdr64(buf + shoff + (4u * 64u), 41u, 1u, (uint64_t)img_off,   (uint64_t)img_sz);

    *out_size = total;
    return buf;
}

static nv9x_mock_hw_t *alloc_booted_mock(uint16_t pci_dev_id,
                                         uint8_t **out_fw,
                                         nv9x_device_t *dev,
                                         uint32_t stage)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)calloc(1u, sizeof(*hw));
    size_t fw_sz = 0u;
    uint8_t *fw = build_synthetic_gsp_fw(&fw_sz);
    int rc;

    assert(hw != NULL);
    nv9x_mock_hw_init(hw, pci_dev_id, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 0x280000000ULL);
    hw->clock_ms = 1000ULL;
    hw->clock_step_ms = 1ULL;
    nv9x_mock_hw_install_vbios_fwsec(hw, 0x100u);
    assert(nv9x_mock_hw_register_file(hw, NV9X_GSP_DEFAULT_FW_PATH, fw,
                                      (uint64_t)fw_sz) == 0);

    nv9x_vxd_init_device(dev, &hw->ops);
    rc = nv9x_vxd_init_to_stage(dev, stage);
    assert(rc == 0);
    assert(dev->init_stage == stage);

    *out_fw = fw;
    return hw;
}

static uint32_t g_hook_scanline = 0u;

static uint32_t scanline_mmio_hook(nv9x_mock_hw_t *hw, uint32_t offset,
                                   int *handled)
{
    (void)hw;
    if (offset == NV9X_PDISP_RG_LINE_COUNTER(0u)) {
        *handled = 1;
        return g_hook_scanline;
    }
    *handled = 0;
    return 0u;
}

static void vga_write_seq(nv9x_device_t *dev, uint8_t idx, uint8_t val)
{
    nv9x_minivdd_io_out(dev, 0x03C4u, idx);
    nv9x_minivdd_io_out(dev, 0x03C5u, val);
}

static void vga_write_gc(nv9x_device_t *dev, uint8_t idx, uint8_t val)
{
    nv9x_minivdd_io_out(dev, 0x03CEu, idx);
    nv9x_minivdd_io_out(dev, 0x03CFu, val);
}

static void vga_write_crtc(nv9x_device_t *dev, uint8_t idx, uint8_t val)
{
    nv9x_minivdd_io_out(dev, 0x03D4u, idx);
    nv9x_minivdd_io_out(dev, 0x03D5u, val);
}

static void test_int10_no_vbios_text_mode13_modex_dac_font(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev, NV9X_STAGE_FULL);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    nv9x_x86_regs_t r;

    assert(hw->vdd_register_calls == 1u);
    assert(dos != NULL);
    assert(dos->dos3d_ready == 1u);
    assert(dos->minivdd_ready == 1u);
    assert(dos->vdd_registered == 1u);

    /* Text mode 03h (default 9x16 font -> 720x400). */
    memset(&r, 0, sizeof(r));
    r.eax = 0x0003u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert(dos->current_mode == 0x03u);
    assert(dos->cur_width == 720u);
    assert(dos->cur_height == 400u);
    assert(dos->cur_fmt == NV9X_DOS_FMT_TEXT_4BPP);

    /* Switch DosTextFont=1 (8x16 -> 640x400) and re-enter 03h. */
    dev.cfg.dos_text_font = 1u;
    memset(&r, 0, sizeof(r));
    r.eax = 0x0003u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert(dos->cur_width == 640u);
    assert(dos->cur_height == 400u);

    /* Query current mode (AH=0Fh). */
    memset(&r, 0, sizeof(r));
    r.eax = 0x0F00u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert((r.eax & 0xFFu) == 0x03u);
    assert(((r.eax >> 8) & 0xFFu) == 80u);

    /* Set cursor position (AH=02h), read back (AH=03h), write char (AH=0Eh), read (AH=08h). */
    memset(&r, 0, sizeof(r));
    r.eax = 0x0200u;
    r.edx = (2u << 8) | 5u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x0300u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert(((r.edx >> 8) & 0xFFu) == 2u);
    assert((r.edx & 0xFFu) == 5u);

    memset(&r, 0, sizeof(r));
    r.eax = 0x0E41u; /* 'A' */
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x0200u;
    r.edx = (2u << 8) | 5u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x0800u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert((r.eax & 0xFFu) == 'A');

    /* Font load/info calls (AH=11h) never invoke VBIOS. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x1112u; /* 8x8 -> 50 rows */
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert(dos->char_height == 8u);
    assert(dos->text_rows == 50u);
    memset(&r, 0, sizeof(r));
    r.eax = 0x1114u; /* 8x16 -> 25 rows */
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert(dos->char_height == 16u);
    assert(dos->text_rows == 25u);
    memset(&r, 0, sizeof(r));
    r.eax = 0x1130u;
    r.ebx = 0x0600u; /* 8x16 font pointer query */
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert((r.ecx & 0xFFFFu) == 16u);
    assert((r.edx & 0xFFu) == 24u);

    /* Display Combination Code (AH=1Ah AL=00h). */
    memset(&r, 0, sizeof(r));
    r.eax = 0x1A00u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert((r.eax & 0xFFu) == 0x1Au);
    assert((r.ebx & 0xFFu) == 0x08u);

    /* Mode 13h (320x200x256 chained). */
    memset(&r, 0, sizeof(r));
    r.eax = 0x0013u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert(dos->current_mode == 0x13u);
    assert(dos->cur_width == 320u);
    assert(dos->cur_height == 200u);
    assert(dos->cur_fmt == NV9X_DOS_FMT_INDEXED_8);
    assert(dos->unchained == 0u);

    /* Individual DAC register write/read (AH=10h AL=10h/15h) + grayscale sum (AL=1Bh). */
    memset(&r, 0, sizeof(r));
    r.eax = 0x1010u;
    r.ebx = 42u;
    r.edx = (0x3Fu << 8); /* R=63 */
    r.ecx = (0x20u << 8) | 0x10u; /* G=32, B=16 */
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x1015u;
    r.ebx = 42u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert(((r.edx >> 8) & 0xFFu) == 0x3Fu);
    assert(((r.ecx >> 8) & 0xFFu) == 0x20u);
    assert((r.ecx & 0xFFu) == 0x10u);
    memset(&r, 0, sizeof(r));
    r.eax = 0x101Bu;
    r.ebx = 42u;
    r.ecx = 1u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert(dos->dac_lut[42][0] == dos->dac_lut[42][1]);
    assert(dos->dac_lut[42][1] == dos->dac_lut[42][2]);

    /* Switch Mode 13h -> unchained Mode-X (320x240). */
    vga_write_seq(&dev, 0x04u, 0x06u); /* Chain-4 bit 3 cleared */
    vga_write_crtc(&dev, 0x12u, 0xDFu); /* 480 lines doubled -> 240 */
    assert(dos->unchained == 1u);
    assert(dos->cur_width == 320u);
    assert(dos->cur_height == 240u);
    assert(dos->cur_fmt == NV9X_DOS_FMT_MODEX_PLANAR);

    /* Zero calls to card VBIOS ROM across Text, Mode 13h, Mode-X, DAC, and font calls. */
    assert(hw->real_vbios_calls == 0u);

    assert(nv9x_vxd_system_exit(&dev) == 0);
    free(fw);
    free(hw);
}

static void verify_modex_on_gpu(uint16_t pci_dev_id, uint32_t expected_cls_3d,
                                uint8_t expected_sm_arch)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(pci_dev_id, &fw, &dev, NV9X_STAGE_FULL);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    nv9x_x86_regs_t r;
    uint32_t p;
    uint32_t pre_unswizzle;
    uint32_t pre_flip;
    uint32_t found_set_obj = 0u;
    uint32_t found_draw_quad = 0u;
    uint32_t i;

    assert(dos != NULL);
    assert(dos->cls_3d == expected_cls_3d);
    assert(dos->sm_arch == expected_sm_arch);
    assert(dos->shader_vs_gpu_va != 0ULL);
    assert(dos->shader_fs_gpu_va != 0ULL);

    /* Enter DOS fullscreen before expecting live GPU blit/flip submissions. */
    assert(nv9x_minivdd_focus_switch(&dev, 1u, 1) == 0);
    assert(dos->in_dos_fullscreen == 1u);

    /* Enter Mode 13h then unchain into Mode-X 320x240. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x0013u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    vga_write_seq(&dev, 0x04u, 0x06u);
    vga_write_crtc(&dev, 0x12u, 0xDFu);
    assert(dos->unchained == 1u);
    assert(dos->cur_fmt == NV9X_DOS_FMT_MODEX_PLANAR);

    /* Write distinct bytes across all 4 planes in A0000h..AFFFFh (pages 0, 4, 15). */
    for (p = 0u; p < 4u; ++p) {
        vga_write_seq(&dev, 0x02u, (uint8_t)(1u << p));
        nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x0010u, (uint8_t)(0x10u + p));
        nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x4B00u, (uint8_t)(0x40u + p));
        nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0xF005u, (uint8_t)(0x90u + p));
    }

    assert(dos->dirty_plane_mask == 0x0Fu);
    for (p = 0u; p < 4u; ++p) {
        assert((dos->dirty_page_mask[p] & (1u << 0)) != 0u);
        assert((dos->dirty_page_mask[p] & (1u << 4)) != 0u);
        assert((dos->dirty_page_mask[p] & (1u << 15)) != 0u);
    }

    /* Read back planar isolation via GC 04h (Read Map Select). */
    for (p = 0u; p < 4u; ++p) {
        vga_write_gc(&dev, 0x04u, (uint8_t)p);
        assert(nv9x_minivdd_vga_read8(&dev, 0xA0000u + 0x0010u) == (uint8_t)(0x10u + p));
        assert(nv9x_minivdd_vga_read8(&dev, 0xA0000u + 0x4B00u) == (uint8_t)(0x40u + p));
        assert(nv9x_minivdd_vga_read8(&dev, 0xA0000u + 0xF005u) == (uint8_t)(0x90u + p));
    }

    /* CRTC 0Ch/0Dh Start Address flip to Mode-X page 1 (0x4B00 -> byte offset 0x12C00). */
    pre_unswizzle = dos->unswizzle_count;
    pre_flip = dos->page_flip_count;
    vga_write_crtc(&dev, 0x0Cu, 0x4Bu);
    vga_write_crtc(&dev, 0x0Du, 0x00u);

    assert(dos->unswizzle_count > pre_unswizzle);
    assert(dos->page_flip_count > pre_flip);
    assert(dos->display_start_addr == 0x4B00u);
    assert(dos->last_presented_start_off == 0x4B00u * 4u);
    assert(dos->last_cls_3d == expected_cls_3d);
    assert(dos->last_pb_dwords > 0u);
    assert(dos->dirty_any == 0u);
    assert(dos->dirty_plane_mask == 0u);
    for (p = 0u; p < 4u; ++p) {
        assert(dos->dirty_page_mask[p] == 0u);
    }

    /* Verify pushbuffer carries SET_OBJECT(expected_cls_3d) and DRAW_QUAD. */
    for (i = 0u; i + 1u < dos->last_pb_dwords; ++i) {
        uint32_t hdr = dos->pb_scratch[i];
        uint32_t meth = (hdr & 0x1FFFu) << 2;
        uint32_t subc = (hdr >> 13) & 0x7u;
        if (subc == NV9X_SUBC_3D && meth == NV9X_METH_SET_OBJECT &&
            dos->pb_scratch[i + 1u] == expected_cls_3d) {
            found_set_obj = 1u;
        }
        if (subc == NV9X_SUBC_3D && meth == NV9X_DOS3D_METH_DRAW_QUAD) {
            found_draw_quad = 1u;
        }
    }
    assert(found_set_obj == 1u);
    assert(found_draw_quad == 1u);
    assert(hw->real_vbios_calls == 0u);

    assert(nv9x_vxd_system_exit(&dev) == 0);
    free(fw);
    free(hw);
}

static void test_modex_planar_writes_and_page_flip_ga102_and_ad10x(void)
{
    verify_modex_on_gpu(0x2206u, NV9X_CLS_3D_AMPERE_B, NV9X_SM_ARCH_GA102);
    verify_modex_on_gpu(0x2684u, NV9X_CLS_3D_ADA_A,    NV9X_SM_ARCH_AD10X);
}

static void test_dos_scaling_viewports_1080p_and_1440p(void)
{
    nv9x_dos_rect_t vp;
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw;
    nv9x_dos_state_t *dos;

    /* 1920x1080 output panel. */
    nv9x_dos_compute_viewport(320u, 200u, 1920u, 1080u, NV9X_DOS_SCALE_ASPECT, &vp);
    assert(vp.x == 240u && vp.y == 0u && vp.w == 1440u && vp.h == 1080u);
    nv9x_dos_compute_viewport(320u, 240u, 1920u, 1080u, NV9X_DOS_SCALE_ASPECT, &vp);
    assert(vp.x == 240u && vp.y == 0u && vp.w == 1440u && vp.h == 1080u);

    nv9x_dos_compute_viewport(320u, 200u, 1920u, 1080u, NV9X_DOS_SCALE_INTEGER, &vp);
    assert(vp.x == 160u && vp.y == 40u && vp.w == 1600u && vp.h == 1000u);
    nv9x_dos_compute_viewport(320u, 240u, 1920u, 1080u, NV9X_DOS_SCALE_INTEGER, &vp);
    assert(vp.x == 320u && vp.y == 60u && vp.w == 1280u && vp.h == 960u);
    nv9x_dos_compute_viewport(640u, 480u, 1920u, 1080u, NV9X_DOS_SCALE_INTEGER, &vp);
    assert(vp.x == 320u && vp.y == 60u && vp.w == 1280u && vp.h == 960u);

    nv9x_dos_compute_viewport(320u, 200u, 1920u, 1080u, NV9X_DOS_SCALE_STRETCH, &vp);
    assert(vp.x == 0u && vp.y == 0u && vp.w == 1920u && vp.h == 1080u);

    /* 2560x1440 output panel. */
    nv9x_dos_compute_viewport(320u, 200u, 2560u, 1440u, NV9X_DOS_SCALE_ASPECT, &vp);
    assert(vp.x == 320u && vp.y == 0u && vp.w == 1920u && vp.h == 1440u);
    nv9x_dos_compute_viewport(640u, 480u, 2560u, 1440u, NV9X_DOS_SCALE_ASPECT, &vp);
    assert(vp.x == 320u && vp.y == 0u && vp.w == 1920u && vp.h == 1440u);

    nv9x_dos_compute_viewport(320u, 200u, 2560u, 1440u, NV9X_DOS_SCALE_INTEGER, &vp);
    assert(vp.x == 160u && vp.y == 20u && vp.w == 2240u && vp.h == 1400u);
    nv9x_dos_compute_viewport(320u, 240u, 2560u, 1440u, NV9X_DOS_SCALE_INTEGER, &vp);
    assert(vp.x == 320u && vp.y == 0u && vp.w == 1920u && vp.h == 1440u);
    nv9x_dos_compute_viewport(640u, 480u, 2560u, 1440u, NV9X_DOS_SCALE_INTEGER, &vp);
    assert(vp.x == 320u && vp.y == 0u && vp.w == 1920u && vp.h == 1440u);

    nv9x_dos_compute_viewport(320u, 240u, 2560u, 1440u, NV9X_DOS_SCALE_STRETCH, &vp);
    assert(vp.x == 0u && vp.y == 0u && vp.w == 2560u && vp.h == 1440u);

    /* Edge cases: 5:4 letterbox and integer fallback when src > dst. */
    nv9x_dos_compute_viewport(640u, 480u, 1280u, 1024u, NV9X_DOS_SCALE_ASPECT, &vp);
    assert(vp.x == 0u && vp.y == 32u && vp.w == 1280u && vp.h == 960u);
    nv9x_dos_compute_viewport(1600u, 1200u, 1280u, 1024u, NV9X_DOS_SCALE_INTEGER, &vp);
    assert(vp.w > 0u && vp.h > 0u && vp.w <= 1280u && vp.h <= 1024u);

    /* Verify nv9x_dos3d_present_frame records exact viewport from dev.cfg.dos_scaling. */
    hw = alloc_booted_mock(0x2206u, &fw, &dev, NV9X_STAGE_FULL);
    dos = (nv9x_dos_state_t *)dev.dos;
    dev.cfg.dos_scaling = NV9X_DOS_SCALE_ASPECT;
    assert(nv9x_dos3d_present_frame(&dev, 320u, 200u, NV9X_DOS_FMT_INDEXED_8,
                                    1920u, 1080u) == 0);
    assert(dos->last_viewport.x == 240u && dos->last_viewport.w == 1440u &&
           dos->last_viewport.h == 1080u);

    dev.cfg.dos_scaling = NV9X_DOS_SCALE_INTEGER;
    assert(nv9x_dos3d_present_frame(&dev, 320u, 240u, NV9X_DOS_FMT_MODEX_PLANAR,
                                    2560u, 1440u) == 0);
    assert(dos->last_viewport.x == 320u && dos->last_viewport.y == 0u &&
           dos->last_viewport.w == 1920u && dos->last_viewport.h == 1440u);

    dev.cfg.dos_scaling = NV9X_DOS_SCALE_STRETCH;
    assert(nv9x_dos3d_present_frame(&dev, 320u, 200u, NV9X_DOS_FMT_INDEXED_8,
                                    2560u, 1440u) == 0);
    assert(dos->last_viewport.x == 0u && dos->last_viewport.y == 0u &&
           dos->last_viewport.w == 2560u && dos->last_viewport.h == 1440u);

    assert(nv9x_vxd_system_exit(&dev) == 0);
    free(fw);
    free(hw);
}

static void test_port_3da_retrace_native_and_70hz(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev, NV9X_STAGE_FULL);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    uint32_t ms;
    uint32_t prev_vb = 0u;
    uint32_t rising_edges = 0u;
    uint32_t mmio_before;

    /* Native mode (VgaRetraceMode=0): port 3DAh bit 3 follows NVDisplay head vblank. */
    dev.cfg.vga_retrace_mode = 0u;
    hw->mmio_read_hook = scanline_mmio_hook;

    /* Toggle AC flip-flop via 3C0h write, verify 3DAh read resets flip-flop. */
    nv9x_minivdd_io_out(&dev, 0x03C0u, 0x05u);
    assert(dos->ac_flip_flop == 1u);

    /* Initial desktop mode is 1024x768 (phys_height == 768). */
    g_hook_scanline = 0u;
    assert((nv9x_minivdd_io_in(&dev, 0x03DAu) & 0x08u) == 0u);
    assert(dos->ac_flip_flop == 0u);
    g_hook_scanline = 767u;
    assert((nv9x_minivdd_io_in(&dev, 0x03DAu) & 0x08u) == 0u);
    g_hook_scanline = 768u;
    assert((nv9x_minivdd_io_in(&dev, 0x03DAu) & 0x09u) == 0x09u);

    /* Switch head timing to 2560x1440 and confirm 3DAh tracks new vactive=1440. */
    assert(nv9x_disp_probe_and_modeset(&dev, 2560u, 1440u, 32u, 60u) == 0);
    g_hook_scanline = 720u;
    {
        uint8_t s0 = nv9x_minivdd_io_in(&dev, 0x03DAu);
        uint8_t s1 = nv9x_minivdd_io_in(&dev, 0x03DAu);
        assert((s0 & 0x08u) == 0u);
        assert((s1 & 0x08u) == 0u);
        assert((s0 & 0x01u) != (s1 & 0x01u)); /* HSync toggles during active scan */
    }
    g_hook_scanline = 1439u;
    assert((nv9x_minivdd_io_in(&dev, 0x03DAu) & 0x08u) == 0u);
    g_hook_scanline = 1440u;
    assert((nv9x_minivdd_io_in(&dev, 0x03DAu) & 0x09u) == 0x09u);
    g_hook_scanline = 1470u;
    assert((nv9x_minivdd_io_in(&dev, 0x03DAu) & 0x09u) == 0x09u);
    g_hook_scanline = 12u;
    assert((nv9x_minivdd_io_in(&dev, 0x03DAu) & 0x08u) == 0u);

    /* Virtual 70 Hz mode (VgaRetraceMode=1): deterministic 70 rising edges/sec, zero MMIO. */
    dev.cfg.vga_retrace_mode = 1u;
    hw->clock_step_ms = 0ULL;
    mmio_before = hw->mmio_read_count;
    for (ms = 0u; ms < 1000u; ++ms) {
        uint8_t st;
        uint32_t vb;
        hw->clock_ms = (uint64_t)ms;
        st = nv9x_minivdd_io_in(&dev, 0x03DAu);
        vb = (st & 0x08u) ? 1u : 0u;
        if (vb != 0u) {
            assert((st & 0x01u) == 0x01u);
        }
        if (vb == 1u && prev_vb == 0u) {
            rising_edges += 1u;
        }
        prev_vb = vb;
    }
    assert(hw->mmio_read_count == mmio_before);
    assert(rising_edges == 70u);

    assert(nv9x_vxd_system_exit(&dev) == 0);
    free(fw);
    free(hw);
}

static void test_focus_switch_restores_desktop_preserves_dos_shadow(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev, NV9X_STAGE_FULL);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    nv9x_disp_state_t *disp;
    uint32_t cursor_argb[NV9X_CURSOR_DIM * NV9X_CURSOR_DIM];
    nv9x_gamma_lut_t lut;
    nv9x_x86_regs_t r;
    nv9x_dos_state_req_t req;
    uint32_t bytes_ret = 0u;
    uint32_t i;

    /* Set desktop mode 1920x1080x32@60 + cursor + gamma LUT. */
    assert(nv9x_disp_probe_and_modeset(&dev, 1920u, 1080u, 32u, 60u) == 0);
    for (i = 0u; i < NV9X_CURSOR_DIM * NV9X_CURSOR_DIM; ++i) {
        cursor_argb[i] = 0xFF00AA55u + i;
    }
    assert(nv9x_disp_set_cursor(&dev, 123, 456, cursor_argb, 1) == 0);
    for (i = 0u; i < NV9X_GAMMA_ENTRIES; ++i) {
        lut.red[i] = (uint16_t)(i * 257u);
        lut.green[i] = (uint16_t)((255u - i) * 257u);
        lut.blue[i] = (uint16_t)(i * 128u);
    }
    assert(nv9x_disp_set_gamma_lut(&dev, &lut) == 0);

    /* Switch into DOS VM 7 fullscreen. */
    assert(nv9x_minivdd_focus_switch(&dev, 7u, 1) == 0);
    assert(dos->in_dos_fullscreen == 1u);
    assert(dos->active_vm_id == 7u);
    assert(dos->active_scanout_off == NV9X_BAR1_DOS_OFF);

    /* Enter Mode-X and write known patterns into all 4 planes + flip to sync BAR1_DOS. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x0013u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    vga_write_seq(&dev, 0x04u, 0x06u);
    for (i = 0u; i < 4u; ++i) {
        vga_write_seq(&dev, 0x02u, (uint8_t)(1u << i));
        nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x0020u, (uint8_t)(0xC0u + i));
    }
    vga_write_crtc(&dev, 0x0Cu, 0x20u);
    assert(hw->bar1_dos_write_count > 0u);
    assert(hw->bar1_dos_shadow[0x0020u] == 0xC0u);
    assert(hw->bar1_dos_shadow[NV9X_DOS_PLANE_SIZE + 0x0020u] == 0xC1u);
    assert(hw->bar1_dos_shadow[(2u * NV9X_DOS_PLANE_SIZE) + 0x0020u] == 0xC2u);
    assert(hw->bar1_dos_shadow[(3u * NV9X_DOS_PLANE_SIZE) + 0x0020u] == 0xC3u);

    /* Switch back to Windows desktop: scanout 0x00000000 restored, BAR1 DOS shadow intact. */
    hw->last_rm_ctrl_cmd = 0u;
    assert(nv9x_minivdd_focus_switch(&dev, 7u, 0) == 0);
    assert(dos->in_dos_fullscreen == 0u);
    assert(dos->active_scanout_off == 0x00000000u);
    assert(dos->dos_bar1_off == NV9X_BAR1_DOS_OFF);
    assert(dos->desktop_restored_count >= 1u);
    assert(hw->last_rm_ctrl_cmd != 0u);

    disp = (nv9x_disp_state_t *)dev.disp;
    assert(disp != NULL);
    assert(disp->active_mode.scanout_off == 0x00000000u);
    assert(disp->active_mode.width == 1920u);
    assert(disp->active_mode.height == 1080u);
    assert(disp->cursor_x == 123);
    assert(disp->cursor_y == 456);
    assert(disp->cursor_visible == 1u);
    assert(disp->gamma_lut.red[100] == lut.red[100]);

    /* Verify DOS shadow planes + BAR1_DOS (0x02000000) remain byte-for-byte preserved. */
    assert(dos->planes[0][0x0020u] == 0xC0u);
    assert(dos->planes[1][0x0020u] == 0xC1u);
    assert(dos->planes[2][0x0020u] == 0xC2u);
    assert(dos->planes[3][0x0020u] == 0xC3u);
    assert(hw->bar1_dos_shadow[0x0020u] == 0xC0u);
    assert(hw->bar1_dos_shadow[NV9X_DOS_PLANE_SIZE + 0x0020u] == 0xC1u);
    assert(hw->bar1_dos_shadow[(2u * NV9X_DOS_PLANE_SIZE) + 0x0020u] == 0xC2u);
    assert(hw->bar1_dos_shadow[(3u * NV9X_DOS_PLANE_SIZE) + 0x0020u] == 0xC3u);

    /* Verify NV9X_IOCTL_DOS_STATE dispatch (QUERY, FOCUS_SWITCH, SET_MODE, PRESENT). */
    memset(&req, 0, sizeof(req));
    req.op = NV9X_DOS_OP_QUERY;
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_DOS_STATE,
                          &req, (uint32_t)sizeof(req),
                          &req, (uint32_t)sizeof(req), &bytes_ret) == 0);
    assert(bytes_ret == sizeof(req));
    assert(req.vm_id == 7u);
    assert((req.flags & 0x01u) == 0x01u); /* dos3d_ready */
    assert((req.flags & 0x02u) == 0x00u); /* not fullscreen */

    memset(&req, 0, sizeof(req));
    req.op = NV9X_DOS_OP_FOCUS_SWITCH;
    req.vm_id = 9u;
    req.flags = 1u; /* to_dos_fullscreen */
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_DOS_STATE,
                          &req, (uint32_t)sizeof(req),
                          &req, (uint32_t)sizeof(req), &bytes_ret) == 0);
    assert(dos->active_vm_id == 9u);
    assert(dos->in_dos_fullscreen == 1u);

    memset(&req, 0, sizeof(req));
    req.op = NV9X_DOS_OP_SET_MODE;
    req.mode = 0x13u;
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_DOS_STATE,
                          &req, (uint32_t)sizeof(req),
                          &req, (uint32_t)sizeof(req), &bytes_ret) == 0);
    assert(dos->current_mode == 0x13u);

    memset(&req, 0, sizeof(req));
    req.op = NV9X_DOS_OP_PRESENT;
    req.mode = NV9X_DOS_FMT_INDEXED_8;
    req.width = 320u;
    req.height = 200u;
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_DOS_STATE,
                          &req, (uint32_t)sizeof(req),
                          &req, (uint32_t)sizeof(req), &bytes_ret) == 0);
    assert(hw->real_vbios_calls == 0u);

    assert(nv9x_vxd_system_exit(&dev) == 0);
    free(fw);
    free(hw);
}

static void test_stage6_isolation_and_exit_cleanup(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev, NV9X_STAGE_DISPLAY);

    assert(hw->vdd_register_calls == 0u);
    assert(dev.dos == NULL);

    assert(nv9x_vxd_init_to_stage(&dev, NV9X_STAGE_FULL) == 0);
    assert(dev.init_stage == NV9X_STAGE_FULL);
    assert(hw->vdd_register_calls == 1u);
    assert(dev.dos != NULL);

    assert(nv9x_vxd_system_exit(&dev) == 0);
    assert(dev.dos == NULL);
    assert(hw->real_vbios_calls == 0u);

    free(fw);
    free(hw);
}

static void test_mode_switch_clear_syncs_bar1_dos(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev, NV9X_STAGE_FULL);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    nv9x_x86_regs_t r;
    uint32_t i;

    assert(nv9x_minivdd_focus_switch(&dev, 5u, 1) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x0013u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    vga_write_seq(&dev, 0x04u, 0x06u);

    vga_write_seq(&dev, 0x02u, 0x01u);
    nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x0010u, 0xAAu);
    vga_write_seq(&dev, 0x02u, 0x02u);
    nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x4500u, 0xBBu);
    vga_write_seq(&dev, 0x02u, 0x04u);
    nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x8000u, 0xCCu);
    vga_write_seq(&dev, 0x02u, 0x08u);
    nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0xF000u, 0xDDu);
    vga_write_crtc(&dev, 0x0Cu, 0x10u);

    assert(hw->bar1_dos_shadow[0x0010u] == 0xAAu);
    assert(hw->bar1_dos_shadow[NV9X_DOS_PLANE_SIZE + 0x4500u] == 0xBBu);
    assert(hw->bar1_dos_shadow[(2u * NV9X_DOS_PLANE_SIZE) + 0x8000u] == 0xCCu);
    assert(hw->bar1_dos_shadow[(3u * NV9X_DOS_PLANE_SIZE) + 0xF000u] == 0xDDu);

    /* Mode switch with bit 7 clear (no_clear == 0) clears shadow AND BAR1_DOS. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x0013u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    for (i = 0u; i < (uint32_t)sizeof(hw->bar1_dos_shadow); ++i) {
        assert(hw->bar1_dos_shadow[i] == 0u);
    }

    /* Mode switch with bit 7 set (no_clear == 1) preserves VRAM contents. */
    vga_write_seq(&dev, 0x04u, 0x06u);
    vga_write_seq(&dev, 0x02u, 0x01u);
    nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x0024u, 0x5Au);
    vga_write_crtc(&dev, 0x0Cu, 0x04u);
    assert(hw->bar1_dos_shadow[0x0024u] == 0x5Au);
    memset(&r, 0, sizeof(r));
    r.eax = 0x0093u; /* Mode 13h | no_clear */
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert(dos->planes[0][0x0024u] == 0x5Au);
    assert(hw->bar1_dos_shadow[0x0024u] == 0x5Au);

    assert(nv9x_vxd_system_exit(&dev) == 0);
    free(fw);
    free(hw);
}

static void test_non_fullscreen_does_not_clobber_desktop_scanout(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev, NV9X_STAGE_FULL);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    nv9x_x86_regs_t r;

    /* Stage 7 init must not blit over desktop scanout 0x00000000. */
    assert(dos->in_dos_fullscreen == 0u);
    assert(dos->present_count == 0u);

    /* Non-fullscreen INT 10h AH=00h and CRTC 0Ch/0Dh must not blit desktop scanout. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x0003u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x0013u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    vga_write_seq(&dev, 0x04u, 0x06u);
    vga_write_seq(&dev, 0x02u, 0x01u);
    nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x0008u, 0x77u);
    vga_write_crtc(&dev, 0x0Cu, 0x20u);
    assert(dos->present_count == 0u);
    assert(dos->unswizzle_count == 0u);
    assert(dos->dirty_any == 1u);

    /* Entering fullscreen syncs pending shadow and submits first GPU blit. */
    assert(nv9x_minivdd_focus_switch(&dev, 2u, 1) == 0);
    assert(dos->present_count == 1u);
    assert(dos->unswizzle_count == 1u);
    assert(dos->dirty_any == 0u);
    assert(hw->bar1_dos_shadow[0x0008u] == 0x77u);

    assert(nv9x_vxd_system_exit(&dev) == 0);
    free(fw);
    free(hw);
}

static void test_bar1_sync_error_fails_closed_preserves_dirty_bits(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev, NV9X_STAGE_FULL);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    uint32_t slot = (dos->chan_handle & 0x00FFu) - 1u;
    uint32_t saved_off;
    uint32_t pre_present;
    uint32_t pre_unswizzle;
    uint64_t pre_fence;
    uint32_t pre_dwords;
    nv9x_x86_regs_t r;

    assert(nv9x_minivdd_focus_switch(&dev, 3u, 1) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x0013u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    vga_write_seq(&dev, 0x04u, 0x06u);

    /* Dirty plane 0 page 0 and plane 2 page 4. */
    vga_write_seq(&dev, 0x02u, 0x01u);
    nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x0010u, 0xE1u);
    vga_write_seq(&dev, 0x02u, 0x04u);
    nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x4010u, 0xE2u);

    pre_present = dos->present_count;
    pre_unswizzle = dos->unswizzle_count;
    pre_fence = dos->last_fence;
    pre_dwords = dev.gsp->channels[slot].submitted_dwords;

    /* Force out-of-range BAR1_DOS offset so dos_bar1_write_checked returns -ERANGE. */
    saved_off = dos->dos_bar1_off;
    dos->dos_bar1_off = (uint32_t)dev.bar1_size - 4096u;
    assert(nv9x_dos3d_present_frame(&dev, 320u, 240u,
                                    NV9X_DOS_FMT_MODEX_PLANAR,
                                    1024u, 768u) == -ERANGE);

    /* Must fail closed: no GPU submit, counters unchanged, dirty bits intact. */
    assert(dos->present_count == pre_present);
    assert(dos->unswizzle_count == pre_unswizzle);
    assert(dos->last_fence == pre_fence);
    assert(dev.gsp->channels[slot].submitted_dwords == pre_dwords);
    assert(dos->dirty_any == 1u);
    assert(dos->dirty_plane_mask == 0x05u);
    assert(dos->dirty_page_mask[0] == 0x0001u);
    assert(dos->dirty_page_mask[2] == 0x0010u);

    /* Restoring valid BAR1_DOS offset allows retry to sync, submit, and clear dirty bits. */
    dos->dos_bar1_off = saved_off;
    assert(nv9x_dos3d_present_frame(&dev, 320u, 240u,
                                    NV9X_DOS_FMT_MODEX_PLANAR,
                                    1024u, 768u) == 0);
    assert(dos->present_count == pre_present + 1u);
    assert(dos->unswizzle_count == pre_unswizzle + 1u);
    assert(dev.gsp->channels[slot].submitted_dwords > pre_dwords);
    assert(dos->dirty_any == 0u);
    assert(dos->dirty_plane_mask == 0u);
    assert(dos->dirty_page_mask[0] == 0u);
    assert(dos->dirty_page_mask[2] == 0u);
    assert(hw->bar1_dos_shadow[0x0010u] == 0xE1u);
    assert(hw->bar1_dos_shadow[(2u * NV9X_DOS_PLANE_SIZE) + 0x4010u] == 0xE2u);

    assert(nv9x_vxd_system_exit(&dev) == 0);
    free(fw);
    free(hw);
}

int main(void)
{
    test_int10_no_vbios_text_mode13_modex_dac_font();
    test_modex_planar_writes_and_page_flip_ga102_and_ad10x();
    test_dos_scaling_viewports_1080p_and_1440p();
    test_port_3da_retrace_native_and_70hz();
    test_focus_switch_restores_desktop_preserves_dos_shadow();
    test_stage6_isolation_and_exit_cleanup();
    test_mode_switch_clear_syncs_bar1_dos();
    test_non_fullscreen_does_not_clobber_desktop_scanout();
    test_bar1_sync_error_fails_closed_preserves_dirty_bits();
    printf("test_m2_minivdd_vga: PASS\n");
    return 0;
}
