/* SPDX-License-Identifier: MIT */
/*
 * Unit and artifact-verification tests for Task 14:
 * PowerVR Series 1 (PCX1/PCX2) SGL.DLL (142 alphabetical Matrox m3D 4.1.1.5
 * ordinals) and SGLHW.INI.
 */

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"
#include "pvr_internal.h"

#ifndef NV9X_SGL_DLL
#define NV9X_SGL_DLL "dist/nv9x/SGL.DLL"
#endif
#ifndef NV9X_SGLHW_INI
#define NV9X_SGLHW_INI "dist/nv9x/SGLHW.INI"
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

static uint32_t f32_bits(float v)
{
    uint32_t u = 0u;
    memcpy(&u, &v, sizeof(u));
    return u;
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
    assert(sz >= 0);
    assert(fseek(fp, 0, SEEK_SET) == 0);
    buf = (uint8_t *)malloc((size_t)sz + 1u);
    assert(buf != NULL);
    nread = (sz > 0) ? fread(buf, 1u, (size_t)sz, fp) : 0u;
    fclose(fp);
    assert(nread == (size_t)sz);
    buf[sz] = '\0';
    *out_size = (size_t)sz;
    return buf;
}

static void write_text_file(const char *path, const char *content)
{
    FILE *fp = fopen(path, "wb");
    size_t len = strlen(content);
    assert(fp != NULL);
    if (len > 0u) {
        assert(fwrite(content, 1u, len, fp) == len);
    }
    fclose(fp);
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

/*
 * Authentic Matrox m3D 4.1.1.5 SGL.DLL 142-export ordinal table:
 * 140 uncommented public API_FN symbols from MIT PowerVR-Series1 Source/sgl.h
 * + SglSetGlobal (@7, Source/sgl.h) + sgl_register_api (@87, Source/sgl_api.h).
 * Note: sgl_render_time is commented out upstream and sgltri_lightvol does not
 * exist in PowerVR-Series1 or Matrox m3D 4.1.1.5 (light volumes are submitted
 * via sgltri_shadow with ENABLE_LIGHTVOLS and sgl_create_light_volume).
 */
static const char *const k_expected_sgl_exports[142] = {
    "ConvertBMPtoSGL", "FreeAllBMPTextures", "FreeBMPTexture", "FreeSglBinTextures",
    "LoadBMPTexture", "LoadSglBin", "SglSetGlobal", "TexasWriteBMP",
    "sgl_add_face", "sgl_add_plane", "sgl_add_shadow_limit_plane", "sgl_add_simple_plane",
    "sgl_add_vertices", "sgl_attach_list", "sgl_create_ambient_light", "sgl_create_cached_texture",
    "sgl_create_camera", "sgl_create_convex", "sgl_create_detail_levels", "sgl_create_extruded_poly",
    "sgl_create_hidden_convex", "sgl_create_light_volume", "sgl_create_list", "sgl_create_material",
    "sgl_create_mesh", "sgl_create_parallel_light", "sgl_create_point", "sgl_create_point_light",
    "sgl_create_prism", "sgl_create_rectprism", "sgl_create_screen_device", "sgl_create_sphere",
    "sgl_create_texture", "sgl_create_transform", "sgl_create_viewport", "sgl_delete_all_textures",
    "sgl_delete_device", "sgl_delete_face", "sgl_delete_list", "sgl_delete_mesh",
    "sgl_delete_plane", "sgl_delete_texture", "sgl_delete_vertex", "sgl_delete_viewport",
    "sgl_detach_list", "sgl_direct_set_texture", "sgl_dump_list", "sgl_free_pixels",
    "sgl_get_camera", "sgl_get_detail_levels", "sgl_get_device", "sgl_get_errors",
    "sgl_get_face", "sgl_get_free_texture_mem", "sgl_get_free_texture_mem_info", "sgl_get_ini_int",
    "sgl_get_ini_string", "sgl_get_versions", "sgl_get_vertex", "sgl_get_viewport",
    "sgl_get_win_versions", "sgl_instance_substitutions", "sgl_load_cached_texture", "sgl_modify_convex",
    "sgl_modify_list", "sgl_modify_material", "sgl_modify_mesh", "sgl_modify_transform",
    "sgl_new_translucent", "sgl_num_face_vertices", "sgl_num_faces", "sgl_num_vertices",
    "sgl_plane_count", "sgl_position_light", "sgl_position_point", "sgl_preprocess_texture",
    "sgl_pseudo_multishadows", "sgl_qual_collision_detection", "sgl_qual_dither", "sgl_qual_fog",
    "sgl_qual_generate_shadows", "sgl_qual_smooth_shading", "sgl_qual_texture_filter", "sgl_qual_texturing",
    "sgl_query_point", "sgl_rand", "sgl_register_api", "sgl_register_texture_callback",
    "sgl_render", "sgl_revolve_polygon", "sgl_rotate", "sgl_scale",
    "sgl_set_ambient", "sgl_set_ambient_light", "sgl_set_background_colour", "sgl_set_camera",
    "sgl_set_cull_mode", "sgl_set_detail_levels", "sgl_set_diffuse", "sgl_set_face",
    "sgl_set_fog", "sgl_set_glow", "sgl_set_ignore_list", "sgl_set_omap",
    "sgl_set_opacity", "sgl_set_parallel_light", "sgl_set_plane", "sgl_set_point",
    "sgl_set_point_light", "sgl_set_simple_plane", "sgl_set_smap", "sgl_set_specular",
    "sgl_set_texture", "sgl_set_texture_effect", "sgl_set_texture_extended", "sgl_set_texture_map",
    "sgl_set_vertex", "sgl_set_viewport", "sgl_srand", "sgl_subtract_viewport",
    "sgl_switch_light", "sgl_switch_point", "sgl_texture_size", "sgl_to_parent",
    "sgl_translate", "sgl_unload_cached_texture", "sgl_use_address_mode", "sgl_use_ddraw_mode",
    "sgl_use_eor_callback", "sgl_use_instance", "sgl_use_material_instance", "sgltri_isrendercomplete",
    "sgltri_lines", "sgltri_points", "sgltri_quads", "sgltri_render",
    "sgltri_renderstrip", "sgltri_rerender", "sgltri_shadow", "sgltri_sprites",
    "sgltri_startofframe", "sgltri_triangles"
};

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

typedef struct mock_transport {
    uint32_t    submits;
    uint32_t    last_dwords;
    uint32_t    last_chan;
    uint64_t    last_ptr;
    int         fail_rc;
    sgl_uint32 *watch_status;
    sgl_uint32  status_during_ioctl;
} mock_transport_t;

static int mock_ioctl(void *user_ctx, uint32_t code,
                      const void *in_buf, uint32_t in_len,
                      void *out_buf, uint32_t out_len,
                      uint32_t *bytes_ret)
{
    mock_transport_t *t = (mock_transport_t *)user_ctx;
    nv9x_chan_submit_req_t req;

    assert(code == NV9X_IOCTL_CHAN_SUBMIT);
    assert(in_buf != NULL && in_len == (uint32_t)sizeof(req));
    if (t->watch_status != NULL) {
        t->status_during_ioctl = *t->watch_status;
    }
    memcpy(&req, in_buf, sizeof(req));
    t->submits += 1u;
    t->last_dwords = req.num_dwords;
    t->last_chan = req.chan_handle;
    t->last_ptr = req.cmd_user_ptr;
    if (t->fail_rc != 0) {
        return t->fail_rc;
    }
    req.fence_out = (uint64_t)t->submits;
    if (out_buf != NULL && out_len >= (uint32_t)sizeof(req)) {
        memcpy(out_buf, &req, sizeof(req));
        if (bytes_ret != NULL) {
            *bytes_ret = (uint32_t)sizeof(req);
        }
    }
    return 0;
}

static CALLBACK_SURFACE_PARAMS g_ddraw_cb_params;
static int g_ddraw_cb_calls = 0;

static int CALL_CONV mock_ddraw_cb(P_CALLBACK_SURFACE_PARAMS p)
{
    assert(p != NULL);
    *p = g_ddraw_cb_params;
    ++g_ddraw_cb_calls;
    return sgl_no_err;
}

static CALLBACK_ADDRESS_PARAMS g_addr_cb_params;
static int g_addr_cb_calls = 0;
static int g_eor_cb_calls = 0;

static int CALL_CONV mock_addr_cb(P_CALLBACK_ADDRESS_PARAMS p)
{
    assert(p != NULL);
    *p = g_addr_cb_params;
    ++g_addr_cb_calls;
    return sgl_no_err;
}

static int CALL_CONV mock_eor_cb(void)
{
    ++g_eor_cb_calls;
    return 0;
}

static void test_sgl_dll_pe_exports_ordinals_and_imports(void)
{
    size_t sz = 0u;
    uint8_t *pe = load_file(NV9X_SGL_DLL, &sz);
    uint32_t pe_off;
    uint16_t machine;
    uint16_t magic;
    uint32_t exp_rva;
    uint32_t imp_rva;
    uint32_t exp_off = 0u;
    uint32_t base;
    uint32_t num_funcs;
    uint32_t num_names;
    uint32_t names_rva;
    uint32_t ords_rva;
    uint32_t names_off = 0u;
    uint32_t ords_off = 0u;
    const char *prev_name = NULL;
    uint32_t i;

    assert(sz >= 256u);
    assert(pe[0] == 'M' && pe[1] == 'Z');
    pe_off = rd_le32(pe + 0x3Cu);
    assert((size_t)pe_off + 24u + 112u <= sz);
    assert(memcmp(pe + pe_off, "PE\0\0", 4u) == 0);
    machine = rd_le16(pe + pe_off + 4u);
    magic = rd_le16(pe + pe_off + 24u);
    assert(machine == 0x014Cu);
    assert(magic == 0x010Bu);

    exp_rva = rd_le32(pe + pe_off + 24u + 96u);
    imp_rva = rd_le32(pe + pe_off + 24u + 104u);
    assert(exp_rva != 0u);
    assert(rva_to_off(pe, sz, pe_off, exp_rva, &exp_off) == 1);

    base = rd_le32(pe + exp_off + 16u);
    num_funcs = rd_le32(pe + exp_off + 20u);
    num_names = rd_le32(pe + exp_off + 24u);
    names_rva = rd_le32(pe + exp_off + 32u);
    ords_rva = rd_le32(pe + exp_off + 36u);

    assert(base == 1u);
    assert(num_funcs == 142u);
    assert(num_names == 142u);
    assert(rva_to_off(pe, sz, pe_off, names_rva, &names_off) == 1);
    assert(rva_to_off(pe, sz, pe_off, ords_rva, &ords_off) == 1);

    for (i = 0u; i < num_names; ++i) {
        uint32_t str_rva = rd_le32(pe + names_off + i * 4u);
        uint32_t str_off = 0u;
        uint16_t ord_idx = rd_le16(pe + ords_off + i * 2u);
        uint32_t ordinal = base + (uint32_t)ord_idx;
        const char *ename;

        assert(rva_to_off(pe, sz, pe_off, str_rva, &str_off) == 1);
        ename = (const char *)(pe + str_off);
        if (ordinal != i + 1u || strcmp(ename, k_expected_sgl_exports[i]) != 0) {
            fprintf(stderr, "Ordinal mismatch at %u: got @%u %s, expected @%u %s\n",
                    i + 1u, ordinal, ename, i + 1u, k_expected_sgl_exports[i]);
            assert(0);
        }
        if (prev_name != NULL) {
            assert(strcmp(prev_name, ename) < 0);
        }
        prev_name = ename;
    }

    assert(imp_rva != 0u);
    {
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
            assert(ascii_eq_ci(dll, "KERNEL32.dll") ||
                   ascii_eq_ci(dll, "msvcrt.dll"));
        }
    }

    free(pe);
    printf("[PASS] test_sgl_dll_pe_exports_ordinals_and_imports\n");
}

