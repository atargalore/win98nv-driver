/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <ctype.h>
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
#include "dd32_shared.h"
#include "sm8x_ir.h"

#ifndef NV9X_NVDD32_DLL
#define NV9X_NVDD32_DLL "dist/nv9x/NVDD32.DLL"
#endif

#define IMAGE_SCN_MEM_SHARED 0x10000000u

/* ------------------------------------------------------------------ */
/* Helpers: mock VxD transport + pushbuffer parser + PE32 inspector   */
/* ------------------------------------------------------------------ */

typedef struct d3d_mock_transport {
    nv9x_device_t *dev;
    uintptr_t      next_handle;
    uint32_t       wait_fence_count;
    uint64_t       waited_fences[32];
    uint32_t       chan_submit_count;
    uint32_t       last_submit_dwords;
    uint32_t       last_submit_pb[NV9X_D3D_PB_CAP_DWORDS];
    uint32_t       all_pb_dwords;
    uint32_t       all_pb[NV9X_D3D_PB_CAP_DWORDS * 2u];
    struct {
        uintptr_t handle;
        uint32_t  pid;
        uint8_t   open;
    } slots[64];
} d3d_mock_transport_t;

typedef struct parsed_method {
    uint32_t subc;
    uint32_t method;
    uint32_t value;
} parsed_method_t;

static uintptr_t mock_open(void *user_ctx, uint32_t pid)
{
    d3d_mock_transport_t *t = (d3d_mock_transport_t *)user_ctx;
    uintptr_t h = t->next_handle++;
    uint32_t i;

    for (i = 0u; i < 64u; ++i) {
        if (t->slots[i].open == 0u && t->slots[i].handle == 0u) {
            t->slots[i].handle = h;
            t->slots[i].pid = pid;
            t->slots[i].open = 1u;
            return h;
        }
    }
    assert(0 && "mock slot table exhausted");
    return 0u;
}

static void mock_close(void *user_ctx, uint32_t pid, uintptr_t handle)
{
    d3d_mock_transport_t *t = (d3d_mock_transport_t *)user_ctx;
    uint32_t i;

    for (i = 0u; i < 64u; ++i) {
        if (t->slots[i].handle == handle && t->slots[i].pid == pid) {
            t->slots[i].open = 0u;
            return;
        }
    }
    assert(0 && "closing unknown handle");
}

static int mock_ioctl(void *user_ctx, uint32_t pid, uintptr_t handle,
                      uint32_t code,
                      const void *in_buf, uint32_t in_len,
                      void *out_buf, uint32_t out_len,
                      uint32_t *bytes_ret)
{
    d3d_mock_transport_t *t = (d3d_mock_transport_t *)user_ctx;
    (void)handle;

    if (code == NV9X_IOCTL_CHAN_WAIT_FENCE && in_buf != NULL &&
        in_len >= (uint32_t)sizeof(nv9x_fence_req_t)) {
        nv9x_fence_req_t req;
        memcpy(&req, in_buf, sizeof(req));
        if (t->wait_fence_count < 32u) {
            t->waited_fences[t->wait_fence_count] = req.fence;
        }
        t->wait_fence_count += 1u;
    } else if (code == NV9X_IOCTL_CHAN_SUBMIT && in_buf != NULL &&
               in_len >= (uint32_t)sizeof(nv9x_chan_submit_req_t)) {
        nv9x_chan_submit_req_t req;
        memcpy(&req, in_buf, sizeof(req));
        t->chan_submit_count += 1u;
        if (req.cmd_user_ptr != 0ULL && req.num_dwords > 0u) {
            uint32_t n = req.num_dwords;
            if (n > NV9X_D3D_PB_CAP_DWORDS) {
                n = NV9X_D3D_PB_CAP_DWORDS;
            }
            memcpy(t->last_submit_pb,
                   (const void *)(uintptr_t)req.cmd_user_ptr,
                   (size_t)n * sizeof(uint32_t));
            t->last_submit_dwords = n;
            if (t->all_pb_dwords + n <= (NV9X_D3D_PB_CAP_DWORDS * 2u)) {
                memcpy(t->all_pb + t->all_pb_dwords,
                       (const void *)(uintptr_t)req.cmd_user_ptr,
                       (size_t)n * sizeof(uint32_t));
                t->all_pb_dwords += n;
            }
        }
    }

    return nv9x_vxd_ioctl(t->dev, pid, code, in_buf, in_len,
                          out_buf, out_len, bytes_ret);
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

static uint8_t *g_test_fw_buf = NULL;
static nv9x_mock_hw_t *g_test_hw_ptr = NULL;

static void setup_mock_gpu(nv9x_mock_hw_t *hw, nv9x_device_t *dev,
                           d3d_mock_transport_t *tr,
                           uint16_t pci_dev_id,
                           nv9x_dd_ctx_t *dd_ctx, uint32_t pid)
{
    nv9x_dd32_vxd_transport_t vxd_tr;
    size_t fw_sz = 0u;
    const nv9x_gpu_desc_t *desc = nv9x_lookup_pci_id(NV9X_PCI_VENDOR_NVIDIA, pci_dev_id);

    (void)hw;
    assert(desc != NULL);
    g_test_hw_ptr = (nv9x_mock_hw_t *)calloc(1u, sizeof(*g_test_hw_ptr));
    assert(g_test_hw_ptr != NULL);
    g_test_fw_buf = build_synthetic_gsp_fw(&fw_sz);
    memset(dev, 0, sizeof(*dev));
    memset(tr, 0, sizeof(*tr));
    memset(dd_ctx, 0, sizeof(*dd_ctx));

    nv9x_mock_hw_init(g_test_hw_ptr, pci_dev_id, 0xFC000000ULL, 0xE0000000ULL,
                      0x10000000ULL, 24ULL * 1024ULL * 1024ULL * 1024ULL);
    g_test_hw_ptr->clock_ms = 1000ULL;
    g_test_hw_ptr->clock_step_ms = 1ULL;
    g_test_hw_ptr->disp_vtotal = 813u;
    g_test_hw_ptr->disp_scanline = 100u;
    nv9x_mock_hw_install_vbios_fwsec(g_test_hw_ptr, 0x100u);
    assert(nv9x_mock_hw_register_file(g_test_hw_ptr, NV9X_GSP_DEFAULT_FW_PATH,
                                      g_test_fw_buf, (uint64_t)fw_sz) == 0);
    nv9x_vxd_init_device(dev, &g_test_hw_ptr->ops);
    assert(nv9x_vxd_init_to_stage(dev, NV9X_STAGE_FULL) == 0);
    assert(dev->gsp_ready == 1u);

    tr->dev = dev;
    tr->next_handle = 100u;

    memset(&vxd_tr, 0, sizeof(vxd_tr));
    vxd_tr.user_ctx = tr;
    vxd_tr.open_fn = mock_open;
    vxd_tr.close_fn = mock_close;
    vxd_tr.ioctl_fn = mock_ioctl;

    nv9x_dd32_reset_handle_table();
    nv9x_dd32_set_vxd_transport(&vxd_tr);

    assert(nv9x_ddraw_init(dd_ctx, pid) == 0);
    assert(dd_ctx->cls_3d == desc->cls_3d);
}

static void teardown_mock_gpu(nv9x_mock_hw_t *hw, nv9x_device_t *dev,
                              nv9x_dd_ctx_t *dd_ctx)
{
    (void)hw;
    nv9x_ddraw_shutdown(dd_ctx);
    nv9x_dd32_reset_handle_table();
    nv9x_dd32_set_vxd_transport(NULL);
    assert(nv9x_vxd_system_exit(dev) == 0);
    nv9x_gsp_destroy(dev);
    nv9x_mm_destroy(dev);
    free(g_test_fw_buf);
    g_test_fw_buf = NULL;
    free(g_test_hw_ptr);
    g_test_hw_ptr = NULL;
}

static uint32_t parse_pb(const uint32_t *words, uint32_t num_dwords,
                         parsed_method_t *out, uint32_t cap)
{
    uint32_t pos = 0u;
    uint32_t emitted = 0u;

    while (pos < num_dwords) {
        uint32_t hdr = words[pos++];
        uint32_t op = (hdr >> 29) & 0x7u;
        uint32_t cnt = (hdr >> 16) & 0x1FFFu;
        uint32_t subc = (hdr >> 13) & 0x7u;
        uint32_t meth = (hdr & 0x1FFFu) << 2;
        uint32_t i;

        if (op == NV9X_PB_OP_INLINE) {
            continue;
        }
        assert(op == NV9X_PB_OP_INC_METHOD ||
               op == NV9X_PB_OP_NON_INC ||
               op == NV9X_PB_OP_ONE_INC);
        assert(cnt <= (num_dwords - pos));

        for (i = 0u; i < cnt; ++i) {
            uint32_t cur_meth = meth;
            if (op == NV9X_PB_OP_INC_METHOD) {
                cur_meth = meth + (i * 4u);
            } else if (op == NV9X_PB_OP_ONE_INC && i > 0u) {
                cur_meth = meth + 4u;
            }
            if (emitted < cap) {
                out[emitted].subc = subc;
                out[emitted].method = cur_meth;
                out[emitted].value = words[pos + i];
            }
            emitted += 1u;
        }
        pos += cnt;
    }
    return emitted;
}

static int pb_has_method_val(const parsed_method_t *pm, uint32_t count,
                             uint32_t subc, uint32_t method, uint32_t val)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        if (pm[i].subc == subc && pm[i].method == method && pm[i].value == val) {
            return 1;
        }
    }
    return 0;
}

