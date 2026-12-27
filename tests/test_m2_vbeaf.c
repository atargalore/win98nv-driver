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
#include "vbeaf_drv.h"

#ifndef NV9X_SOURCE_DIR
#define NV9X_SOURCE_DIR "."
#endif

typedef struct parsed_method {
    uint32_t subc;
    uint32_t method;
    uint32_t value;
} parsed_method_t;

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
    buf = (uint8_t *)malloc((size_t)sz);
    if (buf == NULL) {
        fclose(fp);
        return NULL;
    }
    if (fread(buf, 1u, (size_t)sz, fp) != (size_t)sz) {
        free(buf);
        fclose(fp);
        return NULL;
    }
    fclose(fp);
    if (out_size != NULL) {
        *out_size = (size_t)sz;
    }
    return buf;
}

static uint32_t parse_inc_stream(const uint32_t *words, uint32_t dword_count,
                                 parsed_method_t *out, uint32_t max_out)
{
    uint32_t idx = 0u;
    uint32_t produced = 0u;

    while (idx < dword_count) {
        uint32_t hdr = words[idx++];
        uint32_t op = hdr >> 29;
        uint32_t count = (hdr >> 16) & 0x1FFFu;
        uint32_t subc = (hdr >> 13) & 0x7u;
        uint32_t method = (hdr & 0x1FFFu) << 2;
        uint32_t i;

        assert(op == NV9X_PB_OP_INC_METHOD);
        assert(idx + count <= dword_count);
        for (i = 0u; i < count; ++i) {
            if (produced < max_out) {
                out[produced].subc = subc;
                out[produced].method = method + (i * 4u);
                out[produced].value = words[idx + i];
                produced += 1u;
            }
        }
        idx += count;
    }
    return produced;
}

static int find_method(const parsed_method_t *m, uint32_t n,
                       uint32_t subc, uint32_t method, uint32_t *out_val)
{
    uint32_t i;

    for (i = 0u; i < n; ++i) {
        if (m[i].subc == subc && m[i].method == method) {
            if (out_val != NULL) {
                *out_val = m[i].value;
            }
            return 1;
        }
    }
    return 0;
}

static int ring_has_object(const nv9x_mm_t *mm, uint32_t start_pos,
                           uint32_t dwords, uint32_t subc, uint32_t cls_id)
{
    uint32_t buf[NV9X_MM_CMD_RING_DWORDS];
    parsed_method_t methods[256];
    uint32_t mcnt;
    uint32_t i;
    uint32_t n = dwords;

    if (n > NV9X_MM_CMD_RING_DWORDS) {
        n = NV9X_MM_CMD_RING_DWORDS;
    }
    for (i = 0u; i < n; ++i) {
        buf[i] = mm->cmd_ring[(start_pos + i) % NV9X_MM_CMD_RING_DWORDS];
    }
    mcnt = parse_inc_stream(buf, n, methods, 256u);
    for (i = 0u; i < mcnt; ++i) {
        if (methods[i].subc == subc &&
            methods[i].method == NV9X_METH_SET_OBJECT &&
            methods[i].value == cls_id) {
            return 1;
        }
    }
    return 0;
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
    assert(nv9x_vxd_system_exit(dev) == 0);
    nv9x_gsp_destroy(dev);
    nv9x_mm_destroy(dev);
    free(fw);
    free(hw);
}

