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
#define RTX3080_HIGH_SIZE   (RTX3080_WPR2_LO - NV9X_HIGH_VRAM_OFF)
#define MAX_MM_META_BYTES   (8u * 1024u * 1024u)

static nv9x_mock_hw_t *alloc_mock(void)
{
    nv9x_mock_hw_t *hw = (nv9x_mock_hw_t *)calloc(1u, sizeof(*hw));
    assert(hw != NULL);
    return hw;
}

static void setup_rtx3080_mm(nv9x_mock_hw_t *hw, nv9x_device_t *dev)
{
    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    nv9x_vxd_init_device(dev, &hw->ops);
    assert(nv9x_vxd_init_to_stage(dev, 2u) == 0);
    assert(nv9x_mm_init(dev, RTX3080_VRAM_BYTES, RTX3080_WPR2_LO) == 0);
    assert(dev->mm != NULL);
}

static int ranges_overlap(uint64_t a_off, uint64_t a_sz,
                          uint64_t b_off, uint64_t b_sz)
{
    return (a_off < b_off + b_sz) && (b_off < a_off + a_sz);
}

typedef struct pb_parsed_method {
    uint32_t subc;
    uint32_t method;
    uint32_t value;
} pb_parsed_method_t;

static uint32_t parse_inc_stream(const uint32_t *words, uint32_t num_dwords,
                                 pb_parsed_method_t *out, uint32_t out_cap)
{
    uint32_t pos = 0u;
    uint32_t count_out = 0u;

    while (pos < num_dwords) {
        uint32_t hdr = words[pos++];
        uint32_t op = (hdr >> 29) & 0x7u;
        uint32_t cnt = (hdr >> 16) & 0x1FFFu;
        uint32_t subc = (hdr >> 13) & 0x7u;
        uint32_t meth = (hdr & 0x1FFFu) << 2;
        uint32_t i;

        assert(op == NV9X_PB_OP_INC_METHOD);
        assert(pos + cnt <= num_dwords);
        for (i = 0u; i < cnt; ++i) {
            assert(count_out < out_cap);
            out[count_out].subc = subc;
            out[count_out].method = meth + (i * 4u);
            out[count_out].value = words[pos++];
            count_out += 1u;
        }
    }
    return count_out;
}

static int find_method(const pb_parsed_method_t *m, uint32_t count,
                       uint32_t subc, uint32_t method, uint32_t *out_val)
{
    uint32_t i;
    for (i = 0u; i < count; ++i) {
        if (m[i].subc == subc && m[i].method == method) {
            if (out_val != NULL) {
                *out_val = m[i].value;
            }
            return 1;
        }
    }
    return 0;
}