static int pb_has_method(const parsed_method_t *pm, uint32_t count,
                         uint32_t subc, uint32_t method, uint32_t *out_val)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        if (pm[i].subc == subc && pm[i].method == method) {
            if (out_val != NULL) {
                *out_val = pm[i].value;
            }
            return 1;
        }
    }
    return 0;
}

static void assert_no_0xc8b5(const uint32_t *words, uint32_t count)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        assert(words[i] != 0xC8B5u);
    }
}

typedef struct cmd_builder {
    uint8_t  buf[4096];
    uint32_t len;
} cmd_builder_t;

static void cb_append(cmd_builder_t *cb, const void *data, uint32_t sz)
{
    assert(cb->len + sz <= (uint32_t)sizeof(cb->buf));
    memcpy(cb->buf + cb->len, data, sz);
    cb->len += sz;
}

static void cb_cmd(cmd_builder_t *cb, uint8_t op, uint16_t count)
{
    nv9x_dp2_cmd_t c;
    c.bCommand = op;
    c.bReserved = 0u;
    c.wCount = count;
    cb_append(cb, &c, (uint32_t)sizeof(c));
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

static uint32_t compute_pe_checksum(const uint8_t *buf, size_t size, size_t chk_off)
{
    uint32_t sum = 0u;
    size_t i;

    for (i = 0u; i < size; i += 2u) {
        uint8_t b0 = (i >= chk_off && i < chk_off + 4u) ? 0u : buf[i];
        uint8_t b1 = 0u;
        uint32_t word;

        if (i + 1u < size) {
            b1 = (i + 1u >= chk_off && i + 1u < chk_off + 4u) ? 0u : buf[i + 1u];
        }
        word = (uint32_t)b0 | ((uint32_t)b1 << 8);
        sum += word;
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    sum = (sum & 0xFFFFu) + (sum >> 16);
    return sum + (uint32_t)size;
}

static int contains_ci(const uint8_t *hay, size_t hay_len, const char *needle)
{
    size_t nlen = strlen(needle);
    size_t i, j;

    if (nlen == 0u || hay_len < nlen) {
        return 0;
    }
    for (i = 0u; i <= hay_len - nlen; ++i) {
        for (j = 0u; j < nlen; ++j) {
            if (tolower((unsigned char)hay[i + j]) !=
                tolower((unsigned char)needle[j])) {
                break;
            }
        }
        if (j == nlen) {
            return 1;
        }
    }
    return 0;
}

static uint32_t rva_to_off(const uint8_t *buf, size_t size,
                           size_t sec_off, uint16_t num_secs, uint32_t rva)
{
    uint16_t i;
    for (i = 0u; i < num_secs; ++i) {
        const uint8_t *s = buf + sec_off + ((size_t)i * 40u);
        uint32_t vsize = rd_le32(s + 8u);
        uint32_t va = rd_le32(s + 12u);
        uint32_t rsize = rd_le32(s + 16u);
        uint32_t rptr = rd_le32(s + 20u);
        uint32_t span = (vsize > rsize) ? vsize : rsize;

        if (rva >= va && rva < va + span) {
            uint32_t off = rptr + (rva - va);
            assert((size_t)off < size);
            return off;
        }
    }
    assert(0 && "RVA not mapped to any PE section");
    return 0u;
}

/* ------------------------------------------------------------------ */
/* Test 1: nv9x_d3d_fill_caps (HW T&L enabled vs disabled)            */
/* ------------------------------------------------------------------ */

static void test_d3d_caps_hw_tnl_and_disabled(void)
{
    nv9x_dd_ctx_t ctx;
    nv9x_d3d_caps_t caps;
    uint32_t required;

    memset(&ctx, 0, sizeof(ctx));
    nv9x_config_init_defaults(&ctx.cfg);
    assert(ctx.cfg.enable_hw_tnl == 1u);

    nv9x_d3d_fill_caps(&ctx, &caps);
    required = NV9X_D3DDEVCAPS_HWTRANSFORMANDLIGHT |
               NV9X_D3DDEVCAPS_DRAWPRIMITIVES2EX |
               NV9X_D3DDEVCAPS_HWVERTEXBUFFER |
               NV9X_D3DDEVCAPS_HWINDEXBUFFER |
               NV9X_D3DDEVCAPS_PUREDEVICE;
    assert((caps.dwDevCaps & required) == required);
    assert(caps.dwMaxActiveLights == 8u);
    assert(caps.wMaxUserClipPlanes == 6u);
    assert(caps.wMaxVertexBlendMatrices == 4u);
    assert(caps.dwMaxVertexBlendMatrixIndex == 255u);
    assert(caps.dwMaxStreams == 16u);
    assert(caps.dwVertexShaderVersion == 0xFFFE0101u);
    assert(caps.dwPixelShaderVersion == 0xFFFF0104u);
    assert(caps.dwMaxVertexShaderConst == 96u);
    assert(caps.dvGuardBandLeft == -1e8f);
    assert(caps.dvGuardBandTop == -1e8f);
    assert(caps.dvGuardBandRight == 1e8f);
    assert(caps.dvGuardBandBottom == 1e8f);

    ctx.cfg.enable_hw_tnl = 0u;
    nv9x_d3d_fill_caps(&ctx, &caps);
    assert((caps.dwDevCaps & NV9X_D3DDEVCAPS_HWTRANSFORMANDLIGHT) == 0u);
    assert((caps.dwDevCaps & NV9X_D3DDEVCAPS_PUREDEVICE) == 0u);
    assert(caps.dwVertexShaderVersion == 0u);
    assert((caps.dwDevCaps & NV9X_D3DDEVCAPS_DRAWPRIMITIVES2EX) != 0u);
    assert((caps.dwDevCaps & NV9X_D3DDEVCAPS_HWVERTEXBUFFER) != 0u);
    assert((caps.dwDevCaps & NV9X_D3DDEVCAPS_HWINDEXBUFFER) != 0u);
    assert(caps.dwPixelShaderVersion == 0xFFFF0104u);
    assert(caps.dwMaxStreams == 16u);

    printf("[PASS] test_d3d_caps_hw_tnl_and_disabled\n");
}

/* ------------------------------------------------------------------ */
/* Test 2: Full DP2 pipeline + TIC/TSC overrides on GA102 & AD10x     */
/* ------------------------------------------------------------------ */

static void run_dp2_pipeline_for_gpu(uint16_t pci_dev_id, uint32_t expected_cls_3d)
{
    nv9x_mock_hw_t hw;
    nv9x_device_t dev;
    d3d_mock_transport_t tr;
    nv9x_dd_ctx_t dd;
    nv9x_d3d_ctx_t *d3d = NULL;
    nv9x_dd_surface_desc_t sdesc;
    nv9x_dd_surface_t *rt1 = NULL, *rt2 = NULL, *zb = NULL, *tex = NULL, *tex2 = NULL;
    cmd_builder_t cb;
    parsed_method_t pm[2048];
    uint32_t pm_count;
    uint32_t dd_rc = 0u;
    uint32_t passes = 0u;
    uint32_t val = 0u;
    uint8_t dummy_verts[16 * 36];

    setup_mock_gpu(&hw, &dev, &tr, pci_dev_id, &dd, 0x2001u);

    /* Config overrides for ForcedAnisotropy & LodBiasQuarterSteps. */
    dd.cfg.d3d_anisotropy = 16u;
    dd.cfg.d3d_lod_bias_quarter_steps = -4; /* -1.0 LOD => -256 in 5.8 */

    memset(&sdesc, 0, sizeof(sdesc));
    sdesc.width = 640u;
    sdesc.height = 480u;
    sdesc.bpp = 32u;
    sdesc.caps = NV9X_DDSCAPS_3DDEVICE | NV9X_DDSCAPS_VIDEOMEMORY;
    assert(nv9x_dd_create_surface(&dd, &sdesc, &rt1, &dd_rc) == NV9X_DD_OK);
    assert(nv9x_dd_create_surface(&dd, &sdesc, &rt2, &dd_rc) == NV9X_DD_OK);

    sdesc.bpp = 32u;
    sdesc.caps = NV9X_DDSCAPS_ZBUFFER | NV9X_DDSCAPS_VIDEOMEMORY;
    assert(nv9x_dd_create_surface(&dd, &sdesc, &zb, &dd_rc) == NV9X_DD_OK);

    sdesc.width = 256u;
    sdesc.height = 256u;
    sdesc.bpp = 32u;
    sdesc.caps = NV9X_DDSCAPS_TEXTURE | NV9X_DDSCAPS_VIDEOMEMORY;
    assert(nv9x_dd_create_surface(&dd, &sdesc, &tex, &dd_rc) == NV9X_DD_OK);
    assert(nv9x_dd_create_surface(&dd, &sdesc, &tex2, &dd_rc) == NV9X_DD_OK);

    assert(nv9x_d3d_context_create(&dd, rt1, zb, 0u, &d3d) == NV9X_DD_OK);
    assert(d3d != NULL);
    assert(d3d->cls_3d == expected_cls_3d);
    assert(d3d->tic_pool != NULL && d3d->tsc_pool != NULL);
    assert(dd.tic_pool == d3d->tic_pool && dd.tsc_pool == d3d->tsc_pool);

    /* Minimal valid DX8 vs.1.1 bytecode (m4x4 oPos, v0, c0; mov oD0, v1; end). */
    static const uint32_t vs_code[] = {
        0xFFFE0101u,
        0x00000014u, 0xC00F0000u, 0x90E40000u, 0xA0E40000u, /* m4x4 oPos, v0, c0 */
        0x00000001u, 0xD00F0000u, 0x90E40001u,              /* mov oD0, v1 */
        0x0000FFFFu
    };
    /* Minimal valid DX8 ps.1.1 bytecode (tex t0; mul r0, t0, v0; end). */
    static const uint32_t ps_code[] = {
        0xFFFF0101u,
        0x00000042u, 0xB00F0000u,                           /* tex t0 */
        0x00000005u, 0x800F0000u, 0xB0E40000u, 0x90E40000u, /* mul r0, t0, v0 */
        0x0000FFFFu
    };
    static const uint32_t vs_decl[] = {
        0x20000000u, 0x40020000u, 0x40020003u, 0xFFFFFFFFu
    };

    memset(&cb, 0, sizeof(cb));

    /* VIEWPORTINFO */
    {
        nv9x_dp2_viewportinfo_t vp = { 0u, 0u, 640u, 480u };
        cb_cmd(&cb, NV9X_DDP2OP_VIEWPORTINFO, 1u);
        cb_append(&cb, &vp, (uint32_t)sizeof(vp));
    }
    /* ZRANGE */
    {
        nv9x_dp2_zrange_t zr = { 0.0f, 1.0f };
        cb_cmd(&cb, NV9X_DDP2OP_ZRANGE, 1u);
        cb_append(&cb, &zr, (uint32_t)sizeof(zr));
    }
    /* SETTRANSFORM (WORLD, VIEW, PROJECTION) */
    {
        nv9x_dp2_settransform_t xf[3];
        memset(xf, 0, sizeof(xf));
        xf[0].xfrmType = NV9X_D3DTS_WORLD;
        xf[1].xfrmType = NV9X_D3DTS_VIEW;
        xf[2].xfrmType = NV9X_D3DTS_PROJECTION;
        for (int k = 0; k < 3; ++k) {
            xf[k].matrix.m[0][0] = 1.0f;
            xf[k].matrix.m[1][1] = 1.0f;
            xf[k].matrix.m[2][2] = 1.0f;
            xf[k].matrix.m[3][3] = 1.0f;
        }
        cb_cmd(&cb, NV9X_DDP2OP_SETTRANSFORM, 3u);
        cb_append(&cb, xf, (uint32_t)sizeof(xf));
    }
    /* CREATELIGHT */
    {
        nv9x_dp2_createlight_t cl = { 0u };
        cb_cmd(&cb, NV9X_DDP2OP_CREATELIGHT, 1u);
        cb_append(&cb, &cl, (uint32_t)sizeof(cl));
    }
    /* SETLIGHT (DATA + ENABLE) */
    {
        nv9x_dp2_setlight_t sl;
        nv9x_d3d_light7_t ld;
        memset(&ld, 0, sizeof(ld));
        ld.dltType = NV9X_FF_LIGHT_DIRECTIONAL;
        ld.dcvDiffuse.r = 1.0f;
        ld.dcvDiffuse.g = 0.8f;
        ld.dcvDiffuse.b = 0.6f;
        ld.dcvDiffuse.a = 1.0f;
        ld.dvDirection.z = 1.0f;

        sl.dwIndex = 0u;
        sl.dwDataType = NV9X_D3DHAL_SETLIGHT_DATA;
        cb_cmd(&cb, NV9X_DDP2OP_SETLIGHT, 1u);
        cb_append(&cb, &sl, (uint32_t)sizeof(sl));
        cb_append(&cb, &ld, (uint32_t)sizeof(ld));

        sl.dwDataType = NV9X_D3DHAL_SETLIGHT_ENABLE;
        cb_cmd(&cb, NV9X_DDP2OP_SETLIGHT, 1u);
        cb_append(&cb, &sl, (uint32_t)sizeof(sl));
    }
    /* SETMATERIAL */
    {
        nv9x_dp2_setmaterial_t mat;
        memset(&mat, 0, sizeof(mat));
        mat.diffuse.r = 1.0f; mat.diffuse.g = 1.0f; mat.diffuse.b = 1.0f; mat.diffuse.a = 1.0f;
        mat.ambient.r = 0.2f; mat.ambient.g = 0.2f; mat.ambient.b = 0.2f; mat.ambient.a = 1.0f;
        mat.power = 16.0f;
        cb_cmd(&cb, NV9X_DDP2OP_SETMATERIAL, 1u);
        cb_append(&cb, &mat, (uint32_t)sizeof(mat));
    }
    /* SETCLIPPLANE */
    {
        nv9x_dp2_setclipplane_t cp = { 0u, { 0.0f, 1.0f, 0.0f, 0.5f } };
        cb_cmd(&cb, NV9X_DDP2OP_SETCLIPPLANE, 1u);
        cb_append(&cb, &cp, (uint32_t)sizeof(cp));
    }
    /* RENDERSTATE */
    {
        nv9x_dp2_renderstate_t rs[4] = {
            { NV9X_D3DRS_LIGHTING, 1u },
            { NV9X_D3DRS_CLIPPLANEENABLE, 1u },
            { NV9X_D3DRS_ZENABLE, 1u },
            { NV9X_D3DRS_ZWRITEENABLE, 1u }
        };
        cb_cmd(&cb, NV9X_DDP2OP_RENDERSTATE, 4u);
        cb_append(&cb, rs, (uint32_t)sizeof(rs));
    }
    /* TEXTURESTAGESTATE (stage 0 with texture + filtering) */
    {
        nv9x_dp2_tss_t tss[8] = {
            { 0u, NV9X_D3DTSS_TEXTUREMAP, tex->id },
            { 0u, NV9X_D3DTSS_COLOROP, NV9X_FF_TOP_MODULATE },
            { 0u, NV9X_D3DTSS_COLORARG1, NV9X_FF_TA_TEXTURE },
            { 0u, NV9X_D3DTSS_COLORARG2, NV9X_FF_TA_DIFFUSE },
            { 0u, NV9X_D3DTSS_MAGFILTER, NV9X_D3DTEXF_LINEAR },
            { 0u, NV9X_D3DTSS_MINFILTER, NV9X_D3DTEXF_LINEAR },
            { 0u, NV9X_D3DTSS_MIPFILTER, NV9X_D3DTEXF_LINEAR },
            { 0u, NV9X_D3DTSS_MAXANISOTROPY, 2u }
        };
        cb_cmd(&cb, NV9X_DDP2OP_TEXTURESTAGESTATE, 8u);
        cb_append(&cb, tss, (uint32_t)sizeof(tss));
    }
    /* STATESET: BEGIN(1), set CULLMODE=3, END(1), set CULLMODE=1, EXECUTE(1), CAPTURE(1), DELETE(1) */
    {
        nv9x_dp2_stateset_t ss_begin = { NV9X_D3DHAL_STATESETBEGIN, 1u, 0u };
        nv9x_dp2_stateset_t ss_end = { NV9X_D3DHAL_STATESETEND, 1u, 0u };
        nv9x_dp2_stateset_t ss_exec = { NV9X_D3DHAL_STATESETEXECUTE, 1u, 0u };
        nv9x_dp2_stateset_t ss_cap = { NV9X_D3DHAL_STATESETCAPTURE, 1u, 0u };
        nv9x_dp2_stateset_t ss_del = { NV9X_D3DHAL_STATESETDELETE, 1u, 0u };
        nv9x_dp2_renderstate_t rs_cull3 = { NV9X_D3DRS_CULLMODE, 3u };
        nv9x_dp2_renderstate_t rs_cull1 = { NV9X_D3DRS_CULLMODE, 1u };

        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u); cb_append(&cb, &ss_begin, (uint32_t)sizeof(ss_begin));
        cb_cmd(&cb, NV9X_DDP2OP_RENDERSTATE, 1u); cb_append(&cb, &rs_cull3, (uint32_t)sizeof(rs_cull3));
        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u); cb_append(&cb, &ss_end, (uint32_t)sizeof(ss_end));
        cb_cmd(&cb, NV9X_DDP2OP_RENDERSTATE, 1u); cb_append(&cb, &rs_cull1, (uint32_t)sizeof(rs_cull1));
        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u); cb_append(&cb, &ss_exec, (uint32_t)sizeof(ss_exec));
        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u); cb_append(&cb, &ss_cap, (uint32_t)sizeof(ss_cap));
        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u); cb_append(&cb, &ss_del, (uint32_t)sizeof(ss_del));
    }
    /* CREATEVERTEXSHADER + SETVERTEXSHADER + SETVERTEXSHADERCONST */
    {
        nv9x_dp2_create_vs_t cvs = { 0x1001u, (uint32_t)sizeof(vs_decl), (uint32_t)sizeof(vs_code) };
        nv9x_dp2_vs_handle_t svs = { 0x1001u };
        nv9x_dp2_set_shader_const_t svc = { 0u, 4u };
        float mat[16] = {
            1.0f, 0.0f, 0.0f, 0.0f,
            0.0f, 1.0f, 0.0f, 0.0f,
            0.0f, 0.0f, 1.0f, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f
        };
        cb_cmd(&cb, NV9X_DDP2OP_CREATEVERTEXSHADER, 1u);
        cb_append(&cb, &cvs, (uint32_t)sizeof(cvs));
        cb_append(&cb, vs_decl, (uint32_t)sizeof(vs_decl));
        cb_append(&cb, vs_code, (uint32_t)sizeof(vs_code));
        cb_cmd(&cb, NV9X_DDP2OP_SETVERTEXSHADER, 1u);
        cb_append(&cb, &svs, (uint32_t)sizeof(svs));
        cb_cmd(&cb, NV9X_DDP2OP_SETVERTEXSHADERCONST, 1u);
        cb_append(&cb, &svc, (uint32_t)sizeof(svc));
        cb_append(&cb, mat, (uint32_t)sizeof(mat));
    }
    /* CREATEPIXELSHADER + SETPIXELSHADER + SETPIXELSHADERCONST */
    {
        nv9x_dp2_create_ps_t cps = { 0x2001u, (uint32_t)sizeof(ps_code) };
        nv9x_dp2_vs_handle_t sps = { 0x2001u };
        nv9x_dp2_set_shader_const_t spc = { 0u, 1u };
        float pcol[4] = { 1.0f, 0.5f, 0.25f, 1.0f };
        cb_cmd(&cb, NV9X_DDP2OP_CREATEPIXELSHADER, 1u);
        cb_append(&cb, &cps, (uint32_t)sizeof(cps));
        cb_append(&cb, ps_code, (uint32_t)sizeof(ps_code));
        cb_cmd(&cb, NV9X_DDP2OP_SETPIXELSHADER, 1u);
        cb_append(&cb, &sps, (uint32_t)sizeof(sps));
        cb_cmd(&cb, NV9X_DDP2OP_SETPIXELSHADERCONST, 1u);
        cb_append(&cb, &spc, (uint32_t)sizeof(spc));
        cb_append(&cb, pcol, (uint32_t)sizeof(pcol));
    }
    /* SETSTREAMSOURCE + SETINDICES + INDEXEDTRIANGLELIST2 */
    {
        nv9x_dp2_set_stream_source_t sss = { 0u, 0x3001u, 36u };
        nv9x_dp2_set_indices_t si = { 0x4001u, 2u };
        nv9x_dp2_start_vertex_t sv = { 0u };
        nv9x_dp2_idx_tri2_t tris[2] = { { 0u, 1u, 2u }, { 2u, 1u, 3u } };
        cb_cmd(&cb, NV9X_DDP2OP_SETSTREAMSOURCE, 1u);
        cb_append(&cb, &sss, (uint32_t)sizeof(sss));
        cb_cmd(&cb, NV9X_DDP2OP_SETINDICES, 1u);
        cb_append(&cb, &si, (uint32_t)sizeof(si));
        cb_cmd(&cb, NV9X_DDP2OP_INDEXEDTRIANGLELIST2, 2u);
        cb_append(&cb, &sv, (uint32_t)sizeof(sv));
        cb_append(&cb, tris, (uint32_t)sizeof(tris));
    }
    /* TEXBLT (tex -> tex2) */
    {
        nv9x_dp2_texblt_t tb = { tex2->id, tex->id, 0, 0, { 0, 0, 64, 64 }, 0u };
        cb_cmd(&cb, NV9X_DDP2OP_TEXBLT, 1u);
        cb_append(&cb, &tb, (uint32_t)sizeof(tb));
    }
    /* CLEAR */
    {
        nv9x_dp2_clear_t cl = { NV9X_D3DCLEAR_TARGET | NV9X_D3DCLEAR_ZBUFFER, 0xFF112233u, 1.0f, 0u };
        nv9x_dp2_rect_t r = { 0, 0, 640, 480 };
        cb_cmd(&cb, NV9X_DDP2OP_CLEAR, 1u);
        cb_append(&cb, &cl, (uint32_t)sizeof(cl));
        cb_append(&cb, &r, (uint32_t)sizeof(r));
    }
    /* Mixed XYZRHW HUD draw using fixed-function FVF (even handle = FVF). */
    {
        nv9x_dp2_vs_handle_t fvf_hud = {
            NV9X_D3DFVF_XYZRHW | NV9X_D3DFVF_DIFFUSE | (1u << NV9X_D3DFVF_TEXCOUNT_SHIFT)
        };
        nv9x_dp2_vs_handle_t ps_ff = { 0u };
        nv9x_dp2_start_vertex_t sv = { 0u };
        cb_cmd(&cb, NV9X_DDP2OP_SETVERTEXSHADER, 1u);
        cb_append(&cb, &fvf_hud, (uint32_t)sizeof(fvf_hud));
        cb_cmd(&cb, NV9X_DDP2OP_SETPIXELSHADER, 1u);
        cb_append(&cb, &ps_ff, (uint32_t)sizeof(ps_ff));
        cb_cmd(&cb, NV9X_DDP2OP_TRIANGLESTRIP, 2u);
        cb_append(&cb, &sv, (uint32_t)sizeof(sv));
    }
    /* Switch RT to rt2 and back to verify SETRENDERTARGET. */
    {
        nv9x_dp2_setrendertarget_t srt = { rt2->id, zb->id };
        cb_cmd(&cb, NV9X_DDP2OP_SETRENDERTARGET, 1u);
        cb_append(&cb, &srt, (uint32_t)sizeof(srt));
    }

    memset(dummy_verts, 0, sizeof(dummy_verts));
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len,
                                     dummy_verts, (uint32_t)sizeof(dummy_verts),
                                     36u, 0u) == NV9X_DD_OK);

    /* STATESET execute must have restored CULLMODE = 3. */
    assert(d3d->render_states[NV9X_D3DRS_CULLMODE] == 3u);
    assert(d3d->light_created[0] == 1u && d3d->light_enabled[0] == 1u);
    assert(d3d->render_target == rt2);
    assert(d3d->draw_count == 2u);
    assert(d3d->xyzrhw_draw_count == 1u);
    assert(d3d->clear_count == 1u);
    assert(d3d->shader_compiles >= 2u);

    /* Validate emitted pushbuffer contains 0xC797 / 0xC997, TIC/TSC, XYZRHW, and NEVER 0xC8B5. */
    assert(tr.last_submit_dwords > 0u);
    assert(tr.all_pb_dwords > 0u);
    assert_no_0xc8b5(tr.all_pb, tr.all_pb_dwords);
    assert_no_0xc8b5(d3d->last_pb, d3d->last_pb_dwords);

    pm_count = parse_pb(tr.all_pb, tr.all_pb_dwords, pm, 2048u);
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NV9X_METH_SET_OBJECT, expected_cls_3d));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_SET_TIC_POOL_A + 8u, NV9X_TIC_POOL_ENTRIES - 1u));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_SET_TSC_POOL_A + 8u, NV9X_TSC_POOL_ENTRIES - 1u));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_SET_XYZRHW_PASSTHROUGH, 1u));
    assert(pb_has_method(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_INDEX_A, &val));
    assert(pb_has_method(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_SET_VS_PROG_A + 8u, &val) && val > 0u);
    assert(pb_has_method(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_SET_PS_PROG_A + 8u, &val) && val > 0u);
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_SET_CLIP_PLANE_ENABLE, 1u));
    assert(pb_has_method(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_CLEAR_BUFFERS, &val));

    /* Validate TIC & TSC descriptors and ForcedAnisotropy / LodBiasQuarterSteps overrides. */
    assert(d3d->tic_pool->valid_count >= 1u);
    assert(d3d->tsc_pool->valid_count >= 1u);
    {
        uint32_t tic_idx = d3d->last_bound_tic[0];
        uint32_t tsc_idx = d3d->last_bound_tsc[0];
        const nv9x_tic_desc_t *tic = &d3d->tic_pool->entries[tic_idx];
        const nv9x_tsc_desc_t *tsc = &d3d->tsc_pool->entries[tsc_idx];
        uint32_t aniso_enc = (tsc->word[0] & NV9X_TSC0_MAX_ANISO_MASK) >> NV9X_TSC0_MAX_ANISO_SHIFT;
        uint32_t mag_f = (tsc->word[1] >> NV9X_TSC1_MAG_SHIFT) & 0x3u;
        uint32_t min_f = (tsc->word[1] >> NV9X_TSC1_MIN_SHIFT) & 0x3u;
        int32_t bias_raw = (int32_t)((tsc->word[1] & NV9X_TSC1_LOD_BIAS_MASK) >> NV9X_TSC1_LOD_BIAS_SHIFT);
        if ((bias_raw & 0x1000) != 0) {
            bias_raw |= ~0x1FFF;
        }
        assert(tic->word[1] == (uint32_t)(tex->gpu_va & 0xFFFFFFFFu));
        assert((tic->word[4] & 0xFFFFu) == (tex->width - 1u));
        assert((tic->word[5] & 0xFFFFu) == (tex->height - 1u));
        assert(aniso_enc == 4u); /* 16x */
        assert(mag_f == NV9X_TSC_FILTER_ANISO && min_f == NV9X_TSC_FILTER_ANISO);
        assert(bias_raw == -256); /* -4 quarter-steps = -1.0 LOD * 256 */
    }

    /* Validate TSS returns 1 pass for valid config and rejects unknown op. */
    assert(nv9x_d3d_validate_tss(&dd, d3d, &passes) == NV9X_DD_OK);
    assert(passes == 1u);
    d3d->tss_states[0][NV9X_D3DTSS_COLOROP] = 99u;
    assert(nv9x_d3d_validate_tss(&dd, d3d, &passes) == NV9X_DDERR_UNSUPPORTED);
    d3d->tss_states[0][NV9X_D3DTSS_COLOROP] = NV9X_FF_TOP_MODULATE;

    assert(nv9x_d3d_context_destroy(&dd, d3d) == NV9X_DD_OK);
    assert(dd.d3d_ctx == NULL);
    assert(dd.tic_pool == NULL && dd.tsc_pool == NULL);
    teardown_mock_gpu(&hw, &dev, &dd);
}

