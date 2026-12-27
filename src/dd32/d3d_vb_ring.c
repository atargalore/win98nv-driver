/* SPDX-License-Identifier: MIT */
/*
 * Hardware vertex & index buffer allocator and fence-safe BAR1 WC
 * DISCARD / NOOVERWRITE ring manager.
 *
 * - Static VB/IB (!DYNAMIC): allocates in High VRAM (>= 0x10000000) and stages
 *   CPU Lock/Unlock through BAR1_LOCKABLE (0x08000000) bounce BOs via
 *   AMPERE_DMA_COPY_B (0xC7B5, never 0xC8B5), keeping in-flight bounce BOs
 *   attached on busy/error DMA sync (fail-closed, zero UAF).
 * - Dynamic VB/IB (DYNAMIC): sub-allocates 256-byte-aligned slices from the
 *   BAR1 WC ring (0x04000000..0x07FFFFFF). Tracks [start, end, fence] slices
 *   so DISCARD wraps wait on exact in-flight fences before reusing memory.
 */

#include "dd32_shared.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#define NV9X_VB_MAX_STATIC_BYTES 0x20000000u /* 512 MB cap */

/* ------------------------------------------------------------------ */
/* Helpers                                                            */
/* ------------------------------------------------------------------ */

static int vb_align_up_256(uint32_t val, uint32_t *out)
{
    if (val > UINT32_MAX - (NV9X_VB_RING_ALIGN - 1u)) {
        return -EINVAL;
    }
    *out = (val + (NV9X_VB_RING_ALIGN - 1u)) & ~(NV9X_VB_RING_ALIGN - 1u);
    return 0;
}

