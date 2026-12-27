/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stddef.h>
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

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] |
           ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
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
                                         nv9x_device_t *dev)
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
    rc = nv9x_vxd_init_to_stage(dev, NV9X_STAGE_FULL);
    assert(rc == 0);
    assert(dev->init_stage == NV9X_STAGE_FULL);

    *out_fw = fw;
    return hw;
}

static void teardown_mock(nv9x_device_t *dev, nv9x_mock_hw_t *hw, uint8_t *fw)
{
    nv9x_vbe_bind_buffer(dev, NULL, 0u);
    assert(nv9x_vxd_system_exit(dev) == 0);
    assert(dev->dos == NULL);
    assert(dev->vbe == NULL);
    nv9x_gsp_destroy(dev);
    nv9x_mm_destroy(dev);
    free(fw);
    free(hw);
}

static uint16_t find_vbe_mode(nv9x_device_t *dev, const uint8_t *info_buf,
                              uint16_t w, uint16_t h, uint8_t bpp)
{
    uint32_t list_ptr = rd_le32(info_buf + 0x00Eu);
    uint16_t list_off = (uint16_t)(list_ptr & 0xFFFFu);
    uint32_t pos = list_off;
    uint8_t mode_buf[256];
    nv9x_x86_regs_t r;

    assert(list_off >= 0x022u && list_off < 0x100u);
    while (pos + 1u < 512u) {
        uint16_t mode_id = rd_le16(info_buf + pos);
        if (mode_id == 0xFFFFu) {
            break;
        }
        memset(mode_buf, 0, sizeof(mode_buf));
        nv9x_vbe_bind_buffer(dev, mode_buf, (uint32_t)sizeof(mode_buf));
        memset(&r, 0, sizeof(r));
        r.eax = 0x4F01u;
        r.ecx = mode_id;
        assert(nv9x_minivdd_int10(dev, &r) == 0);
        assert((r.eax & 0xFFFFu) == 0x004Fu);
        if (rd_le16(mode_buf + 0x12u) == w &&
            rd_le16(mode_buf + 0x14u) == h &&
            mode_buf[0x19u] == bpp) {
            return mode_id;
        }
        pos += 2u;
    }
    return 0u;
}

static void test_4f00_controller_info_and_vram_cap(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    uint8_t info[512];
    uint8_t v12[512];
    nv9x_x86_regs_t r;
    uint32_t oem_ptr;
    uint16_t oem_off;
    uint32_t i;

    /* VBE 2.0/3.0 query with "VBE2" input and default VbeVramMB=32 -> 512 blocks. */
    memset(info, 0xCC, sizeof(info));
    memcpy(info, "VBE2", 4u);
    nv9x_vbe_bind_buffer(&dev, info, (uint32_t)sizeof(info));
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F00u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert(memcmp(info, "VESA", 4u) == 0);
    assert(rd_le16(info + 0x004u) == 0x0300u);
    assert((rd_le32(info + 0x00Au) & 0x01u) == 0x01u); /* 6/8-bit switchable DAC */
    assert(rd_le16(info + 0x012u) == 512u);

    oem_ptr = rd_le32(info + 0x006u);
    oem_off = (uint16_t)(oem_ptr & 0xFFFFu);
    assert(oem_off >= 0x100u && oem_off < 0x200u);
    assert(strcmp((const char *)(info + oem_off), "NV9X Virtual VBE 3.0") == 0);

    /* VbeVramMB = 8 -> 128 blocks, 16 -> 256 blocks, >32 clamped to 512. */
    dev.cfg.vbe_vram_mb = 8u;
    memcpy(info, "VBE2", 4u);
    nv9x_vbe_bind_buffer(&dev, info, (uint32_t)sizeof(info));
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F00u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert(rd_le16(info + 0x012u) == 128u);

    dev.cfg.vbe_vram_mb = 16u;
    memcpy(info, "VBE2", 4u);
    nv9x_vbe_bind_buffer(&dev, info, (uint32_t)sizeof(info));
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F00u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(rd_le16(info + 0x012u) == 256u);

    dev.cfg.vbe_vram_mb = 64u;
    memcpy(info, "VBE2", 4u);
    nv9x_vbe_bind_buffer(&dev, info, (uint32_t)sizeof(info));
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F00u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(rd_le16(info + 0x012u) <= 512u);
    assert(rd_le16(info + 0x012u) == 512u);

    /* VBE 1.2 caller (no "VBE2" input) must leave bytes 256..511 untouched. */
    memset(v12, 0xA5, sizeof(v12));
    nv9x_vbe_bind_buffer(&dev, v12, 256u);
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F00u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert(memcmp(v12, "VESA", 4u) == 0);
    oem_off = (uint16_t)(rd_le32(v12 + 0x006u) & 0xFFFFu);
    assert(oem_off < 256u);
    assert(strcmp((const char *)(v12 + oem_off), "NV9X Virtual VBE 3.0") == 0);
    for (i = 256u; i < 512u; ++i) {
        assert(v12[i] == 0xA5u);
    }

    assert(hw->real_vbios_calls == 0u);
    teardown_mock(&dev, hw, fw);
}

