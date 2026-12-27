/* SPDX-License-Identifier: MIT */
/*
 * Native DirectDraw 1-7 HAL & per-PID VxD handle table.
 *
 * - Zero WineD3D dependencies.
 * - Zero shared Win32 VxD HANDLEs across processes: every handle is keyed
 *   strictly by PID inside g_pid_handles.
 * - Reports DDCAPS.dwVidMemTotal / dwVidMemFree clamped to [64, 512] MB so
 *   signed 32-bit DirectDraw 1-7 apps never see bit 31 set, while routing
 *   static textures, render targets, and Z-buffers to High VRAM (>= 0x10000000)
 *   with AMPERE_DMA_COPY_B (0xC7B5, never 0xC8B5) bounce staging on Lock/Unlock.
 */

#include "dd32_shared.h"

#include <string.h>

typedef struct nv9x_pid_handle_entry {
    uint32_t  pid;
    uint32_t  refcount;
    uint8_t   in_use;
    uint8_t   closing;
    uint8_t   pad[2];
    uintptr_t handle;
} nv9x_pid_handle_entry_t;

typedef struct nv9x_pid_snap {
    uint32_t  slot;
    uint32_t  pid;
    uintptr_t handle;
} nv9x_pid_snap_t;

typedef struct nv9x_table_guard {
    nv9x_dd32_vxd_transport_t tr;
    int                       use_hooks;
} nv9x_table_guard_t;

static NV9X_DD32_SHARED_DATA nv9x_dd32_vxd_transport_t g_vxd_transport = { 0 };
static NV9X_DD32_SHARED_DATA nv9x_pid_handle_entry_t   g_pid_handles[NV9X_DD32_MAX_PID_HANDLES] = { { 0 } };

#if defined(__GNUC__) || defined(__clang__)
static NV9X_DD32_SHARED_DATA volatile unsigned char g_transport_spin = 0u;
static NV9X_DD32_SHARED_DATA volatile unsigned char g_handle_spin = 0u;

static void dd32_spin_lock(volatile unsigned char *lock)
{
    while (__atomic_test_and_set(lock, __ATOMIC_ACQUIRE)) {
        /* spin */
    }
}

static void dd32_spin_unlock(volatile unsigned char *lock)
{
    __atomic_clear(lock, __ATOMIC_RELEASE);
}
#else
static NV9X_DD32_SHARED_DATA volatile uint32_t g_transport_spin = 0u;
static NV9X_DD32_SHARED_DATA volatile uint32_t g_handle_spin = 0u;

static void dd32_spin_lock(volatile uint32_t *lock)
{
    while (*lock != 0u) {
        /* spin */
    }
    *lock = 1u;
}

static void dd32_spin_unlock(volatile uint32_t *lock)
{
    *lock = 0u;
}
#endif

static void dd32_snapshot_transport(nv9x_dd32_vxd_transport_t *out)
{
    dd32_spin_lock(&g_transport_spin);
    *out = g_vxd_transport;
    dd32_spin_unlock(&g_transport_spin);
}

static void dd32_table_lock(nv9x_table_guard_t *g)
{
    dd32_snapshot_transport(&g->tr);
    g->use_hooks = (g->tr.lock_fn != NULL && g->tr.unlock_fn != NULL) ? 1 : 0;
    if (g->use_hooks) {
        g->tr.lock_fn(g->tr.user_ctx);
    } else {
        dd32_spin_lock(&g_handle_spin);
    }
}

static void dd32_table_unlock(const nv9x_table_guard_t *g)
{
    if (g->use_hooks) {
        g->tr.unlock_fn(g->tr.user_ctx);
    } else {
        dd32_spin_unlock(&g_handle_spin);
    }
}

/* ------------------------------------------------------------------ */
/* Per-PID VxD Handle Table                                           */
/* ------------------------------------------------------------------ */

void nv9x_dd32_set_vxd_transport(const nv9x_dd32_vxd_transport_t *transport)
{
    dd32_spin_lock(&g_transport_spin);
    if (transport == NULL) {
        memset(&g_vxd_transport, 0, sizeof(g_vxd_transport));
    } else {
        g_vxd_transport = *transport;
    }
    dd32_spin_unlock(&g_transport_spin);
}

void nv9x_dd32_reset_handle_table(void)
{
    nv9x_table_guard_t g;
    nv9x_pid_snap_t to_close[NV9X_DD32_MAX_PID_HANDLES];
    uint32_t close_count = 0u;
    uint32_t i;

    dd32_table_lock(&g);
    for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
        if (g_pid_handles[i].in_use != 0u) {
            to_close[close_count].slot = i;
            to_close[close_count].pid = g_pid_handles[i].pid;
            to_close[close_count].handle = g_pid_handles[i].handle;
            close_count += 1u;
        }
    }
    memset(g_pid_handles, 0, sizeof(g_pid_handles));
    dd32_table_unlock(&g);

    if (g.tr.close_fn != NULL) {
        for (i = 0u; i < close_count; ++i) {
            g.tr.close_fn(g.tr.user_ctx, to_close[i].pid, to_close[i].handle);
        }
    }
}

static uint32_t dd32_reap_dead_pids(const nv9x_dd32_vxd_transport_t *tr)
{
    nv9x_table_guard_t g;
    nv9x_pid_snap_t snap[NV9X_DD32_MAX_PID_HANDLES];
    nv9x_pid_snap_t to_close[NV9X_DD32_MAX_PID_HANDLES];
    uint32_t snap_count = 0u;
    uint32_t dead_count = 0u;
    uint32_t closed_count = 0u;
    uint32_t i;

    if (tr->pid_alive_fn == NULL) {
        return 0u;
    }

    dd32_table_lock(&g);
    for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
        if (g_pid_handles[i].in_use != 0u &&
            g_pid_handles[i].closing == 0u &&
            g_pid_handles[i].refcount == 0u) {
            snap[snap_count].slot = i;
            snap[snap_count].pid = g_pid_handles[i].pid;
            snap[snap_count].handle = g_pid_handles[i].handle;
            snap_count += 1u;
        }
    }
    dd32_table_unlock(&g);

    for (i = 0u; i < snap_count; ++i) {
        if (tr->pid_alive_fn(tr->user_ctx, snap[i].pid) == 0) {
            snap[dead_count++] = snap[i];
        }
    }
    if (dead_count == 0u) {
        return 0u;
    }

    dd32_table_lock(&g);
    for (i = 0u; i < dead_count; ++i) {
        nv9x_pid_handle_entry_t *e = &g_pid_handles[snap[i].slot];
        if (e->in_use != 0u && e->closing == 0u && e->refcount == 0u &&
            e->pid == snap[i].pid && e->handle == snap[i].handle) {
            to_close[closed_count++] = snap[i];
            memset(e, 0, sizeof(*e));
        }
    }
    dd32_table_unlock(&g);

    if (tr->close_fn != NULL) {
        for (i = 0u; i < closed_count; ++i) {
            tr->close_fn(tr->user_ctx, to_close[i].pid, to_close[i].handle);
        }
    }
    return closed_count;
}

static uintptr_t dd32_open_or_find_handle(uint32_t pid, int take_ref)
{
    nv9x_table_guard_t g;
    nv9x_dd32_vxd_transport_t tr;
    uint32_t i;
    uint32_t free_slot = NV9X_DD32_MAX_PID_HANDLES;
    uintptr_t h;
    uintptr_t existing = 0u;
    int closing_hit = 0;

    /* Kernel PID 0 is reserved exclusively for Ring-0 internal BOs. */
    if (pid == 0u) {
        return 0u;
    }

    dd32_table_lock(&g);
    tr = g.tr;
    for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
        if (g_pid_handles[i].in_use != 0u) {
            if (g_pid_handles[i].pid == pid) {
                if (g_pid_handles[i].closing != 0u) {
                    closing_hit = 1;
                } else {
                    if (take_ref) {
                        g_pid_handles[i].refcount += 1u;
                    }
                    existing = g_pid_handles[i].handle;
                }
                break;
            }
        } else if (free_slot == NV9X_DD32_MAX_PID_HANDLES) {
            free_slot = i;
        }
    }
    dd32_table_unlock(&g);

    if (closing_hit) {
        return 0u;
    }
    if (existing != 0u) {
        return existing;
    }
    if (tr.open_fn == NULL) {
        return 0u;
    }

    if (free_slot == NV9X_DD32_MAX_PID_HANDLES) {
        if (dd32_reap_dead_pids(&tr) == 0u) {
            return 0u;
        }
        dd32_table_lock(&g);
        for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
            if (g_pid_handles[i].in_use != 0u) {
                if (g_pid_handles[i].pid == pid) {
                    if (g_pid_handles[i].closing != 0u) {
                        closing_hit = 1;
                    } else {
                        if (take_ref) {
                            g_pid_handles[i].refcount += 1u;
                        }
                        existing = g_pid_handles[i].handle;
                    }
                    break;
                }
            } else if (free_slot == NV9X_DD32_MAX_PID_HANDLES) {
                free_slot = i;
            }
        }
        dd32_table_unlock(&g);

        if (closing_hit) {
            return 0u;
        }
        if (existing != 0u) {
            return existing;
        }
        if (free_slot == NV9X_DD32_MAX_PID_HANDLES) {
            return 0u;
        }
    }

    h = tr.open_fn(tr.user_ctx, pid);
    if (h == 0u || h == (uintptr_t)-1) {
        return 0u;
    }

    /* Re-lock and re-check against concurrent open/close/exhaustion. */
    dd32_table_lock(&g);
    free_slot = NV9X_DD32_MAX_PID_HANDLES;
    for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
        if (g_pid_handles[i].in_use != 0u) {
            if (g_pid_handles[i].pid == pid) {
                if (g_pid_handles[i].closing != 0u) {
                    closing_hit = 1;
                } else {
                    if (take_ref) {
                        g_pid_handles[i].refcount += 1u;
                    }
                    existing = g_pid_handles[i].handle;
                }
                break;
            }
        } else if (free_slot == NV9X_DD32_MAX_PID_HANDLES) {
            free_slot = i;
        }
    }
    if (closing_hit == 0 && existing == 0u && free_slot < NV9X_DD32_MAX_PID_HANDLES) {
        g_pid_handles[free_slot].pid = pid;
        g_pid_handles[free_slot].handle = h;
        g_pid_handles[free_slot].refcount = take_ref ? 1u : 0u;
        g_pid_handles[free_slot].closing = 0u;
        g_pid_handles[free_slot].in_use = 1u;
        dd32_table_unlock(&g);
        return h;
    }
    dd32_table_unlock(&g);

    /* Duplicate open lost the race or table filled concurrently; close outside lock. */
    if (tr.close_fn != NULL) {
        tr.close_fn(tr.user_ctx, pid, h);
    }
    return closing_hit ? 0u : existing;
}

