/* SPDX-License-Identifier: MIT */
/*
 * Ring-0 VRAM / BAR1 4-partition buddy allocator, 40-bit 4-level GPU VA
 * descriptor manager, per-PID BO handle table, and kernel CE (0xC7B5) /
 * 2D (0x902D) pushbuffer submission helpers.
 *
 * Strictly integer-only, zero heap allocation, stack frames <= 512 bytes.
 */

#include "vxd_platform.h"
#include "nv9x_pushbuf.h"

#include <string.h>

#define NV9X_MM_POOL_SLOTS      4u
#define NV9X_MM_HANDLE_MASK     0x0FFFu
#define NV9X_MM_HANDLE_SHIFT    12u
#define NV9X_MM_MAX_GEN         0x000FFFFFu
#define NV9X_MM_DEFAULT_ALIGN   4096u
#define NV9X_MM_BIG_ALIGN       65536u
#define NV9X_ROP3_PATCOPY       0x000000F0u

/* Static pool kept well under 8 MB total even with 4 concurrent devices. */
static nv9x_mm_t g_mm_pool[NV9X_MM_POOL_SLOTS];

static uint64_t mm_round_up_pow2(uint64_t val)
{
    uint64_t p = 1ULL;

    if (val <= 1ULL) {
        return 1ULL;
    }
    if (val > (1ULL << 62)) {
        return 0ULL;
    }
    while (p < val) {
        p <<= 1;
    }
    return p;
}

static uint8_t mm_log2_pow2(uint64_t val)
{
    uint8_t s = 0u;

    while ((val >> 1) != 0ULL) {
        val >>= 1;
        s += 1u;
    }
    return s;
}

static void mm_sync_dev_vram(nv9x_device_t *dev, const nv9x_mm_t *mm)
{
    uint64_t free_sum = 0ULL;
    uint32_t h;

    /* Exclude SYS_COHERENT_GART from VRAM free-space accounting. */
    for (h = 0u; h <= NV9X_HEAP_VRAM_ONLY; ++h) {
        free_sum += mm->heaps[h].free_bytes;
    }
    dev->vram_total_bytes = mm->total_vram;
    dev->vram_free_bytes = free_sum;
    dev->wpr2_lo = mm->wpr2_lo;
}

static uint16_t mm_node_alloc(nv9x_mm_t *mm)
{
    uint16_t idx = mm->node_free_head;
    nv9x_buddy_node_t *n;

    if (idx == NV9X_MM_IDX_NONE) {
        return NV9X_MM_IDX_NONE;
    }
    n = &mm->buddy_nodes[idx];
    mm->node_free_head = n->next;
    n->next = NV9X_MM_IDX_NONE;
    n->prev = NV9X_MM_IDX_NONE;
    n->in_use = 1u;
    if (mm->free_node_count > 0u) {
        mm->free_node_count -= 1u;
    }
    return idx;
}

static void mm_node_free(nv9x_mm_t *mm, uint16_t idx)
{
    nv9x_buddy_node_t *n = &mm->buddy_nodes[idx];

    n->addr = 0ULL;
    n->prev = NV9X_MM_IDX_NONE;
    n->order = 0u;
    n->heap_id = 0u;
    n->in_use = 0u;
    n->next = mm->node_free_head;
    mm->node_free_head = idx;
    mm->free_node_count += 1u;
}

static void mm_freelist_push(nv9x_mm_t *mm, nv9x_mm_heap_t *heap,
                             uint8_t order, uint16_t node_idx)
{
    uint16_t head = heap->free_head[order];
    nv9x_buddy_node_t *n = &mm->buddy_nodes[node_idx];

    n->order = order;
    n->prev = NV9X_MM_IDX_NONE;
    n->next = head;
    if (head != NV9X_MM_IDX_NONE) {
        mm->buddy_nodes[head].prev = node_idx;
    }
    heap->free_head[order] = node_idx;
}

static void mm_freelist_remove(nv9x_mm_t *mm, nv9x_mm_heap_t *heap,
                               uint8_t order, uint16_t node_idx)
{
    nv9x_buddy_node_t *n = &mm->buddy_nodes[node_idx];

    if (n->prev != NV9X_MM_IDX_NONE) {
        mm->buddy_nodes[n->prev].next = n->next;
    } else {
        heap->free_head[order] = n->next;
    }
    if (n->next != NV9X_MM_IDX_NONE) {
        mm->buddy_nodes[n->next].prev = n->prev;
    }
    n->next = NV9X_MM_IDX_NONE;
    n->prev = NV9X_MM_IDX_NONE;
}

static int mm_heap_seed(nv9x_mm_t *mm, uint32_t heap_id,
                        uint64_t base, uint64_t size, uint8_t min_shift)
{
    nv9x_mm_heap_t *heap = &mm->heaps[heap_id];
    uint64_t min_block = 1ULL << min_shift;
    uint64_t max_block = 1ULL << (min_shift + NV9X_MM_MAX_ORDERS - 1u);
    uint64_t cur;
    uint64_t end;
    uint32_t o;

    heap->base = base;
    heap->end = base + size;
    heap->total_bytes = size;
    heap->free_bytes = 0ULL;
    heap->min_shift = min_shift;
    heap->max_order = (uint8_t)(NV9X_MM_MAX_ORDERS - 1u);
    for (o = 0u; o < NV9X_MM_MAX_ORDERS; ++o) {
        heap->free_head[o] = NV9X_MM_IDX_NONE;
    }

    if (size == 0ULL) {
        return 0;
    }

    /* Decompose [base, base + size) into naturally aligned power-of-two blocks. */
    cur = base;
    end = base + size;
    while (cur < end) {
        uint64_t rem = end - cur;
        uint64_t align_bit = (cur == 0ULL) ? max_block : (cur & (~cur + 1ULL));
        uint64_t blk = max_block;
        uint8_t order;
        uint16_t node_idx;

        if (blk > align_bit) {
            blk = align_bit;
        }
        while (blk > rem && blk > min_block) {
            blk >>= 1;
        }
        if (blk < min_block || blk > rem) {
            break;
        }
        order = (uint8_t)(mm_log2_pow2(blk) - min_shift);
        node_idx = mm_node_alloc(mm);
        if (node_idx == NV9X_MM_IDX_NONE) {
            return -ENOMEM;
        }
        mm->buddy_nodes[node_idx].addr = cur;
        mm->buddy_nodes[node_idx].heap_id = (uint8_t)heap_id;
        mm_freelist_push(mm, heap, order, node_idx);
        heap->free_bytes += blk;
        cur += blk;
    }
    return 0;
}

