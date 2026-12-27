#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"
#include "vxd_platform.h"
#include "nv9x_mock_hw.h"

#define RTX3080_VRAM_BYTES  0x280000000ULL /* 10 GB */
#define RTX3080_WPR2_LO     0x276000000ULL
#define TEST_FW_PATH        "C:\\WINDOWS\\SYSTEM\\GSPGA10X.BIN"

static uint32_t test_crc32_ieee(const uint8_t *data, size_t len)
{
    static uint32_t tbl[256];
    static int inited = 0;
    uint32_t crc = 0xFFFFFFFFu;
    size_t i;

    if (!inited) {
        uint32_t k;
        int b;
        for (k = 0u; k < 256u; ++k) {
            uint32_t c = k;
            for (b = 0; b < 8; ++b) {
                c = ((c & 1u) != 0u) ? ((c >> 1) ^ 0xEDB88320u) : (c >> 1);
            }
            tbl[k] = c;
        }
        inited = 1;
    }
    for (i = 0u; i < len; ++i) {
        crc = (crc >> 8) ^ tbl[(crc ^ (uint32_t)data[i]) & 0xFFu];
    }
    return ~crc;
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

static uint64_t rd_le64(const uint8_t *p)
{
    uint64_t lo = (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
                  ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
    uint64_t hi = (uint32_t)p[4] | ((uint32_t)p[5] << 8) |
                  ((uint32_t)p[6] << 16) | ((uint32_t)p[7] << 24);
    return lo | (hi << 32);
}

static void write_shdr(uint8_t *sh, uint32_t name_off, uint32_t type,
                       uint64_t offset, uint64_t size)
{
    memset(sh, 0, 64u);
    wr_le32(sh + 0x00, name_off);
    wr_le32(sh + 0x04, type);
    wr_le64(sh + 0x18, offset);
    wr_le64(sh + 0x20, size);
}

/*
 * Builds a synthetic ELF64 LE GSP firmware image with sections:
 *   [0] NULL
 *   [1] .shstrtab
 *   [2] .fwversion
 *   [3] .fwsignature_ga10x
 *   [4] .fwimage
 *   [5] .fwdigest
 */
static uint8_t *build_synth_gsp_elf(size_t fwimage_size,
                                    const char *version_str,
                                    int include_digest,
                                    size_t *out_total_size,
                                    size_t *out_sig_off,
                                    size_t *out_img_off)
{
    static const char shstrtab[] =
        "\0.shstrtab\0.fwversion\0.fwsignature_ga10x\0.fwimage\0.fwdigest\0";
    const size_t shstr_off = 64u;
    const size_t shstr_sz = sizeof(shstrtab);
    const size_t ver_off = (shstr_off + shstr_sz + 15u) & ~15u;
    const size_t ver_sz = strlen(version_str) + 1u;
    const size_t sig_off = (ver_off + ver_sz + 15u) & ~15u;
    const size_t sig_sz = 384u;
    const size_t img_off = (sig_off + sig_sz + 4095u) & ~4095u;
    const size_t digest_off = img_off + fwimage_size;
    const size_t digest_sz = sizeof(nv9x_fw_digest_t);
    const size_t shoff = ((include_digest ? (digest_off + digest_sz) : digest_off) + 15u) & ~15u;
    const uint16_t shnum = include_digest ? 6u : 5u;
    const size_t total = shoff + ((size_t)shnum * 64u);
    uint8_t *buf;
    size_t i;
    nv9x_fw_digest_t digest;

    buf = (uint8_t *)calloc(1u, total);
    assert(buf != NULL);

    /* ELF64 LE header */
    buf[0] = 0x7Fu;
    buf[1] = 'E';
    buf[2] = 'L';
    buf[3] = 'F';
    buf[4] = 2u; /* ELFCLASS64 */
    buf[5] = 1u; /* ELFDATA2LSB */
    buf[6] = 1u; /* EV_CURRENT */
    wr_le16(buf + 0x10, 2u); /* ET_EXEC */
    wr_le16(buf + 0x12, 243u); /* EM_RISCV */
    wr_le32(buf + 0x14, 1u); /* EV_CURRENT */
    wr_le64(buf + 0x28, (uint64_t)shoff);
    wr_le16(buf + 0x34, 64u); /* e_ehsize */
    wr_le16(buf + 0x3A, 64u); /* e_shentsize */
    wr_le16(buf + 0x3C, shnum);
    wr_le16(buf + 0x3E, 1u); /* e_shstrndx = .shstrtab */

    memcpy(buf + shstr_off, shstrtab, shstr_sz);
    memcpy(buf + ver_off, version_str, ver_sz);

    for (i = 0u; i < sig_sz; ++i) {
        buf[sig_off + i] = (uint8_t)(0xA5u ^ (i * 13u + 7u));
    }
    for (i = 0u; i < fwimage_size; i += 256u) {
        buf[img_off + i] = (uint8_t)((i >> 8) ^ 0x5Au);
    }

    if (include_digest) {
        memset(&digest, 0, sizeof(digest));
        digest.magic = NV9X_FW_DIGEST_MAGIC;
        digest.version = 1u;
        digest.fwver_crc32 = test_crc32_ieee(buf + ver_off, ver_sz);
        digest.fwsig_crc32 = test_crc32_ieee(buf + sig_off, sig_sz);
        digest.fwimage_crc32 = test_crc32_ieee(buf + img_off, fwimage_size);
        memcpy(buf + digest_off, &digest, sizeof(digest));
    }

    /* Section headers: string offsets match shstrtab above. */
    write_shdr(buf + shoff + 0u * 64u, 0u, 0u, 0u, 0u);
    write_shdr(buf + shoff + 1u * 64u, 1u, 3u, shstr_off, shstr_sz); /* .shstrtab */
    write_shdr(buf + shoff + 2u * 64u, 11u, 1u, ver_off, ver_sz); /* .fwversion */
    write_shdr(buf + shoff + 3u * 64u, 22u, 1u, sig_off, sig_sz); /* .fwsignature_ga10x */
    write_shdr(buf + shoff + 4u * 64u, 41u, 1u, img_off, fwimage_size); /* .fwimage */
    if (include_digest) {
        write_shdr(buf + shoff + 5u * 64u, 50u, 1u, digest_off, digest_sz); /* .fwdigest */
    }

    *out_total_size = total;
    if (out_sig_off != NULL) {
        *out_sig_off = sig_off;
    }
    if (out_img_off != NULL) {
        *out_img_off = img_off;
    }
    return buf;
}

static nv9x_mock_hw_t *alloc_mock(void)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)calloc(1u, sizeof(*hw));
    assert(hw != NULL);
    return hw;
}

