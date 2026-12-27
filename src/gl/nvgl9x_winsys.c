/* SPDX-License-Identifier: MIT */
/*
 * NV9X Mesa 24.3.x nvc0 Winsys Bridge, 4 KB GL_EXTENSIONS Token-Boundary
 * Limiter, MaxGlVersion Clamp, and AMPERE_DMA_COPY_B (0xC7B5) Present Copy.
 */

#include "nvgl9x_winsys.h"

#include <errno.h>
#include <string.h>

#ifndef EIO
#define EIO     5
#endif
#ifndef EINVAL
#define EINVAL  22
#endif
#ifndef ENODEV
#define ENODEV  19
#endif

/*
 * Priority Win98 OpenGL extensions promoted to the front when LimitExtensions4KB=1
 * so legacy games (Quake II, Half-Life, SiN, Kingpin, Unreal) always see them
 * before the string is cut at < 4096 bytes.
 */
static const char *const k_nv9x_gl_priority_exts[] = {
    "GL_ARB_multitexture",
    "GL_EXT_texture_compression_s3tc",
    "GL_EXT_compiled_vertex_array",
    "GL_EXT_texture_env_combine",
    "GL_EXT_texture_filter_anisotropic",
    "GL_ARB_texture_compression",
    "GL_ARB_vertex_buffer_object",
    "WGL_EXT_swap_control",
    "GL_ARB_texture_env_combine",
    "GL_ARB_texture_env_dot3",
    "GL_ARB_texture_cube_map",
    "GL_EXT_fog_coord",
    "GL_EXT_secondary_color",
    "GL_EXT_stencil_wrap",
    "GL_EXT_bgra",
    "GL_EXT_abgr"
};

static const size_t k_nv9x_gl_priority_count =
    sizeof(k_nv9x_gl_priority_exts) / sizeof(k_nv9x_gl_priority_exts[0]);

static int gl_is_ws(char c)
{
    return (c == ' ' || c == '\t' || c == '\r' || c == '\n');
}

static int gl_tok_is_priority(const char *tok, size_t tlen)
{
    size_t i;

    for (i = 0u; i < k_nv9x_gl_priority_count; ++i) {
        const char *p = k_nv9x_gl_priority_exts[i];
        size_t plen = strlen(p);
        if (plen == tlen && memcmp(tok, p, tlen) == 0) {
            return 1;
        }
    }
    return 0;
}