static int mm_buddy_alloc(nv9x_mm_t *mm, uint32_t heap_id,
                          uint8_t want_order, uint64_t *out_addr)
{
    nv9x_mm_heap_t *heap = &mm->heaps[heap_id];
    uint32_t k;
    uint32_t splits_needed;
    uint16_t node_idx;
    uint64_t addr;
    uint64_t blk_size;

    if (want_order > heap->max_order) {
        return -ENOMEM;
    }
    blk_size = 1ULL << (heap->min_shift + want_order);
    if (blk_size > heap->free_bytes) {
        return -ENOMEM;
    }

    for (k = want_order; k <= heap->max_order; ++k) {
        if (heap->free_head[k] != NV9X_MM_IDX_NONE) {
            break;
        }
    }
    if (k > heap->max_order) {
        return -ENOMEM;
    }

    splits_needed = k - (uint32_t)want_order;
    /*
     * Guarantee every live buddy allocation can be re-inserted into the
     * freelist even with zero coalescing on free (worst-case fragmentation).
     */
    if (mm->free_node_count < (splits_needed + mm->live_buddy_allocs + 1u)) {
        return -ENOMEM;
    }

    node_idx = heap->free_head[k];
    addr = mm->buddy_nodes[node_idx].addr;
    mm_freelist_remove(mm, heap, (uint8_t)k, node_idx);
    mm_node_free(mm, node_idx);

    while (k > want_order) {
        uint64_t half_size;
        uint16_t right_idx;

        k -= 1u;
        half_size = 1ULL << (heap->min_shift + k);
        right_idx = mm_node_alloc(mm);
        if (right_idx == NV9X_MM_IDX_NONE) {
            return -ENOMEM;
        }
        mm->buddy_nodes[right_idx].addr = addr + half_size;
        mm->buddy_nodes[right_idx].heap_id = (uint8_t)heap_id;
        mm_freelist_push(mm, heap, (uint8_t)k, right_idx);
    }

    heap->free_bytes -= blk_size;
    mm->live_buddy_allocs += 1u;
    *out_addr = addr;
    return 0;
}

static void mm_buddy_free(nv9x_mm_t *mm, uint32_t heap_id,
                          uint64_t addr, uint8_t order)
{
    nv9x_mm_heap_t *heap = &mm->heaps[heap_id];
    uint64_t orig_size = 1ULL << (heap->min_shift + order);
    uint16_t new_idx;

    while (order < heap->max_order) {
        uint64_t blk_size = 1ULL << (heap->min_shift + order);
        uint64_t buddy_addr = addr ^ blk_size;
        uint16_t cur;
        uint16_t found = NV9X_MM_IDX_NONE;

        if (buddy_addr < heap->base || buddy_addr >= heap->end ||
            (heap->end - buddy_addr) < blk_size) {
            break;
        }

        cur = heap->free_head[order];
        while (cur != NV9X_MM_IDX_NONE) {
            if (mm->buddy_nodes[cur].addr == buddy_addr) {
                found = cur;
                break;
            }
            cur = mm->buddy_nodes[cur].next;
        }
        if (found == NV9X_MM_IDX_NONE) {
            break;
        }

        mm_freelist_remove(mm, heap, order, found);
        mm_node_free(mm, found);
        if (buddy_addr < addr) {
            addr = buddy_addr;
        }
        order += 1u;
    }

    new_idx = mm_node_alloc(mm);
    if (new_idx != NV9X_MM_IDX_NONE) {
        mm->buddy_nodes[new_idx].addr = addr;
        mm->buddy_nodes[new_idx].heap_id = (uint8_t)heap_id;
        mm_freelist_push(mm, heap, order, new_idx);
        heap->free_bytes += orig_size;
        if (mm->live_buddy_allocs > 0u) {
            mm->live_buddy_allocs -= 1u;
        }
    }
}

static int mm_slab_alloc_4k(nv9x_mm_t *mm, uint64_t *out_addr,
                            uint16_t *out_slab_idx, uint8_t *out_slot)
{
    uint32_t i;
    uint32_t s;
    uint32_t free_idx = NV9X_MM_MAX_SLABS;
    uint64_t slab_base = 0ULL;
    int rc;

    /* Reuse an active slab with at least one free 4 KB slot. */
    for (i = 0u; i < NV9X_MM_MAX_SLABS; ++i) {
        if (mm->slabs[i].active != 0u && mm->slabs[i].used_mask != 0xFFFFu) {
            for (s = 0u; s < NV9X_MM_SLAB_SLOTS; ++s) {
                if ((mm->slabs[i].used_mask & (uint16_t)(1u << s)) == 0u) {
                    mm->slabs[i].used_mask |= (uint16_t)(1u << s);
                    mm->heaps[NV9X_HEAP_VRAM_ONLY].free_bytes -= NV9X_MM_PAGE_SIZE_4K;
                    *out_addr = mm->slabs[i].base + ((uint64_t)s * NV9X_MM_PAGE_SIZE_4K);
                    *out_slab_idx = (uint16_t)i;
                    *out_slot = (uint8_t)s;
                    return 0;
                }
            }
        } else if (mm->slabs[i].active == 0u && free_idx == NV9X_MM_MAX_SLABS) {
            free_idx = i;
        }
    }

    if (free_idx == NV9X_MM_MAX_SLABS) {
        return -ENOMEM;
    }
    rc = mm_buddy_alloc(mm, NV9X_HEAP_VRAM_ONLY, 0u, &slab_base);
    if (rc != 0) {
        return rc;
    }

    /*
     * Credit the 64 KB buddy page back so heap->free_bytes tracks remaining
     * 4 KB slots precisely until the entire slab is returned on last free.
     */
    mm->heaps[NV9X_HEAP_VRAM_ONLY].free_bytes += NV9X_MM_PAGE_SIZE_64K;
    mm->heaps[NV9X_HEAP_VRAM_ONLY].free_bytes -= NV9X_MM_PAGE_SIZE_4K;

    mm->slabs[free_idx].base = slab_base;
    mm->slabs[free_idx].gpu_va = NV9X_GPU_VA_VRAM_BASE + slab_base;
    mm->slabs[free_idx].used_mask = 1u;
    mm->slabs[free_idx].active = 1u;
    mm->slab_active_count += 1u;

    *out_addr = slab_base;
    *out_slab_idx = (uint16_t)free_idx;
    *out_slot = 0u;
    return 0;
}

