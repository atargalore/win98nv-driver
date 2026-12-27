/* SPDX-License-Identifier: MIT */
#ifndef NV9X_ABI_H
#define NV9X_ABI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Cross-compiler static assertion helper (C11, GCC/Clang, Open Watcom C89/C99). */
#define NV9X_CAT_IMPL(a, b) a##b
#define NV9X_CAT(a, b)      NV9X_CAT_IMPL(a, b)
#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
#define NV9X_STATIC_ASSERT(cond, msg) _Static_assert((cond), msg)
#elif defined(__GNUC__) || defined(__clang__)
#define NV9X_STATIC_ASSERT(cond, msg) __extension__ _Static_assert((cond), msg)
#else
#define NV9X_STATIC_ASSERT(cond, msg) \
    typedef char NV9X_CAT(nv9x_static_assert_, __LINE__)[(cond) ? 1 : -1]
#endif

/* Cross-compiler inline helper (C99/C11, Open Watcom, C89). */
#if defined(__cplusplus)
#define NV9X_INLINE static inline
#elif defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L
#define NV9X_INLINE static inline
#elif defined(__WATCOMC__) || defined(_MSC_VER)
#define NV9X_INLINE static __inline
#elif defined(__GNUC__) || defined(__clang__)
#define NV9X_INLINE static __inline__
#else
#define NV9X_INLINE static
#endif

/* Frozen Ring-0 <-> User-mode identity and versioning. */
#ifndef NV9X_VXD_ID
#define NV9X_VXD_ID             0x7D90u
#endif
#define NV9X_ABI_MAGIC          0x5839564Eu /* 'NV9X' LE */
#define NV9X_ABI_VERSION        1u
#define NV9X_VXD_DEVICE_NAME    "\\\\.\\NV9X.VXD"
#define NV9X_CLSID_CPL_STR      "{7D90C001-4E56-3958-9853-454746583031}"

/* Architectural limits and fixed 256 MB BAR1 aperture map. */
#define NV9X_BAR0_SIZE          0x01000000u /* 16 MB MMIO */
#define NV9X_BAR1_SIZE          0x10000000u /* 256 MB aperture */
#define NV9X_BAR1_SCANOUT_OFF   0x00000000u /* 32 MB WC primary scanout + cursor */
#define NV9X_BAR1_SCANOUT_SIZE  0x02000000u
#define NV9X_BAR1_DOS_OFF       0x02000000u /* 32 MB WC DOS VBE/VGA/Glide */
#define NV9X_BAR1_DOS_SIZE      0x02000000u
#define NV9X_BAR1_FLIP_OFF      0x04000000u /* 64 MB WC DDraw flip + VB/IB/CB ring */
#define NV9X_BAR1_FLIP_SIZE     0x04000000u
#define NV9X_BAR1_LOCKABLE_OFF  0x08000000u /* 127 MB WC lockable surfaces/BOs */
#define NV9X_BAR1_LOCKABLE_SIZE 0x07F00000u
#define NV9X_BAR1_UC_OFF        0x0FF00000u /* 1 MB UC semaphores/notifiers */
#define NV9X_BAR1_UC_SIZE       0x00100000u
#define NV9X_HIGH_VRAM_OFF      0x10000000u /* GPU-only VRAM >= 256 MB */

#define NV9X_GSP_BRANCH_MAJOR       570u
#define NV9X_GAMMA_ENTRIES          256u
#define NV9X_CURSOR_DIM             64u
#define NV9X_WARM_UNLOAD_TIMEOUT_MS 1500u
#define NV9X_BOOT_LOG_MAX_BYTES     (256u * 1024u)

/* Memory heap identifiers for NV9X_IOCTL_BO_ALLOC. */
#define NV9X_HEAP_BAR1_SCANOUT      0u
#define NV9X_HEAP_BAR1_DOS          1u
#define NV9X_HEAP_BAR1_FLIP         2u
#define NV9X_HEAP_BAR1_LOCKABLE     3u
#define NV9X_HEAP_BAR1_UC           4u
#define NV9X_HEAP_VRAM_ONLY         5u
#define NV9X_HEAP_SYS_COHERENT_GART 6u
#define NV9X_HEAP_COUNT             7u

/* Mode info flags. */
#define NV9X_MODE_FLAG_SCALED       (1u << 0)
#define NV9X_MODE_FLAG_CLUT_CONV    (1u << 1)
#define NV9X_MODE_FLAG_NATIVE       (1u << 2)