static void test_vbeaf_binary_header_and_entry_points(void)
{
    char path[512];
    size_t img_sz = 0u;
    uint8_t *img;
    nv9x_vbeaf_hdr_t hdr;
    uint32_t entries[15];
    uint32_t checksum = 0u;
    uint32_t mode_count = 0u;
    uint32_t pos;
    size_t i;
    size_t j;
    static const char expected_sig[12] = "VBEAF.DRV\0\0";

    assert(sizeof(nv9x_vbeaf_hdr_t) == 0x140u);
    snprintf(path, sizeof(path), "%s/dist/nv9x/VBEAF.DRV", NV9X_SOURCE_DIR);
    img = read_entire_file(path, &img_sz);
    assert(img != NULL);
    assert(img_sz > sizeof(nv9x_vbeaf_hdr_t));

    memcpy(&hdr, img, sizeof(hdr));
    /* Exact 12-byte NUL-padded "VBEAF.DRV" signature. */
    assert(memcmp(hdr.Signature, expected_sig, 12u) == 0);
    assert(hdr.Version == 0x0200u);
    assert(hdr.DriverRev > 0u);
    assert(hdr.OemVendorName[79] == '\0');
    assert(strcmp(hdr.OemVendorName, "NV9X") == 0);
    assert(hdr.OemCopyright[79] == '\0');
    assert(hdr.TotalMemory > 0u && hdr.TotalMemory <= 32768u);
    assert(hdr.TotalMemory == 32768u);
    assert(hdr.LinearSize > 0u && hdr.LinearSize <= 32768u);
    assert(hdr.BankSize == 64u);
    assert(hdr.BankedBasePtr == 0x000A0000u);
    assert(hdr.LinearBasePtr == 0xE2000000u);
    assert(hdr.PCIVendorID == NV9X_PCI_VENDOR_NVIDIA);

    /* Additive 32-bit header checksum must sum to zero. */
    for (i = 0u; i < sizeof(nv9x_vbeaf_hdr_t); i += 4u) {
        checksum += rd_le32(img + i);
    }
    assert(checksum == 0u);

    /* AvailableModes table inside image bounds, >= 55 modes, 0xFFFF terminated. */
    assert(hdr.AvailableModes >= sizeof(nv9x_vbeaf_hdr_t));
    assert(hdr.AvailableModes + 2u <= img_sz);
    pos = hdr.AvailableModes;
    while (pos + 2u <= img_sz) {
        uint16_t mode_id = rd_le16(img + pos);
        if (mode_id == 0xFFFFu) {
            break;
        }
        assert(mode_id >= 0x0100u);
        mode_count += 1u;
        pos += 2u;
    }
    assert(pos + 2u <= img_sz);
    assert(rd_le16(img + pos) == 0xFFFFu);
    assert(mode_count >= 55u);

    /* All 15 required VBE/AF 2.0 entry-point offsets must be non-zero, in-bounds, and distinct. */
    entries[0]  = hdr.InitDriver;
    entries[1]  = hdr.SetVideoMode;
    entries[2]  = hdr.SetBank;
    entries[3]  = hdr.SetDisplayStart;
    entries[4]  = hdr.WaitTillIdle;
    entries[5]  = hdr.DrawScan;
    entries[6]  = hdr.DrawRect;
    entries[7]  = hdr.DrawLine;
    entries[8]  = hdr.BitBlt;
    entries[9]  = hdr.BitBltSys;
    entries[10] = hdr.SrcTransBlt;
    entries[11] = hdr.SetCursor;
    entries[12] = hdr.MoveCursor;
    entries[13] = hdr.SetPaletteData;
    entries[14] = hdr.EnableDirectAccess;

    for (i = 0u; i < 15u; ++i) {
        assert(entries[i] != 0u);
        assert(entries[i] >= sizeof(nv9x_vbeaf_hdr_t));
        assert(entries[i] < img_sz);
        for (j = i + 1u; j < 15u; ++j) {
            assert(entries[i] != entries[j]);
        }
    }

    /* Verify Hopper copy-engine class 0xC8B5 never appears and 0x902D/0xC7B5 are present. */
    {
        int has_902d = 0;
        int has_c7b5 = 0;
        for (i = 0u; i + 4u <= img_sz; ++i) {
            uint32_t v = rd_le32(img + i);
            assert(v != 0xC8B5u);
            if (v == NV9X_CLS_2D) {
                has_902d = 1;
            }
            if (v == NV9X_CLS_CE) {
                has_c7b5 = 1;
            }
        }
        assert(has_902d == 1);
        assert(has_c7b5 == 1);
    }

    free(img);
}