static void mm_slab_free_4k(nv9x_mm_t *mm, uint16_t slab_idx, uint8_t slot)
{
    nv9x_mm_slab_t *slab = &mm->slabs[slab_idx];

    slab->used_mask &= (uint16_t)(~(1u << slot));
    mm->heaps[NV9X_HEAP_VRAM_ONLY].free_bytes += NV9X_MM_PAGE_SIZE_4K;

    if (slab->used_mask == 0u) {
        uint64_t base = slab->base;

        mm->heaps[NV9X_HEAP_VRAM_ONLY].free_bytes -= NV9X_MM_PAGE_SIZE_64K;
        slab->base = 0ULL;
        slab->gpu_va = 0ULL;
        slab->active = 0u;
        mm->slab_active_count -= 1u;
        mm_buddy_free(mm, NV9X_HEAP_VRAM_ONLY, base, 0u);
    }
}

static uint16_t mm_va_dir_get(nv9x_mm_t *mm, uint8_t level,
                              uint16_t pde2, uint16_t pde1, uint16_t pde0)
{
    uint32_t i;
    uint16_t free_idx = NV9X_MM_IDX_NONE;

    for (i = 0u; i < NV9X_MM_MAX_VA_DIRS; ++i) {
        nv9x_va_dir_t *d = &mm->va_dirs[i];
        if (d->in_use != 0u) {
            if (d->level == level && d->pde2_idx == pde2 &&
                d->pde1_idx == pde1 && (level == 1u || d->pde0_idx == pde0)) {
                d->refcount += 1u;
                return (uint16_t)i;
            }
        } else if (free_idx == NV9X_MM_IDX_NONE) {
            free_idx = (uint16_t)i;
        }
    }

    if (free_idx == NV9X_MM_IDX_NONE) {
        return NV9X_MM_IDX_NONE;
    }
    mm->va_dirs[free_idx].pde2_idx = pde2;
    mm->va_dirs[free_idx].pde1_idx = pde1;
    mm->va_dirs[free_idx].pde0_idx = (level == 1u) ? 0u : pde0;
    mm->va_dirs[free_idx].refcount = 1u;
    mm->va_dirs[free_idx].level = level;
    mm->va_dirs[free_idx].in_use = 1u;
    mm->va_dir_count += 1u;
    return free_idx;
}

static void mm_va_dir_put(nv9x_mm_t *mm, uint16_t idx)
{
    nv9x_va_dir_t *d;

    if (idx == NV9X_MM_IDX_NONE || idx >= NV9X_MM_MAX_VA_DIRS) {
        return;
    }
    d = &mm->va_dirs[idx];
    if (d->in_use == 0u || d->refcount == 0u) {
        return;
    }
    d->refcount -= 1u;
    if (d->refcount == 0u) {
        d->in_use = 0u;
        d->pde2_idx = 0u;
        d->pde1_idx = 0u;
        d->pde0_idx = 0u;
        d->level = 0u;
        mm->va_dir_count -= 1u;
    }
}

static int mm_va_map(nv9x_mm_t *mm, uint32_t heap_id, uint64_t gpu_va,
                     uint64_t phys_addr, uint64_t size, uint8_t page_shift,
                     uint16_t *out_va_idx)
{
    uint16_t pde2;
    uint16_t pde1;
    uint16_t pde0;
    uint16_t pte;
    uint16_t d1_idx;
    uint16_t d0_idx;
    uint16_t leaf_idx = NV9X_MM_IDX_NONE;
    uint32_t i;
    uint8_t flags = NV9X_VA_FLAG_VALID;

    if (gpu_va == 0ULL || gpu_va >= NV9X_GPU_VA_LIMIT ||
        size > (NV9X_GPU_VA_LIMIT - gpu_va)) {
        return -ERANGE;
    }

    pde2 = (uint16_t)((gpu_va >> 38) & 0x3u);
    pde1 = (uint16_t)((gpu_va >> 29) & 0x1FFu);
    pde0 = (uint16_t)((gpu_va >> 21) & 0xFFu);
    pte = (uint16_t)((gpu_va >> 12) & 0x1FFu);

    for (i = 0u; i < NV9X_MM_MAX_VA_LEAVES; ++i) {
        if ((mm->va_leaves[i].flags & NV9X_VA_FLAG_VALID) == 0u) {
            leaf_idx = (uint16_t)i;
            break;
        }
    }
    if (leaf_idx == NV9X_MM_IDX_NONE) {
        return -ENOMEM;
    }

    d1_idx = mm_va_dir_get(mm, 1u, pde2, pde1, 0u);
    if (d1_idx == NV9X_MM_IDX_NONE) {
        return -ENOMEM;
    }
    d0_idx = mm_va_dir_get(mm, 0u, pde2, pde1, pde0);
    if (d0_idx == NV9X_MM_IDX_NONE) {
        mm_va_dir_put(mm, d1_idx);
        return -ENOMEM;
    }

    if (heap_id == NV9X_HEAP_BAR1_UC) {
        flags |= NV9X_VA_FLAG_UC;
    } else if (heap_id <= NV9X_HEAP_BAR1_LOCKABLE) {
        flags |= NV9X_VA_FLAG_WC;
    } else if (heap_id == NV9X_HEAP_SYS_COHERENT_GART) {
        flags |= NV9X_VA_FLAG_GART;
    }
    if (page_shift == NV9X_MM_PAGE_SHIFT_64K) {
        flags |= NV9X_VA_FLAG_BIG_PAGE;
    }

    mm->va_leaves[leaf_idx].gpu_va = gpu_va;
    mm->va_leaves[leaf_idx].phys_addr = phys_addr;
    mm->va_leaves[leaf_idx].size = size;
    mm->va_leaves[leaf_idx].pde2_idx = pde2;
    mm->va_leaves[leaf_idx].pde1_idx = pde1;
    mm->va_leaves[leaf_idx].pde0_idx = pde0;
    mm->va_leaves[leaf_idx].pte_idx = pte;
    mm->va_leaves[leaf_idx].pde1_dir_idx = d1_idx;
    mm->va_leaves[leaf_idx].pde0_dir_idx = d0_idx;
    mm->va_leaves[leaf_idx].page_shift = page_shift;
    mm->va_leaves[leaf_idx].heap_id = (uint8_t)heap_id;
    mm->va_leaves[leaf_idx].flags = flags;
    mm->pde2_ref[pde2] += 1u;
    mm->va_leaf_count += 1u;

    *out_va_idx = leaf_idx;
    return 0;
}