static int gl_find_exact_token(const char *src, const char *tok, size_t tlen)
{
    const char *p = src;

    while (*p != '\0') {
        const char *end;
        while (*p != '\0' && gl_is_ws(*p)) {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        end = p;
        while (*end != '\0' && !gl_is_ws(*end)) {
            ++end;
        }
        if ((size_t)(end - p) == tlen && memcmp(p, tok, tlen) == 0) {
            return 1;
        }
        p = end;
    }
    return 0;
}

static int gl_append_token(char *out, size_t max_len, size_t *pos,
                           const char *tok, size_t tlen)
{
    size_t sep = (*pos > 0u) ? 1u : 0u;

    if (tlen > max_len || sep > (max_len - tlen) || *pos > (max_len - tlen - sep)) {
        return 0;
    }
    if (sep != 0u) {
        out[*pos] = ' ';
        *pos += 1u;
    }
    memcpy(out + *pos, tok, tlen);
    *pos += tlen;
    return 1;
}

size_t nv9x_gl_format_extensions(const char *full_ext, int limit_4kb,
                                 char *out, size_t out_cap)
{
    size_t max_len;
    size_t pos = 0u;
    const char *p;

    if (out == NULL || out_cap == 0u) {
        return 0u;
    }
    if (out_cap == 1u || full_ext == NULL) {
        out[0] = '\0';
        return 0u;
    }

    max_len = out_cap - 1u;
    if (limit_4kb != 0 && max_len >= NV9X_GL_EXT_LIMIT_BYTES) {
        max_len = NV9X_GL_EXT_LIMIT_BYTES - 1u;
    }

    if (limit_4kb != 0) {
        size_t i;
        for (i = 0u; i < k_nv9x_gl_priority_count; ++i) {
            const char *prio = k_nv9x_gl_priority_exts[i];
            size_t plen = strlen(prio);
            if (gl_find_exact_token(full_ext, prio, plen)) {
                if (!gl_append_token(out, max_len, &pos, prio, plen)) {
                    out[pos] = '\0';
                    return pos;
                }
            }
        }
    }

    p = full_ext;
    while (*p != '\0') {
        const char *end;
        size_t tlen;

        while (*p != '\0' && gl_is_ws(*p)) {
            ++p;
        }
        if (*p == '\0') {
            break;
        }
        end = p;
        while (*end != '\0' && !gl_is_ws(*end)) {
            ++end;
        }
        tlen = (size_t)(end - p);
        if (limit_4kb != 0 && gl_tok_is_priority(p, tlen)) {
            p = end;
            continue;
        }
        if (!gl_append_token(out, max_len, &pos, p, tlen)) {
            break;
        }
        p = end;
    }

    out[pos] = '\0';
    return pos;
}

const char *nv9x_gl_select_version_string(const nv9x_config_t *cfg,
                                          const char *mesa_full_version)
{
    uint32_t mode = (cfg != NULL) ? cfg->max_gl_version : NV9X_GL_VER_2_1;

    switch (mode) {
    case NV9X_GL_VER_1_5:
        return NV9X_GL_VER_STR_1_5;
    case NV9X_GL_VER_FULL:
        if (mesa_full_version != NULL && mesa_full_version[0] != '\0') {
            return mesa_full_version;
        }
        return NV9X_GL_DEFAULT_MESA_VERSION;
    case NV9X_GL_VER_2_1:
    default:
        return NV9X_GL_VER_STR_2_1;
    }
}

static void gl_rebuild_strings(nv9x_gl_winsys_t *ws)
{
    const char *ver = nv9x_gl_select_version_string(&ws->cfg, NULL);
    size_t vlen = strlen(ver);
    char filtered[NV9X_GL_EXT_BUF_CAP];
    const char *src_ext = NV9X_GL_CORE_EXTENSIONS;

    if (vlen >= sizeof(ws->gl_version_str)) {
        vlen = sizeof(ws->gl_version_str) - 1u;
    }
    memcpy(ws->gl_version_str, ver, vlen);
    ws->gl_version_str[vlen] = '\0';

    /* Honor OpenGL\EnableS3TC=0 by omitting GL_EXT_texture_compression_s3tc. */
    if (ws->cfg.gl_enable_s3tc == 0u) {
        const char *p = NV9X_GL_CORE_EXTENSIONS;
        size_t pos = 0u;
        const size_t max_len = sizeof(filtered) - 1u;
        static const char s3tc[] = "GL_EXT_texture_compression_s3tc";
        const size_t s3tc_len = sizeof(s3tc) - 1u;

        while (*p != '\0') {
            const char *end;
            size_t tlen;

            while (*p != '\0' && gl_is_ws(*p)) {
                ++p;
            }
            if (*p == '\0') {
                break;
            }
            end = p;
            while (*end != '\0' && !gl_is_ws(*end)) {
                ++end;
            }
            tlen = (size_t)(end - p);
            if (!(tlen == s3tc_len && memcmp(p, s3tc, s3tc_len) == 0)) {
                if (!gl_append_token(filtered, max_len, &pos, p, tlen)) {
                    break;
                }
            }
            p = end;
        }
        filtered[pos] = '\0';
        src_ext = filtered;
    }

    ws->ext_buf_len = (uint32_t)nv9x_gl_format_extensions(
        src_ext, (ws->cfg.limit_extensions_4kb != 0u) ? 1 : 0,
        ws->gl_ext_buf, sizeof(ws->gl_ext_buf));
}

static void gl_apply_vsync_policy(nv9x_gl_winsys_t *ws, int32_t requested)
{
    if (ws->cfg.gl_vsync_mode == NV9X_VSYNC_ON) {
        ws->swap_interval = 1;
    } else if (ws->cfg.gl_vsync_mode == NV9X_VSYNC_OFF) {
        ws->swap_interval = 0;
    } else {
        if (requested < 0) {
            ws->swap_interval = 0;
        } else if (requested > 4) {
            ws->swap_interval = 4;
        } else {
            ws->swap_interval = requested;
        }
    }
}

static uint32_t gl_bpp_to_bytes(uint32_t bpp)
{
    switch (bpp) {
    case 8u:
        return 1u;
    case 15u:
    case 16u:
        return 2u;
    case 24u:
        return 3u;
    case 32u:
        return 4u;
    default:
        return 0u;
    }
}

static int gl_validate_pushbuf(uint32_t cls_3d, const uint32_t *words,
                               uint32_t num_dwords)
{
    uint32_t pos = 0u;

    while (pos < num_dwords) {
        uint32_t hdr = words[pos++];
        uint32_t op = (hdr >> 29) & 0x7u;
        uint32_t cnt = (hdr >> 16) & 0x1FFFu;
        uint32_t subc = (hdr >> 13) & 0x7u;
        uint32_t method = (hdr & 0x1FFFu) << 2;
        uint32_t i;

        if (op == NV9X_PB_OP_INLINE) {
            if (method == NV9X_GL_METH_SET_OBJECT) {
                if (cnt == 0xC8B5u) {
                    return -EINVAL;
                }
                if (subc == NV9X_SUBC_3D && cnt != cls_3d) {
                    return -EINVAL;
                }
                if (subc == NV9X_SUBC_CE && cnt != NV9X_CLS_CE) {
                    return -EINVAL;
                }
            }
            continue;
        }

        if (op != NV9X_PB_OP_INC_METHOD &&
            op != NV9X_PB_OP_NON_INC &&
            op != NV9X_PB_OP_ONE_INC) {
            return -EINVAL;
        }
        if (cnt > (num_dwords - pos)) {
            return -EINVAL;
        }

        for (i = 0u; i < cnt; ++i) {
            uint32_t m = method;
            uint32_t val = words[pos + i];

            if (op == NV9X_PB_OP_INC_METHOD) {
                m = method + (i * 4u);
            } else if (op == NV9X_PB_OP_ONE_INC && i > 0u) {
                m = method + 4u;
            }
            if (m == NV9X_GL_METH_SET_OBJECT) {
                /* Never allow legacy bogus 0xC8B5 copy engine class. */
                if (val == 0xC8B5u) {
                    return -EINVAL;
                }
                if (subc == NV9X_SUBC_3D && val != cls_3d) {
                    return -EINVAL;
                }
                if (subc == NV9X_SUBC_CE && val != NV9X_CLS_CE) {
                    return -EINVAL;
                }
            }
        }
        pos += cnt;
    }
    return 0;
}

int nv9x_gl_winsys_init(nv9x_gl_winsys_t *ws, const nv9x_config_t *cfg,
                        uint8_t sm_arch, nv9x_gl_ioctl_fn ioctl_fn,
                        void *ioctl_ctx)
{
    uint8_t arch = sm_arch;
    uint32_t fb_w = 640u;
    uint32_t fb_h = 480u;
    uint32_t fb_bpp = 32u;

    if (ws == NULL) {
        return -EINVAL;
    }

    memset(ws, 0, sizeof(*ws));
    if (cfg != NULL) {
        ws->cfg = *cfg;
    } else {
        nv9x_config_init_defaults(&ws->cfg);
    }
    ws->ioctl_fn = ioctl_fn;
    ws->ioctl_ctx = ioctl_ctx;

    if (ioctl_fn != NULL) {
        nv9x_caps_t caps;
        uint32_t ret = 0u;
        int rc;

        memset(&caps, 0, sizeof(caps));
        rc = ioctl_fn(ioctl_ctx, NV9X_IOCTL_GET_CAPS,
                      NULL, 0u, &caps, (uint32_t)sizeof(caps), &ret);
        if (rc != 0) {
            memset(ws, 0, sizeof(*ws));
            return rc;
        }
        if (caps.abi_magic != NV9X_ABI_MAGIC) {
            memset(ws, 0, sizeof(*ws));
            return -EINVAL;
        }
        if (caps.cls_ce == 0xC8B5u || caps.cls_3d == 0xC8B5u) {
            memset(ws, 0, sizeof(*ws));
            return -EINVAL;
        }
        if (caps.sm_arch == NV9X_SM_ARCH_GA102 ||
            caps.sm_arch == NV9X_SM_ARCH_AD10X) {
            arch = caps.sm_arch;
        }
        if (caps.active_width > 0u && caps.active_height > 0u) {
            fb_w = caps.active_width;
            fb_h = caps.active_height;
        }
        if (gl_bpp_to_bytes(caps.active_bpp) != 0u) {
            fb_bpp = caps.active_bpp;
        }
        ws->has_caps = 1u;
    } else if (arch == 0u) {
        arch = NV9X_SM_ARCH_GA102;
    }

    if (arch != NV9X_SM_ARCH_GA102 && arch != NV9X_SM_ARCH_AD10X) {
        memset(ws, 0, sizeof(*ws));
        return -EINVAL;
    }

    ws->sm_arch = arch;
    ws->cls_3d = (arch == NV9X_SM_ARCH_AD10X)
        ? NV9X_CLS_3D_ADA_A : NV9X_CLS_3D_AMPERE_B;
    ws->cls_ce = NV9X_CLS_CE; /* 0xC7B5 (AMPERE_DMA_COPY_B), never 0xC8B5 */
    ws->fb_width = fb_w;
    ws->fb_height = fb_h;
    ws->fb_bpp = fb_bpp;
    ws->fb_pitch = fb_w * gl_bpp_to_bytes(fb_bpp);
    ws->back_gpu_va = NV9X_GL_DEFAULT_GPU_VA_BASE + NV9X_BAR1_FLIP_OFF;
    ws->front_gpu_va = NV9X_GL_DEFAULT_GPU_VA_BASE + NV9X_BAR1_SCANOUT_OFF;

    if (ioctl_fn != NULL) {
        nv9x_chan_create_req_t req;
        uint32_t ret = 0u;
        int rc;

        memset(&req, 0, sizeof(req));
        req.cls_3d = ws->cls_3d;
        rc = ioctl_fn(ioctl_ctx, NV9X_IOCTL_CHAN_CREATE,
                      &req, (uint32_t)sizeof(req),
                      &req, (uint32_t)sizeof(req), &ret);
        if (rc != 0) {
            memset(ws, 0, sizeof(*ws));
            return rc;
        }
        ws->chan_handle = req.chan_handle;
    } else {
        ws->chan_handle = 1u;
    }

    gl_apply_vsync_policy(ws, 1);
    gl_rebuild_strings(ws);
    ws->initialized = 1u;
    return 0;
}

void nv9x_gl_winsys_destroy(nv9x_gl_winsys_t *ws)
{
    if (ws == NULL) {
        return;
    }
    if (ws->initialized != 0u && ws->ioctl_fn != NULL && ws->chan_handle != 0u) {
        uint32_t handle = ws->chan_handle;
        (void)ws->ioctl_fn(ws->ioctl_ctx, NV9X_IOCTL_CHAN_DESTROY,
                           &handle, (uint32_t)sizeof(handle),
                           NULL, 0u, NULL);
    }
    memset(ws, 0, sizeof(*ws));
}

void nv9x_gl_winsys_refresh_config(nv9x_gl_winsys_t *ws,
                                   const nv9x_config_t *cfg)
{
    if (ws == NULL || cfg == NULL) {
        return;
    }
    ws->cfg = *cfg;
    gl_apply_vsync_policy(ws, ws->swap_interval);
    gl_rebuild_strings(ws);
}

int nv9x_gl_winsys_bo_new(nv9x_gl_winsys_t *ws, uint32_t heap, uint64_t size,
                          uint32_t align, uint32_t flags, nv9x_gl_bo_t *out_bo)
{
    nv9x_bo_alloc_req_t req;
    uint32_t ret = 0u;
    int rc;

    if (ws == NULL || out_bo == NULL || size == 0ULL || heap >= NV9X_HEAP_COUNT) {
        return -EINVAL;
    }
    if (ws->initialized == 0u || ws->ioctl_fn == NULL) {
        return -ENODEV;
    }

    memset(&req, 0, sizeof(req));
    req.heap = heap;
    req.size = size;
    req.align = (align == 0u) ? 4096u : align;
    req.flags = flags;

    rc = ws->ioctl_fn(ws->ioctl_ctx, NV9X_IOCTL_BO_ALLOC,
                      &req, (uint32_t)sizeof(req),
                      &req, (uint32_t)sizeof(req), &ret);
    if (rc != 0) {
        return rc;
    }

    memset(out_bo, 0, sizeof(*out_bo));
    out_bo->handle = req.handle;
    out_bo->heap = heap;
    out_bo->size = req.size;
    out_bo->align = req.align;
    out_bo->flags = flags;
    out_bo->gpu_va = req.gpu_va;
    out_bo->vram_off = req.vram_off;
    out_bo->cpu_ptr = (void *)(uintptr_t)req.cpu_ptr;

    ws->bo_alloc_count += 1u;
    ws->last_bo_handle = req.handle;
    ws->last_bo_gpu_va = req.gpu_va;
    return 0;
}

int nv9x_gl_winsys_bo_map(nv9x_gl_winsys_t *ws, nv9x_gl_bo_t *bo,
                          uint32_t flags, void **out_ptr)
{
    nv9x_bo_map_req_t req;
    uint32_t ret = 0u;
    int rc;

    if (ws == NULL || bo == NULL || out_ptr == NULL || bo->handle == 0u) {
        return -EINVAL;
    }
    if (ws->initialized == 0u || ws->ioctl_fn == NULL) {
        return -ENODEV;
    }

    memset(&req, 0, sizeof(req));
    req.handle = bo->handle;
    req.flags = flags;

    rc = ws->ioctl_fn(ws->ioctl_ctx, NV9X_IOCTL_BO_MAP,
                      &req, (uint32_t)sizeof(req),
                      &req, (uint32_t)sizeof(req), &ret);
    if (rc != 0) {
        return rc;
    }

    bo->cpu_ptr = (void *)(uintptr_t)req.cpu_ptr;
    bo->gpu_va = (req.gpu_va != 0ULL) ? req.gpu_va : bo->gpu_va;
    bo->mapped = 1u;
    *out_ptr = bo->cpu_ptr;
    return 0;
}

int nv9x_gl_winsys_bo_unmap(nv9x_gl_winsys_t *ws, nv9x_gl_bo_t *bo)
{
    nv9x_bo_free_req_t req;
    int rc;

    if (ws == NULL || bo == NULL || bo->handle == 0u) {
        return -EINVAL;
    }
    if (bo->mapped == 0u) {
        return 0;
    }
    if (ws->initialized == 0u || ws->ioctl_fn == NULL) {
        return -ENODEV;
    }

    memset(&req, 0, sizeof(req));
    req.handle = bo->handle;

    rc = ws->ioctl_fn(ws->ioctl_ctx, NV9X_IOCTL_BO_UNMAP,
                      &req, (uint32_t)sizeof(req), NULL, 0u, NULL);
    if (rc != 0) {
        return rc;
    }
    bo->mapped = 0u;
    bo->cpu_ptr = NULL;
    return 0;
}

int nv9x_gl_winsys_bo_free(nv9x_gl_winsys_t *ws, nv9x_gl_bo_t *bo)
{
    nv9x_bo_free_req_t req;
    int rc;

    if (ws == NULL || bo == NULL || bo->handle == 0u) {
        return -EINVAL;
    }
    if (ws->initialized == 0u || ws->ioctl_fn == NULL) {
        return -ENODEV;
    }

    if (bo->mapped != 0u) {
        rc = nv9x_gl_winsys_bo_unmap(ws, bo);
        if (rc != 0) {
            return rc;
        }
    }

    memset(&req, 0, sizeof(req));
    req.handle = bo->handle;
    rc = ws->ioctl_fn(ws->ioctl_ctx, NV9X_IOCTL_BO_FREE,
                      &req, (uint32_t)sizeof(req), NULL, 0u, NULL);
    if (rc != 0) {
        return rc;
    }
    memset(bo, 0, sizeof(*bo));
    return 0;
}

int nv9x_gl_winsys_pushbuf_submit(nv9x_gl_winsys_t *ws, uint32_t bo_handle,
                                  uint32_t cmd_offset, const uint32_t *words,
                                  uint32_t num_dwords, uint32_t flags,
                                  uint64_t *out_fence)
{
    nv9x_chan_submit_req_t req;
    uint32_t ret = 0u;
    int rc;

    if (ws == NULL || words == NULL || num_dwords == 0u) {
        return -EINVAL;
    }
    if (ws->initialized == 0u || ws->ioctl_fn == NULL || ws->chan_handle == 0u) {
        return -ENODEV;
    }
    if (ws->cls_3d != NV9X_CLS_3D_AMPERE_B && ws->cls_3d != NV9X_CLS_3D_ADA_A) {
        return -EINVAL;
    }

    rc = gl_validate_pushbuf(ws->cls_3d, words, num_dwords);
    if (rc != 0) {
        return rc;
    }

    memset(&req, 0, sizeof(req));
    req.chan_handle = ws->chan_handle;
    req.bo_handle = bo_handle;
    req.cmd_offset = cmd_offset;
    req.num_dwords = num_dwords;
    req.flags = flags;
    req.cmd_user_ptr = (uint64_t)(uintptr_t)words;

    rc = ws->ioctl_fn(ws->ioctl_ctx, NV9X_IOCTL_CHAN_SUBMIT,
                      &req, (uint32_t)sizeof(req),
                      &req, (uint32_t)sizeof(req), &ret);
    if (rc != 0) {
        return rc;
    }

    ws->last_fence = req.fence_out;
    ws->last_submit_dwords = num_dwords;
    ws->submit_count += 1u;
    if (out_fence != NULL) {
        *out_fence = req.fence_out;
    }
    return 0;
}

int nv9x_gl_winsys_wait_fence(nv9x_gl_winsys_t *ws, uint64_t fence,
                              uint32_t timeout_ms)
{
    nv9x_fence_req_t req;
    uint32_t ret = 0u;

    if (ws == NULL) {
        return -EINVAL;
    }
    if (ws->initialized == 0u || ws->ioctl_fn == NULL || ws->chan_handle == 0u) {
        return -ENODEV;
    }

    memset(&req, 0, sizeof(req));
    req.chan_handle = ws->chan_handle;
    req.fence = fence;
    req.timeout_ms = timeout_ms;
    return ws->ioctl_fn(ws->ioctl_ctx, NV9X_IOCTL_CHAN_WAIT_FENCE,
                        &req, (uint32_t)sizeof(req),
                        &req, (uint32_t)sizeof(req), &ret);
}

int nv9x_gl_winsys_present_copy(nv9x_gl_winsys_t *ws, uint64_t src_gpu_va,
                                uint64_t dst_gpu_va, uint32_t width,
                                uint32_t height, uint32_t pitch_bytes,
                                uint32_t bpp)
{
    uint32_t bpp_bytes;
    uint32_t line_len;
    uint32_t pitch;
    nv9x_pb_t pb;
    uint32_t pkt[NV9X_GL_PRESENT_PB_CAP];

    if (ws == NULL || ws->initialized == 0u) {
        return -EINVAL;
    }
    if (ws->cls_ce != NV9X_CLS_CE || ws->cls_ce == 0xC8B5u) {
        return -EINVAL;
    }
    bpp_bytes = gl_bpp_to_bytes(bpp);
    if (bpp_bytes == 0u || width == 0u || height == 0u ||
        width > (UINT32_MAX / bpp_bytes)) {
        return -EINVAL;
    }
    line_len = width * bpp_bytes;
    if (pitch_bytes != 0u && pitch_bytes < line_len) {
        return -EINVAL;
    }
    pitch = (pitch_bytes != 0u) ? pitch_bytes : line_len;

    nv9x_pb_init(&pb, pkt, NV9X_GL_PRESENT_PB_CAP);
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_METH_SET_OBJECT,
                       NV9X_CLS_CE) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_CE_METH_OFFSET_IN_UPPER,
                       (uint32_t)(src_gpu_va >> 32)) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_CE_METH_OFFSET_IN_LOWER,
                       (uint32_t)(src_gpu_va & 0xFFFFFFFFu)) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_CE_METH_OFFSET_OUT_UPPER,
                       (uint32_t)(dst_gpu_va >> 32)) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_CE_METH_OFFSET_OUT_LOWER,
                       (uint32_t)(dst_gpu_va & 0xFFFFFFFFu)) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_CE_METH_PITCH_IN,
                       pitch) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_CE_METH_PITCH_OUT,
                       pitch) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_CE_METH_LINE_LENGTH_IN,
                       line_len) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_CE_METH_LINE_COUNT,
                       height) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_GL_CE_METH_LAUNCH_DMA,
                       NV9X_GL_CE_LAUNCH_FLAGS) != 0) {
        return -EIO;
    }

    memcpy(ws->last_present_pb, pkt, (size_t)pb.count_dwords * sizeof(uint32_t));
    ws->last_present_dwords = pb.count_dwords;
    ws->last_present_cls = NV9X_CLS_CE;

    if (ws->ioctl_fn != NULL && ws->chan_handle != 0u) {
        uint64_t fence = 0ULL;
        int rc = nv9x_gl_winsys_pushbuf_submit(ws, 0u, 0u,
                                               pkt, pb.count_dwords,
                                               0u, &fence);
        if (rc != 0) {
            return rc;
        }
        if (ws->swap_interval > 0 && ws->has_caps != 0u) {
            uint32_t wait_dummy = 0u;
            (void)ws->ioctl_fn(ws->ioctl_ctx, NV9X_IOCTL_WAIT_VBLANK,
                               NULL, 0u,
                               &wait_dummy, (uint32_t)sizeof(wait_dummy), NULL);
        }
    }

    ws->swap_count += 1u;
    return 0;
}

int nv9x_gl_winsys_set_swap_interval(nv9x_gl_winsys_t *ws, int32_t interval)
{
    if (ws == NULL) {
        return -EINVAL;
    }
    gl_apply_vsync_policy(ws, interval);
    return 0;
}

int32_t nv9x_gl_winsys_get_swap_interval(const nv9x_gl_winsys_t *ws)
{
    return (ws != NULL) ? ws->swap_interval : 0;
}

const char *nv9x_gl_winsys_get_version(const nv9x_gl_winsys_t *ws)
{
    return (ws != NULL) ? ws->gl_version_str : NV9X_GL_VER_STR_2_1;
}

const char *nv9x_gl_winsys_get_extensions(const nv9x_gl_winsys_t *ws)
{
    return (ws != NULL) ? ws->gl_ext_buf : "";
}