uintptr_t nv9x_dd32_get_vxd_handle(uint32_t pid)
{
    return dd32_open_or_find_handle(pid, 0);
}

uintptr_t nv9x_dd32_acquire_vxd_handle(uint32_t pid)
{
    return dd32_open_or_find_handle(pid, 1);
}

void nv9x_dd32_release_vxd_handle(uint32_t pid, uintptr_t handle)
{
    nv9x_table_guard_t g;
    uint32_t i;
    int do_close = 0;

    if (pid == 0u || handle == 0u) {
        return;
    }

    dd32_table_lock(&g);
    for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
        nv9x_pid_handle_entry_t *e = &g_pid_handles[i];
        if (e->in_use != 0u && e->pid == pid && e->handle == handle) {
            if (e->refcount > 0u) {
                e->refcount -= 1u;
            }
            if (e->refcount == 0u && e->closing != 0u) {
                memset(e, 0, sizeof(*e));
                do_close = 1;
            }
            break;
        }
    }
    dd32_table_unlock(&g);

    if (do_close && g.tr.close_fn != NULL) {
        g.tr.close_fn(g.tr.user_ctx, pid, handle);
    }
}

int nv9x_dd32_close_vxd_handle(uint32_t pid)
{
    nv9x_table_guard_t g;
    uint32_t i;
    int found = 0;
    int do_close = 0;
    uintptr_t h = 0u;

    if (pid == 0u) {
        return -1;
    }

    dd32_table_lock(&g);
    for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
        nv9x_pid_handle_entry_t *e = &g_pid_handles[i];
        if (e->in_use != 0u && e->pid == pid && e->closing == 0u) {
            found = 1;
            e->closing = 1u;
            if (e->refcount == 0u) {
                h = e->handle;
                memset(e, 0, sizeof(*e));
                do_close = 1;
            }
            break;
        }
    }
    dd32_table_unlock(&g);

    if (do_close && g.tr.close_fn != NULL) {
        g.tr.close_fn(g.tr.user_ctx, pid, h);
    }
    return found ? 0 : -1;
}

int nv9x_dd32_is_vxd_handle_open(uint32_t pid)
{
    nv9x_table_guard_t g;
    uint32_t i;
    int open = 0;

    if (pid == 0u) {
        return 0;
    }

    dd32_table_lock(&g);
    for (i = 0u; i < NV9X_DD32_MAX_PID_HANDLES; ++i) {
        if (g_pid_handles[i].in_use != 0u &&
            g_pid_handles[i].closing == 0u &&
            g_pid_handles[i].pid == pid) {
            open = 1;
            break;
        }
    }
    dd32_table_unlock(&g);
    return open;
}

int nv9x_dd32_ioctl(uint32_t pid, uint32_t code,
                    const void *in_buf, uint32_t in_len,
                    void *out_buf, uint32_t out_len,
                    uint32_t *bytes_ret)
{
    nv9x_dd32_vxd_transport_t tr;
    uintptr_t h;
    int rc;

    dd32_snapshot_transport(&tr);
    if (tr.ioctl_fn == NULL) {
        return -1;
    }
    h = nv9x_dd32_acquire_vxd_handle(pid);
    if (h == 0u) {
        return -1;
    }
    rc = tr.ioctl_fn(tr.user_ctx, pid, h,
                     code, in_buf, in_len,
                     out_buf, out_len, bytes_ret);
    nv9x_dd32_release_vxd_handle(pid, h);
    return rc;
}

/* ------------------------------------------------------------------ */
/* Internal Helpers                                                   */
/* ------------------------------------------------------------------ */

static void set_handled(uint32_t *out_ddhal_rc)
{
    if (out_ddhal_rc != NULL) {
        *out_ddhal_rc = NV9X_DDHAL_DRIVER_HANDLED;
    }
}

static uint32_t align_up_256(uint64_t val)
{
    return (uint32_t)((val + 255ULL) & ~255ULL);
}

static uint32_t dd_clamped_vram_mb(const nv9x_config_t *cfg)
{
    uint32_t mb = (cfg != NULL) ? cfg->reported_vram_mb : NV9X_DD32_DEF_VRAM_MB;

    if (mb == 0u) {
        mb = NV9X_DD32_DEF_VRAM_MB;
    }
    if (mb < NV9X_DD32_MIN_VRAM_MB) {
        mb = NV9X_DD32_MIN_VRAM_MB;
    }
    if (mb > NV9X_DD32_MAX_VRAM_MB) {
        mb = NV9X_DD32_MAX_VRAM_MB;
    }
    return mb;
}

static uint64_t dd_capped_vram_total_bytes(const nv9x_dd_ctx_t *ctx)
{
    uint64_t cap = (uint64_t)dd_clamped_vram_mb(&ctx->cfg) * 1024ULL * 1024ULL;

    if (ctx->hw_caps.vram_total_bytes > 0ULL &&
        ctx->hw_caps.vram_total_bytes < cap) {
        cap = ctx->hw_caps.vram_total_bytes;
    }
    /* Strict guard: bit 31 must never be set (max 512 MB = 0x20000000). */
    if (cap > 0x20000000ULL) {
        cap = 0x20000000ULL;
    }
    return cap;
}

static uint32_t dd_choose_heap(uint32_t caps)
{
    if ((caps & (NV9X_DDSCAPS_PRIMARYSURFACE | NV9X_DDSCAPS_FLIP |
                 NV9X_DDSCAPS_BACKBUFFER | NV9X_DDSCAPS_FRONTBUFFER)) != 0u) {
        return NV9X_HEAP_BAR1_FLIP;
    }
    if ((caps & (NV9X_DDSCAPS_TEXTURE | NV9X_DDSCAPS_ZBUFFER |
                 NV9X_DDSCAPS_3DDEVICE)) != 0u) {
        return NV9X_HEAP_VRAM_ONLY;
    }
    return NV9X_HEAP_BAR1_LOCKABLE;
}

static int dd_is_dxt_fourcc(uint32_t fourcc)
{
    return (fourcc == NV9X_FOURCC_DXT1 || fourcc == NV9X_FOURCC_DXT2 ||
            fourcc == NV9X_FOURCC_DXT3 || fourcc == NV9X_FOURCC_DXT4 ||
            fourcc == NV9X_FOURCC_DXT5);
}

static int dd_is_yuv_overlay_fourcc(uint32_t fourcc)
{
    return (fourcc == NV9X_FOURCC_YUY2 || fourcc == NV9X_FOURCC_UYVY);
}