static void test_bar1_4_partitions_stay_in_bounds(void)
{
    struct part_expect {
        uint32_t heap;
        uint64_t base;
        uint64_t size;
        uint64_t alloc_sz;
    } parts[5] = {
        { NV9X_HEAP_BAR1_SCANOUT,  NV9X_BAR1_SCANOUT_OFF,  NV9X_BAR1_SCANOUT_SIZE,  0x00800000ULL },
        { NV9X_HEAP_BAR1_DOS,      NV9X_BAR1_DOS_OFF,      NV9X_BAR1_DOS_SIZE,      0x00400000ULL },
        { NV9X_HEAP_BAR1_FLIP,     NV9X_BAR1_FLIP_OFF,     NV9X_BAR1_FLIP_SIZE,     0x01000000ULL },
        { NV9X_HEAP_BAR1_LOCKABLE, NV9X_BAR1_LOCKABLE_OFF, NV9X_BAR1_LOCKABLE_SIZE, 0x02000000ULL },
        { NV9X_HEAP_BAR1_UC,       NV9X_BAR1_UC_OFF,       NV9X_BAR1_UC_SIZE,       0x00080000ULL },
    };
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    uint32_t handles[10];
    uint64_t vas[10];
    uint64_t offs[10];
    uint64_t sizes[10];
    uint32_t i, j;
    uint32_t h_full = 0u;
    uint64_t va_full = 0ULL;
    uint64_t off_full = 0ULL;
    uint64_t uc_free_before;

    setup_rtx3080_mm(hw, &dev);

    /* Allocate 2 blocks per BAR1 partition and verify strict containment + 40-bit VA. */
    for (i = 0u; i < 5u; ++i) {
        for (j = 0u; j < 2u; ++j) {
            uint32_t idx = (i * 2u) + j;
            uint64_t sz = (j == 0u) ? parts[i].alloc_sz : 4096ULL;
            int rc = nv9x_bo_alloc(&dev, 100u, parts[i].heap, sz, 4096u,
                                   &handles[idx], &vas[idx], &offs[idx]);
            assert(rc == 0);
            assert(handles[idx] != 0u);
            assert(offs[idx] >= parts[i].base);
            assert(offs[idx] + sz <= parts[i].base + parts[i].size);
            assert((offs[idx] & 0xFFFULL) == 0ULL);
            assert(vas[idx] != 0ULL && vas[idx] < NV9X_GPU_VA_LIMIT);
            sizes[idx] = sz;
        }
    }

    /* Check pairwise non-overlap across all 10 BAR1 allocations. */
    for (i = 0u; i < 10u; ++i) {
        for (j = i + 1u; j < 10u; ++j) {
            assert(!ranges_overlap(offs[i], sizes[i], offs[j], sizes[j]));
            assert(!ranges_overlap(vas[i], sizes[i], vas[j], sizes[j]));
        }
    }

    assert(dev.mm->va_leaf_count == 10u);
    assert(dev.mm->pde2_ref[0] == 10u);

    /* Free all 10 BOs and confirm VA descriptors return cleanly to zero. */
    for (i = 0u; i < 10u; ++i) {
        assert(nv9x_bo_free(&dev, 100u, handles[i]) == 0);
    }
    assert(dev.mm->live_bo_count == 0u);
    assert(dev.mm->va_leaf_count == 0u);
    assert(dev.mm->va_dir_count == 0u);
    assert(dev.mm->pde2_ref[0] == 0u);

    /* Verify UC partition (1 MB) fills with two 512 KB blocks, rejects 3rd, coalesces to 1 MB. */
    uc_free_before = dev.mm->heaps[NV9X_HEAP_BAR1_UC].free_bytes;
    assert(uc_free_before == NV9X_BAR1_UC_SIZE);
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_BAR1_UC, 0x80000ULL, 4096u,
                         &handles[0], &vas[0], &offs[0]) == 0);
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_BAR1_UC, 0x80000ULL, 4096u,
                         &handles[1], &vas[1], &offs[1]) == 0);
    assert(dev.mm->heaps[NV9X_HEAP_BAR1_UC].free_bytes == 0ULL);
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_BAR1_UC, 4096ULL, 4096u,
                         &h_full, &va_full, &off_full) == -ENOMEM);
    assert(nv9x_bo_free(&dev, 100u, handles[0]) == 0);
    assert(nv9x_bo_free(&dev, 100u, handles[1]) == 0);
    assert(dev.mm->heaps[NV9X_HEAP_BAR1_UC].free_bytes == NV9X_BAR1_UC_SIZE);
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_BAR1_UC, NV9X_BAR1_UC_SIZE, 4096u,
                         &h_full, &va_full, &off_full) == 0);
    assert(off_full == NV9X_BAR1_UC_OFF);
    assert(nv9x_bo_free(&dev, 100u, h_full) == 0);

    nv9x_mm_destroy(&dev);
    free(hw);
}

