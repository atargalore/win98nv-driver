/* SPDX-License-Identifier: MIT */
/*
 * Unit and artifact-verification tests for Task 15:
 * OpenGL 1.5 / 2.1 WGL ICD (NVGL9X.DLL), Mesa 24.3.x nvc0 winsys bridge,
 * MaxGlVersion clamping, 0xC7B5 present copy, and 4 KB extension limiter.
 */

#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_mock_hw.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"
#include "vxd_platform.h"
#include "nvgl9x_winsys.h"

#ifndef NV9X_NVGL9X_DLL
#define NV9X_NVGL9X_DLL "dist/nv9x/NVGL9X.DLL"
#endif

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

static uint8_t *load_file(const char *path, size_t *out_size)
{
    FILE *fp = fopen(path, "rb");
    long sz;
    uint8_t *buf;
    size_t nread;

    assert(fp != NULL);
    assert(fseek(fp, 0, SEEK_END) == 0);
    sz = ftell(fp);
    assert(sz > 0);
    assert(fseek(fp, 0, SEEK_SET) == 0);
    buf = (uint8_t *)malloc((size_t)sz);
    assert(buf != NULL);
    nread = fread(buf, 1u, (size_t)sz, fp);
    fclose(fp);
    assert(nread == (size_t)sz);
    *out_size = (size_t)sz;
    return buf;
}

static int rva_to_off(const uint8_t *pe, size_t pe_size, uint32_t pe_off,
                      uint32_t rva, uint32_t *out_off)
{
    uint16_t num_secs = rd_le16(pe + pe_off + 6u);
    uint16_t opt_size = rd_le16(pe + pe_off + 20u);
    uint32_t sec_off = pe_off + 24u + opt_size;
    uint16_t i;

    for (i = 0u; i < num_secs; ++i) {
        uint32_t s = sec_off + (uint32_t)i * 40u;
        uint32_t v_size;
        uint32_t v_addr;
        uint32_t raw_size;
        uint32_t raw_ptr;
        uint32_t span;

        assert((size_t)s + 40u <= pe_size);
        v_size = rd_le32(pe + s + 8u);
        v_addr = rd_le32(pe + s + 12u);
        raw_size = rd_le32(pe + s + 16u);
        raw_ptr = rd_le32(pe + s + 20u);
        span = (v_size > raw_size) ? v_size : raw_size;
        if (rva >= v_addr && rva < v_addr + span) {
            uint32_t delta = rva - v_addr;
            if (delta < raw_size && (size_t)raw_ptr + delta < pe_size) {
                *out_off = raw_ptr + delta;
                return 1;
            }
        }
    }
    return 0;
}

static int ascii_eq_ci(const char *a, const char *b)
{
    while (*a != '\0' && *b != '\0') {
        char ca = *a;
        char cb = *b;
        if (ca >= 'A' && ca <= 'Z') {
            ca = (char)(ca + ('a' - 'A'));
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = (char)(cb + ('a' - 'A'));
        }
        if (ca != cb) {
            return 0;
        }
        ++a;
        ++b;
    }
    return (*a == '\0' && *b == '\0');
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

typedef struct gl_mock_transport {
    nv9x_device_t *dev;
    uint32_t       pid;
    uint32_t       ioctl_calls;
    uint32_t       bo_alloc_calls;
    uint32_t       bo_map_calls;
    uint32_t       chan_create_calls;
    uint32_t       chan_submit_calls;
    uint32_t       last_chan_cls;
    uint32_t       last_submit_dwords;
    uint32_t       last_submit_bo;
    uint32_t       last_submit_pb[64];
} gl_mock_transport_t;

static int gl_mock_ioctl(void *user_ctx, uint32_t code,
                         const void *in_buf, uint32_t in_len,
                         void *out_buf, uint32_t out_len,
                         uint32_t *bytes_ret)
{
    gl_mock_transport_t *t = (gl_mock_transport_t *)user_ctx;

    t->ioctl_calls += 1u;
    if (code == NV9X_IOCTL_BO_ALLOC) {
        t->bo_alloc_calls += 1u;
    } else if (code == NV9X_IOCTL_BO_MAP) {
        t->bo_map_calls += 1u;
    } else if (code == NV9X_IOCTL_CHAN_CREATE && in_buf != NULL &&
               in_len >= (uint32_t)sizeof(nv9x_chan_create_req_t)) {
        nv9x_chan_create_req_t req;
        memcpy(&req, in_buf, sizeof(req));
        t->chan_create_calls += 1u;
        t->last_chan_cls = req.cls_3d;
    } else if (code == NV9X_IOCTL_CHAN_SUBMIT && in_buf != NULL &&
               in_len >= (uint32_t)sizeof(nv9x_chan_submit_req_t)) {
        nv9x_chan_submit_req_t req;
        memcpy(&req, in_buf, sizeof(req));
        t->chan_submit_calls += 1u;
        t->last_submit_dwords = req.num_dwords;
        t->last_submit_bo = req.bo_handle;
        if (req.cmd_user_ptr != 0ULL && req.num_dwords <= 64u) {
            memcpy(t->last_submit_pb,
                   (const void *)(uintptr_t)req.cmd_user_ptr,
                   (size_t)req.num_dwords * sizeof(uint32_t));
        }
    }

    return nv9x_vxd_ioctl(t->dev, t->pid, code, in_buf, in_len,
                          out_buf, out_len, bytes_ret);
}

static void setup_mock_dev(nv9x_device_t *dev, nv9x_mock_hw_t **out_hw,
                           uint8_t **out_fw, uint16_t pci_dev_id,
                           gl_mock_transport_t *tr)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)calloc(1u, sizeof(*hw));
    size_t fw_sz = 0u;
    uint8_t *fw = build_synthetic_gsp_fw(&fw_sz);

    assert(hw != NULL);
    nv9x_mock_hw_init(hw, pci_dev_id, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 24ULL * 1024ULL * 1024ULL * 1024ULL);
    hw->clock_ms = 1000ULL;
    hw->clock_step_ms = 1ULL;
    hw->disp_vtotal = 813u;
    hw->disp_scanline = 100u;
    nv9x_mock_hw_install_vbios_fwsec(hw, 0x100u);
    assert(nv9x_mock_hw_register_file(hw, NV9X_GSP_DEFAULT_FW_PATH, fw,
                                      (uint64_t)fw_sz) == 0);
    nv9x_vxd_init_device(dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(dev, NV9X_STAGE_FULL) == 0);

    memset(tr, 0, sizeof(*tr));
    tr->dev = dev;
    tr->pid = 400u;

    *out_hw = hw;
    *out_fw = fw;
}