static int dd_compute_layout(const nv9x_dd_surface_desc_t *desc,
                             uint32_t *out_bpp,
                             uint32_t *out_pitch,
                             uint64_t *out_size)
{
    uint64_t min_row;
    uint64_t pitch;
    uint64_t rows;
    uint64_t total;
    uint32_t bpp;

    if (desc == NULL || desc->width == 0u || desc->height == 0u) {
        return -1;
    }
    if (desc->width > 16384u || desc->height > 16384u) {
        return -1;
    }

    if (dd_is_dxt_fourcc(desc->fourcc)) {
        uint64_t bw = ((uint64_t)desc->width + 3ULL) / 4ULL;
        uint64_t bh = ((uint64_t)desc->height + 3ULL) / 4ULL;
        uint64_t bsize = (desc->fourcc == NV9X_FOURCC_DXT1) ? 8ULL : 16ULL;
        bpp = (desc->fourcc == NV9X_FOURCC_DXT1) ? 4u : 8u;
        min_row = bw * bsize;
        rows = bh;
    } else if (dd_is_yuv_overlay_fourcc(desc->fourcc)) {
        bpp = 16u;
        min_row = (uint64_t)desc->width * 2ULL;
        rows = (uint64_t)desc->height;
    } else if (desc->fourcc == 0u) {
        if (desc->bpp != 8u && desc->bpp != 16u &&
            desc->bpp != 24u && desc->bpp != 32u) {
            return -1;
        }
        bpp = desc->bpp;
        min_row = (uint64_t)desc->width * (uint64_t)(bpp / 8u);
        rows = (uint64_t)desc->height;
    } else {
        return -1;
    }

    if ((uint64_t)desc->pitch > min_row) {
        min_row = (uint64_t)desc->pitch;
    }
    pitch = (uint64_t)align_up_256(min_row);
    total = pitch * rows;
    if (total == 0ULL || total > 0x20000000ULL) {
        return -1;
    }

    if (out_bpp != NULL) {
        *out_bpp = bpp;
    }
    if (out_pitch != NULL) {
        *out_pitch = (uint32_t)pitch;
    }
    if (out_size != NULL) {
        *out_size = total;
    }
    return 0;
}

static uint32_t dd_format_902d(uint32_t bpp)
{
    if (bpp == 16u) {
        return NV902D_FMT_R5G6B5;
    }
    if (bpp == 8u) {
        return NV902D_FMT_Y8;
    }
    return NV902D_FMT_A8R8G8B8;
}

static void dd_record_pb(nv9x_dd_ctx_t *ctx, const uint32_t *words, uint32_t count)
{
    if (count > NV9X_DD32_PB_CAP_DWORDS) {
        count = NV9X_DD32_PB_CAP_DWORDS;
    }
    if (count > 0u) {
        memcpy(ctx->last_pb, words, (size_t)count * sizeof(uint32_t));
    }
    ctx->last_pb_dwords = count;
}

static int dd_submit_pb(nv9x_dd_ctx_t *ctx, const uint32_t *words,
                        uint32_t count, uint64_t *out_fence)
{
    nv9x_chan_submit_req_t req;
    uint32_t ret_bytes = 0u;
    int rc;

    if (ctx->chan_handle == 0u || count == 0u) {
        return -1;
    }
    memset(&req, 0, sizeof(req));
    req.cmd_user_ptr = (uint64_t)(uintptr_t)words;
    req.chan_handle = ctx->chan_handle;
    req.num_dwords = count;

    rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_CHAN_SUBMIT,
                         &req, (uint32_t)sizeof(req),
                         &req, (uint32_t)sizeof(req), &ret_bytes);
    if (rc != 0) {
        return rc;
    }

    dd_record_pb(ctx, words, count);
    ctx->last_fence = req.fence_out;
    if (out_fence != NULL) {
        *out_fence = req.fence_out;
    }
    return 0;
}

int nv9x_dd32_emit_ce_copy(nv9x_dd_ctx_t *ctx,
                           uint32_t src_handle, uint64_t src_va, uint64_t src_off,
                           uint32_t dst_handle, uint64_t dst_va, uint64_t dst_off,
                           uint64_t size, uint64_t *out_dma_fence)
{
    nv9x_dma_copy_req_t req;
    nv9x_pb_t pb;
    uint32_t pb_buf[16];
    uint32_t offs[4];
    uint32_t dims[2];
    uint32_t launch;
    uint32_t ret_bytes = 0u;
    uint64_t sva = src_va + src_off;
    uint64_t dva = dst_va + dst_off;
    int rc;

    if (ctx == NULL || size == 0ULL || size > 0xFFFFFFFFULL) {
        return -1;
    }

    memset(&req, 0, sizeof(req));
    req.src_handle = src_handle;
    req.dst_handle = dst_handle;
    req.src_off = src_off;
    req.dst_off = dst_off;
    req.size = size;

    rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_DMA_COPY,
                         &req, (uint32_t)sizeof(req),
                         &req, (uint32_t)sizeof(req), &ret_bytes);
    if (rc != 0) {
        return rc;
    }

    /* Record exact AMPERE_DMA_COPY_B (0xC7B5, never 0xC8B5) packet emitted. */
    offs[0] = (uint32_t)(sva >> 32);
    offs[1] = (uint32_t)(sva & 0xFFFFFFFFu);
    offs[2] = (uint32_t)(dva >> 32);
    offs[3] = (uint32_t)(dva & 0xFFFFFFFFu);
    dims[0] = (uint32_t)size;
    dims[1] = 1u;
    launch = NVC7B5_LAUNCH_XFER_NON_PIPELINED |
             NVC7B5_LAUNCH_FLUSH_ENABLE |
             NVC7B5_LAUNCH_SRC_LAYOUT_PITCH |
             NVC7B5_LAUNCH_DST_LAYOUT_PITCH |
             NVC7B5_LAUNCH_SRC_TYPE_VIRTUAL |
             NVC7B5_LAUNCH_DST_TYPE_VIRTUAL;

    nv9x_pb_init(&pb, pb_buf, 16u);
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_METH_SET_OBJECT, NV9X_CLS_CE) == 0 &&
        nv9x_pb_emit(&pb, NV9X_SUBC_CE, NVC7B5_METH_OFFSET_IN_UPPER, 4u, offs) == 0 &&
        nv9x_pb_emit(&pb, NV9X_SUBC_CE, NVC7B5_METH_LINE_LENGTH_IN, 2u, dims) == 0 &&
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NVC7B5_METH_LAUNCH_DMA, launch) == 0) {
        dd_record_pb(ctx, pb_buf, pb.count_dwords);
    }

    ctx->dma_copy_count += 1u;
    if (out_dma_fence != NULL) {
        *out_dma_fence = req.fence_out;
    }
    return 0;
}

static int dd_emit_ce_copy(nv9x_dd_ctx_t *ctx,
                           uint32_t src_handle, uint64_t src_va, uint64_t src_off,
                           uint32_t dst_handle, uint64_t dst_va, uint64_t dst_off,
                           uint64_t size, uint64_t *out_dma_fence)
{
    return nv9x_dd32_emit_ce_copy(ctx, src_handle, src_va, src_off,
                                  dst_handle, dst_va, dst_off,
                                  size, out_dma_fence);
}

int nv9x_dd32_wait_dma_fence(uint32_t pid, uint64_t fence,
                             uint32_t timeout_ms, uint32_t donotwait)
{
    nv9x_dd32_vxd_transport_t tr;

    if (fence == 0ULL) {
        return 0;
    }
    dd32_snapshot_transport(&tr);
    if (tr.wait_dma_fence_fn != NULL) {
        return tr.wait_dma_fence_fn(tr.user_ctx, pid, fence,
                                    timeout_ms, donotwait);
    }
    /*
     * When no wait_dma_fence_fn hook is supplied, NV9X_IOCTL_BO_DMA_COPY in
     * the frozen v1 ABI commits synchronously into dev->mm->cmd_ring (and
     * mm->last_fence is distinct from channel fences, so it must never be
     * passed to NV9X_IOCTL_CHAN_WAIT_FENCE).
     */
    return 0;
}

static int dd_sync_dma_fence(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                             uint32_t donotwait)
{
    int rc;

    if (surf == NULL || surf->last_dma_fence == 0ULL) {
        return 0;
    }

    rc = nv9x_dd32_wait_dma_fence(ctx->pid, surf->last_dma_fence,
                                  donotwait ? 0u : 1000u, donotwait);
    if (rc != 0) {
        return rc;
    }
    surf->last_dma_fence = 0ULL;
    return 0;
}

static int dd_sync_surface_fence(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                                 uint32_t donotwait)
{
    int dma_rc;

    if (surf == NULL) {
        return 0;
    }

    dma_rc = dd_sync_dma_fence(ctx, surf, donotwait);
    if (dma_rc != 0) {
        return dma_rc;
    }

    if (surf->last_fence == 0ULL || ctx->chan_handle == 0u) {
        return 0;
    }

    {
        nv9x_fence_req_t req;
        uint32_t ret_bytes = 0u;
        uint32_t code;
        int rc;

        memset(&req, 0, sizeof(req));
        req.chan_handle = ctx->chan_handle;
        req.fence = surf->last_fence;
        req.timeout_ms = donotwait ? 0u : 1000u;
        code = donotwait ? NV9X_IOCTL_CHAN_QUERY_FENCE : NV9X_IOCTL_CHAN_WAIT_FENCE;

        rc = nv9x_dd32_ioctl(ctx->pid, code,
                             &req, (uint32_t)sizeof(req),
                             &req, (uint32_t)sizeof(req), &ret_bytes);
        if (rc != 0) {
            return rc;
        }
        if (req.signaled == 0u) {
            return 1; /* busy */
        }
    }
    return 0;
}