static void mm_va_unmap(nv9x_mm_t *mm, uint16_t leaf_idx)
{
    nv9x_va_pt_desc_t *leaf;

    if (leaf_idx == NV9X_MM_IDX_NONE || leaf_idx >= NV9X_MM_MAX_VA_LEAVES) {
        return;
    }
    leaf = &mm->va_leaves[leaf_idx];
    if ((leaf->flags & NV9X_VA_FLAG_VALID) == 0u) {
        return;
    }

    mm_va_dir_put(mm, leaf->pde0_dir_idx);
    mm_va_dir_put(mm, leaf->pde1_dir_idx);
    if (mm->pde2_ref[leaf->pde2_idx] > 0u) {
        mm->pde2_ref[leaf->pde2_idx] -= 1u;
    }
    memset(leaf, 0, sizeof(*leaf));
    if (mm->va_leaf_count > 0u) {
        mm->va_leaf_count -= 1u;
    }
}

static int mm_find_bo(const nv9x_mm_t *mm, uint32_t pid, uint32_t handle,
                      const nv9x_bo_t **out_bo, uint32_t *out_slot)
{
    uint32_t slot_1b = handle & NV9X_MM_HANDLE_MASK;
    uint32_t slot;
    const nv9x_bo_t *bo;

    if (handle == 0u || slot_1b == 0u || slot_1b > NV9X_MM_MAX_BOS) {
        return -ENOENT;
    }
    slot = slot_1b - 1u;
    bo = &mm->bos[slot];
    if (bo->in_use == 0u || bo->handle != handle) {
        return -ENOENT;
    }
    if (bo->pid != pid) {
        return -EPERM;
    }
    if (out_bo != NULL) {
        *out_bo = bo;
    }
    if (out_slot != NULL) {
        *out_slot = slot;
    }
    return 0;
}

static void mm_release_bo_slot(nv9x_device_t *dev, nv9x_mm_t *mm, uint32_t slot)
{
    nv9x_bo_t *bo = &mm->bos[slot];

    if (bo->in_use == 0u) {
        return;
    }
    mm_va_unmap(mm, bo->va_idx);
    if (bo->is_slab != 0u) {
        mm_slab_free_4k(mm, bo->slab_idx, bo->slab_slot);
    } else {
        mm_buddy_free(mm, bo->heap_id, bo->vram_off, bo->order);
    }
    memset(bo, 0, sizeof(*bo));
    if (mm->live_bo_count > 0u) {
        mm->live_bo_count -= 1u;
    }
    mm_sync_dev_vram(dev, mm);
}

static int mm_record_cmd(nv9x_mm_t *mm, const uint32_t *words, uint32_t count)
{
    uint32_t off;

    if (count == 0u || count > NV9X_MM_CMD_RING_DWORDS) {
        return -EINVAL;
    }
    /* Wrap cleanly to 0 so every submitted packet stays contiguous. */
    if (mm->cmd_write_pos + count > NV9X_MM_CMD_RING_DWORDS) {
        mm->cmd_write_pos = 0u;
    }
    off = mm->cmd_write_pos;
    memcpy(&mm->cmd_ring[off], words, (size_t)count * sizeof(uint32_t));
    mm->cmd_write_pos = off + count;
    mm->cmd_total_dwords += count;
    mm->last_cmd_offset = off;
    mm->last_cmd_dwords = count;
    mm->last_fence += 1ULL;
    return 0;
}

static nv9x_mm_t *mm_acquire_instance(nv9x_device_t *dev)
{
    uint32_t i;

    if (dev->mm != NULL) {
        return dev->mm;
    }
    for (i = 0u; i < NV9X_MM_POOL_SLOTS; ++i) {
        if (g_mm_pool[i].owner == dev) {
            return &g_mm_pool[i];
        }
    }
    for (i = 0u; i < NV9X_MM_POOL_SLOTS; ++i) {
        if (g_mm_pool[i].owner == NULL) {
            return &g_mm_pool[i];
        }
    }
    return NULL;
}