static void test_high_vram_alignment_subslab_and_coalesce(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    uint64_t high_free_initial;
    uint64_t total_free_initial;
    uint32_t h_big[4];
    uint64_t va_big[4];
    uint64_t off_big[4];
    uint64_t sz_big[4] = { 0x10000ULL, 0x100000ULL, 0x400000ULL, 0x20000ULL };
    uint32_t h_small[3];
    uint64_t va_small[3];
    uint64_t off_small[3];
    uint32_t h_aligned = 0u;
    uint64_t va_aligned = 0ULL;
    uint64_t off_aligned = 0ULL;
    uint32_t h_4g = 0u;
    uint64_t va_4g = 0ULL;
    uint64_t off_4g = 0ULL;
    uint32_t i;

    setup_rtx3080_mm(hw, &dev);
    high_free_initial = dev.mm->heaps[NV9X_HEAP_VRAM_ONLY].free_bytes;
    total_free_initial = dev.vram_free_bytes;
    assert(high_free_initial == RTX3080_HIGH_SIZE);
    assert(total_free_initial == NV9X_BAR1_SIZE + RTX3080_HIGH_SIZE);

    /* Large High-VRAM allocations land in [0x10000000, 0x276000000) with 64 KB alignment. */
    for (i = 0u; i < 4u; ++i) {
        assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_VRAM_ONLY, sz_big[i], 0u,
                             &h_big[i], &va_big[i], &off_big[i]) == 0);
        assert(off_big[i] >= NV9X_HIGH_VRAM_OFF);
        assert(off_big[i] + sz_big[i] <= RTX3080_WPR2_LO);
        assert((off_big[i] & 0xFFFFULL) == 0ULL);
        assert((va_big[i] & 0xFFFFULL) == 0ULL);
        assert(va_big[i] < NV9X_GPU_VA_LIMIT);
    }

    /* Descriptors <= 4096 bytes pack into a single 64 KB sub-slab with 4 KB alignment. */
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_VRAM_ONLY, 256ULL, 0u,
                         &h_small[0], &va_small[0], &off_small[0]) == 0);
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_VRAM_ONLY, 1024ULL, 0u,
                         &h_small[1], &va_small[1], &off_small[1]) == 0);
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_VRAM_ONLY, 4096ULL, 4096u,
                         &h_small[2], &va_small[2], &off_small[2]) == 0);
    assert(dev.mm->slab_active_count == 1u);
    for (i = 0u; i < 3u; ++i) {
        assert(off_small[i] >= NV9X_HIGH_VRAM_OFF);
        assert(off_small[i] + 4096ULL <= RTX3080_WPR2_LO);
        assert((off_small[i] & 0xFFFULL) == 0ULL);
    }
    assert((off_small[0] & ~0xFFFFULL) == (off_small[1] & ~0xFFFFULL));
    assert((off_small[1] & ~0xFFFFULL) == (off_small[2] & ~0xFFFFULL));
    assert(va_small[1] - va_small[0] == 4096ULL);
    assert(va_small[2] - va_small[1] == 4096ULL);

    /* Explicit 64 KB alignment bypasses the 4 KB sub-slab. */
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_VRAM_ONLY, 256ULL, 65536u,
                         &h_aligned, &va_aligned, &off_aligned) == 0);
    assert((off_aligned & 0xFFFFULL) == 0ULL);
    assert(dev.mm->slab_active_count == 1u);

    /* Free everything and confirm sub-slab returns to buddy heap and coalesces fully. */
    for (i = 0u; i < 4u; ++i) {
        assert(nv9x_bo_free(&dev, 100u, h_big[i]) == 0);
    }
    for (i = 0u; i < 3u; ++i) {
        assert(nv9x_bo_free(&dev, 100u, h_small[i]) == 0);
    }
    assert(nv9x_bo_free(&dev, 100u, h_aligned) == 0);

    assert(dev.mm->slab_active_count == 0u);
    assert(dev.mm->heaps[NV9X_HEAP_VRAM_ONLY].free_bytes == high_free_initial);
    assert(dev.vram_free_bytes == total_free_initial);

    /* Prove buddy coalescing restored the full 4 GB block at 0x100000000. */
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_VRAM_ONLY, 0x100000000ULL, 0u,
                         &h_4g, &va_4g, &off_4g) == 0);
    assert(off_4g >= NV9X_HIGH_VRAM_OFF);
    assert(off_4g + 0x100000000ULL <= RTX3080_WPR2_LO);
    assert(nv9x_bo_free(&dev, 100u, h_4g) == 0);
    assert(dev.mm->heaps[NV9X_HEAP_VRAM_ONLY].free_bytes == high_free_initial);

    nv9x_mm_destroy(&dev);
    free(hw);
}

static void test_cross_heap_overflow_returns_enomem_safely(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    uint32_t h_scan = 0u, h_dos = 0u, h_flip = 0u, h_lock = 0u, h_uc = 0u, h_hi = 0u;
    uint32_t h_bad = 0u;
    uint64_t va = 0ULL, off = 0ULL;
    uint64_t free_after_neighbors;

    setup_rtx3080_mm(hw, &dev);

    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_SCANOUT, 4096ULL, 0u, &h_scan, &va, &off) == 0);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_DOS, 4096ULL, 0u, &h_dos, &va, &off) == 0);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_FLIP, 4096ULL, 0u, &h_flip, &va, &off) == 0);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_LOCKABLE, 4096ULL, 0u, &h_lock, &va, &off) == 0);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_UC, 4096ULL, 0u, &h_uc, &va, &off) == 0);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_VRAM_ONLY, 0x10000ULL, 0u, &h_hi, &va, &off) == 0);
    free_after_neighbors = dev.vram_free_bytes;

    /* Overflow attempts across every heap must return -ENOMEM without leaking or corrupting neighbors. */
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_SCANOUT, NV9X_BAR1_SCANOUT_SIZE + 4096ULL, 0u, &h_bad, &va, &off) == -ENOMEM);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_SCANOUT, NV9X_BAR1_SCANOUT_SIZE, 0u, &h_bad, &va, &off) == -ENOMEM);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_DOS, NV9X_BAR1_DOS_SIZE + 4096ULL, 0u, &h_bad, &va, &off) == -ENOMEM);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_FLIP, NV9X_BAR1_FLIP_SIZE + 4096ULL, 0u, &h_bad, &va, &off) == -ENOMEM);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_LOCKABLE, 0x08000000ULL, 0u, &h_bad, &va, &off) == -ENOMEM);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_UC, NV9X_BAR1_UC_SIZE + 4096ULL, 0u, &h_bad, &va, &off) == -ENOMEM);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_VRAM_ONLY, RTX3080_HIGH_SIZE + 0x10000ULL, 0u, &h_bad, &va, &off) == -ENOMEM);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_VRAM_ONLY, UINT64_MAX, 0u, &h_bad, &va, &off) == -ENOMEM);

    /* Invalid size/heap/align return -EINVAL. */
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_SCANOUT, 0ULL, 0u, &h_bad, &va, &off) == -EINVAL);
    assert(nv9x_bo_alloc(&dev, 10u, 99u, 4096ULL, 0u, &h_bad, &va, &off) == -EINVAL);
    assert(nv9x_bo_alloc(&dev, 10u, NV9X_HEAP_BAR1_SCANOUT, 4096ULL, 3000u, &h_bad, &va, &off) == -EINVAL);

    /* Free bytes and all neighbor BOs remain completely intact. */
    assert(dev.vram_free_bytes == free_after_neighbors);
    assert(dev.mm->live_bo_count == 6u);
    assert(nv9x_bo_free(&dev, 10u, h_scan) == 0);
    assert(nv9x_bo_free(&dev, 10u, h_dos) == 0);
    assert(nv9x_bo_free(&dev, 10u, h_flip) == 0);
    assert(nv9x_bo_free(&dev, 10u, h_lock) == 0);
    assert(nv9x_bo_free(&dev, 10u, h_uc) == 0);
    assert(nv9x_bo_free(&dev, 10u, h_hi) == 0);
    assert(dev.mm->live_bo_count == 0u);
    assert(dev.vram_free_bytes == NV9X_BAR1_SIZE + RTX3080_HIGH_SIZE);

    nv9x_mm_destroy(&dev);
    free(hw);
}