static void test_radix3_48mb_uses_only_4kb_pagefixed_and_frees_on_init_done(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    nv9x_radix3_t r3;
    const size_t img_48mb = 48u * 1024u * 1024u;
    size_t fw_size = 0u;
    uint8_t *fw;
    const uint8_t *lvl0;
    const uint8_t *lvl1;
    const uint8_t *lvl2;
    int rc;

    fw = build_synth_gsp_elf(img_48mb, "570.144", 1, &fw_size, NULL, NULL);
    assert(fw_size > img_48mb);

    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);

    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 2u) == 0);

    /* Direct radix3 structure check: lvl0 -> lvl1 -> lvl2 -> 4 KB data pages. */
    memset(&r3, 0, sizeof(r3));
    rc = nv9x_radix3_build_from_file(&dev, TEST_FW_PATH, 570u, &r3);
    assert(rc == 0);
    assert(hw->contig_alloc_calls == 0u);
    assert(r3.valid == 1u);
    assert(r3.data_pages >= 12288u);
    assert(r3.lvl1_pages == 1u);
    assert(r3.lvl2_pages >= 24u);
    assert(r3.fw_version_major == 570u);
    assert(r3.digest_verified == 1u);
    assert(r3.lvl0_lin != NULL && r3.lvl1_first_lin != NULL && r3.lvl2_first_lin != NULL);

    lvl0 = (const uint8_t *)r3.lvl0_lin;
    lvl1 = (const uint8_t *)r3.lvl1_first_lin;
    lvl2 = (const uint8_t *)r3.lvl2_first_lin;
    assert(rd_le64(lvl0) == r3.lvl1_first_phys);
    assert(rd_le64(lvl1) == r3.lvl2_first_phys);
    assert(rd_le64(lvl2) != 0ULL);

    nv9x_radix3_free(&dev, &r3);
    assert(hw->live_staging_pages == 0u);

    /* Full BringupStage=5 boot through vxd_main.c: frees all staging pages on GSP_INIT_DONE. */
    hw->total_page_allocs = 0u;
    hw->total_page_frees = 0u;
    rc = nv9x_vxd_init_to_stage(&dev, 5u);
    assert(rc == 0);
    assert(hw->contig_alloc_calls == 0u);
    assert(hw->total_page_allocs >= 12288u);
    assert(hw->total_page_frees == hw->total_page_allocs);
    assert(hw->live_staging_pages == 0u);
    assert(hw->gsp_init_done_sent == 1u);
    assert(dev.gsp_ready == 1u);
    assert(dev.init_stage == NV9X_STAGE_GSP_BOOT);
    assert(dev.wpr2_lo == RTX3080_WPR2_LO);
    assert(dev.mm != NULL);

    nv9x_gsp_destroy(&dev);
    nv9x_mm_destroy(&dev);
    free(fw);
    free(hw);
}