void nv9x_mm_destroy(nv9x_device_t *dev)
{
    nv9x_mm_t *mm;

    if (dev == NULL || dev->mm == NULL) {
        return;
    }
    mm = dev->mm;
    memset(mm, 0, sizeof(*mm));
    dev->mm = NULL;
    dev->vram_total_bytes = 0ULL;
    dev->vram_free_bytes = 0ULL;
    dev->wpr2_lo = 0ULL;
}

int nv9x_mm_init(nv9x_device_t *dev, uint64_t total_vram, uint64_t wpr2_lo)
{
    nv9x_mm_t *mm;
    uint64_t high_end;
    uint64_t high_size = 0ULL;
    uint32_t i;
    int rc;

    if (dev == NULL || total_vram < NV9X_BAR1_SIZE) {
        return -EINVAL;
    }

    mm = mm_acquire_instance(dev);
    if (mm == NULL) {
        return -ENOSPC;
    }
    memset(mm, 0, sizeof(*mm));
    mm->owner = dev;
    mm->total_vram = total_vram;
    mm->wpr2_lo = wpr2_lo;
    mm->next_gen = 1u;

    /* Link buddy node freelist. */
    mm->node_free_head = 0u;
    mm->free_node_count = NV9X_MM_MAX_BUDDY_NODES;
    for (i = 0u; i < NV9X_MM_MAX_BUDDY_NODES; ++i) {
        mm->buddy_nodes[i].prev = NV9X_MM_IDX_NONE;
        mm->buddy_nodes[i].next = (i + 1u < NV9X_MM_MAX_BUDDY_NODES)
                                      ? (uint16_t)(i + 1u)
                                      : NV9X_MM_IDX_NONE;
    }

    /* Seed fixed 256 MB BAR1 partitions (4 KB minimum block). */
    rc = mm_heap_seed(mm, NV9X_HEAP_BAR1_SCANOUT,
                      NV9X_BAR1_SCANOUT_OFF, NV9X_BAR1_SCANOUT_SIZE,
                      NV9X_MM_PAGE_SHIFT_4K);
    if (rc != 0) {
        goto fail_release;
    }
    rc = mm_heap_seed(mm, NV9X_HEAP_BAR1_DOS,
                      NV9X_BAR1_DOS_OFF, NV9X_BAR1_DOS_SIZE,
                      NV9X_MM_PAGE_SHIFT_4K);
    if (rc != 0) {
        goto fail_release;
    }
    rc = mm_heap_seed(mm, NV9X_HEAP_BAR1_FLIP,
                      NV9X_BAR1_FLIP_OFF, NV9X_BAR1_FLIP_SIZE,
                      NV9X_MM_PAGE_SHIFT_4K);
    if (rc != 0) {
        goto fail_release;
    }
    rc = mm_heap_seed(mm, NV9X_HEAP_BAR1_LOCKABLE,
                      NV9X_BAR1_LOCKABLE_OFF, NV9X_BAR1_LOCKABLE_SIZE,
                      NV9X_MM_PAGE_SHIFT_4K);
    if (rc != 0) {
        goto fail_release;
    }
    rc = mm_heap_seed(mm, NV9X_HEAP_BAR1_UC,
                      NV9X_BAR1_UC_OFF, NV9X_BAR1_UC_SIZE,
                      NV9X_MM_PAGE_SHIFT_4K);
    if (rc != 0) {
        goto fail_release;
    }

    /* High VRAM strictly excludes WPR2 [wpr2_lo, total_vram) and aligns to 64 KB. */
    if (wpr2_lo != 0ULL && wpr2_lo < total_vram) {
        high_end = wpr2_lo;
    } else {
        high_end = total_vram;
    }
    high_end &= ~(NV9X_MM_PAGE_SIZE_64K - 1ULL);
    if (high_end > NV9X_HIGH_VRAM_OFF) {
        high_size = high_end - NV9X_HIGH_VRAM_OFF;
    }
    rc = mm_heap_seed(mm, NV9X_HEAP_VRAM_ONLY,
                      NV9X_HIGH_VRAM_OFF, high_size,
                      NV9X_MM_PAGE_SHIFT_64K);
    if (rc != 0) {
        goto fail_release;
    }

    /* Coherent system GART virtual aperture (does not consume VRAM). */
    rc = mm_heap_seed(mm, NV9X_HEAP_SYS_COHERENT_GART,
                      0ULL, NV9X_GART_APERTURE_SIZE,
                      NV9X_MM_PAGE_SHIFT_4K);
    if (rc != 0) {
        goto fail_release;
    }

    dev->mm = mm;
    mm_sync_dev_vram(dev, mm);
    (void)nv9x_log_write(dev, "MM",
                         "init total=%uMB wpr2_lo=0x%llx free=%uMB",
                         (uint32_t)(total_vram >> 20),
                         (unsigned long long)wpr2_lo,
                         (uint32_t)(dev->vram_free_bytes >> 20));
    return 0;

fail_release:
    memset(mm, 0, sizeof(*mm));
    dev->mm = NULL;
    return rc;
}