static nv9x_dd_surface_t *dd_find_surface_by_id(nv9x_dd_ctx_t *ctx, uint32_t id)
{
    uint32_t i;

    if (id == 0u) {
        return NULL;
    }
    for (i = 0u; i < NV9X_DD32_MAX_SURFACES; ++i) {
        if (ctx->surfaces[i].in_use != 0u && ctx->surfaces[i].id == id) {
            return &ctx->surfaces[i];
        }
    }
    return NULL;
}

static int dd_rect_in_bounds(const nv9x_dd_rect_t *r, uint32_t max_w, uint32_t max_h)
{
    if (r == NULL || r->w == 0u || r->h == 0u) {
        return 0;
    }
    if (r->x > max_w || r->w > (max_w - r->x)) {
        return 0;
    }
    if (r->y > max_h || r->h > (max_h - r->y)) {
        return 0;
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* HAL Lifecycle & Capabilities                                       */
/* ------------------------------------------------------------------ */

int nv9x_ddraw_init(nv9x_dd_ctx_t *ctx, uint32_t pid)
{
    nv9x_caps_t caps;
    nv9x_chan_create_req_t ch_req;
    uint32_t ret_bytes = 0u;
    int rc;

    if (ctx == NULL || pid == 0u) {
        return -1;
    }

    if (ctx->cfg.reported_vram_mb == 0u) {
        nv9x_config_init_defaults(&ctx->cfg);
    }

    memset(&caps, 0, sizeof(caps));
    rc = nv9x_dd32_ioctl(pid, NV9X_IOCTL_GET_CAPS, NULL, 0u,
                         &caps, (uint32_t)sizeof(caps), &ret_bytes);
    if (rc != 0 || caps.abi_magic != NV9X_ABI_MAGIC) {
        return (rc != 0) ? rc : -1;
    }

    memset(&ch_req, 0, sizeof(ch_req));
    ch_req.cls_3d = caps.cls_3d;
    rc = nv9x_dd32_ioctl(pid, NV9X_IOCTL_CHAN_CREATE,
                         &ch_req, (uint32_t)sizeof(ch_req),
                         &ch_req, (uint32_t)sizeof(ch_req), &ret_bytes);
    if (rc != 0) {
        return rc;
    }

    ctx->pid = pid;
    ctx->hw_caps = caps;
    ctx->chan_handle = ch_req.chan_handle;
    ctx->notifier_gpu_va = ch_req.notifier_gpu_va;
    ctx->cls_3d = (caps.cls_3d != 0u) ? caps.cls_3d : NV9X_CLS_3D_AMPERE_B;
    ctx->cls_ce = NV9X_CLS_CE; /* AMPERE_DMA_COPY_B (0xC7B5), never 0xC8B5 */
    ctx->cls_2d = NV9X_CLS_2D;
    ctx->cls_disp_win = NV9X_CLS_DISP_WIN;
    ctx->next_surface_id = 1u;
    ctx->vsync_mode = ctx->cfg.d3d_vsync_mode;
    ctx->max_frame_latency = ctx->cfg.max_pending_frames;
    if (ctx->max_frame_latency < 1u) {
        ctx->max_frame_latency = 1u;
    } else if (ctx->max_frame_latency > 3u) {
        ctx->max_frame_latency = 3u;
    }
    ctx->initialized = 1u;
    return 0;
}

void nv9x_ddraw_shutdown(nv9x_dd_ctx_t *ctx)
{
    uint32_t i;

    if (ctx == NULL) {
        return;
    }
    for (i = 0u; i < NV9X_DD32_MAX_SURFACES; ++i) {
        if (ctx->surfaces[i].in_use != 0u) {
            (void)nv9x_dd_destroy_surface(ctx, &ctx->surfaces[i], NULL);
        }
    }
    if (ctx->chan_handle != 0u && ctx->pid != 0u) {
        uint32_t h = ctx->chan_handle;
        (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_CHAN_DESTROY,
                              &h, (uint32_t)sizeof(h), NULL, 0u, NULL);
        ctx->chan_handle = 0u;
    }
    ctx->initialized = 0u;
}

void nv9x_ddraw_set_config(nv9x_dd_ctx_t *ctx, const nv9x_config_t *cfg)
{
    if (ctx == NULL || cfg == NULL) {
        return;
    }
    ctx->cfg = *cfg;
    ctx->vsync_mode = cfg->d3d_vsync_mode;
    ctx->max_frame_latency = cfg->max_pending_frames;
    if (ctx->max_frame_latency < 1u) {
        ctx->max_frame_latency = 1u;
    } else if (ctx->max_frame_latency > 3u) {
        ctx->max_frame_latency = 3u;
    }
}

void nv9x_ddraw_build_halinfo(nv9x_dd_ctx_t *ctx, nv9x_ddhalinfo_t *out)
{
    uint64_t cap_bytes;
    uint64_t free_bytes;

    if (ctx == NULL || out == NULL) {
        return;
    }

    memset(out, 0, sizeof(*out));
    out->dwSize = (uint32_t)sizeof(*out);

    cap_bytes = dd_capped_vram_total_bytes(ctx);
    free_bytes = (cap_bytes > ctx->vram_used_bytes)
                     ? (cap_bytes - ctx->vram_used_bytes)
                     : 0ULL;
    if (ctx->hw_caps.vram_free_bytes > 0ULL &&
        ctx->hw_caps.vram_free_bytes < free_bytes) {
        free_bytes = ctx->hw_caps.vram_free_bytes;
    }

    out->caps.dwSize = (uint32_t)sizeof(out->caps);
    out->caps.dwCaps = NV9X_DDCAPS_3D |
                       NV9X_DDCAPS_BLT |
                       NV9X_DDCAPS_BLTSTRETCH |
                       NV9X_DDCAPS_BLTCOLORFILL |
                       NV9X_DDCAPS_COLORKEY |
                       NV9X_DDCAPS_OVERLAY |
                       NV9X_DDCAPS_OVERLAYSTRETCH |
                       NV9X_DDCAPS_READSCANLINE |
                       NV9X_DDCAPS_CANBLTSYSMEM;
    out->caps.dwCaps2 = NV9X_DDCAPS2_WIDESURFACES |
                        NV9X_DDCAPS2_PRIMARYGAMMA |
                        NV9X_DDCAPS2_CANRENDERWINDOWED |
                        NV9X_DDCAPS2_FLIPINTERVAL |
                        NV9X_DDCAPS2_FLIPNOVSYNC;
    out->caps.dwCKeyCaps = NV9X_DDCKEYCAPS_SRCBLT |
                           NV9X_DDCKEYCAPS_SRCOVERLAY |
                           NV9X_DDCKEYCAPS_DESTOVERLAY;
    /* Clamped strictly <= 512 MB so bit 31 (sign bit) is always 0. */
    out->caps.dwVidMemTotal = (uint32_t)(cap_bytes & 0x7FFFFFFFu);
    out->caps.dwVidMemFree = (uint32_t)(free_bytes & 0x7FFFFFFFu);
    out->caps.dwMaxVisibleOverlays = 1u;
    out->caps.dwAlignBoundarySrc = 256u;
    out->caps.dwAlignSizeSrc = 256u;
    out->caps.dwAlignBoundaryDest = 256u;
    out->caps.dwAlignSizeDest = 256u;
    out->caps.ddsCaps = NV9X_DDSCAPS_BACKBUFFER |
                        NV9X_DDSCAPS_COMPLEX |
                        NV9X_DDSCAPS_FLIP |
                        NV9X_DDSCAPS_FRONTBUFFER |
                        NV9X_DDSCAPS_OFFSCREENPLAIN |
                        NV9X_DDSCAPS_OVERLAY |
                        NV9X_DDSCAPS_PRIMARYSURFACE |
                        NV9X_DDSCAPS_TEXTURE |
                        NV9X_DDSCAPS_3DDEVICE |
                        NV9X_DDSCAPS_VIDEOMEMORY |
                        NV9X_DDSCAPS_ZBUFFER |
                        NV9X_DDSCAPS_LOCALVIDMEM;

    out->callbacks.can_create_surface = nv9x_dd_can_create_surface;
    out->callbacks.create_surface = nv9x_dd_create_surface;
    out->callbacks.wait_vblank = nv9x_dd_wait_vblank;
    out->callbacks.get_scanline = nv9x_dd_get_scanline;
    out->callbacks.destroy_surface = nv9x_dd_destroy_surface;
    out->callbacks.flip = nv9x_dd_flip;
    out->callbacks.get_flip_status = nv9x_dd_get_flip_status;
    out->callbacks.lock = nv9x_dd_lock;
    out->callbacks.unlock = nv9x_dd_unlock;
    out->callbacks.blt = nv9x_dd_blt;
    out->callbacks.update_overlay = nv9x_dd_update_overlay;
    out->callbacks.set_gamma_ramp = nv9x_dd_set_gamma_ramp;

    out->dwDisplayWidth = ctx->hw_caps.active_width;
    out->dwDisplayHeight = ctx->hw_caps.active_height;
    out->dwDisplayBpp = ctx->hw_caps.active_bpp;
    out->dwDisplayRefreshHz = ctx->hw_caps.active_refresh_hz;
    out->dwDisplayPitch = align_up_256((uint64_t)ctx->hw_caps.active_width *
                                       (uint64_t)(ctx->hw_caps.active_bpp / 8u));
}

/* ------------------------------------------------------------------ */
/* Surface Lifecycle & Lock/Unlock Staging                            */
/* ------------------------------------------------------------------ */

uint32_t nv9x_dd_can_create_surface(nv9x_dd_ctx_t *ctx,
                                    const nv9x_dd_surface_desc_t *desc,
                                    uint32_t *out_ddhal_rc)
{
    uint64_t byte_size = 0ULL;
    uint64_t cap_bytes;

    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u || desc == NULL) {
        return NV9X_DDERR_INVALIDPARAMS;
    }
    if ((desc->caps & NV9X_DDSCAPS_SYSTEMMEMORY) != 0u) {
        return NV9X_DDERR_UNSUPPORTED;
    }
    if (dd_compute_layout(desc, NULL, NULL, &byte_size) != 0) {
        return NV9X_DDERR_INVALIDPARAMS;
    }
    cap_bytes = dd_capped_vram_total_bytes(ctx);
    if (byte_size > cap_bytes) {
        return NV9X_DDERR_OUTOFVIDEOMEMORY;
    }
    return NV9X_DD_OK;
}

uint32_t nv9x_dd_create_surface(nv9x_dd_ctx_t *ctx,
                                const nv9x_dd_surface_desc_t *desc,
                                nv9x_dd_surface_t **out_surf,
                                uint32_t *out_ddhal_rc)
{
    uint32_t bpp = 0u;
    uint32_t pitch = 0u;
    uint64_t byte_size = 0ULL;
    uint32_t heap;
    uint32_t slot = NV9X_DD32_MAX_SURFACES;
    uint32_t i;
    nv9x_bo_alloc_req_t alloc;
    uint32_t ret_bytes = 0u;
    nv9x_dd_surface_t *s;
    int rc;

    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u || desc == NULL || out_surf == NULL) {
        return NV9X_DDERR_INVALIDPARAMS;
    }
    *out_surf = NULL;

    if ((desc->caps & NV9X_DDSCAPS_SYSTEMMEMORY) != 0u) {
        return NV9X_DDERR_UNSUPPORTED;
    }
    if (dd_compute_layout(desc, &bpp, &pitch, &byte_size) != 0) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    for (i = 0u; i < NV9X_DD32_MAX_SURFACES; ++i) {
        if (ctx->surfaces[i].in_use == 0u) {
            slot = i;
            break;
        }
    }
    if (slot == NV9X_DD32_MAX_SURFACES) {
        return NV9X_DDERR_OUTOFMEMORY;
    }

    heap = dd_choose_heap(desc->caps);
    memset(&alloc, 0, sizeof(alloc));
    alloc.heap = heap;
    alloc.size = byte_size;
    alloc.align = (heap == NV9X_HEAP_VRAM_ONLY) ? 65536u : 4096u;

    rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_ALLOC,
                         &alloc, (uint32_t)sizeof(alloc),
                         &alloc, (uint32_t)sizeof(alloc), &ret_bytes);
    if (rc != 0) {
        return NV9X_DDERR_OUTOFVIDEOMEMORY;
    }

    s = &ctx->surfaces[slot];
    memset(s, 0, sizeof(*s));
    s->in_use = 1u;
    s->id = ctx->next_surface_id++;
    if (ctx->next_surface_id == 0u) {
        ctx->next_surface_id = 1u;
    }
    s->pid = ctx->pid;
    s->width = desc->width;
    s->height = desc->height;
    s->bpp = bpp;
    s->pitch = pitch;
    s->fourcc = desc->fourcc;
    s->caps = desc->caps;
    s->heap = heap;
    s->bo_handle = alloc.handle;
    s->gpu_va = alloc.gpu_va;
    s->vram_off = alloc.vram_off;
    s->byte_size = byte_size;
    s->cpu_ptr = (heap == NV9X_HEAP_VRAM_ONLY) ? 0ULL : alloc.cpu_ptr;
    s->in_high_vram = (heap == NV9X_HEAP_VRAM_ONLY ||
                       alloc.vram_off >= (uint64_t)NV9X_HIGH_VRAM_OFF) ? 1u : 0u;

    if ((desc->caps & NV9X_DDSCAPS_PRIMARYSURFACE) != 0u) {
        ctx->current_primary_id = s->id;
    }
    ctx->vram_used_bytes += byte_size;
    *out_surf = s;
    return NV9X_DD_OK;
}