static void teardown_mock_dev(nv9x_device_t *dev, nv9x_mock_hw_t *hw, uint8_t *fw)
{
    assert(nv9x_vxd_system_exit(dev) == 0);
    nv9x_gsp_destroy(dev);
    nv9x_mm_destroy(dev);
    free(fw);
    free(hw);
}

typedef struct pb_method_entry {
    uint32_t subc;
    uint32_t method;
    uint32_t value;
} pb_method_entry_t;

static size_t decode_pb(const uint32_t *pb, uint32_t dwords,
                        pb_method_entry_t *out, size_t cap)
{
    uint32_t pos = 0u;
    size_t n = 0u;

    while (pos < dwords) {
        uint32_t hdr = pb[pos++];
        uint32_t op = hdr >> 29;
        uint32_t count = (hdr >> 16) & 0x1FFFu;
        uint32_t subc = (hdr >> 13) & 0x7u;
        uint32_t method = (hdr & 0x1FFFu) << 2;
        uint32_t i;

        assert(op == NV9X_PB_OP_INC_METHOD || op == NV9X_PB_OP_NON_INC ||
               op == NV9X_PB_OP_ONE_INC);
        assert(pos + count <= dwords);
        for (i = 0u; i < count; ++i) {
            uint32_t m = method;
            if (op == NV9X_PB_OP_INC_METHOD) {
                m = method + i * 4u;
            } else if (op == NV9X_PB_OP_ONE_INC && i > 0u) {
                m = method + 4u;
            }
            if (out != NULL && n < cap) {
                out[n].subc = subc;
                out[n].method = m;
                out[n].value = pb[pos + i];
            }
            ++n;
        }
        pos += count;
    }
    return n;
}

static int find_method_val(const pb_method_entry_t *log, size_t n,
                           uint32_t subc, uint32_t method, uint32_t *out_val)
{
    size_t i;
    for (i = 0u; i < n; ++i) {
        if (log[i].subc == subc && log[i].method == method) {
            if (out_val != NULL) {
                *out_val = log[i].value;
            }
            return 1;
        }
    }
    return 0;
}