static void test_sglhw_ini_defaults_and_pod2_safety(void)
{
    nv9x_pvr_ctx_t ctx;
    nv9x_config_t cfg;
    char expected_ini[128];
    size_t expected_len;
    size_t file_sz = 0u;
    uint8_t *file_buf;
    sgl_int32 val = 0;
    char str_buf[32];
    const char *missing_path = "/tmp/nv9x_nonexistent_sglhw_12345.ini";
    const char *empty_path = "/tmp/nv9x_empty_sglhw_test.ini";
    const char *zero_path = "/tmp/nv9x_zero_sglhw_test.ini";
    const char *custom_path = "/tmp/nv9x_custom_sglhw_test.ini";

    nv9x_config_init_defaults(&cfg);
    expected_len = nv9x_config_format_sglhw_ini(&cfg, expected_ini, sizeof(expected_ini));
    file_buf = load_file(NV9X_SGLHW_INI, &file_sz);
    assert(file_sz == expected_len);
    assert(memcmp(file_buf, expected_ini, expected_len) == 0);
    assert(strstr((const char *)file_buf, "[Default]\r\nSW_XRegionSize=32\r\nSW_YRegionSize=32\r\n") != NULL);
    free(file_buf);

    assert(nv9x_pvr_ctx_init(&ctx, &cfg, NV9X_SM_ARCH_GA102) == 0);
    nv9x_pvr_set_default_ctx(&ctx);

    /* Missing sglhw.ini -> MUST return 32 (never 0, preventing POD 2.0 divide-by-zero). */
    nv9x_pvr_ctx_set_ini_path(&ctx, missing_path);
    val = -1;
    assert(sgl_get_ini_int(&val, 0, "Default", "SW_XRegionSize") == TRUE);
    assert(val == 32);
    val = -1;
    assert(sgl_get_ini_int(&val, 0, "Default", "SW_YRegionSize") == TRUE);
    assert(val == 32);

    /* Empty sglhw.ini -> MUST still return 32. */
    write_text_file(empty_path, "");
    nv9x_pvr_ctx_set_ini_path(&ctx, empty_path);
    val = 0;
    assert(sgl_get_ini_int(&val, 0, "Default", "SW_XRegionSize") == TRUE);
    assert(val == 32);
    val = 0;
    assert(sgl_get_ini_int(&val, 0, "Default", "SW_YRegionSize") == TRUE);
    assert(val == 32);

    /* Explicit 0 in sglhw.ini -> MUST clamp to 32 (never divide by zero). */
    write_text_file(zero_path, "[Default]\r\nSW_XRegionSize=0\r\nSW_YRegionSize=0\r\n");
    nv9x_pvr_ctx_set_ini_path(&ctx, zero_path);
    val = 0;
    assert(sgl_get_ini_int(&val, 0, "Default", "SW_XRegionSize") == TRUE);
    assert(val == 32);
    val = 0;
    assert(sgl_get_ini_int(&val, 0, "Default", "SW_YRegionSize") == TRUE);
    assert(val == 32);

    /* Valid custom INI (comments, whitespace, CRLF, case-insensitive). */
    write_text_file(custom_path,
                    "; comment\r\n"
                    "[default]\r\n"
                    "  sw_xregionsize = 64  \r\n"
                    "SW_YRegionSize=32\r\n"
                    "AdapterName = PowerVR PCX2\r\n");
    nv9x_pvr_ctx_set_ini_path(&ctx, custom_path);
    val = 0;
    assert(sgl_get_ini_int(&val, 0, "Default", "SW_XRegionSize") == TRUE);
    assert(val == 64);
    assert(sgl_get_ini_int(&val, 0, "Default", "SW_YRegionSize") == TRUE);
    assert(val == 32);
    assert(sgl_get_ini_int(&val, 77, "Default", "UnknownKey") == TRUE);
    assert(val == 77);

    memset(str_buf, 0xAA, sizeof(str_buf));
    assert(sgl_get_ini_string(str_buf, (int)sizeof(str_buf), "Fallback",
                              "Default", "AdapterName") == TRUE);
    assert(strcmp(str_buf, "PowerVR PCX2") == 0);
    assert(sgl_get_ini_string(str_buf, 6, "Fallback",
                              "Default", "AdapterName") == TRUE);
    assert(strcmp(str_buf, "Power") == 0);
    assert(sgl_get_ini_string(str_buf, (int)sizeof(str_buf), "Fallback",
                              "Default", "MissingStr") == TRUE);
    assert(strcmp(str_buf, "Fallback") == 0);
    assert(sgl_get_ini_string(str_buf, 0, "Fallback",
                              "Default", "AdapterName") == FALSE);
    assert(sgl_get_ini_int(NULL, 0, "Default", "SW_XRegionSize") == FALSE);

    remove(empty_path);
    remove(zero_path);
    remove(custom_path);

    nv9x_pvr_ctx_destroy(&ctx);
    nv9x_pvr_set_default_ctx(NULL);
    printf("[PASS] test_sglhw_ini_defaults_and_pod2_safety\n");
}