/* 2D blit operation flags (nv9x_blit2d_req_t.op_flags). */
#define NV9X_BLIT_OP_PATCOPY        0u
#define NV9X_BLIT_OP_SRCCOPY        1u
#define NV9X_BLIT_OP_SRCCOLORKEY    2u
#define NV9X_BLIT_OP_DSTCOLORKEY    3u
#define NV9X_BLIT_OP_STRETCH        (1u << 8)
#define NV9X_BLIT_OP_ROP_MASK       0xFFu

/* DOS state IOCTL ops. */
#define NV9X_DOS_OP_QUERY           0u
#define NV9X_DOS_OP_FOCUS_SWITCH    1u
#define NV9X_DOS_OP_SET_MODE        2u
#define NV9X_DOS_OP_PRESENT         3u

/* Win32 DeviceIoControl codes (FILE_DEVICE_UNKNOWN = 0x22, METHOD_BUFFERED = 0). */
#define NV9X_CTL_CODE(fn)           ((0x0022u << 16) | (((uint32_t)(fn)) << 2))

#define NV9X_IOCTL_GET_CAPS         NV9X_CTL_CODE(0x801u)
#define NV9X_IOCTL_MODE_LIST        NV9X_CTL_CODE(0x802u)
#define NV9X_IOCTL_MODE_SET         NV9X_CTL_CODE(0x803u)
#define NV9X_IOCTL_MODE_GET         NV9X_CTL_CODE(0x804u)
#define NV9X_IOCTL_GET_SCANLINE     NV9X_CTL_CODE(0x805u)
#define NV9X_IOCTL_WAIT_VBLANK      NV9X_CTL_CODE(0x806u)
#define NV9X_IOCTL_CURSOR_SET       NV9X_CTL_CODE(0x807u)
#define NV9X_IOCTL_BO_ALLOC         NV9X_CTL_CODE(0x810u)
#define NV9X_IOCTL_BO_FREE          NV9X_CTL_CODE(0x811u)
#define NV9X_IOCTL_BO_MAP           NV9X_CTL_CODE(0x812u)
#define NV9X_IOCTL_BO_UNMAP         NV9X_CTL_CODE(0x813u)
#define NV9X_IOCTL_BO_DMA_COPY      NV9X_CTL_CODE(0x814u)
#define NV9X_IOCTL_CHAN_CREATE      NV9X_CTL_CODE(0x820u)
#define NV9X_IOCTL_CHAN_DESTROY     NV9X_CTL_CODE(0x821u)
#define NV9X_IOCTL_CHAN_SUBMIT      NV9X_CTL_CODE(0x822u)
#define NV9X_IOCTL_CHAN_WAIT_FENCE  NV9X_CTL_CODE(0x823u)
#define NV9X_IOCTL_CHAN_QUERY_FENCE NV9X_CTL_CODE(0x824u)
#define NV9X_IOCTL_BLIT_2D          NV9X_CTL_CODE(0x830u)
#define NV9X_IOCTL_SET_GAMMA_LUT    NV9X_CTL_CODE(0x831u)
#define NV9X_IOCTL_RELOAD_CONFIG    NV9X_CTL_CODE(0x832u)
#define NV9X_IOCTL_DOS_STATE        NV9X_CTL_CODE(0x840u)
#define NV9X_IOCTL_GLIDE_DISPATCH   NV9X_CTL_CODE(0x841u)

#pragma pack(push, 1)

typedef struct nv9x_caps {
    uint32_t abi_magic;
    uint32_t abi_version;
    uint32_t vxd_id;
    uint32_t config_gen;
    uint16_t pci_vendor;
    uint16_t pci_device;
    uint8_t  sm_arch;
    uint8_t  pat_wc_active;
    uint8_t  gsp_ready;
    uint8_t  active_head;
    uint32_t cls_3d;
    uint32_t cls_disp;
    uint32_t cls_disp_core;
    uint32_t cls_compute;
    uint32_t cls_ce;
    uint32_t cls_2d;
    uint64_t bar0_phys;
    uint64_t bar1_phys;
    uint64_t vram_total_bytes;
    uint64_t vram_free_bytes;
    uint64_t wpr2_lo;
    uint32_t bar1_size;
    uint32_t bar1_scanout_off;
    uint32_t bar1_dos_off;
    uint32_t bar1_flip_off;
    uint32_t bar1_lockable_off;
    uint32_t bar1_uc_off;
    uint32_t active_width;
    uint32_t active_height;
    uint32_t active_bpp;
    uint32_t active_refresh_hz;
} nv9x_caps_t;

typedef struct nv9x_mode_info {
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t refresh_hz;
    uint32_t pitch_bytes;
    uint32_t buffer_count;
    uint32_t flags;
    uint32_t scanout_off;
} nv9x_mode_info_t;