static int contains_exact_token(const char *haystack, const char *token)
{
    size_t tlen = strlen(token);
    const char *p = haystack;

    while (*p != '\0') {
        const char *end;
        while (*p == ' ') {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        end = p;
        while (*end != '\0' && *end != ' ') {
            ++end;
        }
        if ((size_t)(end - p) == tlen && memcmp(p, token, tlen) == 0) {
            return 1;
        }
        p = end;
    }
    return 0;
}

static void assert_all_tokens_valid_and_clean(const char *out, const char *src)
{
    size_t len = strlen(out);
    const char *p = out;

    if (len == 0u) {
        return;
    }
    /* No leading space, no trailing space, no double spaces. */
    assert(out[0] != ' ');
    assert(out[len - 1u] != ' ');
    assert(strstr(out, "  ") == NULL);

    while (*p != '\0') {
        const char *end = p;
        char tok[128];
        size_t tlen;

        while (*end != '\0' && *end != ' ') {
            ++end;
        }
        tlen = (size_t)(end - p);
        assert(tlen > 0u && tlen < sizeof(tok));
        memcpy(tok, p, tlen);
        tok[tlen] = '\0';
        assert(contains_exact_token(src, tok) == 1);
        p = (*end == ' ') ? (end + 1) : end;
    }
}

static void test_gl_extension_string_limiter_truncates_on_token_boundary_under_4096(void)
{
    static const char *const core_exts[] = {
        "GL_ARB_multitexture",
        "GL_EXT_texture_compression_s3tc",
        "GL_EXT_compiled_vertex_array",
        "GL_EXT_texture_env_combine",
        "GL_EXT_texture_filter_anisotropic",
        "GL_ARB_texture_compression",
        "GL_ARB_vertex_buffer_object",
        "WGL_EXT_swap_control"
    };
    char *buried = (char *)calloc(1u, 12000u);
    char *ordered = (char *)calloc(1u, 12000u);
    char *out = (char *)calloc(1u, 12000u);
    char small[128];
    char tok[64];
    size_t pos_b = 0u;
    size_t pos_o = 0u;
    size_t len;
    size_t i;
    const char *prev_ptr;

    assert(buried != NULL && ordered != NULL && out != NULL);

    /* Case A: 9000+ bytes with core Win98 extensions buried at the END. */
    i = 0u;
    while (pos_b < 8800u) {
        int n = snprintf(tok, sizeof(tok), "GL_NV_synthetic_extension_name_%04u",
                         (unsigned)i++);
        assert(n > 0);
        if (pos_b > 0u) {
            buried[pos_b++] = ' ';
        }
        memcpy(buried + pos_b, tok, (size_t)n);
        pos_b += (size_t)n;
    }
    for (i = 0u; i < sizeof(core_exts) / sizeof(core_exts[0]); ++i) {
        size_t clen = strlen(core_exts[i]);
        buried[pos_b++] = ' ';
        memcpy(buried + pos_b, core_exts[i], clen);
        pos_b += clen;
    }
    buried[pos_b] = '\0';
    assert(strlen(buried) > 9000u);

    memset(out, 0xCC, 12000u);
    len = nv9x_gl_format_extensions(buried, 1, out, 12000u);
    assert(len == strlen(out));
    assert(len < 4096u);
    assert(len > 3900u);
    assert_all_tokens_valid_and_clean(out, buried);

    /* Core Win98 extensions must be promoted right to the front, in order. */
    prev_ptr = out;
    for (i = 0u; i < sizeof(core_exts) / sizeof(core_exts[0]); ++i) {
        const char *hit = strstr(out, core_exts[i]);
        assert(hit != NULL);
        assert(hit >= prev_ptr);
        assert((size_t)(hit - out) < 512u);
        prev_ptr = hit + strlen(core_exts[i]);
    }
    assert(strstr(out, "GL_NV_synthetic_extension_name_0000") != NULL);

    /* Case B: 9000+ bytes already ordered with core Win98 extensions at front. */
    for (i = 0u; i < sizeof(core_exts) / sizeof(core_exts[0]); ++i) {
        size_t clen = strlen(core_exts[i]);
        if (pos_o > 0u) {
            ordered[pos_o++] = ' ';
        }
        memcpy(ordered + pos_o, core_exts[i], clen);
        pos_o += clen;
    }
    i = 0u;
    while (pos_o < 9200u) {
        int n = snprintf(tok, sizeof(tok), "GL_ARB_long_extension_token_%04u",
                         (unsigned)i++);
        assert(n > 0);
        ordered[pos_o++] = ' ';
        memcpy(ordered + pos_o, tok, (size_t)n);
        pos_o += (size_t)n;
    }
    ordered[pos_o] = '\0';
    assert(strlen(ordered) > 9000u);

    memset(out, 0xCC, 12000u);
    len = nv9x_gl_format_extensions(ordered, 1, out, 12000u);
    assert(len == strlen(out));
    assert(len < 4096u);
    assert(len > 3900u);
    assert(strncmp(out, ordered, len) == 0);
    assert(ordered[len] == ' ' || ordered[len] == '\0');
    assert(out[len - 1u] != ' ');
    assert_all_tokens_valid_and_clean(out, ordered);

    /* Case B2: exact 4096-byte output buffer still guarantees < 4096. */
    len = nv9x_gl_format_extensions(ordered, 1, out, 4096u);
    assert(len == strlen(out));
    assert(len < 4096u);
    assert(ordered[len] == ' ' || ordered[len] == '\0');

    /* Case C: limit_4kb = 0 returns the full string cleanly. */
    memset(out, 0xCC, 12000u);
    len = nv9x_gl_format_extensions(ordered, 0, out, 12000u);
    assert(len == strlen(ordered));
    assert(strcmp(out, ordered) == 0);

    /* Case C2: limit_4kb = 0 with tight out_cap still cuts on token boundary. */
    len = nv9x_gl_format_extensions(ordered, 0, small, 100u);
    assert(len == strlen(small));
    assert(len < 100u);
    assert(strncmp(small, ordered, len) == 0);
    assert(ordered[len] == ' ' || ordered[len] == '\0');
    assert(small[len - 1u] != ' ');

    /* Case D: edge cases (out_cap 0/1, NULL, whitespace, prefix collision). */
    small[0] = 'X';
    assert(nv9x_gl_format_extensions(ordered, 1, small, 0u) == 0u);
    assert(small[0] == 'X');
    assert(nv9x_gl_format_extensions(ordered, 1, small, 1u) == 0u);
    assert(small[0] == '\0');
    small[0] = 'X';
    assert(nv9x_gl_format_extensions(NULL, 1, small, sizeof(small)) == 0u);
    assert(small[0] == '\0');
    assert(nv9x_gl_format_extensions(ordered, 1, NULL, sizeof(small)) == 0u);

    /* Whitespace normalization & exact token match (not prefix collision). */
    len = nv9x_gl_format_extensions(
        "  \t GL_ARB_multitexture_extra   GL_EXT_foo\n  GL_ARB_multitexture  \r\n",
        1, small, sizeof(small));
    assert(len == strlen(small));
    assert(strcmp(small,
                  "GL_ARB_multitexture GL_ARB_multitexture_extra GL_EXT_foo") == 0);

    /* Tiny out_cap smaller than first token emits empty string (no partial). */
    len = nv9x_gl_format_extensions("GL_ARB_multitexture GL_EXT_foo", 1, small, 10u);
    assert(len == 0u);
    assert(small[0] == '\0');

    free(buried);
    free(ordered);
    free(out);
    printf("[PASS] test_gl_extension_string_limiter_truncates_on_token_boundary_under_4096\n");
}

static void test_max_gl_version_clamping_and_s3tc_config(void)
{
    nv9x_config_t cfg;
    nv9x_gl_winsys_t ws;
    const char *v;

    nv9x_config_init_defaults(&cfg);
    assert(cfg.max_gl_version == NV9X_GL_VER_2_1);
    assert(cfg.limit_extensions_4kb == 1u);

    /* Default = 2.1 */
    v = nv9x_gl_select_version_string(&cfg, "4.6 (Compatibility Profile) Mesa 24.3.4");
    assert(strncmp(v, "2.1", 3u) == 0);
    assert(strcmp(v, "2.1.0 NV9X") == 0);

    /* 1.5 clamp */
    assert(nv9x_config_set_kv(&cfg, "OpenGL", "MaxGlVersion", NV9X_GL_VER_1_5) == 0);
    v = nv9x_gl_select_version_string(&cfg, "4.6 (Compatibility Profile) Mesa 24.3.4");
    assert(strncmp(v, "1.5", 3u) == 0);
    assert(strcmp(v, "1.5.0 NV9X") == 0);

    /* Full Mesa string */
    assert(nv9x_config_set_kv(&cfg, "OpenGL", "MaxGlVersion", NV9X_GL_VER_FULL) == 0);
    v = nv9x_gl_select_version_string(&cfg, "4.6 (Compatibility Profile) Mesa 24.3.4");
    assert(strcmp(v, "4.6 (Compatibility Profile) Mesa 24.3.4") == 0);
    v = nv9x_gl_select_version_string(&cfg, NULL);
    assert(strstr(v, "Mesa 24.3") != NULL);

    /* Offline winsys init + live refresh_config + S3TC toggle */
    cfg.max_gl_version = NV9X_GL_VER_1_5;
    cfg.gl_enable_s3tc = 1u;
    assert(nv9x_gl_winsys_init(&ws, &cfg, NV9X_SM_ARCH_GA102, NULL, NULL) == 0);
    assert(strcmp(nv9x_gl_winsys_get_version(&ws), "1.5.0 NV9X") == 0);
    assert(contains_exact_token(nv9x_gl_winsys_get_extensions(&ws),
                                "GL_EXT_texture_compression_s3tc") == 1);

    cfg.max_gl_version = NV9X_GL_VER_FULL;
    cfg.gl_enable_s3tc = 0u;
    nv9x_gl_winsys_refresh_config(&ws, &cfg);
    assert(strstr(nv9x_gl_winsys_get_version(&ws), "Mesa 24.3") != NULL);
    assert(contains_exact_token(nv9x_gl_winsys_get_extensions(&ws),
                                "GL_EXT_texture_compression_s3tc") == 0);
    assert(contains_exact_token(nv9x_gl_winsys_get_extensions(&ws),
                                "GL_ARB_multitexture") == 1);
    nv9x_gl_winsys_destroy(&ws);

    printf("[PASS] test_max_gl_version_clamping_and_s3tc_config\n");
}

static void run_winsys_routing_check(uint16_t pci_dev_id, uint32_t expected_cls_3d,
                                     uint32_t wrong_cls_3d)
{
    nv9x_device_t dev;
    nv9x_mock_hw_t *hw = NULL;
    uint8_t *fw = NULL;
    gl_mock_transport_t tr;
    nv9x_config_t cfg;
    nv9x_gl_winsys_t ws;
    nv9x_gl_bo_t bo_bar1;
    nv9x_gl_bo_t bo_vram;
    void *mapped_ptr = NULL;
    nv9x_pb_t pb;
    uint32_t cmd[16];
    uint64_t fence1 = 0ULL;
    uint64_t fence2 = 0ULL;
    pb_method_entry_t log[16];
    size_t log_n;
    uint32_t val = 0u;
    uint32_t base_bos;
    uint32_t base_chans;

    setup_mock_dev(&dev, &hw, &fw, pci_dev_id, &tr);
    nv9x_config_init_defaults(&cfg);

    base_bos = dev.mm->live_bo_count;
    base_chans = dev.gsp->live_channel_count;

    assert(nv9x_gl_winsys_init(&ws, &cfg, 0u, gl_mock_ioctl, &tr) == 0);
    assert(dev.mm->live_bo_count == base_bos + 1u); /* channel notifier BO */
    assert(dev.gsp->live_channel_count == base_chans + 1u);
    assert(ws.cls_3d == expected_cls_3d);
    assert(ws.cls_3d != 0xC8B5u);
    assert(ws.cls_ce == NV9X_CLS_CE);
    assert(ws.cls_ce == 0xC7B5u);
    assert(tr.chan_create_calls == 1u);
    assert(tr.last_chan_cls == expected_cls_3d);
    assert(ws.chan_handle != 0u);

    /* Allocate BAR1 lockable BO + map/unmap. */
    memset(&bo_bar1, 0, sizeof(bo_bar1));
    assert(nv9x_gl_winsys_bo_new(&ws, NV9X_HEAP_BAR1_LOCKABLE, 65536ULL, 4096u,
                                 0u, &bo_bar1) == 0);
    assert(bo_bar1.handle != 0u);
    assert(bo_bar1.gpu_va >= NV9X_GPU_VA_VRAM_BASE);
    assert(bo_bar1.gpu_va < NV9X_GPU_VA_LIMIT);
    assert(tr.bo_alloc_calls == 1u);

    assert(nv9x_gl_winsys_bo_map(&ws, &bo_bar1, 0u, &mapped_ptr) == 0);
    assert(mapped_ptr != NULL && bo_bar1.mapped == 1u);
    assert(tr.bo_map_calls == 1u);
    assert(nv9x_gl_winsys_bo_unmap(&ws, &bo_bar1) == 0);
    assert(bo_bar1.mapped == 0u);

    /* Allocate High-VRAM BO for textures/RTs. */
    memset(&bo_vram, 0, sizeof(bo_vram));
    assert(nv9x_gl_winsys_bo_new(&ws, NV9X_HEAP_VRAM_ONLY, 1024ULL * 1024ULL,
                                 65536u, 0u, &bo_vram) == 0);
    assert(bo_vram.handle != 0u && bo_vram.handle != bo_bar1.handle);
    assert(bo_vram.vram_off >= NV9X_HIGH_VRAM_OFF);
    assert(tr.bo_alloc_calls == 2u);
    assert(dev.mm->live_bo_count == base_bos + 3u);

    /* Submit valid GPFIFO batch binding expected 3D class (0xC797 or 0xC997). */
    nv9x_pb_init(&pb, cmd, 16u);
    assert(nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_GL_METH_SET_OBJECT,
                          expected_cls_3d) == 0);
    assert(nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, 0x0100u, 0x12345678u) == 0);
    assert(nv9x_gl_winsys_pushbuf_submit(&ws, bo_bar1.handle, 0u,
                                         cmd, pb.count_dwords, 0u,
                                         &fence1) == 0);
    assert(fence1 >= 1ULL);
    assert(tr.chan_submit_calls == 1u);
    assert(tr.last_submit_bo == bo_bar1.handle);
    log_n = decode_pb(tr.last_submit_pb, tr.last_submit_dwords, log, 16u);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D,
                           NV9X_GL_METH_SET_OBJECT, &val));
    assert(val == expected_cls_3d);

    /* Negative check: reject forbidden 0xC8B5 SET_OBJECT. */
    nv9x_pb_init(&pb, cmd, 16u);
    assert(nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_METH_SET_OBJECT,
                          0xC8B5u) == 0);
    assert(nv9x_gl_winsys_pushbuf_submit(&ws, bo_bar1.handle, 0u,
                                         cmd, pb.count_dwords, 0u,
                                         &fence2) == -EINVAL);
    assert(tr.chan_submit_calls == 1u);

    /* Negative check: reject mismatched 3D class on NV9X_SUBC_3D. */
    nv9x_pb_init(&pb, cmd, 16u);
    assert(nv9x_pb_emit_1(&pb, NV9X_SUBC_3D, NV9X_GL_METH_SET_OBJECT,
                          wrong_cls_3d) == 0);
    assert(nv9x_gl_winsys_pushbuf_submit(&ws, bo_bar1.handle, 0u,
                                         cmd, pb.count_dwords, 0u,
                                         &fence2) == -EINVAL);
    assert(tr.chan_submit_calls == 1u);

    assert(nv9x_gl_winsys_wait_fence(&ws, fence1, 100u) == 0);

    assert(nv9x_gl_winsys_bo_free(&ws, &bo_vram) == 0);
    assert(nv9x_gl_winsys_bo_free(&ws, &bo_bar1) == 0);
    assert(dev.mm->live_bo_count == base_bos + 1u); /* channel notifier BO only */

    nv9x_gl_winsys_destroy(&ws);
    assert(dev.gsp->live_channel_count == base_chans);
    assert(dev.mm->live_bo_count == base_bos);

    teardown_mock_dev(&dev, hw, fw);
}