static void make_tri(SGLVERTEX v[3], int f[1][3], float inv_w)
{
    f[0][0] = 0;
    f[0][1] = 1;
    f[0][2] = 2;
    memset(v, 0, sizeof(SGLVERTEX) * 3u);
    v[0].fX = 10.0f;  v[0].fY = 10.0f;  v[0].fInvW = inv_w; v[0].u32Colour = 0x80FF0000u;
    v[1].fX = 100.0f; v[1].fY = 10.0f;  v[1].fInvW = inv_w; v[1].u32Colour = 0x8000FF00u;
    v[2].fX = 50.0f;  v[2].fY = 100.0f; v[2].fInvW = inv_w; v[2].u32Colour = 0x800000FFu;
    v[0].fUOverW = 0.0f; v[0].fVOverW = 0.0f;
    v[1].fUOverW = 1.0f; v[1].fVOverW = 0.0f;
    v[2].fUOverW = 0.5f; v[2].fVOverW = 1.0f;
}

static void test_pass_ordering_depth_stencil_gouraud_ddraw_and_ce(void)
{
    nv9x_pvr_ctx_t ctx;
    nv9x_config_t cfg;
    mock_transport_t tr;
    SGLCONTEXT sc;
    SGLVERTEX v_sh[3], v_tr_near[3], v_tr_far[3], v_pt[3], v_op[3];
    int f[1][3];
    float bbox[2][2] = { { 0.0f, 0.0f }, { 200.0f, 200.0f } };
    sgl_map_pixel pixels[32 * 32];
    sgl_intermediate_map imap;
    int tex_pt;
    pb_method_entry_t log[1024];
    size_t log_n;
    uint32_t pass_seq[8];
    size_t pass_n = 0u;
    uint32_t val = 0u;
    uint64_t hash_intensity = 0u;
    uint64_t hash_full_rgb = 0u;
    uint8_t fake_ddraw_mem[64 * 4];
    uint8_t fake_addr_mem[64 * 4];
    sgl_uint32 *status_ptr = NULL;
    size_t i;

    memset(&tr, 0, sizeof(tr));
    memset(pixels, 0xFF, sizeof(pixels));
    memset(&imap, 0, sizeof(imap));
    memcpy(imap.id, "IMAP", 4u);
    imap.x_dim = 32;
    imap.y_dim = 32;
    imap.pixels = pixels;

    nv9x_config_init_defaults(&cfg);
    assert(cfg.full_rgb_gouraud == 0u);
    assert(nv9x_pvr_ctx_init(&ctx, &cfg, NV9X_SM_ARCH_GA102) == 0);
    nv9x_pvr_ctx_set_transport(&ctx, mock_ioctl, &tr);
    nv9x_pvr_set_default_ctx(&ctx);

    /* Zero-copy DirectDraw surface bind. */
    memset(&g_ddraw_cb_params, 0, sizeof(g_ddraw_cb_params));
    g_ddraw_cb_params.pDDObject = (void *)(uintptr_t)0x11110000u;
    g_ddraw_cb_params.p3DSurfaceObject = (void *)(uintptr_t)0x22220000u;
    g_ddraw_cb_params.p3DSurfaceMemory = fake_ddraw_mem;
    g_ddraw_cb_params.wBitsPerPixel = 16u;
    g_ddraw_cb_params.dwStride = 1280u;
    g_ddraw_cb_params.wWidth = 640u;
    g_ddraw_cb_params.wHeight = 480u;
    g_ddraw_cb_calls = 0;
    assert(sgl_use_ddraw_mode((void *)(uintptr_t)0x3333u, mock_ddraw_cb) == sgl_no_err);
    assert(g_ddraw_cb_calls == 1);

    /* Create a 16-bit punch-through alpha texture. */
    tex_pt = sgl_create_texture(sgl_map_trans16, sgl_map_32x32,
                                sgl_mipmap_generate_none, FALSE, &imap, NULL);
    assert(tex_pt > 0);
    assert(sgl_get_free_texture_mem() < (4u * 1024u * 1024u));

    /* Submit deliberately OUT OF ORDER: shadow -> trans(near) -> trans(far) -> punch -> opaque. */
    memset(&sc, 0, sizeof(sc));
    sc.eShadowLightVolMode = ENABLE_SHADOWS;
    sc.u.fShadowBrightness = 0.5f;
    sc.u32Flags = SGLTT_SELECTTRANSSORT;
    sc.eTransSortMethod = MINZ_SORT;
    sc.cBackgroundColour[0] = 0.1f;
    sc.cBackgroundColour[1] = 0.2f;
    sc.cBackgroundColour[2] = 0.3f;
    sgltri_startofframe(&sc);

    make_tri(v_sh, f, 0.4f);
    sgltri_shadow(&sc, 1, f, v_sh, bbox);

    make_tri(v_tr_near, f, 0.8f);
    sc.u32Flags = SGLTT_GOURAUD | SGLTT_GLOBALTRANS;
    sc.u32GlobalTrans = 128u;
    sgltri_triangles(&sc, 1, f, v_tr_near);

    make_tri(v_tr_far, f, 0.2f);
    sgltri_triangles(&sc, 1, f, v_tr_far);

    make_tri(v_pt, f, 0.5f);
    sc.u32Flags = SGLTT_GOURAUD | SGLTT_TEXTURE;
    sc.nTextureName = tex_pt;
    sgltri_triangles(&sc, 1, f, v_pt);

    make_tri(v_op, f, 0.9f);
    sc.u32Flags = SGLTT_GOURAUD;
    sc.nTextureName = SGL_NULL_TEXTURE;
    sgltri_triangles(&sc, 1, f, v_op);

    sgltri_render(&sc);

    assert(tr.submits == 1u);
    assert(ctx.ddraw_zero_copy_bound == 1u);
    assert(ctx.last_full_rgb_gouraud == 0u);
    hash_intensity = ctx.last_shader_hash;
    assert(hash_intensity != 0u);

    log_n = decode_pb(ctx.pb_buf, ctx.pb.count_dwords, log, 1024u);
    assert(log_n > 0u);

    /* D32FS8 depth format with 0..1 fInvW reversed-Z. */
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_SET_OBJECT, &val));
    assert(val == NV9X_CLS_3D_AMPERE_B);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_FORMAT, &val));
    assert(val == NV9X_PVR_DEPTH_FMT_D32FS8);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_FUNC, &val));
    assert(val == NV9X_PVR_CMP_GEQUAL);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_CLEAR_VAL, &val));
    assert(val == f32_bits(0.0f));
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_RANGE_MIN, &val));
    assert(val == f32_bits(0.0f));
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_DEPTH_RANGE_MAX, &val));
    assert(val == f32_bits(1.0f));

    /* Zero-copy DDraw surface bound with exact stride and address. */
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_RT_BIND_ZERO_COPY, &val));
    assert(val == (uint32_t)(uintptr_t)fake_ddraw_mem);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_RT_STRIDE, &val));
    assert(val == 1280u);

    /* Hardware two-sided stencil ops emitted for sgltri_shadow. */
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_TWOSIDED, &val));
    assert(val == 1u);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_FRONT_ZFAIL, &val));
    assert(val == NV9X_PVR_STENCIL_INCR_WRAP);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_BACK_ZFAIL, &val));
    assert(val == NV9X_PVR_STENCIL_DECR_WRAP);

    /* Verify strict pass ordering: opaque(0) -> punch(1) -> trans_far(2) -> trans_near(2) -> shadow(3). */
    for (i = 0u; i < log_n; ++i) {
        if (log[i].subc == NV9X_SUBC_3D && log[i].method == NV9X_PVR_METH_PASS_BEGIN) {
            assert(pass_n < 8u);
            pass_seq[pass_n++] = log[i].value;
        }
    }
    assert(pass_n == 5u);
    assert(pass_seq[0] == NV9X_PVR_PASS_ORDER_OPAQUE);
    assert(pass_seq[1] == NV9X_PVR_PASS_ORDER_PUNCHTHROUGH);
    assert(pass_seq[2] == NV9X_PVR_PASS_ORDER_TRANSLUCENT);
    assert(pass_seq[3] == NV9X_PVR_PASS_ORDER_TRANSLUCENT);
    assert(pass_seq[4] == NV9X_PVR_PASS_ORDER_SHADOW_VOL);

    /* Confirm MINZ_SORT placed far translucent (invW=0.2) BEFORE near (invW=0.8). */
    assert(ctx.last_pass_invw_order[2] == 0.2f);
    assert(ctx.last_pass_invw_order[3] == 0.8f);

    /* Test FullRGBGouraud=1 produces a distinct shader hash. */
    assert(nv9x_config_set_kv(&ctx.cfg, "PowerVR", "FullRGBGouraud", 1u) == 0);
    sc.eShadowLightVolMode = ENABLE_LIGHTVOLS;
    sc.u.u32LightVolColour = 0x004080FFu;
    sc.u32Flags = 0u;
    sgltri_startofframe(&sc);
    sgltri_triangles(&sc, 1, f, v_op);
    sgltri_shadow(&sc, 1, f, v_sh, bbox);
    sgltri_render(&sc);
    assert(ctx.last_full_rgb_gouraud == 1u);
    hash_full_rgb = ctx.last_shader_hash;
    assert(hash_full_rgb != 0u && hash_full_rgb != hash_intensity);
    log_n = decode_pb(ctx.pb_buf, ctx.pb.count_dwords, log, 1024u);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_SHADOW_RESOLVE, &val));
    assert(val == 0x004080FFu);

    /* Test sgl_use_address_mode emits 0xC7B5 (AMPERE_DMA_COPY_B, never 0xC8B5) readback. */
    memset(&g_addr_cb_params, 0, sizeof(g_addr_cb_params));
    g_addr_cb_params.pMem = fake_addr_mem;
    g_addr_cb_params.wStride = 640u * 2u; /* 1280 bytes for 640x480x16bpp */
    g_addr_cb_params.bBitsPerPixel = 16u;
    g_addr_cb_calls = 0;
    g_eor_cb_calls = 0;
    assert(sgl_use_address_mode(mock_addr_cb, &status_ptr) == sgl_no_err);
    assert(status_ptr != NULL);
    tr.watch_status = status_ptr;
    tr.status_during_ioctl = 99u;
    tr.fail_rc = 0;
    assert(sgl_use_eor_callback(mock_eor_cb) == sgl_no_err);

    sc.eShadowLightVolMode = NO_SHADOWS_OR_LIGHTVOLS;
    sc.u32Flags = SGLTT_GOURAUD;
    sgltri_startofframe(&sc);
    assert(*status_ptr == SGL_STATUS_RENDER_BUSY);
    sgltri_triangles(&sc, 1, f, v_op);
    sgltri_render(&sc);

    assert(g_addr_cb_calls >= 1);
    assert(g_eor_cb_calls == 1);
    /* Status must remain BUSY inside ioctl_fn and become 0 only after ioctl succeeds. */
    assert(tr.status_during_ioctl == SGL_STATUS_RENDER_BUSY);
    assert(*status_ptr == 0u);
    assert(ctx.ce_readback_class == NV9X_CLS_CE);
    assert(ctx.ce_readback_class == 0xC7B5u);
    assert(ctx.ce_readback_count == 1u);
    log_n = decode_pb(ctx.pb_buf, ctx.pb.count_dwords, log, 1024u);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE, NV9X_PVR_METH_CE_SET_OBJECT, &val));
    assert(val == 0xC7B5u && val != 0xC8B5u);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE, NV9X_PVR_METH_CE_DST_ADDR_LO, &val));
    assert(val == (uint32_t)(uintptr_t)fake_addr_mem);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE, NV9X_PVR_METH_CE_LINE_LENGTH, &val));
    assert(val == 1280u);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE, NV9X_PVR_METH_CE_PITCH_OUT, &val));
    assert(val == 1280u);

    /* Verify exact byte widths for 24bpp (3 Bpp), 8bpp (1 Bpp), and 32bpp (4 Bpp). */
    g_addr_cb_params.bBitsPerPixel = 24u;
    g_addr_cb_params.wStride = 640u * 3u;
    sgltri_startofframe(&sc);
    sgltri_triangles(&sc, 1, f, v_op);
    assert(nv9x_pvr_submit_frame(&ctx) == 0);
    log_n = decode_pb(ctx.pb_buf, ctx.pb.count_dwords, log, 1024u);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE, NV9X_PVR_METH_CE_LINE_LENGTH, &val));
    assert(val == 1920u);

    g_addr_cb_params.bBitsPerPixel = 8u;
    g_addr_cb_params.wStride = 640u;
    sgltri_startofframe(&sc);
    sgltri_triangles(&sc, 1, f, v_op);
    assert(nv9x_pvr_submit_frame(&ctx) == 0);
    log_n = decode_pb(ctx.pb_buf, ctx.pb.count_dwords, log, 1024u);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE, NV9X_PVR_METH_CE_LINE_LENGTH, &val));
    assert(val == 640u);

    g_addr_cb_params.bBitsPerPixel = 32u;
    g_addr_cb_params.wStride = 640u * 4u;
    sgltri_startofframe(&sc);
    sgltri_triangles(&sc, 1, f, v_op);
    assert(nv9x_pvr_submit_frame(&ctx) == 0);
    log_n = decode_pb(ctx.pb_buf, ctx.pb.count_dwords, log, 1024u);
    assert(find_method_val(log, log_n, NV9X_SUBC_CE, NV9X_PVR_METH_CE_LINE_LENGTH, &val));
    assert(val == 2560u);

    /* Negative check: wStride < line_len fails closed without emitting 0xC7B5. */
    {
        uint32_t prev_ce_count = ctx.ce_readback_count;
        g_addr_cb_params.bBitsPerPixel = 16u;
        g_addr_cb_params.wStride = 256u; /* too small for 640 * 2 = 1280 */
        sgltri_startofframe(&sc);
        sgltri_triangles(&sc, 1, f, v_op);
        assert(nv9x_pvr_submit_frame(&ctx) == -EINVAL);
        assert(ctx.ce_readback_count == prev_ce_count);
        assert(ctx.batch_count == 0u && ctx.vert_count == 0u && ctx.in_frame == 0u);
        assert(*status_ptr == NV9X_PVR_STATUS_ERROR);
        assert((*status_ptr & SGL_STATUS_RENDER_BUSY) == 0u);
        log_n = decode_pb(ctx.pb_buf, ctx.pb.count_dwords, log, 1024u);
        assert(!find_method_val(log, log_n, NV9X_SUBC_CE, NV9X_PVR_METH_CE_SET_OBJECT, &val));
    }

    /* Negative check: unsupported bpp fails closed without emitting 0xC7B5. */
    {
        uint32_t prev_ce_count = ctx.ce_readback_count;
        g_addr_cb_params.bBitsPerPixel = 7u;
        g_addr_cb_params.wStride = 2048u;
        sgltri_startofframe(&sc);
        sgltri_triangles(&sc, 1, f, v_op);
        assert(nv9x_pvr_submit_frame(&ctx) == -EINVAL);
        assert(ctx.ce_readback_count == prev_ce_count);
        assert(ctx.batch_count == 0u && ctx.vert_count == 0u && ctx.in_frame == 0u);
        assert(*status_ptr == NV9X_PVR_STATUS_ERROR);
    }

    /* Negative check: ioctl failure resets frame state and sets error status (not 0 or BUSY). */
    g_addr_cb_params.bBitsPerPixel = 16u;
    g_addr_cb_params.wStride = 1280u;
    tr.fail_rc = -5;
    sgltri_startofframe(&sc);
    sgltri_triangles(&sc, 1, f, v_op);
    assert(nv9x_pvr_submit_frame(&ctx) == -5);
    assert(ctx.batch_count == 0u && ctx.vert_count == 0u && ctx.in_frame == 0u);
    assert(*status_ptr == NV9X_PVR_STATUS_ERROR);
    assert((*status_ptr & SGL_STATUS_RENDER_BUSY) == 0u);
    tr.fail_rc = 0;

    /* Test NO_SORT preserves submission order for translucent batches. */
    ctx.cfg.full_rgb_gouraud = 0u;
    sc.u32Flags = SGLTT_SELECTTRANSSORT;
    sc.eTransSortMethod = NO_SORT;
    sgltri_startofframe(&sc);
    sc.u32Flags = SGLTT_GOURAUD | SGLTT_GLOBALTRANS;
    sgltri_triangles(&sc, 1, f, v_tr_near);
    sgltri_triangles(&sc, 1, f, v_tr_far);
    sgltri_render(&sc);
    assert(ctx.last_pass_invw_order[0] == 0.8f);
    assert(ctx.last_pass_invw_order[1] == 0.2f);
    assert(*status_ptr == 0u);
    tr.watch_status = NULL;

    /* Test Ada SM89 class selection. */
    nv9x_pvr_ctx_destroy(&ctx);
    assert(nv9x_pvr_ctx_init(&ctx, &cfg, NV9X_SM_ARCH_AD10X) == 0);
    nv9x_pvr_set_default_ctx(&ctx);
    sgltri_startofframe(&sc);
    sgltri_triangles(&sc, 1, f, v_op);
    sgltri_render(&sc);
    log_n = decode_pb(ctx.pb_buf, ctx.pb.count_dwords, log, 1024u);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_SET_OBJECT, &val));
    assert(val == NV9X_CLS_3D_ADA_A);

    nv9x_pvr_ctx_destroy(&ctx);
    nv9x_pvr_set_default_ctx(NULL);
    printf("[PASS] test_pass_ordering_depth_stencil_gouraud_ddraw_and_ce\n");
}