static void test_dp2_full_pipeline_ga102_and_ad10x(void)
{
    run_dp2_pipeline_for_gpu(0x2204u, NV9X_CLS_3D_AMPERE_B); /* RTX 3090 GA102 */
    run_dp2_pipeline_for_gpu(0x2684u, NV9X_CLS_3D_ADA_A);    /* RTX 4090 AD102 */
    printf("[PASS] test_dp2_full_pipeline_ga102_and_ad10x\n");
}

/* ------------------------------------------------------------------ */
/* Test 3: Legacy DX3 Execute buffer + malformed rejection            */
/* ------------------------------------------------------------------ */

static void test_dx3_execute_buffer(void)
{
    nv9x_mock_hw_t hw;
    nv9x_device_t dev;
    d3d_mock_transport_t tr;
    nv9x_dd_ctx_t dd;
    nv9x_d3d_ctx_t *d3d = NULL;
    nv9x_dd_surface_desc_t sdesc;
    nv9x_dd_surface_t *rt = NULL;
    cmd_builder_t cb;
    parsed_method_t pm[512];
    uint32_t pm_count;
    uint32_t dd_rc = 0u;
    uint8_t verts[256];

    setup_mock_gpu(&hw, &dev, &tr, 0x2204u, &dd, 0x2002u);

    memset(&sdesc, 0, sizeof(sdesc));
    sdesc.width = 320u; sdesc.height = 240u; sdesc.bpp = 32u;
    sdesc.caps = NV9X_DDSCAPS_3DDEVICE | NV9X_DDSCAPS_VIDEOMEMORY;
    assert(nv9x_dd_create_surface(&dd, &sdesc, &rt, &dd_rc) == NV9X_DD_OK);
    assert(nv9x_d3d_context_create(&dd, rt, NULL, 0u, &d3d) == NV9X_DD_OK);

    memset(&cb, 0, sizeof(cb));
    {
        nv9x_d3d_instruction_t inst;
        nv9x_d3d_state_t st = { NV9X_D3DRS_ZENABLE, 1u };
        nv9x_d3d_process_vertices_t pv = { 0u, 0u, 0u, 3u, 0u };
        nv9x_d3d_triangle_t tri = { 0u, 1u, 2u, 0u };
        nv9x_d3d_line_t ln = { 0u, 1u };
        nv9x_d3d_point_t pt = { 1u, 0u };

        inst.bOpcode = NV9X_D3DOP_STATERENDER; inst.bSize = (uint8_t)sizeof(st); inst.wCount = 1u;
        cb_append(&cb, &inst, (uint32_t)sizeof(inst));
        cb_append(&cb, &st, (uint32_t)sizeof(st));

        inst.bOpcode = NV9X_D3DOP_PROCESSVERTICES; inst.bSize = (uint8_t)sizeof(pv); inst.wCount = 1u;
        cb_append(&cb, &inst, (uint32_t)sizeof(inst));
        cb_append(&cb, &pv, (uint32_t)sizeof(pv));

        inst.bOpcode = NV9X_D3DOP_TRIANGLE; inst.bSize = (uint8_t)sizeof(tri); inst.wCount = 1u;
        cb_append(&cb, &inst, (uint32_t)sizeof(inst));
        cb_append(&cb, &tri, (uint32_t)sizeof(tri));

        inst.bOpcode = NV9X_D3DOP_LINE; inst.bSize = (uint8_t)sizeof(ln); inst.wCount = 1u;
        cb_append(&cb, &inst, (uint32_t)sizeof(inst));
        cb_append(&cb, &ln, (uint32_t)sizeof(ln));

        inst.bOpcode = NV9X_D3DOP_POINT; inst.bSize = (uint8_t)sizeof(pt); inst.wCount = 1u;
        cb_append(&cb, &inst, (uint32_t)sizeof(inst));
        cb_append(&cb, &pt, (uint32_t)sizeof(pt));

        inst.bOpcode = NV9X_D3DOP_EXIT; inst.bSize = 0u; inst.wCount = 0u;
        cb_append(&cb, &inst, (uint32_t)sizeof(inst));
    }

    memset(verts, 0, sizeof(verts));
    assert(nv9x_d3d_execute_dx3(&dd, d3d, cb.buf, cb.len, verts, (uint32_t)sizeof(verts)) == NV9X_DD_OK);
    assert(d3d->dx3_execute_count == 1u);
    assert(d3d->draw_count == 3u);
    assert_no_0xc8b5(d3d->last_pb, d3d->last_pb_dwords);

    pm_count = parse_pb(d3d->last_pb, d3d->last_pb_dwords, pm, 512u);
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NV9X_METH_SET_OBJECT, NV9X_CLS_3D_AMPERE_B));
    assert(pb_has_method(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_VERTEX_BEGIN, NULL));
    assert(pb_has_method(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_END, NULL));

    /* Negative: truncated instruction payload and oversized count. */
    {
        nv9x_d3d_instruction_t bad = { NV9X_D3DOP_TRIANGLE, (uint8_t)sizeof(nv9x_d3d_triangle_t), 50u };
        assert(nv9x_d3d_execute_dx3(&dd, d3d, &bad, (uint32_t)sizeof(bad), verts, (uint32_t)sizeof(verts)) == NV9X_DDERR_INVALIDPARAMS);
    }

    assert(nv9x_d3d_context_destroy(&dd, d3d) == NV9X_DD_OK);
    teardown_mock_gpu(&hw, &dev, &dd);
    printf("[PASS] test_dx3_execute_buffer\n");
}