static void test_vbeaf_init_clamps_vram_and_sets_pci_id(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2684u, &fw, &dev); /* AD102 RTX 4090 */
    nv9x_vbeaf_ctx_t *ctx = (nv9x_vbeaf_ctx_t *)calloc(1u, sizeof(*ctx));
    uint32_t base_bos = dev.mm->live_bo_count;

    assert(ctx != NULL);

    /* Default 32 MB -> 32768 KB. */
    assert(nv9x_vbeaf_init_driver(ctx, &dev, 77u) == NV9X_VBEAF_OK);
    assert(ctx->hdr.TotalMemory == 32768u);
    assert(ctx->hdr.LinearBasePtr == (uint32_t)(dev.bar1_phys + NV9X_BAR1_DOS_OFF));
    assert(ctx->hdr.PCIVendorID == 0x10DEu);
    assert(ctx->hdr.PCIDeviceID == 0x2684u);
    nv9x_vbeaf_shutdown(ctx);
    assert(dev.mm->live_bo_count == base_bos);

    /* 8 MB -> 8192 KB. */
    dev.cfg.vbe_vram_mb = 8u;
    assert(nv9x_vbeaf_init_driver(ctx, &dev, 77u) == NV9X_VBEAF_OK);
    assert(ctx->hdr.TotalMemory == 8192u);
    assert(ctx->hdr.LinearSize == 8192u);
    nv9x_vbeaf_shutdown(ctx);

    /* 16 MB -> 16384 KB. */
    dev.cfg.vbe_vram_mb = 16u;
    assert(nv9x_vbeaf_init_driver(ctx, &dev, 77u) == NV9X_VBEAF_OK);
    assert(ctx->hdr.TotalMemory == 16384u);
    nv9x_vbeaf_shutdown(ctx);

    /* > 32 MB clamped strictly to 32768 KB. */
    dev.cfg.vbe_vram_mb = 128u;
    assert(nv9x_vbeaf_init_driver(ctx, &dev, 77u) == NV9X_VBEAF_OK);
    assert(ctx->hdr.TotalMemory == 32768u);
    nv9x_vbeaf_shutdown(ctx);

    /* < 8 MB clamped to 8192 KB. */
    dev.cfg.vbe_vram_mb = 2u;
    assert(nv9x_vbeaf_init_driver(ctx, &dev, 77u) == NV9X_VBEAF_OK);
    assert(ctx->hdr.TotalMemory == 8192u);
    nv9x_vbeaf_shutdown(ctx);

    free(ctx);
    teardown_mock(&dev, hw, fw);
}