int nv9x_bo_alloc(nv9x_device_t *dev, uint32_t pid, uint32_t heap,
                  uint64_t size, uint32_t align,
                  uint32_t *out_handle, uint64_t *out_gpu_va,
                  uint64_t *out_vram_off)
{
    nv9x_mm_t *mm;
    nv9x_bo_t *bo;
    uint32_t slot = NV9X_MM_MAX_BOS;
    uint32_t i;
    uint32_t eff_align;
    uint64_t alloc_size = 0ULL;
    uint64_t addr = 0ULL;
    uint64_t gpu_va;
    uint16_t va_idx = NV9X_MM_IDX_NONE;
    uint16_t slab_idx = NV9X_MM_IDX_NONE;
    uint8_t slab_slot = 0u;
    uint8_t is_slab = 0u;
    uint8_t order = 0u;
    uint8_t page_shift = NV9X_MM_PAGE_SHIFT_4K;
    uint32_t handle;
    int rc;

    if (dev == NULL || out_handle == NULL || size == 0ULL ||
        heap >= NV9X_HEAP_COUNT) {
        return -EINVAL;
    }
    if (align != 0u && (align & (align - 1u)) != 0u) {
        return -EINVAL;
    }
    mm = dev->mm;
    if (mm == NULL) {
        return -ENODEV;
    }

    if (size > mm->heaps[heap].total_bytes) {
        return -ENOMEM;
    }

    for (i = 0u; i < NV9X_MM_MAX_BOS; ++i) {
        if (mm->bos[i].in_use == 0u) {
            slot = i;
            break;
        }
    }
    if (slot == NV9X_MM_MAX_BOS) {
        return -ENOMEM;
    }

    if (heap == NV9X_HEAP_VRAM_ONLY &&
        size <= NV9X_MM_PAGE_SIZE_4K &&
        align <= (uint32_t)NV9X_MM_PAGE_SIZE_4K) {
        rc = mm_slab_alloc_4k(mm, &addr, &slab_idx, &slab_slot);
        if (rc != 0) {
            return rc;
        }
        is_slab = 1u;
        alloc_size = NV9X_MM_PAGE_SIZE_4K;
        eff_align = NV9X_MM_DEFAULT_ALIGN;
        page_shift = NV9X_MM_PAGE_SHIFT_4K;
    } else {
        uint64_t min_blk = 1ULL << mm->heaps[heap].min_shift;
        uint64_t want = size;

        eff_align = (align != 0u) ? align
                                  : ((heap == NV9X_HEAP_VRAM_ONLY)
                                         ? NV9X_MM_BIG_ALIGN
                                         : NV9X_MM_DEFAULT_ALIGN);
        if (want < min_blk) {
            want = min_blk;
        }
        if (want < (uint64_t)eff_align) {
            want = (uint64_t)eff_align;
        }
        alloc_size = mm_round_up_pow2(want);
        if (alloc_size == 0ULL || alloc_size > mm->heaps[heap].total_bytes) {
            return -ENOMEM;
        }
        order = (uint8_t)(mm_log2_pow2(alloc_size) - mm->heaps[heap].min_shift);
        rc = mm_buddy_alloc(mm, heap, order, &addr);
        if (rc != 0) {
            return rc;
        }
        page_shift = mm->heaps[heap].min_shift;
    }

    gpu_va = (heap == NV9X_HEAP_SYS_COHERENT_GART)
                 ? (NV9X_GPU_VA_GART_BASE + addr)
                 : (NV9X_GPU_VA_VRAM_BASE + addr);

    rc = mm_va_map(mm, heap, gpu_va, addr, alloc_size, page_shift, &va_idx);
    if (rc != 0) {
        if (is_slab != 0u) {
            mm_slab_free_4k(mm, slab_idx, slab_slot);
        } else {
            mm_buddy_free(mm, heap, addr, order);
        }
        return rc;
    }

    handle = (mm->next_gen << NV9X_MM_HANDLE_SHIFT) | (slot + 1u);
    mm->next_gen += 1u;
    if (mm->next_gen == 0u || mm->next_gen > NV9X_MM_MAX_GEN) {
        mm->next_gen = 1u;
    }

    bo = &mm->bos[slot];
    bo->vram_off = addr;
    bo->gpu_va = gpu_va;
    bo->size = size;
    bo->alloc_size = alloc_size;
    bo->handle = handle;
    bo->pid = pid;
    bo->heap_id = heap;
    bo->align = eff_align;
    bo->va_idx = va_idx;
    bo->slab_idx = slab_idx;
    bo->order = order;
    bo->slab_slot = slab_slot;
    bo->is_slab = is_slab;
    bo->in_use = 1u;
    bo->mapped = 0u;
    mm->live_bo_count += 1u;

    mm_sync_dev_vram(dev, mm);

    *out_handle = handle;
    if (out_gpu_va != NULL) {
        *out_gpu_va = gpu_va;
    }
    if (out_vram_off != NULL) {
        *out_vram_off = addr;
    }
    return 0;
}

int nv9x_bo_free(nv9x_device_t *dev, uint32_t pid, uint32_t handle)
{
    uint32_t slot = 0u;
    int rc;

    if (dev == NULL || dev->mm == NULL) {
        return -ENODEV;
    }
    rc = mm_find_bo(dev->mm, pid, handle, NULL, &slot);
    if (rc != 0) {
        return rc;
    }
    mm_release_bo_slot(dev, dev->mm, slot);
    return 0;
}

int nv9x_bo_lookup(const nv9x_device_t *dev, uint32_t pid, uint32_t handle,
                   uint64_t *out_gpu_va, uint64_t *out_vram_off,
                   uint64_t *out_size, uint32_t *out_heap)
{
    const nv9x_bo_t *bo = NULL;
    int rc;

    if (dev == NULL || dev->mm == NULL) {
        return -ENODEV;
    }
    rc = mm_find_bo(dev->mm, pid, handle, &bo, NULL);
    if (rc != 0) {
        return rc;
    }
    if (out_gpu_va != NULL) {
        *out_gpu_va = bo->gpu_va;
    }
    if (out_vram_off != NULL) {
        *out_vram_off = bo->vram_off;
    }
    if (out_size != NULL) {
        *out_size = bo->size;
    }
    if (out_heap != NULL) {
        *out_heap = bo->heap_id;
    }
    return 0;
}

int nv9x_bo_map(nv9x_device_t *dev, uint32_t pid, nv9x_bo_map_req_t *req)
{
    uint32_t slot = 0u;
    nv9x_bo_t *bo;
    int rc;

    if (dev == NULL || req == NULL) {
        return -EINVAL;
    }
    if (dev->mm == NULL) {
        return -ENODEV;
    }
    rc = mm_find_bo(dev->mm, pid, req->handle, NULL, &slot);
    if (rc != 0) {
        return rc;
    }
    bo = &dev->mm->bos[slot];
    if (bo->heap_id > NV9X_HEAP_BAR1_UC) {
        /* High VRAM and GART cannot be mapped linearly through BAR1. */
        return -EINVAL;
    }
    if (dev->bar1_lin == NULL) {
        return -ENODEV;
    }
    bo->mapped = 1u;
    req->cpu_ptr = (uint64_t)(uintptr_t)dev->bar1_lin + bo->vram_off;
    req->gpu_va = bo->gpu_va;
    req->map_size = bo->size;
    return 0;
}