typedef struct nv9x_cursor_req {
    int32_t  x;
    int32_t  y;
    uint32_t visible;
    uint32_t hotspot_xy;
    uint64_t argb64_user_ptr;
} nv9x_cursor_req_t;

typedef struct nv9x_bo_alloc_req {
    uint64_t size;
    uint64_t gpu_va;
    uint64_t vram_off;
    uint32_t heap;
    uint32_t align;
    uint32_t flags;
    uint32_t handle;
    uint64_t cpu_ptr;
} nv9x_bo_alloc_req_t;

typedef struct nv9x_bo_free_req {
    uint32_t handle;
    uint32_t flags;
} nv9x_bo_free_req_t;

typedef struct nv9x_bo_map_req {
    uint64_t cpu_ptr;
    uint64_t gpu_va;
    uint64_t map_size;
    uint32_t handle;
    uint32_t flags;
} nv9x_bo_map_req_t;

typedef struct nv9x_dma_copy_req {
    uint64_t src_off;
    uint64_t dst_off;
    uint64_t size;
    uint32_t src_handle;
    uint32_t dst_handle;
    uint32_t flags;
    uint32_t reserved;
    uint64_t fence_out;
} nv9x_dma_copy_req_t;

typedef struct nv9x_chan_create_req {
    uint32_t cls_3d;
    uint32_t flags;
    uint32_t chan_handle;
    uint32_t reserved;
    uint64_t notifier_gpu_va;
} nv9x_chan_create_req_t;

typedef struct nv9x_chan_submit_req {
    uint64_t cmd_user_ptr;
    uint64_t fence_out;
    uint32_t chan_handle;
    uint32_t bo_handle;
    uint32_t cmd_offset;
    uint32_t num_dwords;
    uint32_t flags;
    uint32_t reserved;
} nv9x_chan_submit_req_t;

typedef struct nv9x_fence_req {
    uint64_t fence;
    uint32_t chan_handle;
    uint32_t timeout_ms;
    uint32_t signaled;
    uint32_t reserved;
} nv9x_fence_req_t;

typedef struct nv9x_blit2d_req {
    uint32_t src_handle;
    uint32_t dst_handle;
    uint32_t src_x;
    uint32_t src_y;
    uint32_t dst_x;
    uint32_t dst_y;
    uint32_t width;
    uint32_t height;
    uint32_t src_pitch;
    uint32_t dst_pitch;
    uint32_t rop_or_color;
    uint32_t op_flags;
} nv9x_blit2d_req_t;

typedef struct nv9x_gamma_lut {
    uint16_t red[NV9X_GAMMA_ENTRIES];
    uint16_t green[NV9X_GAMMA_ENTRIES];
    uint16_t blue[NV9X_GAMMA_ENTRIES];
} nv9x_gamma_lut_t;

typedef struct nv9x_dos_state_req {
    uint32_t vm_id;
    uint32_t op;
    uint32_t mode;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t flags;
    uint32_t status;
} nv9x_dos_state_req_t;

typedef struct nv9x_glide_req {
    uint64_t data_user_ptr;
    uint64_t fence_out;
    uint32_t version;
    uint32_t opcode;
    uint32_t chan_handle;
    uint32_t data_bytes;
    uint32_t flags;
    uint32_t status;
} nv9x_glide_req_t;

#pragma pack(pop)

NV9X_STATIC_ASSERT(sizeof(nv9x_caps_t) == 128u, "nv9x_caps_t must be 128 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_mode_info_t) == 32u, "nv9x_mode_info_t must be 32 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_cursor_req_t) == 24u, "nv9x_cursor_req_t must be 24 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_bo_alloc_req_t) == 48u, "nv9x_bo_alloc_req_t must be 48 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_bo_free_req_t) == 8u, "nv9x_bo_free_req_t must be 8 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_bo_map_req_t) == 32u, "nv9x_bo_map_req_t must be 32 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_dma_copy_req_t) == 48u, "nv9x_dma_copy_req_t must be 48 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_chan_create_req_t) == 24u, "nv9x_chan_create_req_t must be 24 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_chan_submit_req_t) == 40u, "nv9x_chan_submit_req_t must be 40 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_fence_req_t) == 24u, "nv9x_fence_req_t must be 24 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_blit2d_req_t) == 48u, "nv9x_blit2d_req_t must be 48 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_gamma_lut_t) == 1536u, "nv9x_gamma_lut_t must be 1536 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_dos_state_req_t) == 32u, "nv9x_dos_state_req_t must be 32 bytes");
NV9X_STATIC_ASSERT(sizeof(nv9x_glide_req_t) == 40u, "nv9x_glide_req_t must be 40 bytes");

#ifdef __cplusplus
}
#endif

#endif /* NV9X_ABI_H */