static void test_vbeaf_accel_2d_ce_cursor_and_palette(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    nv9x_disp_state_t *disp = (nv9x_disp_state_t *)dev.disp;
    nv9x_vbeaf_ctx_t *ctx = (nv9x_vbeaf_ctx_t *)calloc(1u, sizeof(*ctx));
    nv9x_vbeaf_mono_cursor_t mono;
    nv9x_vbeaf_palette_entry_t pal[4];
    uint32_t sys_pixels[64u * 16u];
    parsed_method_t methods[64];
    uint32_t mcnt;
    uint32_t val;
    uint32_t base_bos;
    uint32_t start_pos;
    uint32_t total_before;
    uint32_t dwords_emitted;
    uint32_t i;

    assert(ctx != NULL);
    base_bos = dev.mm->live_bo_count;

    assert(nv9x_vbeaf_init_driver(ctx, &dev, 42u) == NV9X_VBEAF_OK);
    assert(nv9x_vbeaf_set_video_mode(ctx, 0x0140u, 640u, 480u, 0u, 2u, 0u) == NV9X_VBEAF_OK);
    assert(ctx->cur_mode == 0x0140u);
    assert(ctx->width == 640u && ctx->height == 480u && ctx->bpp == 32u);
    assert(ctx->pitch == 2560u);

    /* SetBank updates virtual bank index without copying VRAM. */
    {
        uint32_t dos_writes_before = hw->bar1_dos_write_count;
        assert(nv9x_vbeaf_set_bank(ctx, 3u) == NV9X_VBEAF_OK);
        assert(ctx->cur_bank == 3u);
        assert(hw->bar1_dos_write_count == dos_writes_before);
        assert(nv9x_vbeaf_set_bank(ctx, 512u) == NV9X_VBEAF_ERR_RANGE);
    }

    /* SetDisplayStart accepts in-VRAM offset and rejects out-of-VRAM offset. */
    assert(nv9x_vbeaf_set_display_start(ctx, 0u, 480u, 1u) == NV9X_VBEAF_OK);
    assert(ctx->display_start_off == 480u * 2560u);
    assert(nv9x_vbeaf_set_display_start(ctx, 0u, 20000u, 0u) == NV9X_VBEAF_ERR_RANGE);

    /* DrawRect emits FERMI_TWOD_A (0x902D) solid rect fill. */
    assert(nv9x_vbeaf_draw_rect(ctx, 0xFF112233u, 10u, 20u, 64u, 32u) == NV9X_VBEAF_OK);
    assert(ctx->hw_2d_cmds == 1u);
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[dev.mm->last_cmd_offset],
                            dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV9X_METH_SET_OBJECT, &val));
    assert(val == NV9X_CLS_2D);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_MODE, &val));
    assert(val == NV902D_PRIM_MODE_RECTS);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_SOLID_PRIM_COLOR, &val));
    assert(val == 0xFF112233u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_X0, &val));
    assert(val == 10u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_Y0, &val));
    assert(val == 20u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_X1, &val));
    assert(val == 74u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_Y1, &val));
    assert(val == 52u);

    /* DrawScan emits 1px-tall 0x902D span. */
    assert(nv9x_vbeaf_draw_scan(ctx, 0xFFAA5500u, 12u, 25u, 5u) == NV9X_VBEAF_OK);
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[dev.mm->last_cmd_offset],
                            dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV9X_METH_SET_OBJECT, &val));
    assert(val == NV9X_CLS_2D);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_X0, &val));
    assert(val == 5u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_X1, &val));
    assert(val == 26u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_Y1, &val));
    assert(val == 13u);

    /* DrawLine: horizontal & diagonal (with draw_last_pixel=0). */
    assert(nv9x_vbeaf_draw_line(ctx, 0xFF00FF00u, 0u, 3u, 10u, 3u, 1u) == NV9X_VBEAF_OK);
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[dev.mm->last_cmd_offset],
                            dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_X1, &val));
    assert(val == 11u);
    {
        uint32_t cmds_before = ctx->hw_2d_cmds;
        assert(nv9x_vbeaf_draw_line(ctx, 0xFF0000FFu, 0u, 0u, 4u, 4u, 0u) == NV9X_VBEAF_OK);
        assert(ctx->hw_2d_cmds == cmds_before + 4u); /* 4 pixels when last excluded */
    }

    /* BitBlt emits FERMI_TWOD_A (0x902D) SRCCOPY. */
    assert(nv9x_vbeaf_bitblt(ctx, 4u, 8u, 48u, 16u, 12u, 20u,
                             NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_OK);
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[dev.mm->last_cmd_offset],
                            dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV9X_METH_SET_OBJECT, &val));
    assert(val == NV9X_CLS_2D);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_OPERATION, &val));
    assert(val == NV902D_OP_SRCCOPY);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_PIXELS_SAFE_OVERLAP, &val));
    assert(val == 1u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_PIXELS_DST_X0, &val));
    assert(val == 12u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_PIXELS_SRC_Y0_INT, &val));
    assert(val == 8u);

    /* BitBltSys emits AMPERE_DMA_COPY_B (0xC7B5) upload + 0x902D SRCCOPY, never 0xC8B5. */
    for (i = 0u; i < 64u * 16u; ++i) {
        sys_pixels[i] = 0xFF000000u | (i * 17u);
    }
    start_pos = dev.mm->cmd_write_pos;
    total_before = dev.mm->cmd_total_dwords;
    assert(nv9x_vbeaf_bitblt_sys(ctx, sys_pixels, 64u * 4u, 0u, 0u,
                                 64u, 16u, 8u, 8u,
                                 NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_OK);
    assert(ctx->hw_ce_cmds == 1u);
    dwords_emitted = dev.mm->cmd_total_dwords - total_before;
    assert(dwords_emitted > 0u);
    assert(ring_has_object(dev.mm, start_pos, dwords_emitted, NV9X_SUBC_CE, NV9X_CLS_CE));
    assert(ring_has_object(dev.mm, start_pos, dwords_emitted, NV9X_SUBC_2D, NV9X_CLS_2D));
    for (i = 0u; i < dwords_emitted; ++i) {
        assert(dev.mm->cmd_ring[(start_pos + i) % NV9X_MM_CMD_RING_DWORDS] != 0xC8B5u);
    }

    /* SrcTransBlt emits FERMI_TWOD_A (0x902D) with source color key enabled. */
    assert(nv9x_vbeaf_src_trans_blt(ctx, 2u, 4u, 32u, 16u, 16u, 24u,
                                    0x00FF00FFu,
                                    NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_OK);
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[dev.mm->last_cmd_offset],
                            dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV9X_METH_SET_OBJECT, &val));
    assert(val == NV9X_CLS_2D);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_COLOR_KEY_ENABLE, &val));
    assert(val == 1u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_COLOR_KEY, &val));
    assert(val == 0x00FF00FFu);

    /* SetCursor converts 32x32 mono cursor to 64x64 ARGB and emits 0xC67A cursor update. */
    memset(&mono, 0, sizeof(mono));
    for (i = 0u; i < 32u; ++i) {
        mono.and_mask[i] = 0xFFFFFFFFu; /* default transparent */
    }
    /* Row 0: bit 31 (x=0) black (AND=0,XOR=0), bit 30 (x=1) white (AND=0,XOR=1). */
    mono.and_mask[0] = 0x3FFFFFFFu;
    mono.xor_mask[0] = 0x40000000u;
    hw->bar1_write_count = 0u;
    hw->last_rm_ctrl_hclass = 0u;
    assert(nv9x_vbeaf_set_cursor(ctx, &mono, 2, 3) == NV9X_VBEAF_OK);
    assert(ctx->cursor_cmds == 1u);
    assert(hw->last_rm_ctrl_hclass == NV9X_CLS_DISP_CURSOR);
    assert(hw->bar1_write_count == 1u);
    assert(rd_le32(hw->bar1_cursor_shadow + 0u) == 0xFF000000u);
    assert(rd_le32(hw->bar1_cursor_shadow + 4u) == 0xFFFFFFFFu);
    assert(rd_le32(hw->bar1_cursor_shadow + 8u) == 0x00000000u);

    /* MoveCursor repositions without re-uploading pixel bitmap. */
    assert(nv9x_vbeaf_move_cursor(ctx, 120, 240) == NV9X_VBEAF_OK);
    assert(disp->cursor_x == 120 && disp->cursor_y == 240);
    assert(hw->bar1_write_count == 1u);

    /* SetPaletteData updates gamma LUT via NV9X_IOCTL_SET_GAMMA_LUT. */
    memset(pal, 0, sizeof(pal));
    pal[0].blue = 0x10u; pal[0].green = 0x20u; pal[0].red = 0x30u;
    pal[1].blue = 0xFFu; pal[1].green = 0x80u; pal[1].red = 0x00u;
    assert(nv9x_vbeaf_set_palette_data(ctx, pal, 2u, 16u, 1u) == NV9X_VBEAF_OK);
    assert(ctx->palette_cmds == 1u);
    assert(disp->gamma_lut.red[16] == (uint16_t)(0x30u * 257u));
    assert(disp->gamma_lut.green[16] == (uint16_t)(0x20u * 257u));
    assert(disp->gamma_lut.blue[16] == (uint16_t)(0x10u * 257u));
    assert(disp->gamma_lut.blue[17] == 0xFFFFu);

    /* WaitTillIdle and EnableDirectAccess sync GPU before CPU access. */
    assert(nv9x_vbeaf_wait_till_idle(ctx) == NV9X_VBEAF_OK);
    assert(ctx->wait_idle_calls == 1u);
    assert(nv9x_vbeaf_enable_direct_access(ctx) == NV9X_VBEAF_OK);
    assert(ctx->direct_access_active == 1u);
    assert(ctx->wait_idle_calls == 2u);

    nv9x_vbeaf_shutdown(ctx);
    assert(dev.mm->live_bo_count == base_bos);

    free(ctx);
    teardown_mock(&dev, hw, fw);
}