static void test_4f01_full_mode_matrix_and_physbase(void)
{
    static const uint16_t res[][2] = {
        {  320u,  200u },
        {  320u,  240u },
        {  320u,  400u },
        {  512u,  384u },
        {  640u,  400u },
        {  640u,  480u },
        {  800u,  600u },
        { 1024u,  768u },
        { 1280u,  960u },
        { 1280u, 1024u },
        { 1600u, 1200u }
    };
    static const uint8_t bpps[] = { 8u, 15u, 16u, 24u, 32u };
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    uint8_t info[512];
    uint8_t mode_buf[256];
    nv9x_x86_regs_t r;
    size_t ri;
    size_t bi;
    uint32_t expected_lfb = (uint32_t)(dev.bar1_phys + 0x02000000ULL);
    uint32_t total_modes = 0u;
    uint32_t list_off;

    assert(expected_lfb == 0xE2000000u);
    memset(info, 0, sizeof(info));
    memcpy(info, "VBE2", 4u);
    nv9x_vbe_bind_buffer(&dev, info, (uint32_t)sizeof(info));
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F00u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);

    list_off = rd_le32(info + 0x00Eu) & 0xFFFFu;
    while (rd_le16(info + list_off + (total_modes * 2u)) != 0xFFFFu) {
        total_modes += 1u;
        assert(total_modes < 100u);
    }
    assert(total_modes >= 55u);

    for (ri = 0u; ri < sizeof(res) / sizeof(res[0]); ++ri) {
        for (bi = 0u; bi < sizeof(bpps) / sizeof(bpps[0]); ++bi) {
            uint16_t w = res[ri][0];
            uint16_t h = res[ri][1];
            uint8_t bpp = bpps[bi];
            uint32_t bytes_pp = (bpp == 15u) ? 2u : (uint32_t)(bpp / 8u);
            uint16_t mode_id = find_vbe_mode(&dev, info, w, h, bpp);
            uint16_t attr;

            assert(mode_id >= 0x100u);
            memset(mode_buf, 0, sizeof(mode_buf));
            nv9x_vbe_bind_buffer(&dev, mode_buf, (uint32_t)sizeof(mode_buf));
            memset(&r, 0, sizeof(r));
            r.eax = 0x4F01u;
            r.ecx = mode_id;
            assert(nv9x_vbe_dispatch(&dev, &r) == 0);
            assert((r.eax & 0xFFFFu) == 0x004Fu);

            attr = rd_le16(mode_buf + 0x00u);
            assert((attr & 0x009Bu) == 0x009Bu); /* supported, color, graphics, LFB */
            assert((attr & 0x0040u) == 0x0000u); /* banked window available */
            assert(rd_le16(mode_buf + 0x04u) == 64u);
            assert(rd_le16(mode_buf + 0x06u) == 64u);
            assert(rd_le16(mode_buf + 0x08u) == 0xA000u);
            assert(rd_le16(mode_buf + 0x10u) == (uint16_t)(w * bytes_pp));
            assert(rd_le16(mode_buf + 0x32u) == (uint16_t)(w * bytes_pp));
            assert(rd_le32(mode_buf + 0x28u) == expected_lfb);
            assert(mode_buf[0x1Bu] == ((bpp == 8u) ? 0x04u : 0x06u));
            assert(rd_le32(mode_buf + 0x3Eu) >= 25175000u);

            if (bpp == 15u) {
                assert(mode_buf[0x1Fu] == 5u && mode_buf[0x20u] == 10u);
                assert(mode_buf[0x21u] == 5u && mode_buf[0x22u] == 5u);
                assert(mode_buf[0x23u] == 5u && mode_buf[0x24u] == 0u);
            } else if (bpp == 16u) {
                assert(mode_buf[0x1Fu] == 5u && mode_buf[0x20u] == 11u);
                assert(mode_buf[0x21u] == 6u && mode_buf[0x22u] == 5u);
                assert(mode_buf[0x23u] == 5u && mode_buf[0x24u] == 0u);
            } else if (bpp == 24u || bpp == 32u) {
                assert(mode_buf[0x1Fu] == 8u && mode_buf[0x20u] == 16u);
                assert(mode_buf[0x21u] == 8u && mode_buf[0x22u] == 8u);
                assert(mode_buf[0x23u] == 8u && mode_buf[0x24u] == 0u);
            }
        }
    }

    /* Unknown mode must fail cleanly with AX=0x014F. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F01u;
    r.ecx = 0x01FFu;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    assert(hw->real_vbios_calls == 0u);
    teardown_mock(&dev, hw, fw);
}

static void test_4f02_lfb_disable_and_fullscreen_gate(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    uint8_t mode_buf[256];
    nv9x_x86_regs_t r;

    /* With EnableVbeLfb=0, LFB capability bit is cleared and PhysBasePtr == 0. */
    dev.cfg.enable_vbe_lfb = 0u;
    memset(mode_buf, 0, sizeof(mode_buf));
    nv9x_vbe_bind_buffer(&dev, mode_buf, (uint32_t)sizeof(mode_buf));
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F01u;
    r.ecx = 0x0101u; /* 640x480x8 */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((rd_le16(mode_buf + 0x00u) & 0x0080u) == 0u);
    assert((rd_le16(mode_buf + 0x00u) & 0x0040u) == 0u);
    assert(rd_le32(mode_buf + 0x28u) == 0u);

    /* D14 (LFB) mode set fails cleanly without changing mode. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x4101u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);
    assert(dos->vbe.current_mode == 0u);

    /* Banked mode set (D14 clear) succeeds and does not blit desktop while non-fullscreen. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x0101u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert(dos->present_count == 0u);
    assert(dos->cur_width == 640u && dos->cur_height == 480u && dos->cur_bpp == 8u);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F03u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert((r.ebx & 0xFFFFu) == 0x0101u);

    /* Re-enable LFB, enter DOS fullscreen, and verify LFB mode set + D15 no-clear. */
    dev.cfg.enable_vbe_lfb = 1u;
    assert(nv9x_minivdd_focus_switch(&dev, 4u, 1) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x4105u; /* 1024x768x8 LFB */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert(dos->present_count >= 1u);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F03u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.ebx & 0xFFFFu) == 0x4105u);

    dos->planes[0][0x10u] = 0x5Au;
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0xC105u; /* LFB | NO_CLEAR */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(dos->planes[0][0x10u] == 0x5Au);

    /* Save/restore state (4F04h). */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F04u;
    r.edx = 0x0000u; /* query size */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert((r.ebx & 0xFFFFu) > 0u);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F04u;
    r.edx = 0x0001u; /* save */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    dos->vbe.bank_idx = 3u;
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F04u;
    r.edx = 0x0002u; /* restore */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(dos->vbe.bank_idx == 0u);

    assert(hw->real_vbios_calls == 0u);
    teardown_mock(&dev, hw, fw);
}