static void dd_release_bounce_bo(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf)
{
    nv9x_bo_free_req_t freq;

    if (surf->bounce_bo_handle == 0u) {
        return;
    }
    memset(&freq, 0, sizeof(freq));
    freq.handle = surf->bounce_bo_handle;
    (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_UNMAP,
                          &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
    (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_FREE,
                          &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
    surf->bounce_bo_handle = 0u;
    surf->bounce_gpu_va = 0ULL;
    surf->bounce_vram_off = 0ULL;
    surf->bounce_size = 0ULL;
    surf->bounce_cpu_ptr = 0ULL;
    surf->bounce_readback_pending = 0u;
    surf->bounce_upload_pending = 0u;
}

uint32_t nv9x_dd_destroy_surface(nv9x_dd_ctx_t *ctx,
                                 nv9x_dd_surface_t *surf,
                                 uint32_t *out_ddhal_rc)
{
    nv9x_bo_free_req_t freq;
    int sync_rc;

    set_handled(out_ddhal_rc);
    if (ctx == NULL || surf == NULL || surf->in_use == 0u) {
        return NV9X_DDERR_INVALIDOBJECT;
    }

    /* Fail closed rather than freeing surf/bounce BOs under an in-flight DMA. */
    sync_rc = dd_sync_surface_fence(ctx, surf, 0u);
    if (sync_rc != 0) {
        return (sync_rc > 0) ? NV9X_DDERR_WASSTILLDRAWING : NV9X_DDERR_GENERIC;
    }

    if (surf->bounce_bo_handle != 0u) {
        dd_release_bounce_bo(ctx, surf);
    }

    if (surf->bo_handle != 0u) {
        memset(&freq, 0, sizeof(freq));
        freq.handle = surf->bo_handle;
        (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_FREE,
                              &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
    }

    if (ctx->vram_used_bytes >= surf->byte_size) {
        ctx->vram_used_bytes -= surf->byte_size;
    } else {
        ctx->vram_used_bytes = 0ULL;
    }
    if (ctx->current_primary_id == surf->id) {
        ctx->current_primary_id = 0u;
    }
    memset(surf, 0, sizeof(*surf));
    return NV9X_DD_OK;
}

uint32_t nv9x_dd_lock(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                      uint32_t flags, void **out_ptr, uint32_t *out_pitch,
                      uint32_t *out_ddhal_rc)
{
    uint32_t donotwait = ((flags & NV9X_DDLOCK_DONOTWAIT) != 0u) ? 1u : 0u;
    uint32_t ret_bytes = 0u;
    int sync_rc;

    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u || surf == NULL ||
        surf->in_use == 0u || out_ptr == NULL) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    sync_rc = dd_sync_surface_fence(ctx, surf, donotwait);
    if (sync_rc > 0) {
        return NV9X_DDERR_WASSTILLDRAWING;
    }
    if (sync_rc < 0) {
        return NV9X_DDERR_GENERIC;
    }

    if (surf->in_high_vram != 0u) {
        if (surf->lock_count == 0u) {
            /* Prior deferred upload completed during sync_surface_fence; release now. */
            if (surf->bounce_bo_handle != 0u && surf->bounce_upload_pending != 0u) {
                dd_release_bounce_bo(ctx, surf);
            }

            if (surf->bounce_bo_handle != 0u && surf->bounce_readback_pending != 0u) {
                /*
                 * A prior Lock submitted a 0xC7B5 readback that returned busy/error
                 * and kept the bounce BO attached. Now that last_dma_fence signaled,
                 * reuse the already-read-back bounce buffer without a second copy.
                 */
                surf->bounce_readback_pending = 0u;
                surf->lock_flags = flags;
            } else {
                nv9x_bo_alloc_req_t alloc;
                nv9x_bo_map_req_t mreq;
                nv9x_bo_free_req_t freq;
                int rc;

                memset(&alloc, 0, sizeof(alloc));
                alloc.heap = NV9X_HEAP_BAR1_LOCKABLE;
                alloc.size = surf->byte_size;
                alloc.align = 4096u;
                rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_ALLOC,
                                     &alloc, (uint32_t)sizeof(alloc),
                                     &alloc, (uint32_t)sizeof(alloc), &ret_bytes);
                if (rc != 0) {
                    return NV9X_DDERR_OUTOFVIDEOMEMORY;
                }

                memset(&mreq, 0, sizeof(mreq));
                mreq.handle = alloc.handle;
                rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_MAP,
                                     &mreq, (uint32_t)sizeof(mreq),
                                     &mreq, (uint32_t)sizeof(mreq), &ret_bytes);
                if (rc != 0) {
                    memset(&freq, 0, sizeof(freq));
                    freq.handle = alloc.handle;
                    (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_FREE,
                                          &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
                    return NV9X_DDERR_GENERIC;
                }

                /*
                 * Bounce-buffer readback policy:
                 *   READONLY -> readback YES, upload NO
                 *   WRITEONLY -> readback NO, upload YES
                 *   R/W + DISCARDCONTENTS -> readback NO, upload YES
                 *   R/W (no DISCARD) -> readback YES, upload YES
                 */
                if ((flags & NV9X_DDLOCK_WRITEONLY) == 0u &&
                    (flags & NV9X_DDLOCK_DISCARDCONTENTS) == 0u) {
                    uint64_t dma_fence = 0ULL;
                    int dma_sync_rc;

                    rc = dd_emit_ce_copy(ctx,
                                         surf->bo_handle, surf->gpu_va, 0ULL,
                                         alloc.handle, mreq.gpu_va, 0ULL,
                                         surf->byte_size, &dma_fence);
                    if (rc != 0) {
                        /* Copy was not submitted; safe to release bounce BO now. */
                        memset(&freq, 0, sizeof(freq));
                        freq.handle = alloc.handle;
                        (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_UNMAP,
                                              &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
                        (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_FREE,
                                              &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
                        return NV9X_DDERR_GENERIC;
                    }

                    /*
                     * DMA is now in flight targeting alloc.handle. Attach it to
                     * surf BEFORE waiting so a busy/error sync never unmaps or
                     * frees the bounce BO under an active GPU DMA write.
                     */
                    surf->bounce_bo_handle = alloc.handle;
                    surf->bounce_gpu_va = mreq.gpu_va;
                    surf->bounce_vram_off = alloc.vram_off;
                    surf->bounce_size = surf->byte_size;
                    surf->bounce_cpu_ptr = mreq.cpu_ptr;
                    surf->lock_flags = flags;
                    surf->last_dma_fence = dma_fence;
                    surf->bounce_readback_pending = 1u;
                    surf->bounce_upload_pending = 0u;

                    dma_sync_rc = dd_sync_dma_fence(ctx, surf, donotwait);
                    if (dma_sync_rc != 0) {
                        return (dma_sync_rc > 0) ? NV9X_DDERR_WASSTILLDRAWING
                                                 : NV9X_DDERR_GENERIC;
                    }
                    surf->bounce_readback_pending = 0u;
                } else {
                    surf->bounce_bo_handle = alloc.handle;
                    surf->bounce_gpu_va = mreq.gpu_va;
                    surf->bounce_vram_off = alloc.vram_off;
                    surf->bounce_size = surf->byte_size;
                    surf->bounce_cpu_ptr = mreq.cpu_ptr;
                    surf->lock_flags = flags;
                    surf->bounce_readback_pending = 0u;
                    surf->bounce_upload_pending = 0u;
                }
            }
        }
        surf->lock_count += 1u;
        *out_ptr = (void *)(uintptr_t)surf->bounce_cpu_ptr;
    } else {
        if (surf->lock_count == 0u) {
            nv9x_bo_map_req_t mreq;
            int rc;

            memset(&mreq, 0, sizeof(mreq));
            mreq.handle = surf->bo_handle;
            rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_MAP,
                                 &mreq, (uint32_t)sizeof(mreq),
                                 &mreq, (uint32_t)sizeof(mreq), &ret_bytes);
            if (rc != 0) {
                return NV9X_DDERR_GENERIC;
            }
            surf->cpu_ptr = mreq.cpu_ptr;
            surf->lock_flags = flags;
        }
        surf->lock_count += 1u;
        *out_ptr = (void *)(uintptr_t)surf->cpu_ptr;
    }

    if (out_pitch != NULL) {
        *out_pitch = surf->pitch;
    }
    return NV9X_DD_OK;
}

uint32_t nv9x_dd_unlock(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                        uint32_t *out_ddhal_rc)
{
    uint32_t ret_dd = NV9X_DD_OK;

    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u || surf == NULL || surf->in_use == 0u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }
    if (surf->lock_count == 0u) {
        return NV9X_DDERR_NOTLOCKED;
    }

    surf->lock_count -= 1u;
    if (surf->lock_count > 0u) {
        return NV9X_DD_OK;
    }

    if (surf->in_high_vram != 0u && surf->bounce_bo_handle != 0u) {
        if ((surf->lock_flags & NV9X_DDLOCK_READONLY) == 0u) {
            uint64_t dma_fence = 0ULL;
            if (dd_emit_ce_copy(ctx,
                                surf->bounce_bo_handle, surf->bounce_gpu_va, 0ULL,
                                surf->bo_handle, surf->gpu_va, 0ULL,
                                surf->bounce_size, &dma_fence) != 0) {
                ret_dd = NV9X_DDERR_GENERIC;
            } else {
                surf->last_dma_fence = dma_fence;
                surf->bounce_upload_pending = 1u;
            }
        }

        /*
         * Ensure any in-flight DMA copy reading/writing bounce_bo_handle
         * completes before unmap/free; if wait fails, fail closed keeping the
         * bounce BO attached so it is never freed under an active DMA.
         */
        if (surf->last_dma_fence != 0ULL && dd_sync_dma_fence(ctx, surf, 0u) != 0) {
            surf->lock_flags = 0u;
            return NV9X_DDERR_GENERIC;
        }

        dd_release_bounce_bo(ctx, surf);
    } else if (surf->bo_handle != 0u) {
        nv9x_bo_free_req_t freq;
        memset(&freq, 0, sizeof(freq));
        freq.handle = surf->bo_handle;
        (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_UNMAP,
                              &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
    }

    surf->lock_flags = 0u;
    return ret_dd;
}

/* ------------------------------------------------------------------ */
/* 2D Blt (0x902D FERMI_TWOD_A / 0xC7B5 AMPERE_DMA_COPY_B)            */
/* ------------------------------------------------------------------ */

uint32_t nv9x_dd_blt(nv9x_dd_ctx_t *ctx, const nv9x_dd_blt_params_t *params,
                     uint32_t *out_ddhal_rc)
{
    nv9x_dd_surface_t *dst;
    nv9x_dd_surface_t *src;
    nv9x_pb_t pb;
    uint32_t pb_buf[64];
    uint32_t dst_fmt[2];
    uint32_t dst_geom[5];
    uint64_t fence = 0ULL;
    int is_colorfill;
    int has_src_key;
    int has_dst_key;

    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u || params == NULL ||
        params->dst == NULL || params->dst->in_use == 0u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    dst = params->dst;
    src = params->src;
    if (!dd_rect_in_bounds(&params->dst_rect, dst->width, dst->height)) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    is_colorfill = ((params->flags & NV9X_DDBLT_COLORFILL) != 0u);
    has_src_key = ((params->flags & (NV9X_DDBLT_KEYSRC | NV9X_DDBLT_KEYSRCOVERRIDE)) != 0u);
    has_dst_key = ((params->flags & (NV9X_DDBLT_KEYDEST | NV9X_DDBLT_KEYDESTOVERRIDE)) != 0u);

    /*
     * FERMI_TWOD_A (0x902D) exposes only a source color-key register; never
     * write a destination color key into NV902D_METH_SET_COLOR_KEY. Reject
     * even when KEYSRC is also set until a 3D pass backs DESTBLT in Task 12.
     */
    if (has_dst_key) {
        return NV9X_DDERR_UNSUPPORTED;
    }

    if (!is_colorfill) {
        if (src == NULL || src->in_use == 0u) {
            return NV9X_DDERR_INVALIDPARAMS;
        }
        if (!dd_rect_in_bounds(&params->src_rect, src->width, src->height)) {
            return NV9X_DDERR_INVALIDPARAMS;
        }
    }

    /* Ensure prior DMA/channel work on dst (and src) completed before dependent blit. */
    {
        uint32_t donotwait = ((params->flags & NV9X_DDBLT_DONOTWAIT) != 0u) ? 1u : 0u;
        int sync_rc = dd_sync_surface_fence(ctx, dst, donotwait);
        if (sync_rc != 0) {
            return (sync_rc > 0) ? NV9X_DDERR_WASSTILLDRAWING : NV9X_DDERR_GENERIC;
        }
        if (!is_colorfill && src != dst) {
            sync_rc = dd_sync_surface_fence(ctx, src, donotwait);
            if (sync_rc != 0) {
                return (sync_rc > 0) ? NV9X_DDERR_WASSTILLDRAWING : NV9X_DDERR_GENERIC;
            }
            if (src->bounce_bo_handle != 0u && src->lock_count == 0u &&
                src->bounce_upload_pending != 0u) {
                dd_release_bounce_bo(ctx, src);
            }
        }
        /* Overwriting dst invalidates any cached idle readback bounce buffer. */
        if (dst->bounce_bo_handle != 0u && dst->lock_count == 0u) {
            dd_release_bounce_bo(ctx, dst);
        }
    }

    if (!is_colorfill) {
        /* Fast path: full-surface unkeyed equal-size copy involving High VRAM uses 0xC7B5 CE. */
        if (!has_src_key &&
            src->in_high_vram != 0u && dst->in_high_vram != 0u &&
            params->src_rect.x == 0u && params->src_rect.y == 0u &&
            params->dst_rect.x == 0u && params->dst_rect.y == 0u &&
            params->src_rect.w == src->width && params->src_rect.h == src->height &&
            params->dst_rect.w == dst->width && params->dst_rect.h == dst->height &&
            src->pitch == dst->pitch && src->byte_size == dst->byte_size &&
            src->bpp == dst->bpp) {
            uint64_t dma_fence = 0ULL;
            if (dd_emit_ce_copy(ctx,
                                src->bo_handle, src->gpu_va, 0ULL,
                                dst->bo_handle, dst->gpu_va, 0ULL,
                                dst->byte_size, &dma_fence) != 0) {
                return NV9X_DDERR_GENERIC;
            }
            src->last_dma_fence = dma_fence;
            dst->last_dma_fence = dma_fence;
            ctx->blit_count += 1u;
            return NV9X_DD_OK;
        }
    }

    dst_fmt[0] = dd_format_902d(dst->bpp);
    dst_fmt[1] = NV902D_LAYOUT_PITCH;
    dst_geom[0] = dst->pitch;
    dst_geom[1] = dst->width;
    dst_geom[2] = dst->height;
    dst_geom[3] = (uint32_t)(dst->gpu_va >> 32);
    dst_geom[4] = (uint32_t)(dst->gpu_va & 0xFFFFFFFFu);

    nv9x_pb_init(&pb, pb_buf, 64u);
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV9X_METH_SET_OBJECT, ctx->cls_2d) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_DST_FORMAT, 2u, dst_fmt) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_DST_PITCH, 5u, dst_geom) != 0) {
        return NV9X_DDERR_GENERIC;
    }

    if (is_colorfill) {
        uint32_t color_words[2];
        uint32_t rect_pts[4];

        color_words[0] = dst_fmt[0];
        color_words[1] = params->fill_color;
        rect_pts[0] = params->dst_rect.x;
        rect_pts[1] = params->dst_rect.y;
        rect_pts[2] = params->dst_rect.x + params->dst_rect.w;
        rect_pts[3] = params->dst_rect.y + params->dst_rect.h;

        if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_ROP,
                           NV9X_DD_ROP3_PATCOPY) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_OPERATION,
                           NV902D_OP_SRCCOPY) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_MODE,
                           NV902D_PRIM_MODE_RECTS) != 0 ||
            nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_SOLID_PRIM_COLOR_FMT,
                         2u, color_words) != 0 ||
            nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_X0,
                         4u, rect_pts) != 0) {
            return NV9X_DDERR_GENERIC;
        }
    } else {
        uint32_t src_fmt[2];
        uint32_t src_geom[5];
        uint32_t pfm[12];
        uint32_t sample_mode;
        uint32_t du_dx_int;
        uint32_t du_dx_frac;
        uint32_t dv_dy_int;
        uint32_t dv_dy_frac;
        int is_stretch = (params->src_rect.w != params->dst_rect.w ||
                          params->src_rect.h != params->dst_rect.h);

        src_fmt[0] = dd_format_902d(src->bpp);
        src_fmt[1] = NV902D_LAYOUT_PITCH;
        src_geom[0] = src->pitch;
        src_geom[1] = src->width;
        src_geom[2] = src->height;
        src_geom[3] = (uint32_t)(src->gpu_va >> 32);
        src_geom[4] = (uint32_t)(src->gpu_va & 0xFFFFFFFFu);

        if (nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_SRC_FORMAT, 2u, src_fmt) != 0 ||
            nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_SRC_PITCH, 5u, src_geom) != 0) {
            return NV9X_DDERR_GENERIC;
        }

        /*
         * Submit directly via chan_submit so arbitrary stretch ratios emit
         * complete FERMI_TWOD_A (0x902D) command streams on the channel.
         * NV902D_METH_SET_COLOR_KEY is strictly source color key; DSTCOLORKEY
         * is rejected above with NV9X_DDERR_UNSUPPORTED.
         */
        if (has_src_key) {
            uint32_t ckey[3];
            uint32_t key_val = ((params->flags & NV9X_DDBLT_KEYSRCOVERRIDE) != 0u)
                                   ? params->src_color_key
                                   : src->src_color_key;
            ckey[0] = NV902D_COLOR_KEY_FMT_A8R8G8B8;
            ckey[1] = key_val;
            ckey[2] = 1u;
            if (nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_COLOR_KEY_FORMAT,
                             3u, ckey) != 0) {
                return NV9X_DDERR_GENERIC;
            }
        } else {
            if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_COLOR_KEY_ENABLE,
                               0u) != 0) {
                return NV9X_DDERR_GENERIC;
            }
        }

        du_dx_int = params->src_rect.w / params->dst_rect.w;
        du_dx_frac = (uint32_t)(((uint64_t)(params->src_rect.w % params->dst_rect.w) << 32) /
                                (uint64_t)params->dst_rect.w);
        dv_dy_int = params->src_rect.h / params->dst_rect.h;
        dv_dy_frac = (uint32_t)(((uint64_t)(params->src_rect.h % params->dst_rect.h) << 32) /
                                (uint64_t)params->dst_rect.h);
        sample_mode = is_stretch ? NV902D_SAMPLE_CORNER_BILINEAR
                                 : NV902D_SAMPLE_CORNER_POINT;

        pfm[0] = params->dst_rect.x;
        pfm[1] = params->dst_rect.y;
        pfm[2] = params->dst_rect.w;
        pfm[3] = params->dst_rect.h;
        pfm[4] = du_dx_frac;
        pfm[5] = du_dx_int;
        pfm[6] = dv_dy_frac;
        pfm[7] = dv_dy_int;
        pfm[8] = 0u;
        pfm[9] = params->src_rect.x;
        pfm[10] = 0u;
        pfm[11] = params->src_rect.y;

        if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_OPERATION,
                           NV902D_OP_SRCCOPY) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_PIXELS_SAFE_OVERLAP,
                           1u) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_PIXELS_SAMPLE_MODE,
                           sample_mode) != 0 ||
            nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_PIXELS_DST_X0,
                         12u, pfm) != 0) {
            return NV9X_DDERR_GENERIC;
        }
    }

    if (dd_submit_pb(ctx, pb_buf, pb.count_dwords, &fence) != 0) {
        return NV9X_DDERR_GENERIC;
    }

    dst->last_fence = fence;
    if (src != NULL) {
        src->last_fence = fence;
    }
    ctx->blit_count += 1u;
    return NV9X_DD_OK;
}