static void assert_zero_hw_launch_writes(const nv9x_mock_hw_t *hw)
{
    assert(hw->sec2_write_count == 0u);
    assert(hw->gsp_write_count == 0u);
    assert(hw->wpr2_write_count == 0u);
    assert(hw->frts_write_count == 0u);
}

static void test_gsp_corrupt_or_wrong_version_fw_frees_all_pages_and_fails_closed(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    uint8_t *fw;
    size_t fw_size = 0u;
    size_t sig_off = 0u;
    size_t img_off = 0u;
    int rc;

    /* Case A: Truncated ELF. */
    fw = build_synth_gsp_elf(64u * 1024u, "570.144", 1, &fw_size, &sig_off, &img_off);
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size / 2u) == 0);
    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 2u) == 0);
    rc = nv9x_gsp_boot_r570(&dev, TEST_FW_PATH);
    assert(rc < 0);
    assert(hw->live_staging_pages == 0u);
    assert(dev.gsp_ready == 0u);
    assert(strstr(hw->log_buf, "trunc") != NULL || strstr(hw->log_buf, "ELF") != NULL);
    assert_zero_hw_launch_writes(hw);
    nv9x_gsp_destroy(&dev);
    free(fw);

    /* Case B: Flipped signature byte. */
    fw = build_synth_gsp_elf(64u * 1024u, "570.144", 1, &fw_size, &sig_off, &img_off);
    fw[sig_off + 17u] ^= 0x01u;
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);
    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 2u) == 0);
    rc = nv9x_gsp_boot_r570(&dev, TEST_FW_PATH);
    assert(rc < 0);
    assert(hw->live_staging_pages == 0u);
    assert(dev.gsp_ready == 0u);
    assert(strstr(hw->log_buf, "sig") != NULL || strstr(hw->log_buf, "CRC") != NULL ||
           strstr(hw->log_buf, "digest") != NULL);
    assert_zero_hw_launch_writes(hw);
    nv9x_gsp_destroy(&dev);
    free(fw);

    /* Case C: Wrong branch 535.113.01 (vs expected 570). */
    fw = build_synth_gsp_elf(64u * 1024u, "535.113.01", 1, &fw_size, &sig_off, &img_off);
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);
    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 2u) == 0);
    rc = nv9x_gsp_boot_r570(&dev, TEST_FW_PATH);
    assert(rc < 0);
    assert(hw->live_staging_pages == 0u);
    assert(dev.gsp_ready == 0u);
    assert(strstr(hw->log_buf, "535") != NULL && strstr(hw->log_buf, "570") != NULL);
    assert_zero_hw_launch_writes(hw);
    nv9x_gsp_destroy(&dev);
    free(fw);

    /* Case D: Missing VBIOS FWSEC-FRTS header. */
    fw = build_synth_gsp_elf(64u * 1024u, "570.144", 1, &fw_size, &sig_off, &img_off);
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_clear_vbios(hw);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);
    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 2u) == 0);
    rc = nv9x_gsp_boot_r570(&dev, TEST_FW_PATH);
    assert(rc < 0);
    assert(hw->live_staging_pages == 0u);
    assert(dev.gsp_ready == 0u);
    assert(strstr(hw->log_buf, "FWSEC") != NULL);
    assert_zero_hw_launch_writes(hw);
    nv9x_gsp_destroy(&dev);

    /* Case E: Corrupt FWSEC checksum inside otherwise valid PCI ROM. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    hw->vbios_rom[0x104] ^= 0xFFu;
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);
    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 2u) == 0);
    rc = nv9x_gsp_boot_r570(&dev, TEST_FW_PATH);
    assert(rc < 0);
    assert(hw->live_staging_pages == 0u);
    assert(dev.gsp_ready == 0u);
    assert(strstr(hw->log_buf, "FWSEC") != NULL);
    assert_zero_hw_launch_writes(hw);
    nv9x_gsp_destroy(&dev);

    /* Case F: Flipped byte inside .fwimage payload. */
    fw[img_off + 123u] ^= 0x04u;
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);
    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 2u) == 0);
    rc = nv9x_gsp_boot_r570(&dev, TEST_FW_PATH);
    assert(rc < 0);
    assert(hw->live_staging_pages == 0u);
    assert(dev.gsp_ready == 0u);
    assert_zero_hw_launch_writes(hw);
    nv9x_gsp_destroy(&dev);
    free(fw);

    free(hw);
}