static void test_4f05_bank_4f06_4f07_triple_buffer_and_dac(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    uint8_t pal_in[4u * 4u];
    uint8_t pal_out[4u * 4u];
    uint32_t writes_before;
    uint32_t flips_before;
    uint32_t page_bytes;
    nv9x_x86_regs_t r;

    assert(nv9x_minivdd_focus_switch(&dev, 5u, 1) == 0);

    /* Set 640x480x32 LFB (mode 0x140). */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x4140u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(dos->vbe.bytes_per_scanline == 2560u);

    /* 4F05h updates 64 KB sliding window offset with ZERO VRAM copies. */
    writes_before = hw->bar1_dos_write_count;
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F05u;
    r.ebx = 0x0000u; /* BH=0 set, BL=0 window A */
    r.edx = 7u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert(dos->vbe_bank_idx == 7u);
    assert(dos->vbe.bank_byte_off == 7u * 65536u);
    assert(hw->bar1_dos_write_count == writes_before);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F05u;
    r.ebx = 0x0100u; /* BH=1 get */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.edx & 0xFFFFu) == 7u);

    /* Window B and out-of-range bank must fail cleanly. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F05u;
    r.ebx = 0x0001u;
    r.edx = 0u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F05u;
    r.ebx = 0x0000u;
    r.edx = 512u; /* >= 32 MB / 64 KB */
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    /* 4F06h BL=02h sets scanline pitch in bytes for triple buffering. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F06u;
    r.ebx = 0x0002u;
    r.ecx = 4096u; /* 1024 pixels wide at 32bpp */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert((r.ebx & 0xFFFFu) == 4096u);
    assert((r.ecx & 0xFFFFu) == 1024u);
    assert((r.edx & 0xFFFFu) >= 1440u);
    assert(dos->vbe_pitch_bytes == 4096u);

    /* 4F06h BL=01h reads back current pitch; BL=03h reports max. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F06u;
    r.ebx = 0x0001u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.ebx & 0xFFFFu) == 4096u);
    assert((r.ecx & 0xFFFFu) == 1024u);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F06u;
    r.ebx = 0x0003u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.ebx & 0xFFFFu) >= 4096u);

    /* 4F07h BL=02h schedules triple-buffer flip by byte offset; BL=04h queries status. */
    page_bytes = 4096u * 480u;
    flips_before = dos->page_flip_count;
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F07u;
    r.ebx = 0x0002u;
    r.ecx = page_bytes * 2u; /* buffer 2 */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert(dos->vbe.scheduled_start_byte_off == page_bytes * 2u);
    assert(dos->display_start_byte_off == page_bytes * 2u);
    assert(dos->page_flip_count > flips_before);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F07u;
    r.ebx = 0x0004u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert((r.ecx & 0xFFFFu) == 1u); /* flip completed on fullscreen present */

    /* 4F07h BL=80h sets display start (vsync flip) and BL=01h reads it back. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F07u;
    r.ebx = 0x0080u;
    r.ecx = 16u;
    r.edx = 480u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert(dos->vbe.vsync_flip_count == 1u);
    assert(dos->display_start_byte_off == (480u * 4096u) + (16u * 4u));

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F07u;
    r.ebx = 0x0001u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.ecx & 0xFFFFu) == 16u);
    assert((r.edx & 0xFFFFu) == 480u);

    /* Out-of-VRAM display start fails cleanly. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F07u;
    r.ebx = 0x0002u;
    r.ecx = 32u * 1024u * 1024u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    /* 4F08h DAC width 6 -> 8 -> 6 + 4F09h palette update (B, G, R, A order). */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F08u;
    r.ebx = 0x0001u; /* get */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(((r.ebx >> 8) & 0xFFu) == 6u);

    /* Write 6-bit entries starting at index 10. */
    pal_in[0] = 0x11u; pal_in[1] = 0x22u; pal_in[2] = 0x33u; pal_in[3] = 0x00u;
    pal_in[4] = 0x05u; pal_in[5] = 0x15u; pal_in[6] = 0x25u; pal_in[7] = 0x00u;
    nv9x_vbe_bind_buffer(&dev, pal_in, 8u);
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F09u;
    r.ebx = 0x0000u;
    r.ecx = 2u;
    r.edx = 10u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(dos->dac_lut[10][0] == 0x33u);
    assert(dos->dac_lut[10][1] == 0x22u);
    assert(dos->dac_lut[10][2] == 0x11u);

    /* Switch to 8-bit DAC and write full 8-bit palette entries via BL=80h. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F08u;
    r.ebx = 0x0800u; /* BH=8, BL=0 set */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(((r.ebx >> 8) & 0xFFu) == 8u);

    pal_in[0] = 0x20u; pal_in[1] = 0x80u; pal_in[2] = 0xFCu; pal_in[3] = 0x00u;
    nv9x_vbe_bind_buffer(&dev, pal_in, 4u);
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F09u;
    r.ebx = 0x0080u; /* set during retrace */
    r.ecx = 1u;
    r.edx = 20u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(dos->vbe.vsync_pal_count == 1u);
    assert(dos->dac_lut[20][0] == (0xFCu >> 2));
    assert(dos->dac_lut[20][1] == (0x80u >> 2));
    assert(dos->dac_lut[20][2] == (0x20u >> 2));

    memset(pal_out, 0, sizeof(pal_out));
    nv9x_vbe_bind_buffer(&dev, pal_out, 4u);
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F09u;
    r.ebx = 0x0001u; /* get */
    r.ecx = 1u;
    r.edx = 20u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(pal_out[0] == 0x20u && pal_out[1] == 0x80u && pal_out[2] == 0xFCu);

    /* Invalid DAC width (e.g. 10) and out-of-range palette count fail cleanly. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F08u;
    r.ebx = 0x0A00u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F09u;
    r.ebx = 0x0000u;
    r.ecx = 10u;
    r.edx = 250u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    assert(hw->real_vbios_calls == 0u);
    teardown_mock(&dev, hw, fw);
}

static void test_4f0a_pm_table_and_4f0b_native_refresh(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    nv9x_disp_state_t *disp = (nv9x_disp_state_t *)dev.disp;
    uint8_t pm_copy[512];
    uint16_t off_win;
    uint16_t off_start;
    uint16_t off_pal;
    uint16_t off_io;
    uint32_t clk60;
    uint32_t clk120;
    nv9x_x86_regs_t r;

    /* 4F0Ah returns relocatable PM interface table pointing into vbe_pm16.asm blob. */
    assert(nv9x_vbe_pm_table_size > 8u);
    assert(nv9x_vbe_pm_table_size <= sizeof(pm_copy));
    memset(pm_copy, 0, sizeof(pm_copy));
    nv9x_vbe_bind_buffer(&dev, pm_copy, (uint32_t)sizeof(pm_copy));
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F0Au;
    r.ebx = 0x0000u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert((r.ecx & 0xFFFFu) == nv9x_vbe_pm_table_size);
    assert(memcmp(pm_copy, nv9x_vbe_pm_table_blob, nv9x_vbe_pm_table_size) == 0);

    off_win = rd_le16(pm_copy + 0x00u);
    off_start = rd_le16(pm_copy + 0x02u);
    off_pal = rd_le16(pm_copy + 0x04u);
    off_io = rd_le16(pm_copy + 0x06u);

    assert(off_win >= 8u && off_win < nv9x_vbe_pm_table_size);
    assert(off_start >= 8u && off_start < nv9x_vbe_pm_table_size);
    assert(off_pal >= 8u && off_pal < nv9x_vbe_pm_table_size);
    assert(off_io >= 8u && off_io + 2u <= nv9x_vbe_pm_table_size);
    assert(off_win != off_start && off_start != off_pal && off_win != off_pal);
    /* Each stub ends with near RET (0xC3) before the next entry. */
    assert(pm_copy[off_start - 1u] == 0xC3u);
    assert(pm_copy[off_pal - 1u] == 0xC3u);
    assert(pm_copy[off_io - 1u] == 0xC3u);

    /* I/O port list ends with 0xFFFF terminator. */
    assert(rd_le16(pm_copy + nv9x_vbe_pm_table_size - 2u) == 0xFFFFu);

    /* 4F0Bh reports pixel clock derived from monitor native refresh rate. */
    disp->native_refresh_hz = 60u;
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F0Bu;
    r.ebx = 0x0000u;
    r.edx = 0x0105u; /* 1024x768x8 */
    r.ecx = 0u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    clk60 = r.ecx;
    assert(clk60 > 50000000u && clk60 < 90000000u);

    disp->native_refresh_hz = 120u;
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F0Bu;
    r.ebx = 0x0000u;
    r.edx = 0x0105u;
    r.ecx = 0u;
    assert(nv9x_minivdd_int10(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    clk120 = r.ecx;
    assert(clk120 == clk60 * 2u);

    /* Unsupported 4F0Ch+ returns AX=0x014F cleanly. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F0Cu;
    assert(nv9x_minivdd_int10(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    assert(hw->real_vbios_calls == 0u);
    teardown_mock(&dev, hw, fw);
}

static uint32_t pm_get_r8(const uint32_t regs[8], uint32_t r)
{
    if (r < 4u) {
        return regs[r] & 0xFFu;
    }
    return (regs[r - 4u] >> 8) & 0xFFu;
}

static void pm_set_r8(uint32_t regs[8], uint32_t r, uint8_t v)
{
    if (r < 4u) {
        regs[r] = (regs[r] & 0xFFFFFF00u) | (uint32_t)v;
    } else {
        regs[r - 4u] = (regs[r - 4u] & 0xFFFF00FFu) | ((uint32_t)v << 8);
    }
}

static void exec_vbe_pm_stub(nv9x_device_t *dev, const uint8_t *blob,
                             uint32_t blob_len, uint32_t entry_off,
                             nv9x_x86_regs_t *io_regs)
{
    uint32_t regs[8];
    uint32_t stack[16];
    int sp = 0;
    int zf = 0;
    uint32_t pc = entry_off;
    uint32_t steps = 0u;
    uint32_t retrace_seq = 0u;

    regs[0] = io_regs->eax;
    regs[1] = io_regs->ecx;
    regs[2] = io_regs->edx;
    regs[3] = io_regs->ebx;
    regs[4] = 0u;
    regs[5] = 0u;
    regs[6] = io_regs->esi;
    regs[7] = io_regs->edi;

    while (steps < 256u) {
        int op16 = 0;
        uint8_t op;

        assert(pc < blob_len);
        op = blob[pc++];
        if (op == 0x66u) {
            op16 = 1;
            assert(pc < blob_len);
            op = blob[pc++];
        }

        if (op >= 0x50u && op <= 0x57u) {
            assert(sp < 16);
            stack[sp++] = regs[op - 0x50u];
        } else if (op >= 0x58u && op <= 0x5Fu) {
            assert(sp > 0);
            regs[op - 0x58u] = stack[--sp];
        } else if (op == 0x85u) {
            uint8_t modrm = blob[pc++];
            uint32_t r1 = (modrm >> 3) & 7u;
            uint32_t r2 = modrm & 7u;
            uint32_t v;
            assert((modrm >> 6) == 3u);
            v = op16 ? ((regs[r1] & regs[r2]) & 0xFFFFu) : (regs[r1] & regs[r2]);
            zf = (v == 0u) ? 1 : 0;
        } else if (op == 0xA8u) {
            uint8_t imm = blob[pc++];
            zf = (((regs[0] & 0xFFu) & imm) == 0u) ? 1 : 0;
        } else if (op == 0x88u) {
            uint8_t modrm = blob[pc++];
            assert((modrm >> 6) == 3u);
            pm_set_r8(regs, modrm & 7u, (uint8_t)pm_get_r8(regs, (modrm >> 3) & 7u));
        } else if (op == 0x89u) {
            uint8_t modrm = blob[pc++];
            uint32_t src = (modrm >> 3) & 7u;
            uint32_t dst = modrm & 7u;
            assert((modrm >> 6) == 3u);
            if (op16) {
                regs[dst] = (regs[dst] & 0xFFFF0000u) | (regs[src] & 0xFFFFu);
            } else {
                regs[dst] = regs[src];
            }
        } else if (op == 0x8Au) {
            uint8_t modrm = blob[pc++];
            assert((modrm >> 6) == 3u);
            pm_set_r8(regs, (modrm >> 3) & 7u, (uint8_t)pm_get_r8(regs, modrm & 7u));
        } else if (op >= 0xB0u && op <= 0xB7u) {
            pm_set_r8(regs, op - 0xB0u, blob[pc++]);
        } else if (op >= 0xB8u && op <= 0xBFu) {
            if (op16) {
                uint16_t imm = rd_le16(blob + pc);
                pc += 2u;
                regs[op - 0xB8u] = (regs[op - 0xB8u] & 0xFFFF0000u) | (uint32_t)imm;
            } else {
                uint32_t imm = rd_le32(blob + pc);
                pc += 4u;
                regs[op - 0xB8u] = imm;
            }
        } else if (op == 0x74u) {
            int8_t rel = (int8_t)blob[pc++];
            if (zf) {
                pc = (uint32_t)((int32_t)pc + (int32_t)rel);
            }
        } else if (op == 0x75u) {
            int8_t rel = (int8_t)blob[pc++];
            if (!zf) {
                pc = (uint32_t)((int32_t)pc + (int32_t)rel);
            }
        } else if (op == 0xECu) {
            uint16_t port = (uint16_t)(regs[2] & 0xFFFFu);
            uint8_t v;
            if (port == 0x03DAu) {
                /* Transition 08h -> 00h -> 08h so wait-for-retrace exits cleanly. */
                static const uint8_t seq[3] = { 0x08u, 0x00u, 0x08u };
                v = seq[retrace_seq < 3u ? retrace_seq++ : 2u];
            } else {
                v = nv9x_minivdd_io_in(dev, port);
            }
            regs[0] = (regs[0] & 0xFFFFFF00u) | (uint32_t)v;
        } else if (op == 0xEEu) {
            nv9x_minivdd_io_out(dev, (uint16_t)(regs[2] & 0xFFFFu),
                                (uint8_t)(regs[0] & 0xFFu));
        } else if (op == 0xC3u) {
            assert(sp == 0);
            io_regs->eax = regs[0];
            io_regs->ecx = regs[1];
            io_regs->edx = regs[2];
            io_regs->ebx = regs[3];
            io_regs->esi = regs[6];
            io_regs->edi = regs[7];
            return;
        } else {
            assert(0 && "unexpected opcode in vbe_pm16 stub");
        }
        steps += 1u;
    }
    assert(0 && "vbe_pm16 stub exceeded step limit");
}