/* ------------------------------------------------------------------ */
/* Flip, Scanline, VBlank, Gamma, and Overlay (0xC67E)                */
/* ------------------------------------------------------------------ */

uint32_t nv9x_dd_flip(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                      nv9x_dd_surface_t *target_override, uint32_t flags,
                      uint32_t *out_ddhal_rc)
{
    nv9x_dd_surface_t *target;
    nv9x_pb_t pb;
    uint32_t pb_buf[16];
    uint64_t flip_fence = 0ULL;
    int need_vsync = 0;

    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u || surf == NULL || surf->in_use == 0u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    target = target_override;
    if (target == NULL) {
        target = dd_find_surface_by_id(ctx, surf->attached_id);
    }
    if (target == NULL) {
        target = surf;
    }
    if (target->in_use == 0u) {
        return NV9X_DDERR_INVALIDOBJECT;
    }
    if (target != surf &&
        (target->width != surf->width || target->height != surf->height ||
         target->bpp != surf->bpp || target->pitch != surf->pitch ||
         target->byte_size != surf->byte_size)) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    if (target != surf) {
        uint32_t donotwait = ((flags & NV9X_DDFLIP_DONOTWAIT) != 0u) ? 1u : 0u;
        int dma_rc = dd_sync_dma_fence(ctx, target, donotwait);
        if (dma_rc != 0) {
            return (dma_rc > 0) ? NV9X_DDERR_WASSTILLDRAWING : NV9X_DDERR_GENERIC;
        }
    }

    if (ctx->cfg.d3d_vsync_mode == NV9X_VSYNC_ON) {
        need_vsync = 1;
    } else if (ctx->cfg.d3d_vsync_mode == NV9X_VSYNC_APP &&
               (flags & NV9X_DDFLIP_NOVSYNC) == 0u) {
        need_vsync = 1;
    }

    if (need_vsync) {
        uint32_t vb_rc = nv9x_dd_wait_vblank(ctx, 50u, NULL);
        if (vb_rc != NV9X_DD_OK) {
            return vb_rc;
        }
    }

    /*
     * Pure scanout-pointer flip (zero wasted full-frame 0xC7B5 copy): point
     * 0xC67E window DMA directly at target->gpu_va, then swap the backing
     * identities between surf (new frontbuffer) and target (new backbuffer).
     */
    nv9x_pb_init(&pb, pb_buf, 16u);
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NV9X_METH_SET_OBJECT,
                       ctx->cls_disp_win) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_OFFSET_UPPER,
                       (uint32_t)(target->gpu_va >> 32)) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_OFFSET_LOWER,
                       (uint32_t)(target->gpu_va & 0xFFFFFFFFu)) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_UPDATE, 1u) != 0) {
        return NV9X_DDERR_GENERIC;
    }
    if (dd_submit_pb(ctx, pb_buf, pb.count_dwords, &flip_fence) != 0) {
        return NV9X_DDERR_GENERIC;
    }

    if (target != surf) {
        uint32_t tmp_bo = surf->bo_handle;
        uint64_t tmp_va = surf->gpu_va;
        uint64_t tmp_off = surf->vram_off;
        uint64_t tmp_cpu = surf->cpu_ptr;
        uint32_t tmp_heap = surf->heap;
        uint8_t  tmp_hi = surf->in_high_vram;
        uint64_t tmp_fence = surf->last_fence;
        uint64_t tmp_dma = surf->last_dma_fence;

        surf->bo_handle = target->bo_handle;
        surf->gpu_va = target->gpu_va;
        surf->vram_off = target->vram_off;
        surf->cpu_ptr = target->cpu_ptr;
        surf->heap = target->heap;
        surf->in_high_vram = target->in_high_vram;
        surf->last_fence = target->last_fence;
        surf->last_dma_fence = target->last_dma_fence;

        target->bo_handle = tmp_bo;
        target->gpu_va = tmp_va;
        target->vram_off = tmp_off;
        target->cpu_ptr = tmp_cpu;
        target->heap = tmp_heap;
        target->in_high_vram = tmp_hi;
        target->last_fence = tmp_fence;
        target->last_dma_fence = tmp_dma;
    }

    ctx->current_primary_id = surf->id;
    ctx->last_flip_fence = flip_fence;
    ctx->flip_pending = 1u;
    ctx->flip_count += 1u;
    surf->last_fence = flip_fence;
    target->last_fence = flip_fence;

    if ((flags & NV9X_DDFLIP_WAIT) != 0u && (flags & NV9X_DDFLIP_DONOTWAIT) == 0u) {
        if (dd_sync_surface_fence(ctx, surf, 0u) != 0) {
            return NV9X_DDERR_WASSTILLDRAWING;
        }
        ctx->flip_pending = 0u;
    }
    return NV9X_DD_OK;
}