static void test_gsp_rpc_chunks_messages_over_4kb(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    size_t fw_size = 0u;
    uint8_t *fw;
    uint8_t *req_12k;
    uint8_t *rsp_10k;
    uint32_t rsp_len = 10240u;
    uint32_t small_len = 1024u;
    uint32_t i;
    int rc;

    fw = build_synth_gsp_elf(64u * 1024u, "570.144", 1, &fw_size, NULL, NULL);
    req_12k = (uint8_t *)malloc(12288u);
    rsp_10k = (uint8_t *)calloc(1u, 10240u);
    assert(req_12k != NULL && rsp_10k != NULL);

    nv9x_mock_hw_init(hw, 0x2684u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, 0x600000000ULL);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);

    for (i = 0u; i < 12288u; ++i) {
        req_12k[i] = (uint8_t)((i * 37u + 11u) & 0xFFu);
    }
    hw->gsp_rpc_echo_fn = 0x00000099u;
    hw->gsp_rpc_rsp_len = 10240u;
    for (i = 0u; i < 10240u; ++i) {
        hw->gsp_rpc_rsp_buf[i] = (uint8_t)((i * 53u + 0xC3u) & 0xFFu);
    }

    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 5u) == 0);
    assert(dev.gsp_ready == 1u);

    rc = nv9x_gsp_rpc_call(&dev, 0x00000099u, req_12k, 12288u, rsp_10k, &rsp_len);
    assert(rc == 0);
    assert(hw->gsp_rpc_rx_fn == 0x00000099u);
    assert(hw->gsp_rpc_rx_frames == 4u); /* 4016 + 4016 + 4016 + 240 */
    assert(hw->gsp_rpc_rx_len == 12288u);
    assert(memcmp(hw->gsp_rpc_rx_buf, req_12k, 12288u) == 0);
    assert(rsp_len == 10240u);
    assert(memcmp(rsp_10k, hw->gsp_rpc_rsp_buf, 10240u) == 0);

    /* Undersized response buffer fails cleanly with -ENOSPC without overflowing. */
    rc = nv9x_gsp_rpc_call(&dev, 0x00000099u, req_12k, 128u, rsp_10k, &small_len);
    assert(rc == -ENOSPC);

    nv9x_gsp_destroy(&dev);
    nv9x_mm_destroy(&dev);
    free(rsp_10k);
    free(req_12k);
    free(fw);
    free(hw);
}