static void test_ce_dma_copy_and_2d_blit_pushbuf(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    nv9x_bo_alloc_req_t alloc_req;
    nv9x_bo_map_req_t map_req;
    nv9x_bo_free_req_t free_req;
    nv9x_dma_copy_req_t dma_req;
    nv9x_dma_copy_req_t dma_out;
    nv9x_blit2d_req_t blit;
    nv9x_caps_t caps;
    pb_parsed_method_t methods[64];
    uint32_t mcnt, val, i, bytes_ret;
    uint32_t h_src = 0u, h_dst = 0u, h_peer = 0u;
    uint64_t va_src = 0ULL, off_src = 0ULL;
    uint64_t va_dst = 0ULL, off_dst = 0ULL;
    uint64_t va_peer = 0ULL, off_peer = 0ULL;
    uint64_t initial_free;

    setup_rtx3080_mm(hw, &dev);
    initial_free = dev.vram_free_bytes;

    /* Allocate src in BAR1 Lockable and dst in High VRAM via IOCTL path. */
    memset(&alloc_req, 0, sizeof(alloc_req));
    alloc_req.heap = NV9X_HEAP_BAR1_LOCKABLE;
    alloc_req.size = 0x10000ULL;
    alloc_req.align = 4096u;
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_BO_ALLOC,
                          &alloc_req, sizeof(alloc_req),
                          &alloc_req, sizeof(alloc_req), &bytes_ret) == 0);
    assert(bytes_ret == sizeof(alloc_req));
    h_src = alloc_req.handle;
    va_src = alloc_req.gpu_va;
    off_src = alloc_req.vram_off;
    assert(off_src >= NV9X_BAR1_LOCKABLE_OFF && off_src + 0x10000ULL <= NV9X_BAR1_UC_OFF);

    /* BO_MAP on BAR1 succeeds and returns valid CPU pointer. */
    memset(&map_req, 0, sizeof(map_req));
    map_req.handle = h_src;
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_BO_MAP,
                          &map_req, sizeof(map_req),
                          &map_req, sizeof(map_req), &bytes_ret) == 0);
    assert(map_req.cpu_ptr == (uint64_t)(uintptr_t)dev.bar1_lin + off_src);
    assert(map_req.gpu_va == va_src);
    assert(map_req.map_size == 0x10000ULL);

    /* GET_CAPS reflects live MM vram_total_bytes and vram_free_bytes. */
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_GET_CAPS,
                          NULL, 0u, &caps, sizeof(caps), &bytes_ret) == 0);
    assert(caps.vram_total_bytes == RTX3080_VRAM_BYTES);
    assert(caps.vram_free_bytes == initial_free - 0x10000ULL);

    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_VRAM_ONLY, 0x20000ULL, 0u,
                         &h_dst, &va_dst, &off_dst) == 0);
    assert(nv9x_bo_alloc(&dev, 200u, NV9X_HEAP_VRAM_ONLY, 0x10000ULL, 0u,
                         &h_peer, &va_peer, &off_peer) == 0);

    /* High-VRAM BO cannot be CPU-mapped directly. */
    memset(&map_req, 0, sizeof(map_req));
    map_req.handle = h_dst;
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_BO_MAP,
                          &map_req, sizeof(map_req),
                          &map_req, sizeof(map_req), &bytes_ret) == -EINVAL);

    /* CE DMA copy emits AMPERE_DMA_COPY_B (0xC7B5), never 0xC8B5. */
    memset(&dma_req, 0, sizeof(dma_req));
    dma_req.src_handle = h_src;
    dma_req.dst_handle = h_dst;
    dma_req.src_off = 0x1000ULL;
    dma_req.dst_off = 0x4000ULL;
    dma_req.size = 0x8000ULL;
    memset(&dma_out, 0, sizeof(dma_out));
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_BO_DMA_COPY,
                          &dma_req, sizeof(dma_req),
                          &dma_out, sizeof(dma_out), &bytes_ret) == 0);
    assert(dma_out.fence_out == 1ULL);
    assert(dev.mm->last_cmd_dwords > 0u);
    for (i = 0u; i < dev.mm->last_cmd_dwords; ++i) {
        assert(dev.mm->cmd_ring[dev.mm->last_cmd_offset + i] != 0xC8B5u);
    }
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[dev.mm->last_cmd_offset],
                            dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NV9X_METH_SET_OBJECT, &val));
    assert(val == 0xC7B5u);
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_OFFSET_IN_UPPER, &val));
    assert(val == (uint32_t)((va_src + 0x1000ULL) >> 32));
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_OFFSET_IN_LOWER, &val));
    assert(val == (uint32_t)((va_src + 0x1000ULL) & 0xFFFFFFFFu));
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_OFFSET_OUT_UPPER, &val));
    assert(val == (uint32_t)((va_dst + 0x4000ULL) >> 32));
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_OFFSET_OUT_LOWER, &val));
    assert(val == (uint32_t)((va_dst + 0x4000ULL) & 0xFFFFFFFFu));
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_LINE_LENGTH_IN, &val));
    assert(val == 0x8000u);
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_LINE_COUNT, &val));
    assert(val == 1u);
    assert(find_method(methods, mcnt, NV9X_SUBC_CE, NVC7B5_METH_LAUNCH_DMA, &val));
    assert((val & 0x3u) == NVC7B5_LAUNCH_XFER_NON_PIPELINED);
    assert((val & NVC7B5_LAUNCH_FLUSH_ENABLE) != 0u);

    /* Cross-PID DMA and out-of-bounds DMA rejected cleanly. */
    dma_req.dst_handle = h_peer;
    assert(nv9x_bo_dma_copy(&dev, 100u, &dma_req) == -EPERM);
    dma_req.dst_handle = h_dst;
    dma_req.size = 0x100000ULL;
    assert(nv9x_bo_dma_copy(&dev, 100u, &dma_req) == -EINVAL);

    /* 2D PATCOPY emits FERMI_TWOD_A (0x902D) solid rect fill methods. */
    memset(&blit, 0, sizeof(blit));
    blit.dst_handle = h_dst;
    blit.dst_x = 16u;
    blit.dst_y = 24u;
    blit.width = 64u;
    blit.height = 32u;
    blit.dst_pitch = 1024u;
    blit.rop_or_color = 0xFF336699u;
    blit.op_flags = NV9X_BLIT_OP_PATCOPY;
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_BLIT_2D,
                          &blit, sizeof(blit), NULL, 0u, &bytes_ret) == 0);
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[dev.mm->last_cmd_offset],
                            dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV9X_METH_SET_OBJECT, &val));
    assert(val == 0x902Du);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_MODE, &val));
    assert(val == NV902D_PRIM_MODE_RECTS);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_SOLID_PRIM_COLOR, &val));
    assert(val == 0xFF336699u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_X0, &val));
    assert(val == 16u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_RENDER_SOLID_PRIM_Y1, &val));
    assert(val == 56u);

    /* 2D SRCCOPY emits FERMI_TWOD_A (0x902D) pixels-from-memory blit methods. */
    memset(&blit, 0, sizeof(blit));
    blit.src_handle = h_src;
    blit.dst_handle = h_dst;
    blit.src_x = 4u;
    blit.src_y = 8u;
    blit.dst_x = 12u;
    blit.dst_y = 20u;
    blit.width = 48u;
    blit.height = 16u;
    blit.src_pitch = 512u;
    blit.dst_pitch = 1024u;
    blit.op_flags = NV9X_BLIT_OP_SRCCOPY;
    assert(nv9x_blit_2d(&dev, 100u, &blit) == 0);
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[dev.mm->last_cmd_offset],
                            dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV9X_METH_SET_OBJECT, &val));
    assert(val == 0x902Du);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_OPERATION, &val));
    assert(val == NV902D_OP_SRCCOPY);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_SRC_OFFSET_LOWER, &val));
    assert(val == (uint32_t)(va_src & 0xFFFFFFFFu));
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_PIXELS_DST_X0, &val));
    assert(val == 12u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_PIXELS_SRC_Y0_INT, &val));
    assert(val == 8u);

    /* 2D SRCCOLORKEY enables FERMI_TWOD_A color key registers. */
    blit.op_flags = NV9X_BLIT_OP_SRCCOLORKEY;
    blit.rop_or_color = 0x00FF00FFu;
    assert(nv9x_blit_2d(&dev, 100u, &blit) == 0);
    mcnt = parse_inc_stream(&dev.mm->cmd_ring[dev.mm->last_cmd_offset],
                            dev.mm->last_cmd_dwords, methods, 64u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_COLOR_KEY_ENABLE, &val));
    assert(val == 1u);
    assert(find_method(methods, mcnt, NV9X_SUBC_2D, NV902D_METH_SET_COLOR_KEY, &val));
    assert(val == 0x00FF00FFu);

    /* 2D DSTCOLORKEY is unsupported on 0x902D: must return -ENOSYS without emitting words. */
    {
        uint32_t dwords_before = dev.mm->cmd_total_dwords;
        uint64_t fence_before = dev.mm->last_fence;
        nv9x_blit2d_req_t bad;

        blit.op_flags = NV9X_BLIT_OP_DSTCOLORKEY;
        blit.rop_or_color = 0x00FF00FFu;
        assert(nv9x_blit_2d(&dev, 100u, &blit) == -ENOSYS);
        assert(dev.mm->cmd_total_dwords == dwords_before);
        assert(dev.mm->last_fence == fence_before);

        /* Unsupported ROP returns -ENOSYS with zero emitted words. */
        blit.op_flags = 0x5Au;
        assert(nv9x_blit_2d(&dev, 100u, &blit) == -ENOSYS);
        assert(dev.mm->cmd_total_dwords == dwords_before);
        assert(dev.mm->last_fence == fence_before);

        /* Dst pitch < 4 bytes. */
        memset(&bad, 0, sizeof(bad));
        bad.dst_handle = h_dst;
        bad.width = 4u;
        bad.height = 4u;
        bad.dst_pitch = 3u;
        bad.op_flags = NV9X_BLIT_OP_PATCOPY;
        assert(nv9x_blit_2d(&dev, 100u, &bad) == -EINVAL);

        /* Dst row width ((dst_x + width) * 4) exceeds dst_pitch. */
        bad.dst_pitch = 64u;
        bad.dst_x = 12u;
        bad.width = 5u; /* (12 + 5) * 4 = 68 > 64 */
        assert(nv9x_blit_2d(&dev, 100u, &bad) == -EINVAL);

        /* Dst rows ((dst_y + height) * dst_pitch) exceed dst->size (0x20000). */
        bad.dst_x = 0u;
        bad.width = 16u;
        bad.dst_pitch = 1024u;
        bad.dst_y = 120u;
        bad.height = 16u; /* 136 * 1024 = 139264 > 131072 */
        assert(nv9x_blit_2d(&dev, 100u, &bad) == -EINVAL);

        /* Src pitch < 4, src row overflow, and src BO bounds overflow on SRCCOPY/STRETCH. */
        bad.dst_y = 0u;
        bad.height = 4u;
        bad.src_handle = h_src;
        bad.op_flags = NV9X_BLIT_OP_SRCCOPY;
        bad.src_pitch = 2u;
        assert(nv9x_blit_2d(&dev, 100u, &bad) == -EINVAL);

        bad.src_pitch = 64u;
        bad.src_x = 8u;
        bad.width = 9u; /* (8 + 9) * 4 = 68 > 64 */
        bad.op_flags = NV9X_BLIT_OP_SRCCOPY | NV9X_BLIT_OP_STRETCH;
        assert(nv9x_blit_2d(&dev, 100u, &bad) == -EINVAL);

        bad.src_x = 0u;
        bad.width = 16u;
        bad.src_pitch = 1024u;
        bad.src_y = 60u;
        bad.height = 8u; /* 68 * 1024 = 69632 > 65536 (h_src) */
        bad.op_flags = NV9X_BLIT_OP_SRCCOPY;
        assert(nv9x_blit_2d(&dev, 100u, &bad) == -EINVAL);

        /* Confirm none of the rejected blits emitted any commands or bumped fence. */
        assert(dev.mm->cmd_total_dwords == dwords_before);
        assert(dev.mm->last_fence == fence_before);
    }

    /* Unmap and free via IOCTL. */
    free_req.handle = h_src;
    free_req.flags = 0u;
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_BO_UNMAP,
                          &free_req, sizeof(free_req), NULL, 0u, &bytes_ret) == 0);
    assert(nv9x_vxd_ioctl(&dev, 100u, NV9X_IOCTL_BO_FREE,
                          &free_req, sizeof(free_req), NULL, 0u, &bytes_ret) == 0);
    assert(nv9x_bo_free(&dev, 100u, h_dst) == 0);
    assert(nv9x_bo_free(&dev, 200u, h_peer) == 0);
    assert(dev.vram_free_bytes == initial_free);

    nv9x_mm_destroy(&dev);
    free(hw);
}