/* ------------------------------------------------------------------ */
/* Test 4: DP2 bounds & integer overflow rejection                    */
/* ------------------------------------------------------------------ */

static void test_dp2_bounds_and_overflow_rejection(void)
{
    nv9x_mock_hw_t hw;
    nv9x_device_t dev;
    d3d_mock_transport_t tr;
    nv9x_dd_ctx_t dd;
    nv9x_d3d_ctx_t *d3d = NULL;
    nv9x_dd_surface_desc_t sdesc;
    nv9x_dd_surface_t *rt = NULL;
    cmd_builder_t cb;
    uint32_t dd_rc = 0u;

    setup_mock_gpu(&hw, &dev, &tr, 0x2204u, &dd, 0x2003u);
    memset(&sdesc, 0, sizeof(sdesc));
    sdesc.width = 64u; sdesc.height = 64u; sdesc.bpp = 32u;
    sdesc.caps = NV9X_DDSCAPS_3DDEVICE | NV9X_DDSCAPS_VIDEOMEMORY;
    assert(nv9x_dd_create_surface(&dd, &sdesc, &rt, &dd_rc) == NV9X_DD_OK);
    assert(nv9x_d3d_context_create(&dd, rt, NULL, 0u, &d3d) == NV9X_DD_OK);

    /* Truncated header (2 bytes). */
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, &cb, 2u, NULL, 0u, 0u, 0u) == NV9X_DDERR_INVALIDPARAMS);

    /* Huge primitive count. */
    memset(&cb, 0, sizeof(cb));
    cb_cmd(&cb, NV9X_DDP2OP_INDEXEDTRIANGLELIST2, 0xFFFFu);
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 0u, 0u) == NV9X_DDERR_INVALIDPARAMS);

    /* Integer-overflow dwCodeSize in CREATEVERTEXSHADER. */
    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_create_vs_t cvs = { 0x1005u, 16u, 0xFFFFFFF0u };
        cb_cmd(&cb, NV9X_DDP2OP_CREATEVERTEXSHADER, 1u);
        cb_append(&cb, &cvs, (uint32_t)sizeof(cvs));
        assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 0u, 0u) == NV9X_DDERR_INVALIDPARAMS);
    }

    /* Out-of-range VS constant register. */
    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_set_shader_const_t svc = { 95u, 4u };
        float data[16];
        memset(data, 0, sizeof(data));
        cb_cmd(&cb, NV9X_DDP2OP_SETVERTEXSHADERCONST, 1u);
        cb_append(&cb, &svc, (uint32_t)sizeof(svc));
        cb_append(&cb, data, (uint32_t)sizeof(data));
        assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 0u, 0u) == NV9X_DDERR_INVALIDPARAMS);
    }

    /* Out-of-range stream index. */
    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_set_stream_source_t sss = { 16u, 1u, 32u };
        cb_cmd(&cb, NV9X_DDP2OP_SETSTREAMSOURCE, 1u);
        cb_append(&cb, &sss, (uint32_t)sizeof(sss));
        assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 0u, 0u) == NV9X_DDERR_INVALIDPARAMS);
    }

    /* Oversized CLEAR rect count. */
    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_clear_t cl = { NV9X_D3DCLEAR_TARGET, 0u, 1.0f, 0u };
        cb_cmd(&cb, NV9X_DDP2OP_CLEAR, 5000u);
        cb_append(&cb, &cl, (uint32_t)sizeof(cl));
        assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 0u, 0u) == NV9X_DDERR_INVALIDPARAMS);
    }

    assert(nv9x_d3d_context_destroy(&dd, d3d) == NV9X_DD_OK);
    teardown_mock_gpu(&hw, &dev, &dd);
    printf("[PASS] test_dp2_bounds_and_overflow_rejection\n");
}