static void test_vbeaf_disabled_fallback_and_unload(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    nv9x_vbeaf_ctx_t *ctx = (nv9x_vbeaf_ctx_t *)calloc(1u, sizeof(*ctx));
    nv9x_vbeaf_mono_cursor_t mono;
    nv9x_vbeaf_palette_entry_t pal[2];
    uint32_t sys_pixels[16u * 4u];
    uint32_t base_bos;
    uint32_t dwords_before;
    uint32_t bar1_writes_before;

    assert(ctx != NULL);
    memset(&mono, 0, sizeof(mono));
    memset(pal, 0, sizeof(pal));
    memset(sys_pixels, 0x5A, sizeof(sys_pixels));
    base_bos = dev.mm->live_bo_count;

    /* Case A: EnableVbeAf=0 at InitDriver returns unload error and allocates zero BOs. */
    dev.cfg.enable_vbe_af = 0u;
    assert(nv9x_vbeaf_init_driver(ctx, &dev, 99u) == NV9X_VBEAF_ERR_DISABLED);
    assert(ctx->unloaded == 1u);
    assert(ctx->enabled == 0u);
    assert(dev.mm->live_bo_count == base_bos);

    /* Case B: EnableVbeAf=1 at init, then toggled to 0 at runtime -> graceful fallback, 0 GPU cmds. */
    dev.cfg.enable_vbe_af = 1u;
    assert(nv9x_vbeaf_init_driver(ctx, &dev, 99u) == NV9X_VBEAF_OK);
    assert(nv9x_vbeaf_set_video_mode(ctx, 0x0140u, 640u, 480u, 0u, 1u, 0u) == NV9X_VBEAF_OK);

    dev.cfg.enable_vbe_af = 0u;
    dwords_before = dev.mm->cmd_total_dwords;
    bar1_writes_before = hw->bar1_write_count;

    assert(nv9x_vbeaf_draw_rect(ctx, 0xFFFFFFFFu, 0u, 0u, 16u, 16u) == NV9X_VBEAF_SW_FALLBACK);
    assert(nv9x_vbeaf_draw_scan(ctx, 0xFFFFFFFFu, 1u, 0u, 15u) == NV9X_VBEAF_SW_FALLBACK);
    assert(nv9x_vbeaf_draw_line(ctx, 0xFFFFFFFFu, 0u, 0u, 15u, 0u, 1u) == NV9X_VBEAF_SW_FALLBACK);
    assert(nv9x_vbeaf_bitblt(ctx, 0u, 0u, 16u, 16u, 32u, 0u, NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_SW_FALLBACK);
    assert(nv9x_vbeaf_bitblt_sys(ctx, sys_pixels, 16u * 4u, 0u, 0u, 16u, 4u, 0u, 0u, NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_SW_FALLBACK);
    assert(nv9x_vbeaf_src_trans_blt(ctx, 0u, 0u, 16u, 16u, 32u, 0u, 0x00FF00FFu, NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_SW_FALLBACK);
    assert(nv9x_vbeaf_set_cursor(ctx, &mono, 0, 0) == NV9X_VBEAF_SW_FALLBACK);
    assert(nv9x_vbeaf_move_cursor(ctx, 10, 10) == NV9X_VBEAF_SW_FALLBACK);
    assert(nv9x_vbeaf_set_palette_data(ctx, pal, 2u, 0u, 0u) == NV9X_VBEAF_SW_FALLBACK);
    assert(nv9x_vbeaf_enable_direct_access(ctx) == NV9X_VBEAF_SW_FALLBACK);

    assert(ctx->sw_fallback_count == 10u);
    assert(dev.mm->cmd_total_dwords == dwords_before);
    assert(hw->bar1_write_count == bar1_writes_before);

    nv9x_vbeaf_shutdown(ctx);
    assert(dev.mm->live_bo_count == base_bos);

    free(ctx);
    teardown_mock(&dev, hw, fw);
}

static void test_vbeaf_fix_round1_regressions(void)
{
    nv9x_device_t dev;
    uint8_t *fw = NULL;
    nv9x_mock_hw_t *hw = alloc_booted_mock(0x2206u, &fw, &dev);
    nv9x_vbeaf_ctx_t *ctx = (nv9x_vbeaf_ctx_t *)calloc(1u, sizeof(*ctx));
    uint32_t sys_pixels[64u * 16u];
    parsed_method_t methods[64];
    uint32_t mcnt;
    uint32_t val;
    uint32_t dwords_before;
    uint32_t base_bos;
    uint32_t ce_start;
    uint32_t ce_dwords;
    uint32_t expected_src_off;
    uint32_t expected_dma_bytes;
    uint32_t expected_scratch_addr;
    uint32_t active_bytes;
    uint32_t pb_copy[NV9X_VBEAF_PB_RING_DWORDS];
    uint32_t i;

    assert(ctx != NULL);
    memset(sys_pixels, 0x3C, sizeof(sys_pixels));
    base_bos = dev.mm->live_bo_count;

    /* (1) Non-32bpp bitblt_sys must return SW fallback before allocating or emitting 0xC7B5 DMA. */
    assert(nv9x_vbeaf_init_driver(ctx, &dev, 55u) == NV9X_VBEAF_OK);
    assert(nv9x_vbeaf_set_video_mode(ctx, 0x0111u, 640u, 480u, 0u, 1u, 0u) == NV9X_VBEAF_OK); /* 16bpp */
    assert(ctx->bytes_per_pixel == 2u);
    dwords_before = dev.mm->cmd_total_dwords;
    assert(nv9x_vbeaf_bitblt_sys(ctx, sys_pixels, 64u * 2u, 0u, 0u,
                                 32u, 8u, 0u, 0u,
                                 NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_SW_FALLBACK);
    assert(ctx->sw_fallback_count == 1u);
    assert(ctx->hw_ce_cmds == 0u);
    assert(ctx->hw_2d_cmds == 0u);
    assert(ctx->staging_bo_handle == 0u);
    assert(ctx->scratch_bo_handle == 0u);
    assert(dev.mm->cmd_total_dwords == dwords_before);

    /* (2a) Host 32bpp bitblt_sys honors non-zero src_left/src_top and strided src_pitch > width*4. */
    assert(nv9x_vbeaf_set_video_mode(ctx, 0x0140u, 640u, 480u, 0u, 2u, 0u) == NV9X_VBEAF_OK);
    /* Reject src_left * 4 + width * 4 > src_pitch. */
    assert(nv9x_vbeaf_bitblt_sys(ctx, sys_pixels, 64u, 10u, 0u,
                                 8u, 4u, 0u, 0u,
                                 NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_ERR_INVALID);
    /* Valid strided subrect: src_left=4, src_top=2, w=8 (32B), h=4, src_pitch=64B. */
    expected_src_off = (2u * 64u) + (4u * 4u);            /* 144 */
    expected_dma_bytes = ((4u - 1u) * 64u) + (8u * 4u);   /* 224 != 128 packed */
    ce_start = dev.mm->cmd_write_pos;
    dwords_before = dev.mm->cmd_total_dwords;
    assert(nv9x_vbeaf_bitblt_sys(ctx, sys_pixels, 64u, 4u, 2u,
                                 8u, 4u, 16u, 24u,
                                 NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_OK);
    ce_dwords = dev.mm->cmd_total_dwords - dwords_before;
    assert(ce_dwords > dev.mm->last_cmd_dwords);
    /* First packet in ring is 0xC7B5 CE copy with exact src_off and strided dma_bytes. */
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[ce_start],
                            ce_dwords - dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NV9X_METH_SET_OBJECT, &val));
    assert(val == NV9X_CLS_CE);
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_OFFSET_IN_LOWER, &val));
    assert(val == (uint32_t)((ctx->staging_gpu_va + expected_src_off) & 0xFFFFFFFFu));
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_LINE_LENGTH_IN, &val));
    assert(val == expected_dma_bytes);
    /* Last packet is 0x902D blit with src_pitch == 64 (not packed 32, not ctx->pitch 2560). */
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[dev.mm->last_cmd_offset],
                            dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_SRC_PITCH, &val));
    assert(val == 64u);

    /* (4a) Host draw_line rejects extreme endpoint without overflow or hang. */
    dwords_before = dev.mm->cmd_total_dwords;
    assert(nv9x_vbeaf_draw_line(ctx, 0xFF00FF00u, 0, 0, 0x7FFFFFFF, 1, 1) == NV9X_VBEAF_ERR_RANGE);
    assert(dev.mm->cmd_total_dwords == dwords_before);

    nv9x_vbeaf_shutdown(ctx);
    assert(dev.mm->live_bo_count == base_bos);

    /* (2b) Standalone dev == NULL path stages into offscreen scratch end of BAR1_DOS (not LinearBasePtr). */
    assert(nv9x_vbeaf_init_driver(ctx, NULL, 0u) == NV9X_VBEAF_OK);
    /* (4b) Standalone draw_line also rejects 0x7FFFFFFF before SetVideoMode (limit 16384). */
    assert(nv9x_vbeaf_draw_line(ctx, 0xFF00FF00u, 0, 0, 0x7FFFFFFF, 1, 1) == NV9X_VBEAF_ERR_RANGE);
    assert(ctx->pb_total_dwords == 0u);

    assert(nv9x_vbeaf_set_video_mode(ctx, 0x0140u, 640u, 480u, 0u, 2u, 0u) == NV9X_VBEAF_OK);
    active_bytes = 2560u * 480u * 2u;
    expected_scratch_addr = ctx->hdr.LinearBasePtr + (ctx->hdr.TotalMemory * 1024u) - (4u * 64u);
    assert(expected_scratch_addr > ctx->hdr.LinearBasePtr + active_bytes);

    ce_start = ctx->pb_write_pos;
    dwords_before = ctx->pb_total_dwords;
    assert(nv9x_vbeaf_bitblt_sys(ctx, sys_pixels, 64u, 4u, 2u,
                                 8u, 4u, 16u, 24u,
                                 NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_OK);
    ce_dwords = ctx->pb_total_dwords - dwords_before;
    assert(ce_dwords > ctx->pb_last_dwords);
    for (i = 0u; i < ce_dwords; ++i) {
        pb_copy[i] = ctx->pb_ring[(ce_start + i) % NV9X_VBEAF_PB_RING_DWORDS];
    }
    mcnt = parse_inc_stream(pb_copy, ce_dwords - ctx->pb_last_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_OFFSET_OUT_LOWER, &val));
    assert(val != ctx->hdr.LinearBasePtr);
    assert(val == expected_scratch_addr);
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_LINE_LENGTH_IN, &val));
    assert(val == expected_dma_bytes);
    /* Verify 2D blit reads from scratch_addr with src_pitch == 64 (not ctx->pitch 2560). */
    mcnt = parse_inc_stream(&pb_copy[ce_dwords - ctx->pb_last_dwords],
                            ctx->pb_last_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_SRC_OFFSET_LOWER, &val));
    assert(val == expected_scratch_addr);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_SRC_PITCH, &val));
    assert(val == 64u);

    /* Reject oversized standalone scratch overlapping active buffers. */
    dwords_before = ctx->pb_total_dwords;
    assert(nv9x_vbeaf_bitblt_sys(ctx, sys_pixels, 64u * 1024u, 0u, 0u,
                                 8u, 512u, 0u, 0u,
                                 NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_SW_FALLBACK);
    assert(ctx->pb_total_dwords == dwords_before);

    /* (3) Standalone draw_rect, bitblt, and src_trans_blt reject UINT32_MAX coordinate overflow. */
    dwords_before = ctx->pb_total_dwords;
    assert(nv9x_vbeaf_draw_rect(ctx, 0xFF0000FFu, 0xFFFFFFFFu, 0u, 4u, 4u) == NV9X_VBEAF_ERR_RANGE);
    assert(nv9x_vbeaf_draw_rect(ctx, 0xFF0000FFu, 0u, 0xFFFFFFFFu, 4u, 4u) == NV9X_VBEAF_ERR_RANGE);
    assert(nv9x_vbeaf_bitblt(ctx, 0xFFFFFFFFu, 0u, 4u, 4u, 0u, 0u,
                             NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_ERR_RANGE);
    assert(nv9x_vbeaf_bitblt(ctx, 0u, 0u, 4u, 4u, 0xFFFFFFFFu, 0u,
                             NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_ERR_RANGE);
    assert(nv9x_vbeaf_src_trans_blt(ctx, 0u, 0xFFFFFFFFu, 4u, 4u, 0u, 0u,
                                    0x00FF00FFu, NV9X_VBEAF_MIX_REPLACE) == NV9X_VBEAF_ERR_RANGE);
    assert(ctx->pb_total_dwords == dwords_before);

    /* Also verify (x + w) * 4u overflow when ctx->pitch < 4u. */
    ctx->pitch = 0u;
    assert(nv9x_vbeaf_draw_rect(ctx, 0xFF0000FFu, 0x40000000u, 0u, 4u, 4u) == NV9X_VBEAF_ERR_RANGE);
    assert(ctx->pb_total_dwords == dwords_before);

    nv9x_vbeaf_shutdown(ctx);
    free(ctx);
    teardown_mock(&dev, hw, fw);
}

int main(void)
{
    test_vbeaf_binary_header_and_entry_points();
    test_vbeaf_init_clamps_vram_and_sets_pci_id();
    test_vbeaf_accel_2d_ce_cursor_and_palette();
    test_vbeaf_disabled_fallback_and_unload();
    test_vbeaf_fix_round1_regressions();
    printf("PASS: test_m2_vbeaf\n");
    return 0;
}