static void test_vxd_pid_destroy_reclaims_bos_and_channels_without_touching_peer_pid(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    uint32_t h100[4];
    uint32_t h200[3];
    uint64_t va = 0ULL, off = 0ULL, sz = 0ULL;
    uint32_t heap = 0u;
    uint64_t initial_free;
    uint64_t pid200_bytes;
    uint32_t reclaimed;
    uint32_t i;

    setup_rtx3080_mm(hw, &dev);
    initial_free = dev.vram_free_bytes;

    /* PID 100 allocates 4 BOs across BAR1 and High VRAM. */
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_BAR1_SCANOUT, 0x100000ULL, 4096u, &h100[0], &va, &off) == 0);
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_BAR1_FLIP, 0x200000ULL, 4096u, &h100[1], &va, &off) == 0);
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_BAR1_UC, 4096ULL, 4096u, &h100[2], &va, &off) == 0);
    assert(nv9x_bo_alloc(&dev, 100u, NV9X_HEAP_VRAM_ONLY, 0x100000ULL, 0u, &h100[3], &va, &off) == 0);

    /* PID 200 allocates 3 BOs across BAR1 and High VRAM. */
    assert(nv9x_bo_alloc(&dev, 200u, NV9X_HEAP_BAR1_DOS, 0x10000ULL, 4096u, &h200[0], &va, &off) == 0);
    assert(nv9x_bo_alloc(&dev, 200u, NV9X_HEAP_BAR1_LOCKABLE, 0x20000ULL, 4096u, &h200[1], &va, &off) == 0);
    assert(nv9x_bo_alloc(&dev, 200u, NV9X_HEAP_VRAM_ONLY, 0x40000ULL, 0u, &h200[2], &va, &off) == 0);
    pid200_bytes = 0x10000ULL + 0x20000ULL + 0x40000ULL;

    assert(dev.mm->live_bo_count == 7u);

    /* Reclaim PID 100: must return exactly 4 and leave PID 200 untouched. */
    reclaimed = nv9x_pid_cleanup(&dev, 100u);
    assert(reclaimed == 4u);
    assert(nv9x_pid_cleanup(&dev, 100u) == 0u);
    assert(dev.mm->live_bo_count == 3u);
    assert(dev.vram_free_bytes == initial_free - pid200_bytes);

    /* Cross-PID free attempts from PID 100 on PID 200 handles must fail with -EPERM. */
    for (i = 0u; i < 3u; ++i) {
        assert(nv9x_bo_free(&dev, 100u, h200[i]) == -EPERM);
        assert(nv9x_bo_lookup(&dev, 200u, h200[i], &va, &off, &sz, &heap) == 0);
    }

    /* Reclaimed PID 100 handles are gone (-ENOENT). */
    for (i = 0u; i < 4u; ++i) {
        assert(nv9x_bo_free(&dev, 100u, h100[i]) == -ENOENT);
    }

    /* Clean up PID 200 and verify complete reclamation. */
    assert(nv9x_pid_cleanup(&dev, 200u) == 3u);
    assert(dev.mm->live_bo_count == 0u);
    assert(dev.mm->va_leaf_count == 0u);
    assert(dev.vram_free_bytes == initial_free);

    nv9x_mm_destroy(&dev);
    free(hw);
}