/* ------------------------------------------------------------------ */
/* Test 5: Per-surface selective last_fence wait (A=4 never waits B=9)*/
/* ------------------------------------------------------------------ */

static void test_per_surface_selective_fence_wait(void)
{
    nv9x_mock_hw_t hw;
    nv9x_device_t dev;
    d3d_mock_transport_t tr;
    nv9x_dd_ctx_t dd;
    nv9x_dd_surface_desc_t sdesc;
    nv9x_dd_surface_t *surf_a = NULL, *surf_b = NULL;
    uint32_t dd_rc = 0u;
    void *ptr = NULL;
    uint32_t pitch = 0u;
    uint32_t i;

    setup_mock_gpu(&hw, &dev, &tr, 0x2204u, &dd, 0x2004u);

    memset(&sdesc, 0, sizeof(sdesc));
    sdesc.width = 64u; sdesc.height = 64u; sdesc.bpp = 32u;
    sdesc.caps = NV9X_DDSCAPS_3DDEVICE | NV9X_DDSCAPS_VIDEOMEMORY;
    assert(nv9x_dd_create_surface(&dd, &sdesc, &surf_a, &dd_rc) == NV9X_DD_OK);
    assert(nv9x_dd_create_surface(&dd, &sdesc, &surf_b, &dd_rc) == NV9X_DD_OK);

    /* Explicit selective fences: surface A = 4, surface B = 9. */
    surf_a->last_fence = 4ULL;
    surf_b->last_fence = 9ULL;
    dd.last_fence = 9ULL;

    /* Advance mock channel completed fence past 9 so blocking waits return immediately. */
    assert(dev.gsp != NULL);
    for (i = 0u; i < 16u; ++i) {
        if (dev.gsp->channels[i].in_use != 0u &&
            dev.gsp->channels[i].handle == dd.chan_handle) {
            dev.gsp->channels[i].last_fence = 9ULL;
            dev.gsp->channels[i].completed_fence = 9ULL;
            break;
        }
    }

    tr.wait_fence_count = 0u;
    assert(nv9x_d3d_wait_surface_fence(&dd, surf_a, 1000u, 0u) == NV9X_DD_OK);
    assert(tr.wait_fence_count == 1u);
    assert(tr.waited_fences[0] == 4ULL);

    tr.wait_fence_count = 0u;
    assert(nv9x_dd_lock(&dd, surf_a, NV9X_DDLOCK_READONLY, &ptr, &pitch, &dd_rc) == NV9X_DD_OK);
    assert(tr.wait_fence_count == 1u);
    assert(tr.waited_fences[0] == 4ULL);
    assert(nv9x_dd_unlock(&dd, surf_a, &dd_rc) == NV9X_DD_OK);

    tr.wait_fence_count = 0u;
    assert(nv9x_d3d_wait_surface_fence(&dd, surf_b, 1000u, 0u) == NV9X_DD_OK);
    assert(tr.wait_fence_count == 1u);
    assert(tr.waited_fences[0] == 9ULL);

    teardown_mock_gpu(&hw, &dev, &dd);
    printf("[PASS] test_per_surface_selective_fence_wait\n");
}