static void test_pm_stubs_drive_trapped_ports_32bit_start(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    uint16_t off_win = rd_le16(nv9x_vbe_pm_table_blob + 0x00u);
    uint16_t off_start = rd_le16(nv9x_vbe_pm_table_blob + 0x02u);
    nv9x_x86_regs_t r;

    /* Put device in 640x480x32 LFB fullscreen mode. */
    assert(nv9x_minivdd_focus_switch(&dev, 6u, 1) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x4140u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);

    /* Execute assembled SetWindow stub with bank 0x0109 (> 8 bits). */
    memset(&r, 0, sizeof(r));
    r.ebx = 0x0000u;
    r.edx = 0x0109u;
    exec_vbe_pm_stub(&dev, nv9x_vbe_pm_table_blob, nv9x_vbe_pm_table_size,
                     off_win, &r);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert((r.edx & 0xFFFFu) == 0x0109u);
    assert(dos->vbe.bank_idx == 0x0109u);
    assert(dos->vbe_bank_idx == 0x0109u);
    assert(dos->vbe.bank_byte_off == 0x0109u * 65536u);

    /* Read back committed bank bytes via trapped 0x01CE/0x01CF ports. */
    nv9x_minivdd_io_out(&dev, NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_BANK_LO);
    assert(nv9x_minivdd_io_in(&dev, NV9X_VBE_IO_PORT_DATA) == 0x09u);
    nv9x_minivdd_io_out(&dev, NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_BANK_HI);
    assert(nv9x_minivdd_io_in(&dev, NV9X_VBE_IO_PORT_DATA) == 0x01u);

    /* Rejected out-of-range bank write must not change committed BANK_LO/HI readback. */
    nv9x_minivdd_io_out(&dev, NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_BANK_LO);
    nv9x_minivdd_io_out(&dev, NV9X_VBE_IO_PORT_DATA, 0x55u);
    nv9x_minivdd_io_out(&dev, NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_BANK_HI);
    nv9x_minivdd_io_out(&dev, NV9X_VBE_IO_PORT_DATA, 0xFFu);
    assert(dos->vbe.bank_idx == 0x0109u);
    nv9x_minivdd_io_out(&dev, NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_BANK_LO);
    assert(nv9x_minivdd_io_in(&dev, NV9X_VBE_IO_PORT_DATA) == 0x09u);
    nv9x_minivdd_io_out(&dev, NV9X_VBE_IO_PORT_INDEX, NV9X_VBE_IO_INDEX_BANK_HI);
    assert(nv9x_minivdd_io_in(&dev, NV9X_VBE_IO_PORT_DATA) == 0x01u);

    /* Invalid window B rejected by stub without changing bank. */
    memset(&r, 0, sizeof(r));
    r.ebx = 0x0001u;
    r.edx = 0x0002u;
    exec_vbe_pm_stub(&dev, nv9x_vbe_pm_table_blob, nv9x_vbe_pm_table_size,
                     off_win, &r);
    assert((r.eax & 0xFFFFu) == 0x014Fu);
    assert(dos->vbe.bank_idx == 0x0109u);

    /* Execute assembled SetDisplayStart stub with non-zero bits [31:16]. */
    memset(&r, 0, sizeof(r));
    r.ebx = 0x0000u;
    r.edx = 0x0012u; /* bits [31:16] */
    r.ecx = 0x3450u; /* bits [15:0] -> 0x00123450 */
    exec_vbe_pm_stub(&dev, nv9x_vbe_pm_table_blob, nv9x_vbe_pm_table_size,
                     off_start, &r);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert((r.edx & 0xFFFFu) == 0x0012u);
    assert((r.ecx & 0xFFFFu) == 0x3450u);
    assert(dos->vbe.display_start_byte_off == 0x00123450u);
    assert(dos->display_start_byte_off == 0x00123450u);
    assert(dos->display_start_addr == 0x00123450u);
    assert(dos->crtc[0x0Cu] == 0x34u);
    assert(dos->crtc[0x0Du] == 0x50u);

    /* Execute SetDisplayStart with BL=80h (vsync) and high start 0x00251000. */
    memset(&r, 0, sizeof(r));
    r.ebx = 0x0080u;
    r.edx = 0x0025u;
    r.ecx = 0x1000u;
    exec_vbe_pm_stub(&dev, nv9x_vbe_pm_table_blob, nv9x_vbe_pm_table_size,
                     off_start, &r);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert(dos->vbe.display_start_byte_off == 0x00251000u);
    assert(dos->display_start_byte_off == 0x00251000u);
    assert(dos->vbe.vsync_flip_count == 1u);

    assert(hw->real_vbios_calls == 0u);
    teardown_mock(&dev, hw, fw);
}