static void test_buddy_node_reserve_prevents_leak(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t dev;
    uint32_t handles[64];
    uint32_t h_extra = 0u;
    uint64_t va = 0ULL;
    uint64_t off = 0ULL;
    uint64_t initial_free;
    uint32_t initial_nodes;
    uint64_t free_before_fail;
    uint32_t saved_free_node_count;
    uint32_t i;

    setup_rtx3080_mm(hw, &dev);
    initial_free = dev.vram_free_bytes;
    initial_nodes = dev.mm->free_node_count;

    /* Fragment High VRAM with 64 adjacent 64 KB blocks, free odd slots to prevent coalescing. */
    for (i = 0u; i < 64u; ++i) {
        assert(nv9x_bo_alloc(&dev, 300u, NV9X_HEAP_VRAM_ONLY, 0x10000ULL, 0u,
                             &handles[i], &va, &off) == 0);
    }
    for (i = 1u; i < 64u; i += 2u) {
        assert(nv9x_bo_free(&dev, 300u, handles[i]) == 0);
        handles[i] = 0u;
    }
    assert(dev.mm->live_buddy_allocs == 32u);

    /*
     * Simulate buddy node pool reaching the reserve floor (free_node_count == live_buddy_allocs):
     * a new allocation must fail closed with -ENOMEM without mutating free_bytes, and freeing
     * every live block afterwards must restore 100% of VRAM without leaking.
     */
    free_before_fail = dev.mm->heaps[NV9X_HEAP_VRAM_ONLY].free_bytes;
    saved_free_node_count = dev.mm->free_node_count;
    dev.mm->free_node_count = dev.mm->live_buddy_allocs;
    assert(nv9x_bo_alloc(&dev, 300u, NV9X_HEAP_VRAM_ONLY, 0x10000ULL, 0u,
                         &h_extra, &va, &off) == -ENOMEM);
    assert(dev.mm->heaps[NV9X_HEAP_VRAM_ONLY].free_bytes == free_before_fail);
    assert(dev.mm->live_buddy_allocs == 32u);
    dev.mm->free_node_count = saved_free_node_count;

    for (i = 0u; i < 64u; i += 2u) {
        assert(nv9x_bo_free(&dev, 300u, handles[i]) == 0);
    }
    assert(dev.mm->live_buddy_allocs == 0u);
    assert(dev.mm->free_node_count == initial_nodes);
    assert(dev.vram_free_bytes == initial_free);

    nv9x_mm_destroy(&dev);
    free(hw);
}