/* ------------------------------------------------------------------ */
/* Test 6: Cross-built dist/nv9x/NVDD32.DLL PE32 integrity gate       */
/* ------------------------------------------------------------------ */

static void test_nvdd32_dll_pe_integrity(void)
{
    FILE *fp = fopen(NV9X_NVDD32_DLL, "rb");
    long sz;
    uint8_t *buf;
    size_t size;
    uint32_t e_lfanew, coff_off, opt_off, sec_off, chk_off;
    uint16_t num_secs, opt_size, opt_magic, i;
    uint32_t image_base, stored_chk, calc_chk;
    int saw_text_shared = 0;
    int saw_hal_init = 0;
    int saw_get_drv_info = 0;

    assert(fp != NULL && "dist/nv9x/NVDD32.DLL missing (run make m3 first)");
    assert(fseek(fp, 0, SEEK_END) == 0);
    sz = ftell(fp);
    assert(sz > 256);
    rewind(fp);
    size = (size_t)sz;
    buf = (uint8_t *)malloc(size);
    assert(buf != NULL);
    assert(fread(buf, 1u, size, fp) == size);
    fclose(fp);

    assert(rd_le16(buf) == 0x5A4Du); /* MZ */
    e_lfanew = rd_le32(buf + 0x3Cu);
    assert(e_lfanew + 4u + 20u + 96u <= size);
    assert(rd_le32(buf + e_lfanew) == 0x00004550u); /* PE\0\0 */

    coff_off = e_lfanew + 4u;
    num_secs = rd_le16(buf + coff_off + 2u);
    opt_size = rd_le16(buf + coff_off + 16u);
    opt_off = coff_off + 20u;
    opt_magic = rd_le16(buf + opt_off);
    assert(opt_magic == 0x010Bu); /* PE32 */

    image_base = rd_le32(buf + opt_off + 28u);
    assert(image_base == 0xB0000000u);

    chk_off = opt_off + 64u;
    stored_chk = rd_le32(buf + chk_off);
    calc_chk = compute_pe_checksum(buf, size, chk_off);
    assert(stored_chk != 0u && stored_chk == calc_chk);

    uint16_t dll_chars = rd_le16(buf + opt_off + 70u);
    int saw_nvshrd_shared = 0;
    int saw_data = 0;
    int saw_bss = 0;

    assert((dll_chars & 0x0040u) == 0u); /* DYNAMIC_BASE cleared */

    sec_off = opt_off + (uint32_t)opt_size;
    assert(sec_off + ((uint32_t)num_secs * 40u) <= size);
    for (i = 0u; i < num_secs; ++i) {
        const uint8_t *sec = buf + sec_off + ((uint32_t)i * 40u);
        char name[9];
        uint32_t chars = rd_le32(sec + 36u);
        memcpy(name, sec, 8u);
        name[8] = '\0';
        assert(strncmp(name, ".debug", 6u) != 0);
        if (strcmp(name, ".text") == 0) {
            assert((chars & IMAGE_SCN_MEM_SHARED) != 0u);
            saw_text_shared = 1;
        } else if (strcmp(name, ".nvshrd") == 0) {
            assert((chars & IMAGE_SCN_MEM_SHARED) != 0u);
            saw_nvshrd_shared = 1;
        } else if (strcmp(name, ".data") == 0) {
            assert((chars & IMAGE_SCN_MEM_SHARED) == 0u);
            saw_data = 1;
        } else if (strcmp(name, ".bss") == 0) {
            assert((chars & IMAGE_SCN_MEM_SHARED) == 0u);
            saw_bss = 1;
        }
    }
    assert(saw_text_shared == 1 && saw_nvshrd_shared == 1 &&
           saw_data == 1 && saw_bss == 1);

    /* Parse Export Directory (DataDirectory[0] at opt_off + 96). */
    {
        uint32_t exp_rva = rd_le32(buf + opt_off + 96u);
        uint32_t exp_sz = rd_le32(buf + opt_off + 100u);
        assert(exp_rva != 0u && exp_sz >= 40u);
        uint32_t exp_off = rva_to_off(buf, size, sec_off, num_secs, exp_rva);
        uint32_t num_names = rd_le32(buf + exp_off + 24u);
        uint32_t names_rva = rd_le32(buf + exp_off + 32u);
        uint32_t names_off = rva_to_off(buf, size, sec_off, num_secs, names_rva);
        uint32_t k;
        for (k = 0u; k < num_names; ++k) {
            uint32_t nrva = rd_le32(buf + names_off + (k * 4u));
            uint32_t noff = rva_to_off(buf, size, sec_off, num_secs, nrva);
            const char *ename = (const char *)(buf + noff);
            if (strcmp(ename, "HAL_Init") == 0) {
                saw_hal_init = 1;
            } else if (strcmp(ename, "GetDriverInfo") == 0) {
                saw_get_drv_info = 1;
            }
        }
    }
    assert(saw_hal_init == 1 && saw_get_drv_info == 1);

    /* Parse Import Directory (DataDirectory[1] at opt_off + 104): zero d3d8.dll / libgcc. */
    {
        uint32_t imp_rva = rd_le32(buf + opt_off + 104u);
        uint32_t imp_sz = rd_le32(buf + opt_off + 108u);
        if (imp_rva != 0u && imp_sz >= 20u) {
            uint32_t imp_off = rva_to_off(buf, size, sec_off, num_secs, imp_rva);
            uint32_t idx;
            for (idx = 0u; imp_off + ((idx + 1u) * 20u) <= size; ++idx) {
                const uint8_t *desc = buf + imp_off + (idx * 20u);
                uint32_t name_rva = rd_le32(desc + 12u);
                if (name_rva == 0u) {
                    break;
                }
                uint32_t noff = rva_to_off(buf, size, sec_off, num_secs, name_rva);
                const char *dll = (const char *)(buf + noff);
                assert(!contains_ci((const uint8_t *)dll, strlen(dll), "d3d8"));
                assert(!contains_ci((const uint8_t *)dll, strlen(dll), "wined3d"));
                assert(!contains_ci((const uint8_t *)dll, strlen(dll), "libgcc"));
            }
        }
    }

    /* Zero references to "wined3d" anywhere in binary. */
    assert(!contains_ci(buf, size, "wined3d"));

    free(buf);
    printf("[PASS] test_nvdd32_dll_pe_integrity\n");
}