uint32_t nv9x_dd_get_flip_status(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                                 uint32_t flags, uint32_t *out_ddhal_rc)
{
    nv9x_fence_req_t req;
    uint32_t ret_bytes = 0u;
    uint64_t check_fence;
    int rc;

    (void)flags;
    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }
    check_fence = (surf != NULL && surf->last_fence > ctx->last_flip_fence)
                      ? surf->last_fence
                      : ctx->last_flip_fence;
    if (check_fence == 0ULL || ctx->chan_handle == 0u) {
        ctx->flip_pending = 0u;
        return NV9X_DD_OK;
    }

    memset(&req, 0, sizeof(req));
    req.chan_handle = ctx->chan_handle;
    req.fence = check_fence;
    rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_CHAN_QUERY_FENCE,
                         &req, (uint32_t)sizeof(req),
                         &req, (uint32_t)sizeof(req), &ret_bytes);
    if (rc != 0) {
        return NV9X_DDERR_GENERIC;
    }
    if (req.signaled == 0u) {
        return NV9X_DDERR_WASSTILLDRAWING;
    }
    ctx->flip_pending = 0u;
    return NV9X_DD_OK;
}

uint32_t nv9x_dd_get_scanline(nv9x_dd_ctx_t *ctx, uint32_t *out_scanline,
                              uint32_t *out_in_vblank, uint32_t *out_ddhal_rc)
{
    uint32_t line = 0u;
    uint32_t ret_bytes = 0u;
    int rc;

    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u || out_scanline == NULL) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_GET_SCANLINE,
                         NULL, 0u, &line, (uint32_t)sizeof(line), &ret_bytes);
    if (rc != 0) {
        return NV9X_DDERR_GENERIC;
    }
    ctx->last_scanline = line;
    *out_scanline = line;
    if (out_in_vblank != NULL) {
        *out_in_vblank = (ctx->hw_caps.active_height > 0u &&
                          line >= ctx->hw_caps.active_height) ? 1u : 0u;
    }
    return NV9X_DD_OK;
}