static void test_winsys_bo_and_pushbuf_routing_ga102_and_ad10x(void)
{
    run_winsys_routing_check(0x2206u, NV9X_CLS_3D_AMPERE_B, NV9X_CLS_3D_ADA_A);
    run_winsys_routing_check(0x2684u, NV9X_CLS_3D_ADA_A, NV9X_CLS_3D_AMPERE_B);
    printf("[PASS] test_winsys_bo_and_pushbuf_routing_ga102_and_ad10x\n");
}

static void test_drv_swap_buffers_emits_c7b5_and_wgl_swap_interval(void)
{
    nv9x_device_t dev;
    nv9x_mock_hw_t *hw = NULL;
    uint8_t *fw = NULL;
    gl_mock_transport_t tr;
    nv9x_config_t cfg;
    nv9x_gl_winsys_t ws;
    nv9x_gl_pfd_t pfd;
    void *hdc = (void *)(uintptr_t)0x00001234u;
    void *hrc1;
    void *hrc2;
    void *proc;
    int (*swap_interval_fn)(int);
    int (*get_swap_interval_fn)(void);
    const char *(NV9X_GL_API *get_wgl_ext_arb_fn)(nv9x_gl_hdc_t);
    const char *(NV9X_GL_API *get_wgl_ext_fn)(void);
    const unsigned char *(NV9X_GL_API *get_gl_str_fn)(unsigned int);
    void *proc_arb;
    void *proc_ext;
    pb_method_entry_t log[32];
    size_t log_n;
    uint32_t val = 0u;

    setup_mock_dev(&dev, &hw, &fw, 0x2206u, &tr);
    nv9x_config_init_defaults(&cfg);
    cfg.gl_vsync_mode = NV9X_VSYNC_APP;
    cfg.max_gl_version = NV9X_GL_VER_2_1;
    assert(nv9x_gl_winsys_init(&ws, &cfg, 0u, gl_mock_ioctl, &tr) == 0);
    ws.fb_width = 800u;
    ws.fb_height = 600u;
    ws.fb_bpp = 32u;
    ws.fb_pitch = 800u * 4u;
    ws.back_gpu_va = NV9X_GPU_VA_VRAM_BASE + NV9X_BAR1_FLIP_OFF;
    ws.front_gpu_va = NV9X_GPU_VA_VRAM_BASE + NV9X_BAR1_SCANOUT_OFF;

    nv9x_gl_icd_reset();
    nv9x_gl_icd_bind_winsys(&ws);

    assert(DrvValidateVersion(2u) != 0);
    assert(DrvValidateVersion(0u) == 0);
    assert(DrvDescribePixelFormat(hdc, 0, sizeof(pfd), NULL) >= 3);
    memset(&pfd, 0, sizeof(pfd));
    assert(DrvDescribePixelFormat(hdc, 1, sizeof(pfd), &pfd) >= 3);
    assert(pfd.cColorBits == 32u && pfd.cDepthBits == 24u && pfd.cStencilBits == 8u);
    assert(DrvSetPixelFormat(hdc, 1) != 0);
    assert(DrvSetPixelFormat(hdc, 99) == 0);

    hrc1 = (void *)DrvCreateContext(hdc);
    hrc2 = (void *)DrvCreateLayerContext(hdc, 0);
    assert(hrc1 != NULL && hrc2 != NULL && hrc1 != hrc2);
    assert(DrvCreateLayerContext(hdc, 1) == NULL);
    assert(DrvShareLists(hrc1, hrc2) != 0);
    assert(DrvCopyContext(hrc1, hrc2, 0xFFFFFFFFu) != 0);
    assert(DrvSetContext(hdc, hrc1, NULL) != NULL);

    /* WGL_EXT_swap_control + glGetString via DrvGetProcAddress. */
    proc = (void *)DrvGetProcAddress("wglSwapIntervalEXT");
    assert(proc != NULL);
    swap_interval_fn = (int (*)(int))proc;
    proc = (void *)DrvGetProcAddress("wglGetSwapIntervalEXT");
    assert(proc != NULL);
    get_swap_interval_fn = (int (*)(void))proc;
    proc_arb = (void *)DrvGetProcAddress("wglGetExtensionsStringARB");
    assert(proc_arb != NULL);
    get_wgl_ext_arb_fn = (const char *(NV9X_GL_API *)(nv9x_gl_hdc_t))proc_arb;
    proc_ext = (void *)DrvGetProcAddress("wglGetExtensionsStringEXT");
    assert(proc_ext != NULL);
    assert(proc_arb != proc_ext); /* distinct __stdcall arity (ret 4 vs ret) */
    get_wgl_ext_fn = (const char *(NV9X_GL_API *)(void))proc_ext;
    proc = (void *)DrvGetProcAddress("glGetString");
    assert(proc != NULL);
    get_gl_str_fn = (const unsigned char *(NV9X_GL_API *)(unsigned int))proc;
    assert(DrvGetProcAddress("glNonExistentNV9X") == NULL);

    assert(swap_interval_fn(0) == 1);
    assert(get_swap_interval_fn() == 0);
    assert(swap_interval_fn(1) == 1);
    assert(get_swap_interval_fn() == 1);
    assert(strstr(get_wgl_ext_arb_fn(hdc), "WGL_EXT_swap_control") != NULL);
    assert(strstr(get_wgl_ext_fn(), "WGL_EXT_swap_control") != NULL);
    assert(strcmp((const char *)get_gl_str_fn(0x1F02u), "2.1.0 NV9X") == 0);
    assert(strlen((const char *)get_gl_str_fn(0x1F03u)) < 4096u);

    /* Force VSync OFF override clamps wglSwapIntervalEXT to 0. */
    cfg.gl_vsync_mode = NV9X_VSYNC_OFF;
    nv9x_gl_winsys_refresh_config(&ws, &cfg);
    assert(swap_interval_fn(1) == 1);
    assert(get_swap_interval_fn() == 0);

    /* DrvSwapBuffers emits AMPERE_DMA_COPY_B (0xC7B5, NEVER 0xC8B5). */
    assert(DrvSwapBuffers(hdc) != 0);
    assert(DrvSwapBuffers(NULL) == 0);
    assert(ws.swap_count == 1u);
    assert(ws.last_present_cls == NV9X_CLS_CE);
    assert(ws.last_present_cls == 0xC7B5u);
    assert(tr.chan_submit_calls == 1u);

    log_n = decode_pb(ws.last_present_pb, ws.last_present_dwords, log, 32u);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE,
                           NV9X_GL_METH_SET_OBJECT, &val));
    assert(val == 0xC7B5u && val != 0xC8B5u);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE,
                           NV9X_GL_CE_METH_LINE_LENGTH_IN, &val));
    assert(val == 800u * 4u);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE,
                           NV9X_GL_CE_METH_LINE_COUNT, &val));
    assert(val == 600u);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE,
                           NV9X_GL_CE_METH_OFFSET_IN_LOWER, &val));
    assert(val == (uint32_t)(ws.back_gpu_va & 0xFFFFFFFFu));
    assert(find_method_val(log, log_n, NV9X_SUBC_CE,
                           NV9X_GL_CE_METH_OFFSET_OUT_LOWER, &val));
    assert(val == (uint32_t)(ws.front_gpu_va & 0xFFFFFFFFu));
    assert(find_method_val(log, log_n, NV9X_SUBC_CE,
                           NV9X_GL_CE_METH_LAUNCH_DMA, &val));
    assert(val != 0u);

    assert(DrvReleaseContext(hrc1) != 0);
    assert(DrvDeleteContext(hrc1) != 0);
    assert(DrvDeleteContext(hrc2) != 0);
    nv9x_gl_icd_bind_winsys(NULL);
    nv9x_gl_winsys_destroy(&ws);
    teardown_mock_dev(&dev, hw, fw);

    printf("[PASS] test_drv_swap_buffers_emits_c7b5_and_wgl_swap_interval\n");
}