static void vb_release_bounce_bo(nv9x_dd_ctx_t *ctx, nv9x_hw_buf_t *buf)
{
    nv9x_bo_free_req_t freq;

    if (buf->bounce_bo_handle == 0u) {
        return;
    }
    memset(&freq, 0, sizeof(freq));
    freq.handle = buf->bounce_bo_handle;
    (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_UNMAP,
                          &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
    (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_FREE,
                          &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
    buf->bounce_bo_handle = 0u;
    buf->bounce_gpu_va = 0ULL;
    buf->bounce_vram_off = 0ULL;
    buf->bounce_size = 0ULL;
    buf->bounce_cpu_ptr = 0ULL;
    buf->bounce_readback_pending = 0u;
    buf->bounce_upload_pending = 0u;
}

static int vb_sync_chan_fence(nv9x_dd_ctx_t *ctx, uint64_t fence,
                              uint32_t donotwait)
{
    nv9x_fence_req_t req;
    uint32_t ret_bytes = 0u;
    uint32_t code;
    int rc;

    if (fence == 0ULL || ctx == NULL || ctx->chan_handle == 0u) {
        return 0;
    }

    memset(&req, 0, sizeof(req));
    req.chan_handle = ctx->chan_handle;
    req.fence = fence;
    req.timeout_ms = donotwait ? 0u : 1000u;
    code = donotwait ? NV9X_IOCTL_CHAN_QUERY_FENCE : NV9X_IOCTL_CHAN_WAIT_FENCE;

    rc = nv9x_dd32_ioctl(ctx->pid, code,
                         &req, (uint32_t)sizeof(req),
                         &req, (uint32_t)sizeof(req), &ret_bytes);
    if (rc != 0) {
        return -EIO;
    }
    if (req.signaled == 0u) {
        return -EBUSY;
    }
    return 0;
}

static int vb_sync_buf_fences(nv9x_dd_ctx_t *ctx, nv9x_hw_buf_t *buf,
                              uint32_t donotwait)
{
    if (buf->last_dma_fence != 0ULL) {
        int dma_rc = nv9x_dd32_wait_dma_fence(ctx->pid, buf->last_dma_fence,
                                              donotwait ? 0u : 1000u, donotwait);
        if (dma_rc > 0) {
            return -EBUSY;
        }
        if (dma_rc < 0) {
            return -EIO;
        }
        buf->last_dma_fence = 0ULL;
    }

    if (buf->last_fence != 0ULL) {
        int rc = vb_sync_chan_fence(ctx, buf->last_fence, donotwait);
        if (rc != 0) {
            return rc;
        }
        buf->last_fence = 0ULL;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* BAR1 Dynamic VB/IB Ring Slice Tracking                             */
/* ------------------------------------------------------------------ */

static void vb_ring_retire_completed(nv9x_vb_ring_t *r)
{
    uint32_t dst = 0u;
    uint32_t i;

    for (i = 0u; i < r->slice_count; ++i) {
        nv9x_vb_ring_slice_t *s = &r->slices[i];
        if (s->pinned != 0u || s->fence > r->completed_fence) {
            if (dst != i) {
                r->slices[dst] = *s;
            }
            dst += 1u;
        }
    }
    if (dst < r->slice_count) {
        memset(&r->slices[dst], 0,
               (size_t)(r->slice_count - dst) * sizeof(r->slices[0]));
        r->slice_count = dst;
    }
}

static int vb_ring_wait_fence(nv9x_dd_ctx_t *ctx, nv9x_vb_ring_t *r,
                              uint64_t fence, uint32_t donotwait)
{
    if (fence == 0ULL || fence <= r->completed_fence) {
        return 0;
    }

    if (r->wait_fence_fn != NULL) {
        int rc = r->wait_fence_fn(r->wait_fence_ctx, fence,
                                  donotwait ? 0u : 1000u, donotwait);
        r->wait_count += 1u;
        r->last_waited_fence = fence;
        if (rc > 0) {
            return -EBUSY;
        }
        if (rc < 0) {
            return rc;
        }
        if (fence > r->completed_fence) {
            r->completed_fence = fence;
        }
        return 0;
    }

    if (ctx != NULL && ctx->chan_handle != 0u) {
        int rc = vb_sync_chan_fence(ctx, fence, donotwait);
        r->wait_count += 1u;
        r->last_waited_fence = fence;
        if (rc != 0) {
            return rc;
        }
        if (fence > r->completed_fence) {
            r->completed_fence = fence;
        }
        return 0;
    }

    /* Fail closed: never overwrite an in-flight slice with no fence wait path. */
    return -EBUSY;
}

static uint64_t vb_ring_find_overlap(const nv9x_vb_ring_t *r,
                                     uint32_t start, uint32_t end,
                                     uint64_t ignore_owner,
                                     int *out_pinned_hit)
{
    uint64_t max_fence = 0ULL;
    uint32_t i;

    *out_pinned_hit = 0;
    for (i = 0u; i < r->slice_count; ++i) {
        const nv9x_vb_ring_slice_t *s = &r->slices[i];
        if (start < s->end && s->start < end) {
            if (ignore_owner != 0ULL && s->owner_id == ignore_owner) {
                continue;
            }
            if (s->pinned != 0u) {
                *out_pinned_hit = 1;
                return 0ULL;
            }
            if (s->fence > r->completed_fence && s->fence > max_fence) {
                max_fence = s->fence;
            }
        }
    }
    return max_fence;
}

static int vb_ring_ensure_slot(nv9x_dd_ctx_t *ctx, nv9x_vb_ring_t *r,
                               uint32_t donotwait)
{
    uint64_t min_fence = 0ULL;
    int found = 0;
    uint32_t i;
    int rc;

    vb_ring_retire_completed(r);
    if (r->slice_count < NV9X_VB_RING_MAX_SLICES) {
        return 0;
    }

    for (i = 0u; i < r->slice_count; ++i) {
        const nv9x_vb_ring_slice_t *s = &r->slices[i];
        if (s->pinned == 0u) {
            if (!found || s->fence < min_fence) {
                min_fence = s->fence;
                found = 1;
            }
        }
    }
    if (!found) {
        return -EBUSY;
    }

    rc = vb_ring_wait_fence(ctx, r, min_fence, donotwait);
    if (rc != 0) {
        return rc;
    }
    vb_ring_retire_completed(r);
    return (r->slice_count < NV9X_VB_RING_MAX_SLICES) ? 0 : -EBUSY;
}

static int vb_ring_find_own_slice(const nv9x_vb_ring_t *r,
                                  const nv9x_hw_buf_t *buf,
                                  uint32_t *out_idx)
{
    uint32_t end = buf->ring_off + buf->ring_size;
    uint32_t i;

    for (i = 0u; i < r->slice_count; ++i) {
        const nv9x_vb_ring_slice_t *s = &r->slices[i];
        if (s->owner_id == buf->owner_id &&
            s->start == buf->ring_off &&
            s->end == end) {
            *out_idx = i;
            return 1;
        }
    }
    return 0;
}

static int vb_ring_alloc_discard(nv9x_dd_ctx_t *ctx, nv9x_vb_ring_t *r,
                                 const nv9x_hw_buf_t *buf, uint32_t donotwait,
                                 uint32_t *out_off)
{
    uint32_t req_size = buf->alloc_size;
    uint32_t cand_start;
    uint32_t cand_end;
    uint64_t wait_fence;
    int pinned_hit = 0;
    int rc;

    if (req_size == 0u || (req_size & (NV9X_VB_RING_ALIGN - 1u)) != 0u ||
        req_size > r->size) {
        return -ENOMEM;
    }
    if (r->write_off > r->size) {
        return -EINVAL;
    }

    /* Subtraction avoids uint32_t wraparound when checking tail capacity. */
    if (req_size <= r->size - r->write_off) {
        cand_start = r->write_off;
    } else {
        cand_start = 0u;
    }
    cand_end = cand_start + req_size;

    vb_ring_retire_completed(r);

    wait_fence = vb_ring_find_overlap(r, cand_start, cand_end, 0ULL, &pinned_hit);
    if (pinned_hit != 0) {
        return -EBUSY;
    }
    if (wait_fence > 0ULL) {
        rc = vb_ring_wait_fence(ctx, r, wait_fence, donotwait);
        if (rc != 0) {
            return rc;
        }
        vb_ring_retire_completed(r);
        /* Defensive re-check in case callback mutated ring state. */
        wait_fence = vb_ring_find_overlap(r, cand_start, cand_end, 0ULL, &pinned_hit);
        if (pinned_hit != 0 || wait_fence > 0ULL) {
            return -EBUSY;
        }
    }

    rc = vb_ring_ensure_slot(ctx, r, donotwait);
    if (rc != 0) {
        return rc;
    }

    {
        nv9x_vb_ring_slice_t *s = &r->slices[r->slice_count++];
        s->start = cand_start;
        s->end = cand_end;
        s->fence = 0ULL;
        s->owner_id = buf->owner_id;
        s->pinned = 1u;
    }
    r->write_off = (cand_end == r->size) ? 0u : cand_end;
    *out_off = cand_start;
    return 0;
}

static int vb_ring_lock_existing(nv9x_dd_ctx_t *ctx, nv9x_vb_ring_t *r,
                                 const nv9x_hw_buf_t *buf, uint32_t donotwait,
                                 int wait_own_fence)
{
    uint32_t ring_end;
    uint32_t idx = 0u;
    uint32_t i;

    if (buf->ring_off > r->size || buf->ring_size == 0u ||
        buf->ring_size > r->size - buf->ring_off) {
        return -EINVAL;
    }
    ring_end = buf->ring_off + buf->ring_size;

    vb_ring_retire_completed(r);

    /* Never allow NOOVERWRITE/plain lock to alias another live buffer's slice. */
    for (i = 0u; i < r->slice_count; ++i) {
        const nv9x_vb_ring_slice_t *s = &r->slices[i];
        if (s->owner_id != buf->owner_id &&
            buf->ring_off < s->end && s->start < ring_end) {
            return -EBUSY;
        }
    }

    if (vb_ring_find_own_slice(r, buf, &idx)) {
        if (wait_own_fence != 0 && r->slices[idx].fence > r->completed_fence) {
            uint64_t target = r->slices[idx].fence;
            int rc = vb_ring_wait_fence(ctx, r, target, donotwait);
            if (rc != 0) {
                return rc;
            }
            vb_ring_retire_completed(r);
            if (!vb_ring_find_own_slice(r, buf, &idx)) {
                rc = vb_ring_ensure_slot(ctx, r, donotwait);
                if (rc != 0) {
                    return rc;
                }
                {
                    nv9x_vb_ring_slice_t *s = &r->slices[r->slice_count++];
                    s->start = buf->ring_off;
                    s->end = ring_end;
                    s->fence = 0ULL;
                    s->owner_id = buf->owner_id;
                    s->pinned = 1u;
                }
                return 0;
            }
        }
        r->slices[idx].pinned = 1u;
        return 0;
    }

    /* Previous slice already retired and uncontested; re-pin to guard Unlock. */
    {
        int rc = vb_ring_ensure_slot(ctx, r, donotwait);
        if (rc != 0) {
            return rc;
        }
    }
    {
        nv9x_vb_ring_slice_t *s = &r->slices[r->slice_count++];
        s->start = buf->ring_off;
        s->end = ring_end;
        s->fence = 0ULL;
        s->owner_id = buf->owner_id;
        s->pinned = 1u;
    }
    return 0;
}

/* ------------------------------------------------------------------ */
/* Public API                                                         */
/* ------------------------------------------------------------------ */

int nv9x_vb_ring_init(nv9x_vb_ring_t *r, uint64_t gpu_va_base,
                      uint32_t size, void *cpu_ptr)
{
    uint32_t usable_size;

    if (r == NULL || cpu_ptr == NULL || gpu_va_base == 0ULL) {
        return -EINVAL;
    }
    if ((gpu_va_base & (uint64_t)(NV9X_VB_RING_ALIGN - 1u)) != 0ULL) {
        return -EINVAL;
    }
    if (size < NV9X_VB_RING_ALIGN) {
        return -EINVAL;
    }
    if (gpu_va_base > UINT64_MAX - (uint64_t)size) {
        return -EINVAL;
    }
    usable_size = size & ~(NV9X_VB_RING_ALIGN - 1u);
    if (usable_size == 0u) {
        return -EINVAL;
    }

    memset(r, 0, sizeof(*r));
    r->gpu_va_base = gpu_va_base;
    r->size = usable_size;
    r->cpu_ptr = (uint8_t *)cpu_ptr;
    r->next_owner_id = 1ULL;
    r->initialized = 1u;
    return 0;
}

void nv9x_vb_ring_set_fence_cb(nv9x_vb_ring_t *r,
                               nv9x_vb_wait_fence_fn fn, void *user_ctx)
{
    if (r == NULL) {
        return;
    }
    r->wait_fence_fn = fn;
    r->wait_fence_ctx = user_ctx;
}

int nv9x_vb_create(nv9x_dd_ctx_t *ctx, uint32_t size, uint32_t usage,
                   int is_index_buf, nv9x_hw_buf_t **out)
{
    uint32_t aligned_size = 0u;
    int is_dynamic = ((usage & NV9X_BUF_USAGE_DYNAMIC) != 0u);
    nv9x_hw_buf_t *buf;

    if (ctx == NULL || ctx->initialized == 0u || out == NULL || size == 0u) {
        return -EINVAL;
    }
    *out = NULL;

    if (vb_align_up_256(size, &aligned_size) != 0) {
        return -EINVAL;
    }

    if (is_dynamic) {
        nv9x_vb_ring_t *r = (nv9x_vb_ring_t *)ctx->vb_ib_ring;
        if (r == NULL || r->initialized == 0u || r->cpu_ptr == NULL) {
            return -EINVAL;
        }
        if (aligned_size > r->size) {
            return -ENOMEM;
        }

        buf = (nv9x_hw_buf_t *)calloc(1u, sizeof(*buf));
        if (buf == NULL) {
            return -ENOMEM;
        }
        buf->pid = ctx->pid;
        buf->size = size;
        buf->alloc_size = aligned_size;
        buf->usage = usage;
        buf->heap = NV9X_HEAP_BAR1_FLIP;
        buf->vram_off = r->vram_off;
        buf->owner_id = r->next_owner_id++;
        if (r->next_owner_id == 0ULL) {
            r->next_owner_id = 1ULL;
        }
        buf->is_index_buf = is_index_buf ? 1u : 0u;
        buf->is_dynamic = 1u;
        buf->in_high_vram = 0u;
        buf->has_ring_slice = 0u;
        *out = buf;
        return 0;
    }

    /* Static VB/IB (!DYNAMIC): allocate in High VRAM (>= 0x10000000). */
    if (aligned_size > NV9X_VB_MAX_STATIC_BYTES) {
        return -ENOMEM;
    }

    {
        nv9x_bo_alloc_req_t alloc;
        uint32_t ret_bytes = 0u;
        int rc;

        memset(&alloc, 0, sizeof(alloc));
        alloc.heap = NV9X_HEAP_VRAM_ONLY;
        alloc.size = (uint64_t)aligned_size;
        alloc.align = 65536u;

        rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_ALLOC,
                             &alloc, (uint32_t)sizeof(alloc),
                             &alloc, (uint32_t)sizeof(alloc), &ret_bytes);
        if (rc != 0) {
            return -ENOMEM;
        }

        buf = (nv9x_hw_buf_t *)calloc(1u, sizeof(*buf));
        if (buf == NULL) {
            nv9x_bo_free_req_t freq;
            memset(&freq, 0, sizeof(freq));
            freq.handle = alloc.handle;
            (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_FREE,
                                  &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
            return -ENOMEM;
        }

        buf->pid = ctx->pid;
        buf->bo_handle = alloc.handle;
        buf->gpu_va = alloc.gpu_va;
        buf->vram_off = alloc.vram_off;
        buf->size = size;
        buf->alloc_size = aligned_size;
        buf->usage = usage;
        buf->heap = NV9X_HEAP_VRAM_ONLY;
        buf->is_index_buf = is_index_buf ? 1u : 0u;
        buf->is_dynamic = 0u;
        buf->in_high_vram = (alloc.vram_off >= (uint64_t)NV9X_HIGH_VRAM_OFF) ? 1u : 0u;
        ctx->vram_used_bytes += (uint64_t)aligned_size;
        *out = buf;
        return 0;
    }
}

int nv9x_vb_destroy(nv9x_dd_ctx_t *ctx, nv9x_hw_buf_t *buf)
{
    if (ctx == NULL || buf == NULL) {
        return -EINVAL;
    }
    if (buf->locked != 0u) {
        return -EBUSY;
    }

    if (buf->is_dynamic == 0u) {
        nv9x_bo_free_req_t freq;
        int sync_rc = vb_sync_buf_fences(ctx, buf, 0u);
        if (sync_rc != 0) {
            /* Fail closed rather than freeing BO/bounce under an active DMA. */
            return sync_rc;
        }
        if (buf->bounce_bo_handle != 0u) {
            vb_release_bounce_bo(ctx, buf);
        }
        if (buf->bo_handle != 0u) {
            memset(&freq, 0, sizeof(freq));
            freq.handle = buf->bo_handle;
            (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_FREE,
                                  &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
        }
        if (ctx->vram_used_bytes >= (uint64_t)buf->alloc_size) {
            ctx->vram_used_bytes -= (uint64_t)buf->alloc_size;
        } else {
            ctx->vram_used_bytes = 0ULL;
        }
    }

    free(buf);
    return 0;
}

int nv9x_vb_lock(nv9x_dd_ctx_t *ctx, nv9x_hw_buf_t *buf, uint32_t off,
                 uint32_t len, uint32_t flags, void **out_ptr)
{
    uint32_t eff_len;
    uint32_t donotwait = ((flags & NV9X_BUF_LOCK_DONOTWAIT) != 0u) ? 1u : 0u;

    if (out_ptr != NULL) {
        *out_ptr = NULL;
    }
    if (ctx == NULL || ctx->initialized == 0u || buf == NULL || out_ptr == NULL) {
        return -EINVAL;
    }
    if (buf->locked != 0u) {
        return -EBUSY;
    }
    if (off > buf->size) {
        return -EINVAL;
    }
    if (len == 0u) {
        eff_len = buf->size - off;
    } else if (len > buf->size - off) {
        return -EINVAL;
    } else {
        eff_len = len;
    }
    if (eff_len == 0u) {
        return -EINVAL;
    }

    if (buf->is_dynamic != 0u) {
        nv9x_vb_ring_t *r = (nv9x_vb_ring_t *)ctx->vb_ib_ring;
        int do_discard = ((flags & NV9X_BUF_LOCK_DISCARD) != 0u);
        int do_nooverwrite = ((flags & NV9X_BUF_LOCK_NOOVERWRITE) != 0u);

        if (r == NULL || r->initialized == 0u || r->cpu_ptr == NULL) {
            return -EINVAL;
        }

        if (do_discard || buf->has_ring_slice == 0u) {
            uint32_t new_off = 0u;
            int rc = vb_ring_alloc_discard(ctx, r, buf, donotwait, &new_off);
            if (rc != 0) {
                return rc;
            }
            buf->ring_off = new_off;
            buf->ring_size = buf->alloc_size;
            buf->gpu_va = r->gpu_va_base + (uint64_t)new_off;
            buf->cpu_ptr = (uint64_t)(uintptr_t)(r->cpu_ptr + new_off);
            buf->has_ring_slice = 1u;
        } else {
            int rc = vb_ring_lock_existing(ctx, r, buf, donotwait,
                                           do_nooverwrite ? 0 : 1);
            if (rc != 0) {
                return rc;
            }
        }

        buf->locked = 1u;
        buf->lock_off = off;
        buf->lock_len = eff_len;
        buf->lock_flags = flags;
        *out_ptr = (void *)(r->cpu_ptr + buf->ring_off + off);
        return 0;
    }

    /* Static VB/IB in High VRAM: synchronize pending DMA/channel fences first. */
    {
        int sync_rc = vb_sync_buf_fences(ctx, buf, donotwait);
        if (sync_rc != 0) {
            return sync_rc;
        }
    }

    /* Prior deferred upload completed during sync; release old bounce BO now. */
    if (buf->bounce_bo_handle != 0u && buf->bounce_upload_pending != 0u) {
        vb_release_bounce_bo(ctx, buf);
    }

    /* Reuse already-read-back bounce BO if pending readback matches range. */
    if (buf->bounce_bo_handle != 0u && buf->bounce_readback_pending != 0u) {
        int need_readback = ((flags & NV9X_BUF_LOCK_WRITEONLY) == 0u &&
                             (flags & NV9X_BUF_LOCK_DISCARD) == 0u);
        if (!need_readback ||
            (buf->lock_off == off && buf->lock_len == eff_len)) {
            buf->bounce_readback_pending = 0u;
            buf->locked = 1u;
            buf->lock_off = off;
            buf->lock_len = eff_len;
            buf->lock_flags = flags;
            *out_ptr = (void *)((uint8_t *)(uintptr_t)buf->bounce_cpu_ptr + off);
            return 0;
        }
        vb_release_bounce_bo(ctx, buf);
    }

    {
        nv9x_bo_alloc_req_t alloc;
        nv9x_bo_map_req_t mreq;
        nv9x_bo_free_req_t freq;
        uint32_t ret_bytes = 0u;
        int rc;

        memset(&alloc, 0, sizeof(alloc));
        alloc.heap = NV9X_HEAP_BAR1_LOCKABLE;
        alloc.size = (uint64_t)buf->alloc_size;
        alloc.align = 4096u;
        rc = nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_ALLOC,
                             &alloc, (uint32_t)sizeof(alloc),
                             &alloc, (uint32_t)sizeof(alloc), &ret_bytes);
        if (rc != 0) {
            return -ENOMEM;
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
            return -EIO;
        }

        if ((flags & NV9X_BUF_LOCK_WRITEONLY) == 0u &&
            (flags & NV9X_BUF_LOCK_DISCARD) == 0u) {
            uint64_t dma_fence = 0ULL;
            int dma_rc;

            rc = nv9x_dd32_emit_ce_copy(ctx,
                                        buf->bo_handle, buf->gpu_va, (uint64_t)off,
                                        alloc.handle, mreq.gpu_va, (uint64_t)off,
                                        (uint64_t)eff_len, &dma_fence);
            if (rc != 0) {
                memset(&freq, 0, sizeof(freq));
                freq.handle = alloc.handle;
                (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_UNMAP,
                                      &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
                (void)nv9x_dd32_ioctl(ctx->pid, NV9X_IOCTL_BO_FREE,
                                      &freq, (uint32_t)sizeof(freq), NULL, 0u, NULL);
                return -EIO;
            }

            /*
             * DMA write into alloc.handle is now in flight. Attach bounce BO
             * before waiting so a busy/error wait never unmaps/frees under DMA.
             */
            buf->bounce_bo_handle = alloc.handle;
            buf->bounce_gpu_va = mreq.gpu_va;
            buf->bounce_vram_off = alloc.vram_off;
            buf->bounce_size = (uint64_t)buf->alloc_size;
            buf->bounce_cpu_ptr = mreq.cpu_ptr;
            buf->lock_off = off;
            buf->lock_len = eff_len;
            buf->lock_flags = flags;
            buf->last_dma_fence = dma_fence;
            buf->bounce_readback_pending = 1u;
            buf->bounce_upload_pending = 0u;

            dma_rc = nv9x_dd32_wait_dma_fence(ctx->pid, dma_fence,
                                              donotwait ? 0u : 1000u, donotwait);
            if (dma_rc != 0) {
                return (dma_rc > 0) ? -EBUSY : -EIO;
            }
            buf->last_dma_fence = 0ULL;
            buf->bounce_readback_pending = 0u;
        } else {
            buf->bounce_bo_handle = alloc.handle;
            buf->bounce_gpu_va = mreq.gpu_va;
            buf->bounce_vram_off = alloc.vram_off;
            buf->bounce_size = (uint64_t)buf->alloc_size;
            buf->bounce_cpu_ptr = mreq.cpu_ptr;
            buf->lock_off = off;
            buf->lock_len = eff_len;
            buf->lock_flags = flags;
            buf->bounce_readback_pending = 0u;
            buf->bounce_upload_pending = 0u;
        }
    }

    buf->locked = 1u;
    *out_ptr = (void *)((uint8_t *)(uintptr_t)buf->bounce_cpu_ptr + off);
    return 0;
}

int nv9x_vb_unlock(nv9x_dd_ctx_t *ctx, nv9x_hw_buf_t *buf,
                   uint64_t current_fence)
{
    if (ctx == NULL || ctx->initialized == 0u || buf == NULL) {
        return -EINVAL;
    }
    if (buf->locked == 0u) {
        return -EINVAL;
    }

    buf->locked = 0u;

    if (buf->is_dynamic != 0u) {
        nv9x_vb_ring_t *r = (nv9x_vb_ring_t *)ctx->vb_ib_ring;
        uint32_t idx = 0u;

        if (r != NULL && r->initialized != 0u &&
            vb_ring_find_own_slice(r, buf, &idx)) {
            nv9x_vb_ring_slice_t *s = &r->slices[idx];
            s->pinned = 0u;
            if (current_fence > s->fence) {
                s->fence = current_fence;
            }
            vb_ring_retire_completed(r);
        }
        if (current_fence > buf->last_fence) {
            buf->last_fence = current_fence;
        }
        buf->lock_flags = 0u;
        return 0;
    }

    /* Static VB/IB: upload bounce BO via 0xC7B5 and wait before unmap/free. */
    {
        int ret = 0;

        if (buf->bounce_bo_handle != 0u) {
            if ((buf->lock_flags & NV9X_BUF_LOCK_READONLY) == 0u) {
                uint64_t dma_fence = 0ULL;
                if (nv9x_dd32_emit_ce_copy(ctx,
                                           buf->bounce_bo_handle, buf->bounce_gpu_va,
                                           (uint64_t)buf->lock_off,
                                           buf->bo_handle, buf->gpu_va,
                                           (uint64_t)buf->lock_off,
                                           (uint64_t)buf->lock_len,
                                           &dma_fence) != 0) {
                    ret = -EIO;
                } else {
                    buf->last_dma_fence = dma_fence;
                    buf->bounce_upload_pending = 1u;
                }
            }

            if (buf->last_dma_fence != 0ULL) {
                int dma_rc = nv9x_dd32_wait_dma_fence(ctx->pid, buf->last_dma_fence,
                                                      1000u, 0u);
                if (dma_rc != 0) {
                    /* Fail closed: keep bounce BO attached until fence signals. */
                    buf->lock_flags = 0u;
                    return -EIO;
                }
                buf->last_dma_fence = 0ULL;
            }

            vb_release_bounce_bo(ctx, buf);
        }

        if (current_fence > buf->last_fence) {
            buf->last_fence = current_fence;
        }
        buf->lock_flags = 0u;
        return ret;
    }
}

uint64_t nv9x_vb_bind_gpu_va(const nv9x_hw_buf_t *buf)
{
    if (buf == NULL) {
        return 0ULL;
    }
    if (buf->is_dynamic != 0u && buf->has_ring_slice == 0u) {
        return 0ULL;
    }
    return buf->gpu_va;
}