static void test_chan_ioctls_and_pid_isolation(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    size_t fw_size = 0u;
    uint8_t *fw;
    nv9x_chan_create_req_t c_req;
    nv9x_chan_submit_req_t s_req;
    nv9x_fence_req_t f_req;
    uint32_t pb_words[4];
    uint32_t bret = 0u;
    uint32_t h100 = 0u;
    uint32_t h200 = 0u;
    int rc;

    fw = build_synth_gsp_elf(64u * 1024u, "570.144", 1, &fw_size, NULL, NULL);
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);

    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 5u) == 0);

    /* Reject Hopper 0xC8B5 and mismatched AD10x 0xC997 class on GA102. */
    memset(&c_req, 0, sizeof(c_req));
    c_req.cls_3d = 0xC8B5u;
    rc = nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_CHAN_CREATE,
                        &c_req, sizeof(c_req), &c_req, sizeof(c_req), &bret);
    assert(rc == -EINVAL);

    /* Valid GA102 channel for PID 100. */
    c_req.cls_3d = NV9X_CLS_3D_AMPERE_B;
    rc = nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_CHAN_CREATE,
                        &c_req, sizeof(c_req), &c_req, sizeof(c_req), &bret);
    assert(rc == 0);
    assert(bret == sizeof(c_req));
    assert(c_req.chan_handle != 0u);
    assert(c_req.notifier_gpu_va >= NV9X_GPU_VA_VRAM_BASE);
    h100 = c_req.chan_handle;

    /* Valid channel for PID 200. */
    memset(&c_req, 0, sizeof(c_req));
    c_req.cls_3d = NV9X_CLS_3D_AMPERE_B;
    rc = nv9x_vxd_ioctl(&dev, 200u, NV9X_IOCTL_CHAN_CREATE,
                        &c_req, sizeof(c_req), &c_req, sizeof(c_req), &bret);
    assert(rc == 0);
    h200 = c_req.chan_handle;

    /* Submit INC_METHOD (1u) and NON_INC (3u) packets on PID 100's channel. */
    pb_words[0] = nv9x_pb_hdr_inc(NV9X_SUBC_3D, NV9X_METH_SET_OBJECT, 1u);
    pb_words[1] = NV9X_CLS_3D_AMPERE_B;
    pb_words[2] = nv9x_pb_hdr_non_inc(NV9X_SUBC_2D, NV9X_METH_SET_OBJECT, 1u);
    pb_words[3] = NV9X_CLS_2D;

    memset(&s_req, 0, sizeof(s_req));
    s_req.chan_handle = h100;
    s_req.cmd_user_ptr = (uint64_t)(uintptr_t)pb_words;
    s_req.num_dwords = 4u;
    rc = nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_CHAN_SUBMIT,
                        &s_req, sizeof(s_req), &s_req, sizeof(s_req), &bret);
    assert(rc == 0);
    assert(s_req.fence_out == 1ULL);

    /* Query and wait fence on PID 100. */
    memset(&f_req, 0, sizeof(f_req));
    f_req.chan_handle = h100;
    f_req.fence = s_req.fence_out;
    f_req.timeout_ms = 500u;
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_CHAN_QUERY_FENCE,
                          &f_req, sizeof(f_req), &f_req, sizeof(f_req), &bret) == 0);
    assert(f_req.signaled == 1u);
    f_req.signaled = 0u;
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_CHAN_WAIT_FENCE,
                          &f_req, sizeof(f_req), &f_req, sizeof(f_req), &bret) == 0);
    assert(f_req.signaled == 1u);

    /* Peer PID 200 cannot touch PID 100's channel. */
    assert(nv9x_vxd_ioctl(&dev, 200u, NV9X_IOCTL_CHAN_SUBMIT,
                          &s_req, sizeof(s_req), &s_req, sizeof(s_req), &bret) == -EPERM);
    assert(nv9x_vxd_ioctl(&dev, 200u, NV9X_IOCTL_CHAN_DESTROY,
                          &h100, sizeof(h100), NULL, 0u, NULL) == -EPERM);

    /* PID 100 cleanup reclaims PID 100 channel + its notifier BO, leaves PID 200 alive. */
    assert(nv9x_pid_cleanup(&dev, 100u) == 1u);
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_CHAN_QUERY_FENCE,
                          &f_req, sizeof(f_req), &f_req, sizeof(f_req), &bret) == -ENOENT);

    s_req.chan_handle = h200;
    assert(nv9x_vxd_ioctl(&dev, 200u, NV9X_IOCTL_CHAN_SUBMIT,
                          &s_req, sizeof(s_req), &s_req, sizeof(s_req), &bret) == 0);
    assert(s_req.fence_out == 1ULL);

    nv9x_gsp_destroy(&dev);
    nv9x_mm_destroy(&dev);
    free(fw);
    free(hw);
}