uint32_t nv9x_dd_wait_vblank(nv9x_dd_ctx_t *ctx, uint32_t timeout_ms,
                             uint32_t *out_ddhal_rc)
{
    uint32_t tmo = (timeout_ms == 0u) ? 50u : timeout_ms;
    int rc;

    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_WAIT_VBLANK,
                         &tmo, (uint32_t)sizeof(tmo), NULL, 0u, NULL);
    return (rc == 0) ? NV9X_DD_OK : NV9X_DDERR_GENERIC;
}

uint32_t nv9x_dd_set_gamma_ramp(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                                const nv9x_gamma_lut_t *ramp,
                                uint32_t *out_ddhal_rc)
{
    int rc;

    (void)surf;
    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u || ramp == NULL) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_SET_GAMMA_LUT,
                         ramp, (uint32_t)sizeof(*ramp), NULL, 0u, NULL);
    if (rc != 0) {
        return NV9X_DDERR_GENERIC;
    }
    ctx->gamma_count += 1u;
    return NV9X_DD_OK;
}

uint32_t nv9x_dd_update_overlay(nv9x_dd_ctx_t *ctx,
                                nv9x_dd_surface_t *src,
                                nv9x_dd_surface_t *dst,
                                const nv9x_dd_rect_t *src_rect,
                                const nv9x_dd_rect_t *dst_rect,
                                uint32_t flags, uint32_t color_key,
                                uint32_t *out_ddhal_rc)
{
    nv9x_pb_t pb;
    uint32_t pb_buf[32];
    uint64_t fence = 0ULL;
    uint32_t hide = ((flags & NV9X_DDOVER_HIDE) != 0u) ? 1u : 0u;
    uint32_t fmt_code;
    uint32_t ckey_ctrl = NVC67E_CKEY_CTRL_NONE;

    set_handled(out_ddhal_rc);
    if (ctx == NULL || ctx->initialized == 0u || src == NULL || src->in_use == 0u) {
        return NV9X_DDERR_INVALIDPARAMS;
    }

    if (!hide) {
        if (!dd_is_yuv_overlay_fourcc(src->fourcc)) {
            return NV9X_DDERR_UNSUPPORTED;
        }
        if (!dd_rect_in_bounds(src_rect, src->width, src->height)) {
            return NV9X_DDERR_INVALIDPARAMS;
        }
        if (dst_rect == NULL || dst_rect->w == 0u || dst_rect->h == 0u) {
            return NV9X_DDERR_INVALIDPARAMS;
        }
        if (dst != NULL && !dd_rect_in_bounds(dst_rect, dst->width, dst->height)) {
            return NV9X_DDERR_INVALIDPARAMS;
        }
    }

    fmt_code = (src->fourcc == NV9X_FOURCC_UYVY) ? NVC67E_FMT_UYVY : NVC67E_FMT_YUY2;
    if ((flags & NV9X_DDOVER_KEYSRC) != 0u) {
        ckey_ctrl = NVC67E_CKEY_CTRL_SRC;
    } else if ((flags & NV9X_DDOVER_KEYDEST) != 0u) {
        ckey_ctrl = NVC67E_CKEY_CTRL_DST;
    }

    nv9x_pb_init(&pb, pb_buf, 32u);
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NV9X_METH_SET_OBJECT,
                       ctx->cls_disp_win) != 0) {
        return NV9X_DDERR_GENERIC;
    }

    if (!hide) {
        uint32_t pt_in = ((src_rect->y & 0xFFFFu) << 16) | (src_rect->x & 0xFFFFu);
        uint32_t sz_in = ((src_rect->h & 0xFFFFu) << 16) | (src_rect->w & 0xFFFFu);
        uint32_t sz_out = ((dst_rect->h & 0xFFFFu) << 16) | (dst_rect->w & 0xFFFFu);
        uint32_t pt_out = ((dst_rect->y & 0xFFFFu) << 16) | (dst_rect->x & 0xFFFFu);

        if (nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_POINT_IN, pt_in) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_SIZE_IN, sz_in) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_SIZE_OUT, sz_out) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_POINT_OUT, pt_out) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_PARAMS, fmt_code) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_OFFSET_UPPER,
                           (uint32_t)(src->gpu_va >> 32)) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_OFFSET_LOWER,
                           (uint32_t)(src->gpu_va & 0xFFFFFFFFu)) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_PITCH, src->pitch) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_COLOR_KEY, color_key) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_COLOR_KEY_CTRL,
                           ckey_ctrl) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_VISIBLE, 1u) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_UPDATE, 1u) != 0) {
            return NV9X_DDERR_GENERIC;
        }
    } else {
        if (nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_SET_VISIBLE, 0u) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_DISP_WIN, NVC67E_METH_UPDATE, 1u) != 0) {
            return NV9X_DDERR_GENERIC;
        }
    }

    if (dd_submit_pb(ctx, pb_buf, pb.count_dwords, &fence) != 0) {
        return NV9X_DDERR_GENERIC;
    }

    src->last_fence = fence;
    src->overlay_visible = hide ? 0u : 1u;
    ctx->overlay_count += 1u;
    return NV9X_DD_OK;
}