int nv9x_bo_unmap(nv9x_device_t *dev, uint32_t pid, uint32_t handle)
{
    uint32_t slot = 0u;
    int rc;

    if (dev == NULL || dev->mm == NULL) {
        return -ENODEV;
    }
    rc = mm_find_bo(dev->mm, pid, handle, NULL, &slot);
    if (rc != 0) {
        return rc;
    }
    dev->mm->bos[slot].mapped = 0u;
    return 0;
}

int nv9x_bo_dma_copy(nv9x_device_t *dev, uint32_t pid,
                     const nv9x_dma_copy_req_t *req)
{
    const nv9x_bo_t *src = NULL;
    const nv9x_bo_t *dst = NULL;
    nv9x_pb_t pb;
    uint32_t pb_buf[16];
    uint32_t offs[4];
    uint32_t dims[2];
    uint64_t src_va;
    uint64_t dst_va;
    uint32_t launch;
    int rc;

    if (dev == NULL || req == NULL || req->size == 0ULL) {
        return -EINVAL;
    }
    if (dev->mm == NULL) {
        return -ENODEV;
    }
    if (req->size > 0xFFFFFFFFULL) {
        return -EINVAL;
    }

    rc = mm_find_bo(dev->mm, pid, req->src_handle, &src, NULL);
    if (rc != 0) {
        return rc;
    }
    rc = mm_find_bo(dev->mm, pid, req->dst_handle, &dst, NULL);
    if (rc != 0) {
        return rc;
    }
    if (req->src_off > src->size || req->size > (src->size - req->src_off)) {
        return -EINVAL;
    }
    if (req->dst_off > dst->size || req->size > (dst->size - req->dst_off)) {
        return -EINVAL;
    }

    src_va = src->gpu_va + req->src_off;
    dst_va = dst->gpu_va + req->dst_off;

    offs[0] = (uint32_t)(src_va >> 32);
    offs[1] = (uint32_t)(src_va & 0xFFFFFFFFu);
    offs[2] = (uint32_t)(dst_va >> 32);
    offs[3] = (uint32_t)(dst_va & 0xFFFFFFFFu);
    dims[0] = (uint32_t)req->size;
    dims[1] = 1u;
    launch = NVC7B5_LAUNCH_XFER_NON_PIPELINED |
             NVC7B5_LAUNCH_FLUSH_ENABLE |
             NVC7B5_LAUNCH_SRC_LAYOUT_PITCH |
             NVC7B5_LAUNCH_DST_LAYOUT_PITCH |
             NVC7B5_LAUNCH_SRC_TYPE_VIRTUAL |
             NVC7B5_LAUNCH_DST_TYPE_VIRTUAL;

    nv9x_pb_init(&pb, pb_buf, 16u);
    /* Always bind AMPERE_DMA_COPY_B (0xC7B5), never Hopper 0xC8B5. */
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NV9X_METH_SET_OBJECT,
                       NV9X_CLS_CE) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_CE, NVC7B5_METH_OFFSET_IN_UPPER,
                     4u, offs) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_CE, NVC7B5_METH_LINE_LENGTH_IN,
                     2u, dims) != 0 ||
        nv9x_pb_emit_1(&pb, NV9X_SUBC_CE, NVC7B5_METH_LAUNCH_DMA,
                       launch) != 0) {
        return -EIO;
    }

    return mm_record_cmd(dev->mm, pb_buf, pb.count_dwords);
}