static void test_warm_dos_unload_watchdog_1500ms_fallback(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    size_t fw_size = 0u;
    uint8_t *fw;
    uint64_t t0;
    uint64_t elapsed;
    int rc;

    fw = build_synth_gsp_elf(64u * 1024u, "570.144", 1, &fw_size, NULL, NULL);

    /* Sub-case A: booter_unload completes in 100 ms -> returns 0, WPR2 unlocked, VGA 03h restored. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    hw->clock_step_ms = 25u;
    nv9x_mock_hw_set_unload_behavior(hw, 100u, 0u);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);

    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 5u) == 0);
    assert(dev.gsp_ready == 1u);
    assert(hw->wpr2_hi_reg > hw->wpr2_lo_reg);

    rc = nv9x_vxd_system_exit(&dev);
    assert(rc == 0);
    assert(hw->wpr2_lo_reg == 0u && hw->wpr2_hi_reg == 0u);
    assert(hw->wpr2_unlocked_seen == 1u);
    assert(hw->vga_mode_03_restored == 1u);
    assert(dev.gsp_ready == 0u);
    assert(dev.wpr2_lo == 0ULL);
    nv9x_gsp_destroy(&dev);
    nv9x_mm_destroy(&dev);

    /* Sub-case B: booter_unload stalls past 1500 ms -> -ETIMEDOUT at <= 1600 ms. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    hw->clock_step_ms = 25u;
    nv9x_mock_hw_set_unload_behavior(hw, 99999u, 1u);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);

    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 5u) == 0);
    assert(dev.gsp_ready == 1u);

    t0 = hw->clock_ms;
    rc = nv9x_gsp_warm_unload(&dev, 1500u);
    elapsed = hw->clock_ms - t0;
    assert(rc == -ETIMEDOUT);
    assert(elapsed >= 1500ULL && elapsed <= 1600ULL);
    assert(strstr(hw->log_buf, "TIMEOUT") != NULL);
    assert(dev.gsp_ready == 0u);
    nv9x_gsp_destroy(&dev);
    nv9x_mm_destroy(&dev);

    /* Sub-case C: WarmDosUnload=0 skips unload without touching SEC2 unload cmd. */
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_mock_hw_install_vbios_fwsec(hw, NV9X_FRTS_DEFAULT_SIZE_4K);
    assert(nv9x_mock_hw_register_file(hw, TEST_FW_PATH, fw, fw_size) == 0);
    nv9x_vxd_init_device(&dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(&dev, 5u) == 0);
    dev.cfg.warm_dos_unload = 0u;
    hw->sec2_write_count = 0u;
    rc = nv9x_gsp_warm_unload(&dev, 1500u);
    assert(rc == 0);
    assert(hw->sec2_write_count == 0u);
    nv9x_gsp_destroy(&dev);
    nv9x_mm_destroy(&dev);

    free(fw);
    free(hw);
}

int main(void)
{
    test_radix3_48mb_uses_only_4kb_pagefixed_and_frees_on_init_done();
    test_gsp_corrupt_or_wrong_version_fw_frees_all_pages_and_fails_closed();
    test_gsp_rpc_chunks_messages_over_4kb();
    test_chan_ioctls_and_pid_isolation();
    test_warm_dos_unload_watchdog_1500ms_fallback();
    printf("test_m1_gsp_rpc: PASS\n");
    return 0;
}