/* ------------------------------------------------------------------ */
/* Test 7: Fix Round 1 regressions                                    */
/* ------------------------------------------------------------------ */

static uint32_t f32_bits_test(float v)
{
    uint32_t u = 0u;
    memcpy(&u, &v, sizeof(u));
    return u;
}

static int pb_has_cbuf_bank_data(const parsed_method_t *pm, uint32_t count,
                                 uint32_t bank, uint32_t expected_word0)
{
    uint32_t i;
    int active_bank = -1;
    for (i = 0u; i < count; ++i) {
        if (pm[i].subc != NV9X_SUBC_3D) {
            continue;
        }
        if (pm[i].method == NVC797_METH_SET_CBUF_SELECTOR_A) {
            active_bank = (int)pm[i].value;
        } else if (pm[i].method == NVC797_METH_LOAD_CBUF_DATA &&
                   active_bank == (int)bank &&
                   pm[i].value == expected_word0) {
            return 1;
        }
    }
    return 0;
}

static void test_fix_round1_regressions(void)
{
    nv9x_mock_hw_t hw;
    nv9x_device_t dev;
    d3d_mock_transport_t tr;
    nv9x_dd_ctx_t dd;
    nv9x_d3d_ctx_t *d3d = NULL;
    nv9x_dd_surface_desc_t sdesc;
    nv9x_dd_surface_t *rt = NULL, *tex_src = NULL, *tex_dst = NULL;
    cmd_builder_t cb;
    parsed_method_t pm[1024];
    uint32_t pm_count;
    uint32_t dd_rc = 0u;
    uint32_t val = 0u;

    setup_mock_gpu(&hw, &dev, &tr, 0x2204u, &dd, 0x2005u);
    memset(&sdesc, 0, sizeof(sdesc));
    sdesc.width = 128u; sdesc.height = 128u; sdesc.bpp = 32u;
    sdesc.caps = NV9X_DDSCAPS_3DDEVICE | NV9X_DDSCAPS_VIDEOMEMORY;
    assert(nv9x_dd_create_surface(&dd, &sdesc, &rt, &dd_rc) == NV9X_DD_OK);
    sdesc.caps = NV9X_DDSCAPS_TEXTURE | NV9X_DDSCAPS_VIDEOMEMORY;
    assert(nv9x_dd_create_surface(&dd, &sdesc, &tex_src, &dd_rc) == NV9X_DD_OK);
    assert(nv9x_dd_create_surface(&dd, &sdesc, &tex_dst, &dd_rc) == NV9X_DD_OK);
    assert(nv9x_d3d_context_create(&dd, rt, NULL, 0u, &d3d) == NV9X_DD_OK);

    /* 7a. SETINDICES(4) followed by inline 16-bit INDEXEDTRIANGLELIST2 forces stride=2;
     *     subsequent DRAWINDEXEDPRIMITIVE uses IB stride=4 and startIndex * 4 offset. */
    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_set_indices_t si = { 0x4001u, 4u };
        nv9x_dp2_start_vertex_t sv = { 0u };
        nv9x_dp2_idx_tri2_t tri = { 0u, 1u, 2u };
        cb_cmd(&cb, NV9X_DDP2OP_SETINDICES, 1u);
        cb_append(&cb, &si, (uint32_t)sizeof(si));
        cb_cmd(&cb, NV9X_DDP2OP_INDEXEDTRIANGLELIST2, 1u);
        cb_append(&cb, &sv, (uint32_t)sizeof(sv));
        cb_append(&cb, &tri, (uint32_t)sizeof(tri));
    }
    tr.all_pb_dwords = 0u;
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 36u, 0u) == NV9X_DD_OK);
    pm_count = parse_pb(tr.all_pb, tr.all_pb_dwords, pm, 1024u);
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_INDEX_A + 8u, 2u));

    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_draw_indexed_prim_t dip = { 4u /* TRIANGLELIST */, 1u, 0u, 6u, 5u, 2u };
        cb_cmd(&cb, NV9X_DDP2OP_DRAWINDEXEDPRIMITIVE, 1u);
        cb_append(&cb, &dip, (uint32_t)sizeof(dip));
    }
    tr.all_pb_dwords = 0u;
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 36u, 0u) == NV9X_DD_OK);
    pm_count = parse_pb(tr.all_pb, tr.all_pb_dwords, pm, 1024u);
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_INDEX_A + 4u, 0x4001u + 20u));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_INDEX_A + 8u, 4u));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_INDEX_A + 12u, 6u));

    /* 7b. DRAWPRIMITIVE overflow, invalid primType, exact counts, and DRAWPRIMITIVE2 byte offset. */
    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_draw_prim_t dp_ovf = { 4u /* TRIANGLELIST */, 0u, 0x60000000u };
        cb_cmd(&cb, NV9X_DDP2OP_DRAWPRIMITIVE, 1u);
        cb_append(&cb, &dp_ovf, (uint32_t)sizeof(dp_ovf));
    }
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 36u, 0u) == NV9X_DDERR_INVALIDPARAMS);

    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_draw_prim_t dp_bad = { 99u, 0u, 1u };
        cb_cmd(&cb, NV9X_DDP2OP_DRAWPRIMITIVE, 1u);
        cb_append(&cb, &dp_bad, (uint32_t)sizeof(dp_bad));
    }
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 36u, 0u) == NV9X_DDERR_INVALIDPARAMS);

    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_draw_prim_t dp_line = { 2u /* LINELIST */, 0u, 3u };
        nv9x_dp2_draw_prim_t dp_strip = { 5u /* TRIANGLESTRIP */, 0u, 2u };
        nv9x_dp2_draw_prim_t dp_pts = { 1u /* POINTLIST */, 0u, 5u };
        nv9x_dp2_draw_prim_t dp2 = { 4u /* TRIANGLELIST */, 72u /* 2 * 36 */, 1u };
        cb_cmd(&cb, NV9X_DDP2OP_DRAWPRIMITIVE, 3u);
        cb_append(&cb, &dp_line, (uint32_t)sizeof(dp_line));
        cb_append(&cb, &dp_strip, (uint32_t)sizeof(dp_strip));
        cb_append(&cb, &dp_pts, (uint32_t)sizeof(dp_pts));
        cb_cmd(&cb, NV9X_DDP2OP_DRAWPRIMITIVE2, 1u);
        cb_append(&cb, &dp2, (uint32_t)sizeof(dp2));
    }
    tr.all_pb_dwords = 0u;
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 36u, 0u) == NV9X_DD_OK);
    pm_count = parse_pb(tr.all_pb, tr.all_pb_dwords, pm, 1024u);
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_VERTEX_COUNT, 6u));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_VERTEX_COUNT, 4u));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_VERTEX_COUNT, 5u));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_BASE_VERTEX, 2u));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D, NVC797_METH_DRAW_VERTEX_COUNT, 3u));

    /* 7c. STATESETDELETE during recording clears recording_active;
     *     error return clears recording_active;
     *     STATESETEXECUTE re-emits clip plane, VS/PS constants, and stream source. */
    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_stateset_t ss_beg = { NV9X_D3DHAL_STATESETBEGIN, 5u, 0u };
        nv9x_dp2_stateset_t ss_del = { NV9X_D3DHAL_STATESETDELETE, 5u, 0u };
        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u);
        cb_append(&cb, &ss_beg, (uint32_t)sizeof(ss_beg));
        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u);
        cb_append(&cb, &ss_del, (uint32_t)sizeof(ss_del));
    }
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 36u, 0u) == NV9X_DD_OK);
    assert(d3d->recording_active == 0u);
    assert(d3d->recording_handle == 0u);

    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_stateset_t ss_beg = { NV9X_D3DHAL_STATESETBEGIN, 6u, 0u };
        nv9x_dp2_draw_prim_t dp_bad = { 99u, 0u, 1u };
        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u);
        cb_append(&cb, &ss_beg, (uint32_t)sizeof(ss_beg));
        cb_cmd(&cb, NV9X_DDP2OP_DRAWPRIMITIVE, 1u);
        cb_append(&cb, &dp_bad, (uint32_t)sizeof(dp_bad));
    }
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 36u, 0u) == NV9X_DDERR_INVALIDPARAMS);
    assert(d3d->recording_active == 0u);
    assert(d3d->recording_handle == 0u);

    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_stateset_t ss_beg = { NV9X_D3DHAL_STATESETBEGIN, 7u, 0u };
        nv9x_dp2_stateset_t ss_end = { NV9X_D3DHAL_STATESETEND, 7u, 0u };
        nv9x_dp2_setclipplane_t cp_rec = { 1u, { 1.25f, -0.5f, 0.0f, 3.0f } };
        nv9x_dp2_setclipplane_t cp_new = { 1u, { 9.0f, 9.0f, 9.0f, 9.0f } };
        nv9x_dp2_set_shader_const_t vs_sc = { 3u, 1u };
        float vs_rec[4] = { 2.5f, 0.0f, 0.0f, 1.0f };
        float vs_new[4] = { 8.0f, 8.0f, 8.0f, 8.0f };
        nv9x_dp2_set_shader_const_t ps_sc = { 2u, 1u };
        float ps_rec[4] = { 0.75f, 0.25f, 0.5f, 1.0f };
        float ps_new[4] = { 7.0f, 7.0f, 7.0f, 7.0f };
        nv9x_dp2_set_stream_source_t sss_rec = { 0u, 0x3011u, 32u };
        nv9x_dp2_set_stream_source_t sss_new = { 0u, 0x3022u, 64u };

        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u); cb_append(&cb, &ss_beg, (uint32_t)sizeof(ss_beg));
        cb_cmd(&cb, NV9X_DDP2OP_SETCLIPPLANE, 1u); cb_append(&cb, &cp_rec, (uint32_t)sizeof(cp_rec));
        cb_cmd(&cb, NV9X_DDP2OP_SETVERTEXSHADERCONST, 1u); cb_append(&cb, &vs_sc, (uint32_t)sizeof(vs_sc));
        cb_append(&cb, vs_rec, (uint32_t)sizeof(vs_rec));
        cb_cmd(&cb, NV9X_DDP2OP_SETPIXELSHADERCONST, 1u); cb_append(&cb, &ps_sc, (uint32_t)sizeof(ps_sc));
        cb_append(&cb, ps_rec, (uint32_t)sizeof(ps_rec));
        cb_cmd(&cb, NV9X_DDP2OP_SETSTREAMSOURCE, 1u); cb_append(&cb, &sss_rec, (uint32_t)sizeof(sss_rec));
        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u); cb_append(&cb, &ss_end, (uint32_t)sizeof(ss_end));

        cb_cmd(&cb, NV9X_DDP2OP_SETCLIPPLANE, 1u); cb_append(&cb, &cp_new, (uint32_t)sizeof(cp_new));
        cb_cmd(&cb, NV9X_DDP2OP_SETVERTEXSHADERCONST, 1u); cb_append(&cb, &vs_sc, (uint32_t)sizeof(vs_sc));
        cb_append(&cb, vs_new, (uint32_t)sizeof(vs_new));
        cb_cmd(&cb, NV9X_DDP2OP_SETPIXELSHADERCONST, 1u); cb_append(&cb, &ps_sc, (uint32_t)sizeof(ps_sc));
        cb_append(&cb, ps_new, (uint32_t)sizeof(ps_new));
        cb_cmd(&cb, NV9X_DDP2OP_SETSTREAMSOURCE, 1u); cb_append(&cb, &sss_new, (uint32_t)sizeof(sss_new));
    }
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 36u, 0u) == NV9X_DD_OK);

    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_stateset_t ss_exec = { NV9X_D3DHAL_STATESETEXECUTE, 7u, 0u };
        cb_cmd(&cb, NV9X_DDP2OP_STATESET, 1u); cb_append(&cb, &ss_exec, (uint32_t)sizeof(ss_exec));
    }
    tr.all_pb_dwords = 0u;
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 36u, 0u) == NV9X_DD_OK);
    pm_count = parse_pb(tr.all_pb, tr.all_pb_dwords, pm, 1024u);
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D,
                             NVC797_METH_SET_CLIP_PLANE_DATA + 16u, f32_bits_test(1.25f)));
    assert(pb_has_cbuf_bank_data(pm, pm_count, 0u, f32_bits_test(2.5f)));
    assert(pb_has_cbuf_bank_data(pm, pm_count, 2u, f32_bits_test(0.75f)));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D,
                             NVC797_METH_SET_VERTEX_STREAM_A(0u) + 4u, 0x3011u));
    assert(pb_has_method_val(pm, pm_count, NV9X_SUBC_3D,
                             NVC797_METH_SET_VERTEX_STREAM_A(0u) + 8u, 32u));

    /* 7d. TEXBLT with tb.dwFlags = 0x400 (DDBLT_COLORFILL) must NOT trigger COLORFILL. */
    memset(&cb, 0, sizeof(cb));
    {
        nv9x_dp2_texblt_t tb = { tex_dst->id, tex_src->id, 0, 0, { 0, 0, 64, 64 }, NV9X_DDBLT_COLORFILL };
        cb_cmd(&cb, NV9X_DDP2OP_TEXBLT, 1u);
        cb_append(&cb, &tb, (uint32_t)sizeof(tb));
    }
    tr.all_pb_dwords = 0u;
    assert(nv9x_d3d_draw_primitives2(&dd, d3d, cb.buf, cb.len, NULL, 0u, 36u, 0u) == NV9X_DD_OK);
    pm_count = parse_pb(tr.all_pb, tr.all_pb_dwords, pm, 1024u);
    assert(pb_has_method(pm, pm_count, NV9X_SUBC_2D, NV902D_METH_PIXELS_DST_X0, &val));
    assert(!pb_has_method(pm, pm_count, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_X0, NULL));

    /* 7e. nv9x_d3d_get_driver_info with real Win98 DDHAL_GETDRIVERINFODATA layout. */
    {
        static const nv9x_guid_t k_ext_caps = NV9X_GUID_D3DEXTENDEDCAPS_INIT;
        static const nv9x_guid_t k_misc_cb = NV9X_GUID_MISCELLANEOUSCALLBACKS_INIT;
        static const nv9x_guid_t k_unknown = {
            0x12345678u, 0x9ABCu, 0xDEF0u, { 1u, 2u, 3u, 4u, 5u, 6u, 7u, 8u }
        };
        nv9x_ddhal_getdriverinfodata_t di;
        nv9x_d3d_caps_t caps;

        memset(&di, 0, sizeof(di));
        memset(&caps, 0xAA, sizeof(caps));
        di.dwSize = (uint32_t)sizeof(di);
        di.guidInfo = k_ext_caps;
        di.dwExpectedSize = (uint32_t)sizeof(caps);
        di.lpvData = &caps;
        assert(nv9x_d3d_get_driver_info(&dd, &di) == NV9X_DDHAL_DRIVER_HANDLED);
        assert(di.ddRVal == NV9X_DD_OK);
        assert(di.dwActualSize == (uint32_t)sizeof(caps));
        assert((caps.dwDevCaps & NV9X_D3DDEVCAPS_HWTRANSFORMANDLIGHT) != 0u);

        memset(&caps, 0x55, sizeof(caps));
        di.dwExpectedSize = (uint32_t)sizeof(caps) - 1u;
        di.lpvData = &caps;
        di.ddRVal = 0u;
        assert(nv9x_d3d_get_driver_info(&dd, &di) == NV9X_DDHAL_DRIVER_HANDLED);
        assert(di.ddRVal == NV9X_DDERR_INVALIDPARAMS);
        assert(di.dwActualSize == (uint32_t)sizeof(caps));
        assert(((uint8_t *)&caps)[0] == 0x55u);

        di.lpvData = NULL;
        di.dwExpectedSize = (uint32_t)sizeof(caps);
        assert(nv9x_d3d_get_driver_info(&dd, &di) == NV9X_DDHAL_DRIVER_HANDLED);
        assert(di.ddRVal == NV9X_DDERR_INVALIDPARAMS);

        memset(&di, 0, sizeof(di));
        di.dwSize = (uint32_t)sizeof(di);
        di.guidInfo = k_misc_cb;
        assert(nv9x_d3d_get_driver_info(&dd, &di) == NV9X_DDHAL_DRIVER_NOTHANDLED);
        assert(di.ddRVal == NV9X_DDERR_UNSUPPORTED);
        assert(di.dwActualSize == 0u);

        memset(&di, 0, sizeof(di));
        di.dwSize = (uint32_t)sizeof(di);
        di.guidInfo = k_unknown;
        assert(nv9x_d3d_get_driver_info(&dd, &di) == NV9X_DDHAL_DRIVER_NOTHANDLED);
        assert(di.ddRVal == NV9X_DDERR_UNSUPPORTED);
        assert(di.dwActualSize == 0u);

        memset(&di, 0xA5, sizeof(di));
        di.dwSize = 16u;
        assert(nv9x_d3d_get_driver_info(&dd, &di) == NV9X_DDHAL_DRIVER_NOTHANDLED);
        {
            const uint8_t *raw = (const uint8_t *)&di;
            size_t b;
            for (b = 16u; b < sizeof(di); ++b) {
                assert(raw[b] == 0xA5u);
            }
        }
    }

    assert(nv9x_d3d_context_destroy(&dd, d3d) == NV9X_DD_OK);
    teardown_mock_gpu(&hw, &dev, &dd);
    printf("[PASS] test_fix_round1_regressions\n");
}

int main(void)
{
    test_d3d_caps_hw_tnl_and_disabled();
    test_dp2_full_pipeline_ga102_and_ad10x();
    test_dx3_execute_buffer();
    test_dp2_bounds_and_overflow_rejection();
    test_per_surface_selective_fence_wait();
    test_nvdd32_dll_pe_integrity();
    test_fix_round1_regressions();
    printf("[OK] All test_m3_d3d_tnl_dp2 tests passed.\n");
    return 0;
}