static void test_retained_mode_and_sgltri_primitives(void)
{
    nv9x_pvr_ctx_t ctx;
    nv9x_config_t cfg;
    SGLCONTEXT sc;
    SGLVERTEX v[4];
    int quad[1][4] = { { 0, 1, 2, 3 } };
    sgl_uint16 pair[1][2] = { { 0, 1 } };
    sgl_vector verts[4] = {
        { 0.0f, 0.0f, 1.0f },
        { 1.0f, 0.0f, 1.0f },
        { 1.0f, 1.0f, 1.0f },
        { 0.0f, 1.0f, 1.0f }
    };
    sgl_vector pl_p0 = { 0.0f, 0.0f, 2.0f };
    sgl_vector pl_p1 = { 1.0f, 0.0f, 2.0f };
    sgl_vector pl_p2 = { 0.0f, 1.0f, 2.0f };
    sgl_vector pl_n = { 0.0f, 0.0f, -1.0f };
    sgl_2d_vec pl_uv = { 0.0f, 0.0f };
    int face_ids[4] = { 0, 1, 2, 3 };
    sgl_colour col = { 0.5f, 0.6f, 0.7f };
    sgl_vector dir = { 0.0f, 0.0f, -1.0f };
    int dev, vp, cam, mesh, mat, light, lv, sv_obj, cv_obj;
    int e_first = 0, e_last = 0;
    sgl_win_versions *wv;
    sgl_versions *sv;
    int strip_ext[2] = { 0, 64 };
    int n_v = 0;
    sgl_texture_mem_info tinfo;
    pb_method_entry_t log[1024];
    size_t log_n;
    uint32_t pass_seq[8];
    size_t pass_n = 0u;
    uint32_t begin_draw_quad = 0u;
    uint32_t val = 0u;
    size_t i;

    nv9x_config_init_defaults(&cfg);
    assert(nv9x_pvr_ctx_init(&ctx, &cfg, NV9X_SM_ARCH_GA102) == 0);
    nv9x_pvr_set_default_ctx(&ctx);

    sgl_register_api(API_DEV_MAGIC_NUM);
    SglSetGlobal(SGL_DeviceID, (void *)(uintptr_t)PCX2_DEVICE_ID);
    wv = sgl_get_win_versions();
    sv = sgl_get_versions();
    assert(wv != NULL && sv != NULL);
    assert(strcmp(sv->required_header, SGL_HEADER_VERSION) == 0);
    assert(strcmp(wv->pci_bridge_device_id, "0x0046") == 0);

    dev = sgl_create_screen_device(0, 640, 480, sgl_device_16bit, TRUE);
    assert(dev > 0);
    vp = sgl_create_viewport(dev, 0, 0, 640, 480, -1.0f, -1.0f, 1.0f, 1.0f);
    assert(vp > 0);
    cam = sgl_create_camera(1.0f, 1.0f, 0.001f);
    assert(cam > 0);
    mat = sgl_create_material(TRUE, FALSE);
    assert(mat > 0);
    sgl_set_diffuse(col);
    sgl_set_opacity(1.0f);
    light = sgl_create_parallel_light(TRUE, col, dir, TRUE, TRUE);
    assert(light > 0);
    lv = sgl_create_light_volume(TRUE, TRUE, light);
    assert(lv > 0);
    /* Retained-mode shadow volume (bLightVol=FALSE) -> must route to Pass 4. */
    sv_obj = sgl_create_light_volume(TRUE, FALSE, light);
    assert(sv_obj > 0);
    sgl_add_plane(pl_p0, pl_p1, pl_p2, FALSE, pl_n, pl_n, pl_n, pl_uv, pl_uv, pl_uv);
    /* Normal convex -> must stay in Pass 0 (opaque), NOT Pass 4. */
    cv_obj = sgl_create_convex(TRUE);
    assert(cv_obj > 0);
    sgl_add_plane(pl_p0, pl_p1, pl_p2, FALSE, pl_n, pl_n, pl_n, pl_uv, pl_uv, pl_uv);

    /* 4-vertex quad mesh face -> must emit 2 triangles (6 vertices). */
    mesh = sgl_create_mesh(TRUE);
    assert(mesh > 0);
    sgl_add_vertices(4, verts, NULL, NULL);
    sgl_add_face(4, face_ids);
    n_v = sgl_num_vertices();
    assert(n_v == 4);
    assert(sgl_num_faces() == 1);
    sgl_render(vp, cam, TRUE);
    assert(ctx.frame_count == 1u);

    log_n = decode_pb(ctx.pb_buf, ctx.pb.count_dwords, log, 1024u);
    for (i = 0u; i < log_n; ++i) {
        if (log[i].subc == NV9X_SUBC_3D && log[i].method == NV9X_PVR_METH_PASS_BEGIN) {
            assert(pass_n < 8u);
            pass_seq[pass_n++] = log[i].value;
        }
        if (log[i].subc == NV9X_SUBC_3D && log[i].method == NV9X_PVR_METH_BEGIN_DRAW &&
            begin_draw_quad == 0u) {
            begin_draw_quad = log[i].value;
        }
    }
    assert(pass_n == 3u);
    assert(pass_seq[0] == NV9X_PVR_PASS_ORDER_OPAQUE);     /* 4-vert quad mesh */
    assert(pass_seq[1] == NV9X_PVR_PASS_ORDER_OPAQUE);     /* normal convex */
    assert(pass_seq[2] == NV9X_PVR_PASS_ORDER_SHADOW_VOL); /* shadow volume */
    assert((begin_draw_quad >> 8) == 6u);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_STENCIL_TWOSIDED, &val));
    assert(val == 1u);
    assert(find_method_val(log, log_n, NV9X_SUBC_3D, NV9X_PVR_METH_SHADOW_RESOLVE, &val));
    assert(val == f32_bits(0.5f));

    /* Direct quads, sprites, points, lines, renderstrip, isrendercomplete. */
    memset(v, 0, sizeof(v));
    v[0].fX = 10.0f; v[0].fY = 10.0f; v[0].fInvW = 0.5f; v[0].u32Colour = 0xFFFFFFFFu;
    v[1].fX = 60.0f; v[1].fY = 10.0f; v[1].fInvW = 0.5f;
    v[2].fX = 60.0f; v[2].fY = 60.0f; v[2].fInvW = 0.5f;
    v[3].fX = 10.0f; v[3].fY = 60.0f; v[3].fInvW = 0.5f;
    memset(&sc, 0, sizeof(sc));
    sgltri_startofframe(&sc);
    sgltri_quads(&sc, 1, quad, v);
    sgltri_sprites(&sc, 1, pair, v);
    sgltri_points(&sc, 2, v);
    sgltri_lines(&sc, 1, pair, v);
    assert(sgltri_renderstrip(&sc, 0, strip_ext) == TRUE);
    assert(sgltri_isrendercomplete(&sc, 0u) == IRC_RENDER_COMPLETE);
    assert(ctx.frame_count == 2u);

    /* Error queue and invalid argument safety. */
    sgl_get_errors(&e_first, &e_last);
    sgltri_triangles(NULL, 1, NULL, NULL);
    sgltri_triangles(&sc, -5, NULL, NULL);
    sgl_get_errors(&e_first, &e_last);
    assert(e_first == sgl_err_bad_parameter);
    sgl_get_errors(&e_first, &e_last);
    assert(e_first == sgl_no_err && e_last == sgl_no_err);

    /* Texture mem info & RNG. */
    memset(&tinfo, 0, sizeof(tinfo));
    tinfo.u32StructSize = (sgl_uint32)sizeof(tinfo);
    sgl_get_free_texture_mem_info(&tinfo);
    assert(tinfo.u32OtherFreeMem > 0u);
    sgl_srand(12345u);
    assert(sgl_rand() >= 0L);

    nv9x_pvr_ctx_destroy(&ctx);
    nv9x_pvr_set_default_ctx(NULL);
    printf("[PASS] test_retained_mode_and_sgltri_primitives\n");
}

int main(void)
{
    test_sgl_dll_pe_exports_ordinals_and_imports();
    test_sglhw_ini_defaults_and_pod2_safety();
    test_pass_ordering_depth_stencil_gouraud_ddraw_and_ce();
    test_retained_mode_and_sgltri_primitives();
    printf("ALL test_m4_powervr_sgl checks PASSED.\n");
    return 0;
}