static void test_mm_pool_exhaustion_returns_enospc_without_clobber(void)
{
    nv9x_mock_hw_t *hw = alloc_mock();
    nv9x_device_t devs[5];
    uint32_t h_canary = 0u;
    uint64_t va_canary = 0ULL;
    uint64_t off_canary = 0ULL;
    uint64_t va_chk = 0ULL;
    uint64_t off_chk = 0ULL;
    uint64_t sz_chk = 0ULL;
    uint32_t heap_chk = 0u;
    nv9x_mm_t *ptrs[4];
    uint32_t i;

    nv9x_mock_hw_init(hw, 0x2206u, 0xFC000000ULL, 0xE0000000ULL,
                      NV9X_BAR1_SIZE, RTX3080_VRAM_BYTES);
    for (i = 0u; i < 5u; ++i) {
        nv9x_vxd_init_device(&devs[i], &hw->ops);
    }

    for (i = 0u; i < 4u; ++i) {
        assert(nv9x_mm_init(&devs[i], RTX3080_VRAM_BYTES, RTX3080_WPR2_LO) == 0);
        assert(devs[i].mm != NULL);
        ptrs[i] = devs[i].mm;
    }
    assert(nv9x_bo_alloc(&devs[0], 42u, NV9X_HEAP_BAR1_LOCKABLE, 0x10000ULL, 4096u,
                         &h_canary, &va_canary, &off_canary) == 0);

    /* 5th distinct live device must fail with -ENOSPC without clobbering slots 0..3. */
    assert(nv9x_mm_init(&devs[4], RTX3080_VRAM_BYTES, RTX3080_WPR2_LO) == -ENOSPC);
    assert(devs[4].mm == NULL);
    for (i = 0u; i < 4u; ++i) {
        assert(devs[i].mm == ptrs[i]);
        assert(devs[i].mm->owner == &devs[i]);
    }
    assert(nv9x_bo_lookup(&devs[0], 42u, h_canary, &va_chk, &off_chk, &sz_chk, &heap_chk) == 0);
    assert(va_chk == va_canary && off_chk == off_canary && sz_chk == 0x10000ULL);

    /* Releasing slot 1 allows device 4 to initialize cleanly while slot 0 stays intact. */
    nv9x_mm_destroy(&devs[1]);
    assert(devs[1].mm == NULL);
    assert(nv9x_mm_init(&devs[4], RTX3080_VRAM_BYTES, RTX3080_WPR2_LO) == 0);
    assert(devs[4].mm == ptrs[1]);
    assert(nv9x_bo_lookup(&devs[0], 42u, h_canary, &va_chk, &off_chk, &sz_chk, &heap_chk) == 0);
    assert(va_chk == va_canary && off_chk == off_canary);

    nv9x_mm_destroy(&devs[0]);
    nv9x_mm_destroy(&devs[2]);
    nv9x_mm_destroy(&devs[3]);
    nv9x_mm_destroy(&devs[4]);
    free(hw);
}

static void test_allocator_metadata_footprint_under_8mb(void)
{
    printf("INFO: sizeof(nv9x_mm_t) = %lu bytes\n", (unsigned long)sizeof(nv9x_mm_t));
    assert(sizeof(nv9x_mm_t) < MAX_MM_META_BYTES);
}

int main(void)
{
    test_bar1_4_partitions_stay_in_bounds();
    test_high_vram_alignment_subslab_and_coalesce();
    test_cross_heap_overflow_returns_enomem_safely();
    test_ce_dma_copy_and_2d_blit_pushbuf();
    test_vxd_pid_destroy_reclaims_bos_and_channels_without_touching_peer_pid();
    test_buddy_node_reserve_prevents_leak();
    test_mm_pool_exhaustion_returns_enospc_without_clobber();
    test_allocator_metadata_footprint_under_8mb();
    printf("PASS: test_m1_vram_vmm\n");
    return 0;
}