static void test_4f04_full_mode_geometry_restore(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    nv9x_x86_regs_t r;

    /* Set 0x0101 (640x480x8) and save state. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x4101u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F04u;
    r.edx = 0x0001u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);

    /* Switch to 0x0140 (640x480x32). */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x4140u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(dos->vbe.bytes_per_scanline == 2560u);
    assert(dos->cur_fmt == NV9X_DOS_FMT_XRGB8888);

    /* Restore 0x0101 and confirm all VBE and DOS geometry fields match. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F04u;
    r.edx = 0x0002u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(dos->vbe.current_mode == 0x0101u);
    assert(dos->vbe.bytes_per_scanline == 640u);
    assert(dos->vbe.bytes_per_pixel == 1u);
    assert(dos->vbe.cur_width == 640u);
    assert(dos->vbe.cur_height == 480u);
    assert(dos->vbe.cur_bpp == 8u);
    assert(dos->vbe.max_scanlines == ((32u * 1024u * 1024u) / 640u));
    assert(dos->cur_width == 640u);
    assert(dos->cur_height == 480u);
    assert(dos->cur_bpp == 8u);
    assert(dos->cur_fmt == NV9X_DOS_FMT_INDEXED_8);

    assert(hw->real_vbios_calls == 0u);
    teardown_mock(&dev, hw, fw);
}

static void test_present_error_rolls_back_4f02_and_4f07(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    nv9x_dos_state_t *dos = (nv9x_dos_state_t *)dev.dos;
    uint32_t saved_bar1_off;
    uint32_t pre_flips;
    uint32_t pre_vsync_flips;
    uint32_t pre_start_off;
    uint32_t pre_sched;
    uint32_t pre_slot;
    uint32_t i;
    nv9x_x86_regs_t r;

    assert(nv9x_minivdd_focus_switch(&dev, 8u, 1) == 0);
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x4140u; /* 640x480x32 LFB */
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);

    /* Plant sentinel byte in plane 0 page 0 (Chain-4: 0x40 -> p=0, off=0x10) and sync via 4F07h. */
    nv9x_minivdd_vga_write8(&dev, 0xA0000u + 0x40u, 0x77u);
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F07u;
    r.ebx = 0x0000u;
    r.ecx = 16u;
    r.edx = 10u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert(hw->bar1_dos_shadow[0x10u] == 0x77u);

    /* Mark plane 2 page 3 dirty with a distinct sentinel and dirty mask. */
    dos->dirty_plane_mask = 0x04u;
    dos->dirty_page_mask[2] = 0x0008u;
    dos->dirty_any = 1u;
    dos->planes[2][0x3010u] = 0x99u;

    pre_flips = dos->page_flip_count;
    pre_vsync_flips = dos->vbe.vsync_flip_count;
    pre_start_off = dos->vbe.display_start_byte_off;
    pre_sched = dos->vbe.scheduled_start_byte_off;

    /* (a) Force out-of-range BAR1_DOS offset so present fails with -ERANGE. */
    saved_bar1_off = dos->dos_bar1_off;
    dos->dos_bar1_off = NV9X_BAR1_SIZE;

    /* 4F02h with no_clear == 0 fails closed without mutating mode, planes, or dirty bits. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x4101u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);
    assert(dos->vbe.current_mode == 0x0140u);
    assert(dos->vbe.cur_bpp == 32u);
    assert(dos->vbe.bytes_per_scanline == 2560u);
    assert(dos->vbe.display_start_x == 16u);
    assert(dos->vbe.display_start_y == 10u);
    assert(dos->cur_fmt == NV9X_DOS_FMT_XRGB8888);
    assert(dos->planes[0][0x10u] == 0x77u);
    assert(dos->planes[2][0x3010u] == 0x99u);
    assert(dos->dirty_any == 1u);
    assert(dos->dirty_plane_mask == 0x04u);
    assert(dos->dirty_page_mask[2] == 0x0008u);
    assert(hw->bar1_dos_shadow[0x10u] == 0x77u);

    /* 4F07h BL=00h, 80h, 02h, 82h all fail without mutating start or counters. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F07u;
    r.ebx = 0x0000u;
    r.ecx = 4u;
    r.edx = 20u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F07u;
    r.ebx = 0x0080u;
    r.ecx = 4u;
    r.edx = 20u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F07u;
    r.ebx = 0x0002u;
    r.ecx = 2560u * 480u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    memset(&r, 0, sizeof(r));
    r.eax = 0x4F07u;
    r.ebx = 0x0082u;
    r.ecx = 2560u * 480u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);

    assert(dos->vbe.display_start_x == 16u);
    assert(dos->vbe.display_start_y == 10u);
    assert(dos->vbe.display_start_byte_off == pre_start_off);
    assert(dos->vbe.scheduled_start_byte_off == pre_sched);
    assert(dos->display_start_byte_off == pre_start_off);
    assert(dos->page_flip_count == pre_flips);
    assert(dos->vbe.vsync_flip_count == pre_vsync_flips);

    dos->dos_bar1_off = saved_bar1_off;

    /* (b) 4F02h BX=0x4101 (no_clear == 0) with chan_handle == 0u (-ENODEV). */
    {
        uint32_t saved_chan = dos->chan_handle;
        dos->chan_handle = 0u;
        memset(&r, 0, sizeof(r));
        r.eax = 0x4F02u;
        r.ebx = 0x4101u;
        assert(nv9x_vbe_dispatch(&dev, &r) != 0);
        assert((r.eax & 0xFFFFu) == 0x014Fu);
        assert(dos->vbe.current_mode == 0x0140u);
        assert(dos->vbe.cur_bpp == 32u);
        assert(dos->vbe.bytes_per_scanline == 2560u);
        assert(dos->vbe.display_start_x == 16u);
        assert(dos->vbe.display_start_y == 10u);
        assert(dos->vbe.display_start_byte_off == pre_start_off);
        assert(dos->cur_fmt == NV9X_DOS_FMT_XRGB8888);
        assert(dos->display_start_byte_off == pre_start_off);
        assert(dos->planes[0][0x10u] == 0x77u);
        assert(dos->planes[2][0x3010u] == 0x99u);
        assert(dos->dirty_any == 1u);
        assert(dos->dirty_plane_mask == 0x04u);
        assert(dos->dirty_page_mask[2] == 0x0008u);
        assert(hw->bar1_dos_shadow[0x10u] == 0x77u);
        dos->chan_handle = saved_chan;
    }

    /* (c) 4F02h BX=0x4101 (no_clear == 0) with forced nv9x_chan_submit failure. */
    pre_slot = (dos->chan_handle & 0x00FFu) - 1u;
    dev.gsp->channels[pre_slot].in_use = 0u;
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x4101u;
    assert(nv9x_vbe_dispatch(&dev, &r) != 0);
    assert((r.eax & 0xFFFFu) == 0x014Fu);
    assert(dos->vbe.current_mode == 0x0140u);
    assert(dos->vbe.cur_bpp == 32u);
    assert(dos->vbe.bytes_per_scanline == 2560u);
    assert(dos->cur_fmt == NV9X_DOS_FMT_XRGB8888);
    assert(dos->planes[0][0x10u] == 0x77u);
    assert(dos->planes[2][0x3010u] == 0x99u);
    assert(dos->dirty_any == 1u);
    assert(dos->dirty_plane_mask == 0x04u);
    assert(dos->dirty_page_mask[2] == 0x0008u);
    assert(hw->bar1_dos_shadow[0x10u] == 0x77u);
    dev.gsp->channels[pre_slot].in_use = 1u;

    /* (d) Once healthy, 4F02h BX=0x4101 emits CLEAR_FIRST (no DRAW_QUAD/BAR1_DOS sample)
       and zeroes BOTH planes, dirty masks, and BAR1_DOS. */
    memset(&r, 0, sizeof(r));
    r.eax = 0x4F02u;
    r.ebx = 0x4101u;
    assert(nv9x_vbe_dispatch(&dev, &r) == 0);
    assert((r.eax & 0xFFFFu) == 0x004Fu);
    assert(dos->vbe.current_mode == 0x0101u);
    {
        uint32_t found_clear = 0u;
        uint32_t found_draw_quad = 0u;
        uint32_t found_src_addr = 0u;
        for (i = 0u; i + 1u < dos->last_pb_dwords; ++i) {
            uint32_t hdr = dos->pb_scratch[i];
            uint32_t meth = (hdr & 0x1FFFu) << 2;
            uint32_t subc = (hdr >> 13) & 0x7u;
            if (subc == NV9X_SUBC_3D && meth == NV9X_DOS3D_METH_CLEAR_FIRST &&
                dos->pb_scratch[i + 1u] == 0x00000000u) {
                found_clear = 1u;
            }
            if (subc == NV9X_SUBC_3D && meth == NV9X_DOS3D_METH_DRAW_QUAD) {
                found_draw_quad = 1u;
            }
            if (subc == NV9X_SUBC_3D &&
                (meth == NV9X_DOS3D_METH_SET_SRC_ADDR_HI ||
                 meth == NV9X_DOS3D_METH_SET_SRC_ADDR_LO)) {
                found_src_addr = 1u;
            }
        }
        assert(found_clear == 1u);
        assert(found_draw_quad == 0u);
        assert(found_src_addr == 0u);
    }
    assert(dos->planes[0][0x10u] == 0u);
    assert(dos->planes[2][0x3010u] == 0u);
    assert(dos->dirty_any == 0u);
    assert(dos->dirty_plane_mask == 0u);
    for (i = 0u; i < NV9X_DOS_PLANE_COUNT; ++i) {
        assert(dos->dirty_page_mask[i] == 0u);
    }
    for (i = 0u; i < (uint32_t)sizeof(hw->bar1_dos_shadow); ++i) {
        assert(hw->bar1_dos_shadow[i] == 0u);
    }

    assert(hw->real_vbios_calls == 0u);
    teardown_mock(&dev, hw, fw);
}

int main(void)
{
    test_4f00_controller_info_and_vram_cap();
    test_4f01_full_mode_matrix_and_physbase();
    test_4f02_lfb_disable_and_fullscreen_gate();
    test_4f05_bank_4f06_4f07_triple_buffer_and_dac();
    test_4f0a_pm_table_and_4f0b_native_refresh();
    test_pm_stubs_drive_trapped_ports_32bit_start();
    test_4f04_full_mode_geometry_restore();
    test_present_error_rolls_back_4f02_and_4f07();
    printf("PASS: test_m2_vbe30\n");
    return 0;
}