static void test_nvgl9x_dll_pe_exports_and_imports(void)
{
    static const char *const req_exports[12] = {
        "DrvCopyContext",
        "DrvCreateContext",
        "DrvCreateLayerContext",
        "DrvDeleteContext",
        "DrvDescribePixelFormat",
        "DrvGetProcAddress",
        "DrvReleaseContext",
        "DrvSetContext",
        "DrvSetPixelFormat",
        "DrvShareLists",
        "DrvSwapBuffers",
        "DrvValidateVersion"
    };
    size_t sz = 0u;
    uint8_t *pe = load_file(NV9X_NVGL9X_DLL, &sz);
    uint32_t pe_off;
    uint16_t machine;
    uint16_t magic;
    uint32_t exp_rva;
    uint32_t imp_rva;
    uint32_t exp_off = 0u;
    uint32_t num_funcs;
    uint32_t num_names;
    uint32_t names_rva;
    uint32_t names_off = 0u;
    size_t r;
    uint32_t i;

    assert(sz >= 256u);
    assert(pe[0] == 'M' && pe[1] == 'Z');
    pe_off = rd_le32(pe + 0x3Cu);
    assert((size_t)pe_off + 24u + 112u <= sz);
    assert(memcmp(pe + pe_off, "PE\0\0", 4u) == 0);
    machine = rd_le16(pe + pe_off + 4u);
    magic = rd_le16(pe + pe_off + 24u);
    assert(machine == 0x014Cu); /* IMAGE_FILE_MACHINE_I386 */
    assert(magic == 0x010Bu);   /* PE32 */

    exp_rva = rd_le32(pe + pe_off + 24u + 96u);
    imp_rva = rd_le32(pe + pe_off + 24u + 104u);
    assert(exp_rva != 0u);
    assert(rva_to_off(pe, sz, pe_off, exp_rva, &exp_off) == 1);

    num_funcs = rd_le32(pe + exp_off + 20u);
    num_names = rd_le32(pe + exp_off + 24u);
    names_rva = rd_le32(pe + exp_off + 32u);
    assert(num_funcs == 12u);
    assert(num_names == 12u);
    assert(rva_to_off(pe, sz, pe_off, names_rva, &names_off) == 1);

    for (r = 0u; r < 12u; ++r) {
        int found = 0;
        for (i = 0u; i < num_names; ++i) {
            uint32_t str_rva = rd_le32(pe + names_off + i * 4u);
            uint32_t str_off = 0u;
            if (rva_to_off(pe, sz, pe_off, str_rva, &str_off) == 1) {
                const char *ename = (const char *)(pe + str_off);
                if (strcmp(ename, req_exports[r]) == 0) {
                    found = 1;
                    break;
                }
            }
        }
        assert(found == 1);
    }

    if (imp_rva != 0u) {
        uint32_t imp_off = 0u;
        assert(rva_to_off(pe, sz, pe_off, imp_rva, &imp_off) == 1);
        for (i = 0u; i < 64u; ++i) {
            uint32_t desc = imp_off + i * 20u;
            uint32_t name_rva;
            uint32_t name_off = 0u;
            const char *dll;

            assert((size_t)desc + 20u <= sz);
            name_rva = rd_le32(pe + desc + 12u);
            if (name_rva == 0u) {
                break;
            }
            assert(rva_to_off(pe, sz, pe_off, name_rva, &name_off) == 1);
            dll = (const char *)(pe + name_off);
            assert(!ascii_eq_ci(dll, "wined3d.dll"));
            assert(!ascii_eq_ci(dll, "d3d8.dll"));
            assert(!ascii_eq_ci(dll, "d3d9.dll"));
            assert(!ascii_eq_ci(dll, "opengl32.dll"));
            assert(!ascii_eq_ci(dll, "advapi32.dll"));
            assert(strstr(dll, "libgcc") == NULL);
            assert(ascii_eq_ci(dll, "KERNEL32.dll") ||
                   ascii_eq_ci(dll, "GDI32.dll") ||
                   ascii_eq_ci(dll, "msvcrt.dll"));
        }
    }

    free(pe);
    printf("[PASS] test_nvgl9x_dll_pe_exports_and_imports\n");
}

int main(void)
{
    test_gl_extension_string_limiter_truncates_on_token_boundary_under_4096();
    test_max_gl_version_clamping_and_s3tc_config();
    test_winsys_bo_and_pushbuf_routing_ga102_and_ad10x();
    test_drv_swap_buffers_emits_c7b5_and_wgl_swap_interval();
    test_nvgl9x_dll_pe_exports_and_imports();
    printf("[OK] All Task 15 OpenGL ICD tests passed.\n");
    return 0;
}