int nv9x_blit_2d(nv9x_device_t *dev, uint32_t pid,
                 const nv9x_blit2d_req_t *req)
{
    const nv9x_bo_t *dst = NULL;
    const nv9x_bo_t *src = NULL;
    uint32_t op;
    nv9x_pb_t pb;
    uint32_t pb_buf[48];
    uint32_t dst_fmt[2];
    uint32_t dst_geom[5];
    uint64_t dst_end_x;
    uint64_t dst_end_y;
    uint32_t dst_w;
    uint32_t dst_h;
    int rc;

    if (dev == NULL || req == NULL || req->width == 0u || req->height == 0u ||
        req->dst_pitch < 4u) {
        return -EINVAL;
    }
    if (dev->mm == NULL) {
        return -ENODEV;
    }
    if (req->dst_x > (0xFFFFFFFFu - req->width) ||
        req->dst_y > (0xFFFFFFFFu - req->height)) {
        return -EINVAL;
    }

    op = req->op_flags & NV9X_BLIT_OP_ROP_MASK;
    /* FERMI_TWOD_A (0x902D) only exposes a source color-key register; DSTCOLORKEY returns -ENOSYS. */
    if (op != NV9X_BLIT_OP_PATCOPY &&
        op != NV9X_BLIT_OP_SRCCOPY &&
        op != NV9X_BLIT_OP_SRCCOLORKEY) {
        return -ENOSYS;
    }

    rc = mm_find_bo(dev->mm, pid, req->dst_handle, &dst, NULL);
    if (rc != 0) {
        return rc;
    }

    dst_end_x = (uint64_t)req->dst_x + (uint64_t)req->width;
    dst_end_y = (uint64_t)req->dst_y + (uint64_t)req->height;
    if (dst_end_x > ((uint64_t)req->dst_pitch / 4ULL) ||
        dst_end_y > (dst->size / (uint64_t)req->dst_pitch)) {
        return -EINVAL;
    }

    dst_w = (uint32_t)dst_end_x;
    dst_h = (uint32_t)dst_end_y;
    dst_fmt[0] = NV902D_FMT_A8R8G8B8;
    dst_fmt[1] = NV902D_LAYOUT_PITCH;
    dst_geom[0] = req->dst_pitch;
    dst_geom[1] = dst_w;
    dst_geom[2] = dst_h;
    dst_geom[3] = (uint32_t)(dst->gpu_va >> 32);
    dst_geom[4] = (uint32_t)(dst->gpu_va & 0xFFFFFFFFu);

    nv9x_pb_init(&pb, pb_buf, 48u);
    if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV9X_METH_SET_OBJECT,
                       NV9X_CLS_2D) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_DST_FORMAT,
                     2u, dst_fmt) != 0 ||
        nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_DST_PITCH,
                     5u, dst_geom) != 0) {
        return -EIO;
    }

    if (op == NV9X_BLIT_OP_PATCOPY) {
        uint32_t rect_pts[4];
        uint32_t color_words[2];

        rect_pts[0] = req->dst_x;
        rect_pts[1] = req->dst_y;
        rect_pts[2] = dst_w;
        rect_pts[3] = dst_h;
        color_words[0] = NV902D_FMT_A8R8G8B8;
        color_words[1] = req->rop_or_color;

        if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_ROP,
                           NV9X_ROP3_PATCOPY) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_OPERATION,
                           NV902D_OP_SRCCOPY) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_MODE,
                           NV902D_PRIM_MODE_RECTS) != 0 ||
            nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_SOLID_PRIM_COLOR_FMT,
                         2u, color_words) != 0 ||
            nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_X0,
                         4u, rect_pts) != 0) {
            return -EIO;
        }
    } else {
        uint32_t src_fmt[2];
        uint32_t src_geom[5];
        uint32_t pfm[12];
        uint32_t ckey[3];
        uint64_t src_end_x;
        uint64_t src_end_y;
        uint32_t sample_mode;

        if (req->src_pitch < 4u ||
            req->src_x > (0xFFFFFFFFu - req->width) ||
            req->src_y > (0xFFFFFFFFu - req->height)) {
            return -EINVAL;
        }
        rc = mm_find_bo(dev->mm, pid, req->src_handle, &src, NULL);
        if (rc != 0) {
            return rc;
        }

        src_end_x = (uint64_t)req->src_x + (uint64_t)req->width;
        src_end_y = (uint64_t)req->src_y + (uint64_t)req->height;
        if (src_end_x > ((uint64_t)req->src_pitch / 4ULL) ||
            src_end_y > (src->size / (uint64_t)req->src_pitch)) {
            return -EINVAL;
        }

        src_fmt[0] = NV902D_FMT_A8R8G8B8;
        src_fmt[1] = NV902D_LAYOUT_PITCH;
        src_geom[0] = req->src_pitch;
        src_geom[1] = (uint32_t)src_end_x;
        src_geom[2] = (uint32_t)src_end_y;
        src_geom[3] = (uint32_t)(src->gpu_va >> 32);
        src_geom[4] = (uint32_t)(src->gpu_va & 0xFFFFFFFFu);

        if (nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_SRC_FORMAT,
                         2u, src_fmt) != 0 ||
            nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_SRC_PITCH,
                         5u, src_geom) != 0) {
            return -EIO;
        }

        if (op == NV9X_BLIT_OP_SRCCOLORKEY) {
            ckey[0] = NV902D_COLOR_KEY_FMT_A8R8G8B8;
            ckey[1] = req->rop_or_color;
            ckey[2] = 1u;
            if (nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_SET_COLOR_KEY_FORMAT,
                             3u, ckey) != 0) {
                return -EIO;
            }
        } else {
            if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_COLOR_KEY_ENABLE,
                               0u) != 0) {
                return -EIO;
            }
        }

        sample_mode = ((req->op_flags & NV9X_BLIT_OP_STRETCH) != 0u)
                          ? NV902D_SAMPLE_CORNER_BILINEAR
                          : NV902D_SAMPLE_CORNER_POINT;
        pfm[0] = req->dst_x;
        pfm[1] = req->dst_y;
        pfm[2] = req->width;
        pfm[3] = req->height;
        pfm[4] = 0u;           /* du_dx_frac */
        pfm[5] = 1u;           /* du_dx_int */
        pfm[6] = 0u;           /* dv_dy_frac */
        pfm[7] = 1u;           /* dv_dy_int */
        pfm[8] = 0u;           /* src_x0_frac */
        pfm[9] = req->src_x;   /* src_x0_int */
        pfm[10] = 0u;          /* src_y0_frac */
        pfm[11] = req->src_y;  /* src_y0_int (trigger) */

        if (nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_SET_OPERATION,
                           NV902D_OP_SRCCOPY) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_PIXELS_SAFE_OVERLAP,
                           1u) != 0 ||
            nv9x_pb_emit_1(&pb, NV9X_SUBC_2D, NV902D_METH_PIXELS_SAMPLE_MODE,
                           sample_mode) != 0 ||
            nv9x_pb_emit(&pb, NV9X_SUBC_2D, NV902D_METH_PIXELS_DST_X0,
                         12u, pfm) != 0) {
            return -EIO;
        }
    }

    return mm_record_cmd(dev->mm, pb_buf, pb.count_dwords);
}

uint32_t nv9x_pid_cleanup(nv9x_device_t *dev, uint32_t pid)
{
    nv9x_mm_t *mm;
    uint32_t slot;
    uint32_t reclaimed = 0u;

    if (dev == NULL) {
        return 0u;
    }
    /* Reclaim PID-owned channels first (also releases each channel's notifier BO). */
    reclaimed += nv9x_chan_pid_cleanup(dev, pid);

    if (dev->mm == NULL) {
        return reclaimed;
    }
    mm = dev->mm;
    for (slot = 0u; slot < NV9X_MM_MAX_BOS; ++slot) {
        if (mm->bos[slot].in_use != 0u && mm->bos[slot].pid == pid) {
            mm_release_bo_slot(dev, mm, slot);
            reclaimed += 1u;
        }
    }
    return reclaimed;
}
