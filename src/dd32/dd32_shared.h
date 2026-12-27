/* SPDX-License-Identifier: MIT */
#ifndef NV9X_DD32_SHARED_H
#define NV9X_DD32_SHARED_H

/*
 * Shared types, DirectDraw 1-7 HAL interfaces, per-PID VxD handle table API,
 * and reserved slots for Task 10 (VB/IB/CB ring) and Task 12 (D3D HAL / TIC /
 * TSC pools).
 *
 * Self-contained C99/C11 with zero WineD3D dependencies and zero <windows.h>
 * requirement so it compiles cleanly under both 64-bit host GCC and 32-bit
 * i686-w64-mingw32-gcc.
 */

#include <stddef.h>
#include <stdint.h>

#include "nv9x_abi.h"
#include "nv9x_config.h"
#include "nv9x_pci_ids.h"
#include "nv9x_pushbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) && (defined(__GNUC__) || defined(__clang__))
#define NV9X_DD32_SHARED_DATA __attribute__((section(".nvshrd")))
#else
#define NV9X_DD32_SHARED_DATA
#endif

/* DirectDraw HRESULT return codes. */
#define NV9X_DD_OK                      0x00000000u
#define NV9X_DDERR_GENERIC              0x80004005u
#define NV9X_DDERR_UNSUPPORTED          0x80004001u
#define NV9X_DDERR_OUTOFMEMORY          0x8007000Eu
#define NV9X_DDERR_INVALIDPARAMS        0x80070057u
#define NV9X_DDERR_INVALIDCAPS          0x88760064u
#define NV9X_DDERR_INVALIDOBJECT        0x88760082u
#define NV9X_DDERR_OUTOFVIDEOMEMORY     0x8876017Cu
#define NV9X_DDERR_NOTLOCKED            0x8876018Eu
#define NV9X_DDERR_SURFACEBUSY          0x887601AEu
#define NV9X_DDERR_SURFACELOST          0x887601C2u
#define NV9X_DDERR_WASSTILLDRAWING      0x8876021Cu
#define NV9X_DDERR_NOOVERLAYHW          0x88760258u

/* Win98 DDHAL callback disposition codes. */
#define NV9X_DDHAL_DRIVER_NOTHANDLED    0u
#define NV9X_DDHAL_DRIVER_HANDLED       1u

/* DirectDraw surface caps (DDSCAPS_*). */
#define NV9X_DDSCAPS_BACKBUFFER         0x00000004u
#define NV9X_DDSCAPS_COMPLEX            0x00000008u
#define NV9X_DDSCAPS_FLIP               0x00000010u
#define NV9X_DDSCAPS_FRONTBUFFER        0x00000020u
#define NV9X_DDSCAPS_OFFSCREENPLAIN     0x00000040u
#define NV9X_DDSCAPS_OVERLAY            0x00000080u
#define NV9X_DDSCAPS_PRIMARYSURFACE     0x00000200u
#define NV9X_DDSCAPS_SYSTEMMEMORY       0x00000800u
#define NV9X_DDSCAPS_TEXTURE            0x00001000u
#define NV9X_DDSCAPS_3DDEVICE           0x00002000u
#define NV9X_DDSCAPS_VIDEOMEMORY        0x00004000u
#define NV9X_DDSCAPS_ZBUFFER            0x00020000u
#define NV9X_DDSCAPS_MIPMAP             0x00400000u
#define NV9X_DDSCAPS_LOCALVIDMEM        0x10000000u
#define NV9X_DDSCAPS_NONLOCALVIDMEM     0x20000000u

/* DirectDraw Lock flags (DDLOCK_*). */
#define NV9X_DDLOCK_READONLY            0x00000010u
#define NV9X_DDLOCK_WRITEONLY           0x00000020u
#define NV9X_DDLOCK_NOOVERWRITE         0x00001000u
#define NV9X_DDLOCK_DISCARDCONTENTS     0x00002000u
#define NV9X_DDLOCK_DONOTWAIT           0x00004000u

/* DirectDraw Blt flags (DDBLT_*). */
#define NV9X_DDBLT_ASYNC                0x00000200u
#define NV9X_DDBLT_COLORFILL            0x00000400u
#define NV9X_DDBLT_KEYDEST              0x00002000u
#define NV9X_DDBLT_KEYDESTOVERRIDE      0x00004000u
#define NV9X_DDBLT_KEYSRC               0x00008000u
#define NV9X_DDBLT_KEYSRCOVERRIDE       0x00010000u
#define NV9X_DDBLT_ROP                  0x00020000u
#define NV9X_DDBLT_WAIT                 0x01000000u
#define NV9X_DDBLT_DONOTWAIT            0x08000000u

/* DirectDraw Flip flags (DDFLIP_*). */
#define NV9X_DDFLIP_WAIT                0x00000001u
#define NV9X_DDFLIP_NOVSYNC             0x00000008u
#define NV9X_DDFLIP_DONOTWAIT           0x00000020u

/* DirectDraw GetFlipStatus flags (DDGFS_*). */
#define NV9X_DDGFS_CANFLIP              0x00000001u
#define NV9X_DDGFS_ISFLIPDONE           0x00000002u

/* DirectDraw UpdateOverlay flags (DDOVER_*). */
#define NV9X_DDOVER_KEYDEST             0x00000040u
#define NV9X_DDOVER_HIDE                0x00000200u
#define NV9X_DDOVER_KEYSRC              0x00000400u
#define NV9X_DDOVER_SHOW                0x00004000u

/* DirectDraw DDCAPS capability bits. */
#define NV9X_DDCAPS_3D                  0x00000001u
#define NV9X_DDCAPS_BLT                 0x00000040u
#define NV9X_DDCAPS_BLTSTRETCH          0x00000200u
#define NV9X_DDCAPS_COLORKEY            0x00000400u
#define NV9X_DDCAPS_OVERLAY             0x00000800u
#define NV9X_DDCAPS_OVERLAYSTRETCH      0x00004000u
#define NV9X_DDCAPS_READSCANLINE        0x00020000u
#define NV9X_DDCAPS_CANBLTSYSMEM        0x00080000u
#define NV9X_DDCAPS_BLTCOLORFILL        0x04000000u

#define NV9X_DDCAPS2_WIDESURFACES       0x00001000u
#define NV9X_DDCAPS2_PRIMARYGAMMA       0x00020000u
#define NV9X_DDCAPS2_CANRENDERWINDOWED  0x00080000u
#define NV9X_DDCAPS2_FLIPINTERVAL       0x00200000u
#define NV9X_DDCAPS2_FLIPNOVSYNC        0x00400000u

#define NV9X_DDCKEYCAPS_DESTBLT         0x00000002u
#define NV9X_DDCKEYCAPS_DESTOVERLAY     0x00000004u
#define NV9X_DDCKEYCAPS_SRCBLT          0x00000200u
#define NV9X_DDCKEYCAPS_SRCOVERLAY      0x00000400u

/* FourCC pixel formats. */
#define NV9X_FOURCC_YUY2                0x32595559u /* 'YUY2' LE */
#define NV9X_FOURCC_UYVY                0x59565955u /* 'UYVY' LE */
#define NV9X_FOURCC_DXT1                0x31545844u
#define NV9X_FOURCC_DXT2                0x32545844u
#define NV9X_FOURCC_DXT3                0x33545844u
#define NV9X_FOURCC_DXT4                0x34545844u
#define NV9X_FOURCC_DXT5                0x35545844u

/* DirectDraw reported VRAM limits (bit 31 strictly 0). */
#define NV9X_DD32_MIN_VRAM_MB           64u
#define NV9X_DD32_DEF_VRAM_MB           256u
#define NV9X_DD32_MAX_VRAM_MB           512u

/* Static table capacities. */
#define NV9X_DD32_MAX_PID_HANDLES       64u
#define NV9X_DD32_MAX_SURFACES          128u
#define NV9X_DD32_PB_CAP_DWORDS         128u

/* Dedicated subchannel for GA102_DISP_WINDOW_CHANNEL_DMA (0xC67E). */
#define NV9X_SUBC_DISP_WIN              5u

/*
 * Guarded hardware method offsets (mirrors vxd_platform.h so dd32 builds
 * standalone under i686-w64-mingw32-gcc without including Ring-0 headers).
 */
#ifndef NV9X_METH_SET_OBJECT
#define NV9X_METH_SET_OBJECT                    0x0000u
#endif

#ifndef NVC7B5_METH_LAUNCH_DMA
#define NVC7B5_METH_LAUNCH_DMA                  0x0300u
#define NVC7B5_METH_OFFSET_IN_UPPER             0x0400u
#define NVC7B5_METH_OFFSET_IN_LOWER             0x0404u
#define NVC7B5_METH_OFFSET_OUT_UPPER            0x0408u
#define NVC7B5_METH_OFFSET_OUT_LOWER            0x040Cu
#define NVC7B5_METH_PITCH_IN                    0x0410u
#define NVC7B5_METH_PITCH_OUT                   0x0414u
#define NVC7B5_METH_LINE_LENGTH_IN              0x0418u
#define NVC7B5_METH_LINE_COUNT                  0x041Cu
#define NVC7B5_LAUNCH_XFER_NON_PIPELINED        (2u << 0)
#define NVC7B5_LAUNCH_FLUSH_ENABLE              (1u << 2)
#define NVC7B5_LAUNCH_SRC_LAYOUT_PITCH          (1u << 7)
#define NVC7B5_LAUNCH_DST_LAYOUT_PITCH          (1u << 8)
#define NVC7B5_LAUNCH_SRC_TYPE_VIRTUAL          (0u << 12)
#define NVC7B5_LAUNCH_DST_TYPE_VIRTUAL          (0u << 13)
#endif

#ifndef NV902D_METH_SET_DST_FORMAT
#define NV902D_METH_SET_DST_FORMAT              0x0200u
#define NV902D_METH_SET_DST_MEMORY_LAYOUT       0x0204u
#define NV902D_METH_SET_DST_PITCH               0x0214u
#define NV902D_METH_SET_DST_WIDTH               0x0218u
#define NV902D_METH_SET_DST_HEIGHT              0x021Cu
#define NV902D_METH_SET_DST_OFFSET_UPPER        0x0220u
#define NV902D_METH_SET_DST_OFFSET_LOWER        0x0224u
#define NV902D_METH_SET_SRC_FORMAT              0x0230u
#define NV902D_METH_SET_SRC_MEMORY_LAYOUT       0x0234u
#define NV902D_METH_SET_SRC_PITCH               0x0244u
#define NV902D_METH_SET_SRC_WIDTH               0x0248u
#define NV902D_METH_SET_SRC_HEIGHT              0x024Cu
#define NV902D_METH_SET_SRC_OFFSET_UPPER        0x0250u
#define NV902D_METH_SET_SRC_OFFSET_LOWER        0x0254u
#define NV902D_METH_SET_COLOR_KEY_FORMAT        0x0294u
#define NV902D_METH_SET_COLOR_KEY               0x0298u
#define NV902D_METH_SET_COLOR_KEY_ENABLE        0x029Cu
#define NV902D_METH_SET_ROP                     0x02A0u
#define NV902D_METH_SET_OPERATION               0x02ACu
#define NV902D_METH_RENDER_SOLID_PRIM_MODE      0x0580u
#define NV902D_METH_SET_SOLID_PRIM_COLOR_FMT    0x0584u
#define NV902D_METH_SET_SOLID_PRIM_COLOR        0x0588u
#define NV902D_METH_RENDER_SOLID_PRIM_X0        0x0600u
#define NV902D_METH_RENDER_SOLID_PRIM_Y0        0x0604u
#define NV902D_METH_RENDER_SOLID_PRIM_X1        0x0608u
#define NV902D_METH_RENDER_SOLID_PRIM_Y1        0x060Cu
#define NV902D_METH_PIXELS_SAFE_OVERLAP         0x0888u
#define NV902D_METH_PIXELS_SAMPLE_MODE          0x088Cu
#define NV902D_METH_PIXELS_DST_X0               0x08B0u
#define NV902D_METH_PIXELS_SRC_Y0_INT           0x08DCu

#define NV902D_FMT_A8R8G8B8                     0x000000CFu
#define NV902D_LAYOUT_PITCH                     0x00000001u
#define NV902D_COLOR_KEY_FMT_A8R8G8B8           0x00000002u
#define NV902D_OP_SRCCOPY                       0x00000003u
#define NV902D_OP_ROP                           0x00000004u
#define NV902D_PRIM_MODE_RECTS                  0x00000004u
#define NV902D_SAMPLE_CORNER_POINT              0x00000001u
#define NV902D_SAMPLE_CORNER_BILINEAR           0x00000011u
#endif

#define NV902D_FMT_R5G6B5                       0x000000E8u
#define NV902D_FMT_Y8                           0x000000F3u
#define NV9X_DD_ROP3_PATCOPY                    0x000000F0u

/* Symbolic NV9X window DMA method offsets for GA102_DISP_WINDOW_CHANNEL_DMA (0xC67E). */
#define NVC67E_METH_UPDATE                      0x0200u
#define NVC67E_METH_SET_POINT_IN                0x0204u
#define NVC67E_METH_SET_SIZE_IN                 0x0208u
#define NVC67E_METH_SET_SIZE_OUT                0x020Cu
#define NVC67E_METH_SET_POINT_OUT               0x0210u
#define NVC67E_METH_SET_STORAGE                 0x0214u
#define NVC67E_METH_SET_PARAMS                  0x0218u
#define NVC67E_METH_SET_OFFSET_UPPER            0x0220u
#define NVC67E_METH_SET_OFFSET_LOWER            0x0224u
#define NVC67E_METH_SET_PITCH                   0x0228u
#define NVC67E_METH_SET_COLOR_KEY               0x022Cu
#define NVC67E_METH_SET_COLOR_KEY_CTRL          0x0230u
#define NVC67E_METH_SET_VISIBLE                 0x0234u

#define NVC67E_FMT_YUY2                         1u
#define NVC67E_FMT_UYVY                         2u
#define NVC67E_CKEY_CTRL_NONE                   0u
#define NVC67E_CKEY_CTRL_SRC                    1u
#define NVC67E_CKEY_CTRL_DST                    2u

/* Pluggable VxD transport callbacks (Win32 CreateFile/DeviceIoControl or host mock). */
typedef uintptr_t (*nv9x_dd32_open_fn)(void *user_ctx, uint32_t pid);
typedef void      (*nv9x_dd32_close_fn)(void *user_ctx, uint32_t pid, uintptr_t handle);
typedef int       (*nv9x_dd32_ioctl_fn)(void *user_ctx, uint32_t pid, uintptr_t handle,
                                        uint32_t code,
                                        const void *in_buf, uint32_t in_len,
                                        void *out_buf, uint32_t out_len,
                                        uint32_t *bytes_ret);
typedef void      (*nv9x_dd32_lock_fn)(void *user_ctx);
typedef void      (*nv9x_dd32_unlock_fn)(void *user_ctx);
typedef int       (*nv9x_dd32_pid_alive_fn)(void *user_ctx, uint32_t pid);
/*
 * Wait for a DMA copy fence returned by NV9X_IOCTL_BO_DMA_COPY (mm->last_fence
 * domain, separate from channel fences). Returns 0 when signaled, >0 if busy
 * (donotwait), or <0 on error. When NULL, BO_DMA_COPY is assumed synchronous.
 */
typedef int       (*nv9x_dd32_wait_dma_fence_fn)(void *user_ctx, uint32_t pid,
                                                 uint64_t fence,
                                                 uint32_t timeout_ms,
                                                 uint32_t donotwait);

typedef struct nv9x_dd32_vxd_transport {
    void                        *user_ctx;
    nv9x_dd32_open_fn            open_fn;
    nv9x_dd32_close_fn           close_fn;
    nv9x_dd32_ioctl_fn           ioctl_fn;
    nv9x_dd32_lock_fn            lock_fn;
    nv9x_dd32_unlock_fn          unlock_fn;
    nv9x_dd32_pid_alive_fn       pid_alive_fn;
    nv9x_dd32_wait_dma_fence_fn  wait_dma_fence_fn;
} nv9x_dd32_vxd_transport_t;

typedef struct nv9x_dd_rect {
    uint32_t x;
    uint32_t y;
    uint32_t w;
    uint32_t h;
} nv9x_dd_rect_t;

typedef struct nv9x_dd_surface_desc {
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t fourcc;
    uint32_t caps;
} nv9x_dd_surface_desc_t;

typedef struct nv9x_dd_surface {
    uint32_t in_use;
    uint32_t id;
    uint32_t pid;
    uint32_t width;
    uint32_t height;
    uint32_t bpp;
    uint32_t pitch;
    uint32_t fourcc;
    uint32_t caps;
    uint32_t heap;
    uint32_t bo_handle;
    uint64_t gpu_va;
    uint64_t vram_off;
    uint64_t byte_size;
    uint64_t cpu_ptr;
    uint64_t last_fence;
    uint64_t last_dma_fence;
    uint32_t lock_count;
    uint32_t lock_flags;
    uint32_t bounce_bo_handle;
    uint64_t bounce_gpu_va;
    uint64_t bounce_vram_off;
    uint64_t bounce_size;
    uint64_t bounce_cpu_ptr;
    uint32_t attached_id;
    uint32_t src_color_key;
    uint32_t dst_color_key;
    uint8_t  has_src_ckey;
    uint8_t  has_dst_ckey;
    uint8_t  in_high_vram;
    uint8_t  overlay_visible;
    uint8_t  bounce_readback_pending;
    uint8_t  bounce_upload_pending;
    uint8_t  pad_bounce[2];
} nv9x_dd_surface_t;

typedef struct nv9x_dd_blt_params {
    nv9x_dd_surface_t *src;
    nv9x_dd_surface_t *dst;
    nv9x_dd_rect_t     src_rect;
    nv9x_dd_rect_t     dst_rect;
    uint32_t           flags;
    uint32_t           fill_color;
    uint32_t           src_color_key;
    uint32_t           dst_color_key;
    uint32_t           rop;
} nv9x_dd_blt_params_t;

typedef struct nv9x_ddcaps {
    uint32_t dwSize;
    uint32_t dwCaps;
    uint32_t dwCaps2;
    uint32_t dwCKeyCaps;
    uint32_t dwFXCaps;
    uint32_t dwVidMemTotal;
    uint32_t dwVidMemFree;
    uint32_t dwMaxVisibleOverlays;
    uint32_t dwCurrVisibleOverlays;
    uint32_t dwAlignBoundarySrc;
    uint32_t dwAlignSizeSrc;
    uint32_t dwAlignBoundaryDest;
    uint32_t dwAlignSizeDest;
    uint32_t ddsCaps;
} nv9x_ddcaps_t;

typedef struct nv9x_dd_ctx nv9x_dd_ctx_t;

typedef struct nv9x_dd_callbacks {
    uint32_t (*can_create_surface)(nv9x_dd_ctx_t *ctx, const nv9x_dd_surface_desc_t *desc,
                                   uint32_t *out_ddhal_rc);
    uint32_t (*create_surface)(nv9x_dd_ctx_t *ctx, const nv9x_dd_surface_desc_t *desc,
                               nv9x_dd_surface_t **out_surf, uint32_t *out_ddhal_rc);
    uint32_t (*wait_vblank)(nv9x_dd_ctx_t *ctx, uint32_t timeout_ms,
                            uint32_t *out_ddhal_rc);
    uint32_t (*get_scanline)(nv9x_dd_ctx_t *ctx, uint32_t *out_scanline,
                             uint32_t *out_in_vblank, uint32_t *out_ddhal_rc);
    uint32_t (*destroy_surface)(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                                uint32_t *out_ddhal_rc);
    uint32_t (*flip)(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                     nv9x_dd_surface_t *target_override, uint32_t flags,
                     uint32_t *out_ddhal_rc);
    uint32_t (*get_flip_status)(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                                uint32_t flags, uint32_t *out_ddhal_rc);
    uint32_t (*lock)(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf, uint32_t flags,
                     void **out_ptr, uint32_t *out_pitch, uint32_t *out_ddhal_rc);
    uint32_t (*unlock)(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                       uint32_t *out_ddhal_rc);
    uint32_t (*blt)(nv9x_dd_ctx_t *ctx, const nv9x_dd_blt_params_t *params,
                    uint32_t *out_ddhal_rc);
    uint32_t (*update_overlay)(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *src,
                               nv9x_dd_surface_t *dst,
                               const nv9x_dd_rect_t *src_rect,
                               const nv9x_dd_rect_t *dst_rect,
                               uint32_t flags, uint32_t color_key,
                               uint32_t *out_ddhal_rc);
    uint32_t (*set_gamma_ramp)(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                               const nv9x_gamma_lut_t *ramp,
                               uint32_t *out_ddhal_rc);
} nv9x_dd_callbacks_t;

typedef struct nv9x_ddhalinfo {
    uint32_t              dwSize;
    nv9x_ddcaps_t         caps;
    nv9x_dd_callbacks_t   callbacks;
    uint32_t              dwDisplayWidth;
    uint32_t              dwDisplayHeight;
    uint32_t              dwDisplayBpp;
    uint32_t              dwDisplayRefreshHz;
    uint32_t              dwDisplayPitch;
    uint32_t              dwFlags;
    uint64_t              fpPrimary;
} nv9x_ddhalinfo_t;

struct nv9x_dd_ctx {
    uint32_t          pid;
    uint32_t          initialized;
    uint32_t          chan_handle;
    uint32_t          cls_3d;
    uint32_t          cls_ce;
    uint32_t          cls_2d;
    uint32_t          cls_disp_win;
    uint64_t          notifier_gpu_va;

    nv9x_config_t     cfg;
    nv9x_caps_t       hw_caps;

    uint64_t          vram_used_bytes;
    uint64_t          last_fence;
    uint64_t          last_flip_fence;
    uint32_t          flip_pending;
    uint32_t          current_primary_id;
    uint32_t          last_scanline;
    uint32_t          next_surface_id;

    uint32_t          dma_copy_count;
    uint32_t          blit_count;
    uint32_t          overlay_count;
    uint32_t          flip_count;
    uint32_t          gamma_count;
    uint32_t          last_pb_dwords;
    uint32_t          last_pb[NV9X_DD32_PB_CAP_DWORDS];

    nv9x_dd_surface_t surfaces[NV9X_DD32_MAX_SURFACES];

    /* Reserved slots for Task 10 (VB/IB/CB ring) and Task 12 (D3D HAL / TIC / TSC). */
    void             *d3d_ctx;
    void             *vb_ib_ring;
    void             *tic_pool;
    void             *tsc_pool;
    uint32_t          max_frame_latency;
    uint32_t          vsync_mode;
};

/* Buffer usage flags for nv9x_vb_create (mirrors D3DUSAGE_* subset). */
#define NV9X_BUF_USAGE_WRITEONLY        0x00000008u
#define NV9X_BUF_USAGE_DYNAMIC          0x00000200u

/* Buffer lock flags for nv9x_vb_lock (aliases existing DirectDraw lock flags). */
#define NV9X_BUF_LOCK_READONLY          NV9X_DDLOCK_READONLY
#define NV9X_BUF_LOCK_WRITEONLY         NV9X_DDLOCK_WRITEONLY
#define NV9X_BUF_LOCK_NOOVERWRITE       NV9X_DDLOCK_NOOVERWRITE
#define NV9X_BUF_LOCK_DISCARD           NV9X_DDLOCK_DISCARDCONTENTS
#define NV9X_BUF_LOCK_DONOTWAIT         NV9X_DDLOCK_DONOTWAIT

/* Alignment and tracking capacity for BAR1 dynamic VB/IB ring. */
#define NV9X_VB_RING_ALIGN              256u
#define NV9X_VB_RING_MAX_SLICES         64u

/*
 * Wait for a GPU fence before reusing an in-flight VB/IB ring slice.
 * Returns 0 when GPU completed fence >= `fence`, >0 if busy (donotwait),
 * or <0 on error.
 */
typedef int (*nv9x_vb_wait_fence_fn)(void *user_ctx, uint64_t fence,
                                     uint32_t timeout_ms, uint32_t donotwait);

typedef struct nv9x_vb_ring_slice {
    uint32_t start;
    uint32_t end;
    uint64_t fence;
    uint64_t owner_id;
    uint8_t  pinned;
    uint8_t  pad[7];
} nv9x_vb_ring_slice_t;

typedef struct nv9x_vb_ring {
    uint64_t               gpu_va_base;
    uint32_t               size;
    uint32_t               write_off;
    uint8_t               *cpu_ptr;
    uint64_t               completed_fence;
    uint64_t               next_owner_id;
    uint32_t               slice_count;
    uint32_t               wait_count;
    uint64_t               last_waited_fence;
    nv9x_vb_ring_slice_t   slices[NV9X_VB_RING_MAX_SLICES];
    nv9x_vb_wait_fence_fn  wait_fence_fn;
    void                  *wait_fence_ctx;
    uint32_t               bo_handle;
    uint32_t               initialized;
    uint64_t               vram_off;
} nv9x_vb_ring_t;

typedef struct nv9x_hw_buf {
    uint32_t pid;
    uint32_t bo_handle;
    uint64_t gpu_va;
    uint64_t vram_off;
    uint32_t size;
    uint32_t alloc_size;
    uint32_t usage;
    uint32_t heap;
    uint64_t owner_id;
    uint32_t ring_off;
    uint32_t ring_size;
    uint64_t cpu_ptr;
    uint64_t last_fence;
    uint64_t last_dma_fence;
    uint32_t lock_off;
    uint32_t lock_len;
    uint32_t lock_flags;
    uint32_t bounce_bo_handle;
    uint64_t bounce_gpu_va;
    uint64_t bounce_vram_off;
    uint64_t bounce_size;
    uint64_t bounce_cpu_ptr;
    uint8_t  is_index_buf;
    uint8_t  is_dynamic;
    uint8_t  in_high_vram;
    uint8_t  has_ring_slice;
    uint8_t  locked;
    uint8_t  bounce_readback_pending;
    uint8_t  bounce_upload_pending;
    uint8_t  pad;
} nv9x_hw_buf_t;

/* Per-PID VxD handle table API (zero shared Win32 HANDLE across PIDs). */
void      nv9x_dd32_set_vxd_transport(const nv9x_dd32_vxd_transport_t *transport);
void      nv9x_dd32_reset_handle_table(void);
uintptr_t nv9x_dd32_get_vxd_handle(uint32_t pid);
uintptr_t nv9x_dd32_acquire_vxd_handle(uint32_t pid);
void      nv9x_dd32_release_vxd_handle(uint32_t pid, uintptr_t handle);
int       nv9x_dd32_close_vxd_handle(uint32_t pid);
int       nv9x_dd32_is_vxd_handle_open(uint32_t pid);
int       nv9x_dd32_ioctl(uint32_t pid, uint32_t code,
                          const void *in_buf, uint32_t in_len,
                          void *out_buf, uint32_t out_len,
                          uint32_t *bytes_ret);
int       nv9x_dd32_wait_dma_fence(uint32_t pid, uint64_t fence,
                                   uint32_t timeout_ms, uint32_t donotwait);
int       nv9x_dd32_emit_ce_copy(nv9x_dd_ctx_t *ctx,
                                 uint32_t src_handle, uint64_t src_va, uint64_t src_off,
                                 uint32_t dst_handle, uint64_t dst_va, uint64_t dst_off,
                                 uint64_t size, uint64_t *out_dma_fence);

/* Hardware VB/IB allocator & fence-safe BAR1 DISCARD/NOOVERWRITE ring (Task 10). */
int      nv9x_vb_ring_init(nv9x_vb_ring_t *r, uint64_t gpu_va_base,
                           uint32_t size, void *cpu_ptr);
void     nv9x_vb_ring_set_fence_cb(nv9x_vb_ring_t *r,
                                   nv9x_vb_wait_fence_fn fn, void *user_ctx);
int      nv9x_vb_create(nv9x_dd_ctx_t *ctx, uint32_t size, uint32_t usage,
                        int is_index_buf, nv9x_hw_buf_t **out);
int      nv9x_vb_destroy(nv9x_dd_ctx_t *ctx, nv9x_hw_buf_t *buf);
int      nv9x_vb_lock(nv9x_dd_ctx_t *ctx, nv9x_hw_buf_t *buf, uint32_t off,
                      uint32_t len, uint32_t flags, void **out_ptr);
int      nv9x_vb_unlock(nv9x_dd_ctx_t *ctx, nv9x_hw_buf_t *buf,
                        uint64_t current_fence);
uint64_t nv9x_vb_bind_gpu_va(const nv9x_hw_buf_t *buf);

/* DirectDraw 1-7 HAL lifecycle & callbacks. */
int      nv9x_ddraw_init(nv9x_dd_ctx_t *ctx, uint32_t pid);
void     nv9x_ddraw_shutdown(nv9x_dd_ctx_t *ctx);
void     nv9x_ddraw_set_config(nv9x_dd_ctx_t *ctx, const nv9x_config_t *cfg);
void     nv9x_ddraw_build_halinfo(nv9x_dd_ctx_t *ctx, nv9x_ddhalinfo_t *out);

uint32_t nv9x_dd_can_create_surface(nv9x_dd_ctx_t *ctx,
                                    const nv9x_dd_surface_desc_t *desc,
                                    uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_create_surface(nv9x_dd_ctx_t *ctx,
                                const nv9x_dd_surface_desc_t *desc,
                                nv9x_dd_surface_t **out_surf,
                                uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_destroy_surface(nv9x_dd_ctx_t *ctx,
                                 nv9x_dd_surface_t *surf,
                                 uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_lock(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                      uint32_t flags, void **out_ptr, uint32_t *out_pitch,
                      uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_unlock(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                        uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_blt(nv9x_dd_ctx_t *ctx, const nv9x_dd_blt_params_t *params,
                     uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_flip(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                      nv9x_dd_surface_t *target_override, uint32_t flags,
                      uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_get_flip_status(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                                 uint32_t flags, uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_get_scanline(nv9x_dd_ctx_t *ctx, uint32_t *out_scanline,
                              uint32_t *out_in_vblank, uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_wait_vblank(nv9x_dd_ctx_t *ctx, uint32_t timeout_ms,
                             uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_set_gamma_ramp(nv9x_dd_ctx_t *ctx, nv9x_dd_surface_t *surf,
                                const nv9x_gamma_lut_t *ramp,
                                uint32_t *out_ddhal_rc);
uint32_t nv9x_dd_update_overlay(nv9x_dd_ctx_t *ctx,
                                nv9x_dd_surface_t *src,
                                nv9x_dd_surface_t *dst,
                                const nv9x_dd_rect_t *src_rect,
                                const nv9x_dd_rect_t *dst_rect,
                                uint32_t flags, uint32_t color_key,
                                uint32_t *out_ddhal_rc);

/* ------------------------------------------------------------------ */
/* Direct3D 3-8.1 HAL, Hardware T&L, TIC/TSC Pools, and DP2 / Execute */
/* ------------------------------------------------------------------ */

/* Direct3D D3DDEVCAPS_* flags (matches d3d8caps.h / ddk/d3dhal.h). */
#define NV9X_D3DDEVCAPS_EXECUTESYSTEMMEMORY   0x00000010u
#define NV9X_D3DDEVCAPS_EXECUTEVIDEOMEMORY    0x00000020u
#define NV9X_D3DDEVCAPS_TLVERTEXSYSTEMMEMORY  0x00000040u
#define NV9X_D3DDEVCAPS_TLVERTEXVIDEOMEMORY   0x00000080u
#define NV9X_D3DDEVCAPS_TEXTURESYSTEMMEMORY   0x00000100u
#define NV9X_D3DDEVCAPS_TEXTUREVIDEOMEMORY    0x00000200u
#define NV9X_D3DDEVCAPS_DRAWPRIMTLVERTEX      0x00000400u
#define NV9X_D3DDEVCAPS_CANRENDERAFTERFLIP    0x00000800u
#define NV9X_D3DDEVCAPS_TEXTURENONLOCALVIDMEM 0x00001000u
#define NV9X_D3DDEVCAPS_DRAWPRIMITIVES2       0x00002000u
#define NV9X_D3DDEVCAPS_DRAWPRIMITIVES2EX     0x00008000u
#define NV9X_D3DDEVCAPS_HWTRANSFORMANDLIGHT   0x00010000u
#define NV9X_D3DDEVCAPS_CANBLTSYSONNONLOCAL   0x00020000u
#define NV9X_D3DDEVCAPS_HWRASTERIZATION       0x00080000u
#define NV9X_D3DDEVCAPS_PUREDEVICE            0x00100000u
#define NV9X_D3DDEVCAPS_HWVERTEXBUFFER        0x02000000u
#define NV9X_D3DDEVCAPS_HWINDEXBUFFER         0x04000000u

/* Direct3D D3DVTXPCAPS_* subset. */
#define NV9X_D3DVTXPCAPS_TEXGEN               0x00000001u
#define NV9X_D3DVTXPCAPS_MATERIALSOURCE7      0x00000002u
#define NV9X_D3DVTXPCAPS_DIRECTIONALLIGHTS    0x00000008u
#define NV9X_D3DVTXPCAPS_POSITIONALLIGHTS     0x00000010u
#define NV9X_D3DVTXPCAPS_LOCALVIEWER          0x00000020u
#define NV9X_D3DVTXPCAPS_TWEENING             0x00000040u

/* Direct3D D3DPRASTERCAPS_* / D3DPTEXTURECAPS_* / D3DPTFILTERCAPS_* subset. */
#define NV9X_D3DPRASTERCAPS_MIPMAPLODBIAS     0x00002000u
#define NV9X_D3DPRASTERCAPS_ZTEST             0x00000010u
#define NV9X_D3DPRASTERCAPS_FOGVERTEX         0x00000080u
#define NV9X_D3DPRASTERCAPS_FOGTABLE          0x00000100u
#define NV9X_D3DPRASTERCAPS_WFOG              0x00100000u
#define NV9X_D3DPRASTERCAPS_ANISOTROPY        0x00020000u
#define NV9X_D3DPRASTERCAPS_WBUFFER           0x00040000u

#define NV9X_D3DPTEXTURECAPS_PERSPECTIVE      0x00000001u
#define NV9X_D3DPTEXTURECAPS_ALPHA            0x00000004u
#define NV9X_D3DPTEXTURECAPS_MIPMAP           0x00004000u

#define NV9X_D3DPTFILTERCAPS_MINFPOINT        0x00000100u
#define NV9X_D3DPTFILTERCAPS_MINFLINEAR       0x00000200u
#define NV9X_D3DPTFILTERCAPS_MINFANISOTROPIC  0x00000400u
#define NV9X_D3DPTFILTERCAPS_MIPFPOINT        0x00010000u
#define NV9X_D3DPTFILTERCAPS_MIPFLINEAR       0x00020000u
#define NV9X_D3DPTFILTERCAPS_MAGFPOINT        0x01000000u
#define NV9X_D3DPTFILTERCAPS_MAGFLINEAR       0x02000000u
#define NV9X_D3DPTFILTERCAPS_MAGFANISOTROPIC  0x04000000u

/* Direct3D FVF bits used by DP2 / DX3 HAL. */
#define NV9X_D3DFVF_POSITION_MASK             0x0000000Eu
#define NV9X_D3DFVF_XYZ                       0x00000002u
#define NV9X_D3DFVF_XYZRHW                    0x00000004u
#define NV9X_D3DFVF_XYZB1                     0x00000006u
#define NV9X_D3DFVF_XYZB2                     0x00000008u
#define NV9X_D3DFVF_XYZB3                     0x0000000Au
#define NV9X_D3DFVF_XYZB4                     0x0000000Cu
#define NV9X_D3DFVF_XYZB5                     0x0000000Eu
#define NV9X_D3DFVF_NORMAL                    0x00000010u
#define NV9X_D3DFVF_PSIZE                     0x00000020u
#define NV9X_D3DFVF_DIFFUSE                   0x00000040u
#define NV9X_D3DFVF_SPECULAR                  0x00000080u
#define NV9X_D3DFVF_TEXCOUNT_MASK             0x00000F00u
#define NV9X_D3DFVF_TEXCOUNT_SHIFT            8u
#define NV9X_D3DFVF_LASTBETA_UBYTE4           0x00001000u

/* Shader version tokens reported in caps. */
#define NV9X_D3DVS_VERSION_1_1                0xFFFE0101u
#define NV9X_D3DPS_VERSION_1_4                0xFFFF0104u

/* Direct3D hardware limits & static pool capacities. */
#define NV9X_D3D_MAX_ACTIVE_LIGHTS            8u
#define NV9X_D3D_MAX_CLIP_PLANES              6u
#define NV9X_D3D_MAX_BLEND_MATRICES           4u
#define NV9X_D3D_MAX_BLEND_MATRIX_INDEX       255u
#define NV9X_D3D_MAX_STREAMS                  16u
#define NV9X_D3D_MAX_STREAM_STRIDE            256u
#define NV9X_D3D_MAX_TSS_STAGES               8u
#define NV9X_D3D_MAX_RS_INDEX                 256u
#define NV9X_D3D_MAX_TSS_INDEX                32u
#define NV9X_D3D_MAX_VS_CONSTS                96u
#define NV9X_D3D_MAX_PS_CONSTS                8u
#define NV9X_D3D_MAX_SHADERS                  64u
#define NV9X_D3D_MAX_STATEBLOCKS              16u
#define NV9X_D3D_MAX_DX3_MATRICES             16u
#define NV9X_D3D_PB_CAP_DWORDS                4096u

/* TIC (4096 entries) & TSC (256 entries) descriptor pool capacities (32 B each). */
#define NV9X_TIC_POOL_ENTRIES                 4096u
#define NV9X_TSC_POOL_ENTRIES                 256u

/* TIC descriptor formats (Word 0 bits [6:0]). */
#define NV9X_TIC_FMT_A8R8G8B8                 0x01u
#define NV9X_TIC_FMT_R5G6B5                   0x02u
#define NV9X_TIC_FMT_Y8                       0x03u
#define NV9X_TIC_FMT_DXT1                     0x10u
#define NV9X_TIC_FMT_DXT2                     0x11u
#define NV9X_TIC_FMT_DXT3                     0x12u
#define NV9X_TIC_FMT_DXT4                     0x13u
#define NV9X_TIC_FMT_DXT5                     0x14u
#define NV9X_TIC_FMT_YUY2                     0x20u
#define NV9X_TIC_FMT_UYVY                     0x21u

/* TSC Word 0 & Word 1 bitfield layout (32-byte sampler descriptor). */
#define NV9X_TSC0_ADDR_U_SHIFT                0u
#define NV9X_TSC0_ADDR_V_SHIFT                3u
#define NV9X_TSC0_ADDR_P_SHIFT                6u
#define NV9X_TSC0_MAX_ANISO_SHIFT             20u
#define NV9X_TSC0_MAX_ANISO_MASK              0x00700000u

#define NV9X_TSC1_MAG_SHIFT                   0u
#define NV9X_TSC1_MIN_SHIFT                   4u
#define NV9X_TSC1_MIP_SHIFT                   6u
#define NV9X_TSC1_LOD_BIAS_SHIFT              12u
#define NV9X_TSC1_LOD_BIAS_MASK               0x01FFF000u /* 13-bit signed 5.8 */

#define NV9X_TSC_FILTER_POINT                 1u
#define NV9X_TSC_FILTER_LINEAR                2u
#define NV9X_TSC_FILTER_ANISO                 3u
#define NV9X_TSC_MIP_NONE                     1u
#define NV9X_TSC_MIP_POINT                    2u
#define NV9X_TSC_MIP_LINEAR                   3u

#define NV9X_TSC_ADDR_WRAP                    0u
#define NV9X_TSC_ADDR_MIRROR                  1u
#define NV9X_TSC_ADDR_CLAMP                   2u
#define NV9X_TSC_ADDR_BORDER                  3u

/* Symbolic AMPERE_B (0xC797) / ADA_A (0xC997) 3D method offsets on NV9X_SUBC_3D. */
#define NVC797_METH_CLEAR_BUFFERS             0x0674u
#define NVC797_METH_CLEAR_COLOR_R             0x06C0u
#define NVC797_METH_CLEAR_DEPTH               0x06D0u
#define NVC797_METH_CLEAR_STENCIL             0x06D4u
#define NVC797_METH_SET_CT_A                  0x0800u
#define NVC797_METH_SET_VP_TRANSFORM          0x0A00u
#define NVC797_METH_SET_VP_CLIP_HORIZ         0x0C00u
#define NVC797_METH_SET_VP_CLIP_VERT          0x0C08u
#define NVC797_METH_SET_VP_CLIP_MIN_Z         0x0C10u
#define NVC797_METH_SET_CLIP_PLANE_ENABLE     0x0D00u
#define NVC797_METH_SET_CLIP_PLANE_DATA       0x0D04u
#define NVC797_METH_SET_ZT_A                  0x0FE0u
#define NVC797_METH_SET_BLEND_ENABLE          0x133Cu
#define NVC797_METH_SET_DEPTH_TEST_ENABLE     0x13C0u
#define NVC797_METH_SET_DEPTH_WRITE_ENABLE    0x13C4u
#define NVC797_METH_SET_DEPTH_FUNC            0x13C8u
#define NVC797_METH_SET_ALPHA_TEST_ENABLE     0x1420u
#define NVC797_METH_SET_ALPHA_FUNC            0x1424u
#define NVC797_METH_SET_ALPHA_REF             0x1428u
#define NVC797_METH_SET_TIC_POOL_A            0x155Cu
#define NVC797_METH_SET_TSC_POOL_A            0x1574u
#define NVC797_METH_SET_CULL_MODE             0x15B0u
#define NVC797_METH_SET_FOG_ENABLE            0x15C0u
#define NVC797_METH_SET_FOG_MODE              0x15C4u
#define NVC797_METH_SET_FOG_COLOR             0x15C8u
#define NVC797_METH_SET_PRIMITIVE_MODE        0x1600u
#define NVC797_METH_DRAW_VERTEX_BEGIN         0x1604u
#define NVC797_METH_DRAW_VERTEX_COUNT         0x1608u
#define NVC797_METH_DRAW_INDEX_A              0x160Cu
#define NVC797_METH_DRAW_BASE_VERTEX          0x161Cu
#define NVC797_METH_DRAW_END                  0x1620u
#define NVC797_METH_SET_XYZRHW_PASSTHROUGH    0x1640u
#define NVC797_METH_SET_VERTEX_STREAM_A(s)    (0x1C00u + ((uint32_t)(s) * 0x10u))
#define NVC797_METH_SET_VS_PROG_A             0x2000u
#define NVC797_METH_SET_PS_PROG_A             0x2010u
#define NVC797_METH_SET_CBUF_SELECTOR_A       0x2380u
#define NVC797_METH_LOAD_CBUF_OFFSET          0x238Cu
#define NVC797_METH_LOAD_CBUF_DATA            0x2390u
#define NVC797_METH_BIND_TEX_STAGE(s)         (0x2400u + ((uint32_t)(s) * 0x08u))

#define NVC797_PRIM_POINTS                    0u
#define NVC797_PRIM_LINELIST                  1u
#define NVC797_PRIM_LINESTRIP                 2u
#define NVC797_PRIM_TRIANGLIST                3u
#define NVC797_PRIM_TRIANGLESTRIP             4u
#define NVC797_PRIM_TRIANGLEFAN               5u

/* Direct3D 6-8.1 D3DDP2OP_* opcodes (exact ABI values from ddk/d3dhal.h). */
#define NV9X_DDP2OP_POINTS                    1u
#define NV9X_DDP2OP_INDEXEDLINELIST           2u
#define NV9X_DDP2OP_INDEXEDTRIANGLELIST       3u
#define NV9X_DDP2OP_RENDERSTATE               8u
#define NV9X_DDP2OP_LINELIST                  15u
#define NV9X_DDP2OP_LINESTRIP                 16u
#define NV9X_DDP2OP_INDEXEDLINESTRIP          17u
#define NV9X_DDP2OP_TRIANGLELIST              18u
#define NV9X_DDP2OP_TRIANGLESTRIP             19u
#define NV9X_DDP2OP_INDEXEDTRIANGLESTRIP      20u
#define NV9X_DDP2OP_TRIANGLEFAN               21u
#define NV9X_DDP2OP_INDEXEDTRIANGLEFAN        22u
#define NV9X_DDP2OP_TRIANGLEFAN_IMM           23u
#define NV9X_DDP2OP_LINELIST_IMM              24u
#define NV9X_DDP2OP_TEXTURESTAGESTATE         25u
#define NV9X_DDP2OP_INDEXEDTRIANGLELIST2      26u
#define NV9X_DDP2OP_INDEXEDLINELIST2          27u
#define NV9X_DDP2OP_VIEWPORTINFO              28u
#define NV9X_DDP2OP_WINFO                     29u
#define NV9X_DDP2OP_ZRANGE                    32u
#define NV9X_DDP2OP_SETMATERIAL               33u
#define NV9X_DDP2OP_SETLIGHT                  34u
#define NV9X_DDP2OP_CREATELIGHT               35u
#define NV9X_DDP2OP_SETTRANSFORM              36u
#define NV9X_DDP2OP_TEXBLT                    38u
#define NV9X_DDP2OP_STATESET                  39u
#define NV9X_DDP2OP_SETPRIORITY               40u
#define NV9X_DDP2OP_SETRENDERTARGET           41u
#define NV9X_DDP2OP_CLEAR                     42u
#define NV9X_DDP2OP_SETTEXLOD                 43u
#define NV9X_DDP2OP_SETCLIPPLANE              44u
#define NV9X_DDP2OP_CREATEVERTEXSHADER        45u
#define NV9X_DDP2OP_DELETEVERTEXSHADER        46u
#define NV9X_DDP2OP_SETVERTEXSHADER           47u
#define NV9X_DDP2OP_SETVERTEXSHADERCONST      48u
#define NV9X_DDP2OP_SETSTREAMSOURCE           49u
#define NV9X_DDP2OP_SETSTREAMSOURCEUM         50u
#define NV9X_DDP2OP_SETINDICES                51u
#define NV9X_DDP2OP_DRAWPRIMITIVE             52u
#define NV9X_DDP2OP_DRAWINDEXEDPRIMITIVE      53u
#define NV9X_DDP2OP_CREATEPIXELSHADER         54u
#define NV9X_DDP2OP_DELETEPIXELSHADER         55u
#define NV9X_DDP2OP_SETPIXELSHADER            56u
#define NV9X_DDP2OP_SETPIXELSHADERCONST       57u
#define NV9X_DDP2OP_CLIPPEDTRIANGLEFAN        58u
#define NV9X_DDP2OP_DRAWPRIMITIVE2            59u
#define NV9X_DDP2OP_DRAWINDEXEDPRIMITIVE2     60u
#define NV9X_DDP2OP_MULTIPLYTRANSFORM         65u

/* Direct3D 3 Execute Buffer D3DOP_* opcodes (exact ABI values from d3dtypes.h). */
#define NV9X_D3DOP_POINT                      1u
#define NV9X_D3DOP_LINE                       2u
#define NV9X_D3DOP_TRIANGLE                   3u
#define NV9X_D3DOP_MATRIXLOAD                 4u
#define NV9X_D3DOP_MATRIXMULTIPLY             5u
#define NV9X_D3DOP_STATETRANSFORM             6u
#define NV9X_D3DOP_STATELIGHT                 7u
#define NV9X_D3DOP_STATERENDER                8u
#define NV9X_D3DOP_PROCESSVERTICES            9u
#define NV9X_D3DOP_TEXTURELOAD                10u
#define NV9X_D3DOP_EXIT                       11u
#define NV9X_D3DOP_BRANCHFORWARD              12u
#define NV9X_D3DOP_SPAN                       13u
#define NV9X_D3DOP_SETSTATUS                  14u

/* D3DHAL_SETLIGHT_* & D3DHAL_STATESET* constants. */
#define NV9X_D3DHAL_SETLIGHT_ENABLE           0u
#define NV9X_D3DHAL_SETLIGHT_DISABLE          1u
#define NV9X_D3DHAL_SETLIGHT_DATA             2u

#define NV9X_D3DHAL_STATESETBEGIN             0u
#define NV9X_D3DHAL_STATESETEND               1u
#define NV9X_D3DHAL_STATESETDELETE            2u
#define NV9X_D3DHAL_STATESETEXECUTE           3u
#define NV9X_D3DHAL_STATESETCAPTURE           4u

/* Direct3D D3DTS_* / D3DTRANSFORMSTATE_* identifiers. */
#define NV9X_D3DTS_WORLD_DX7                  1u
#define NV9X_D3DTS_VIEW                       2u
#define NV9X_D3DTS_PROJECTION                 3u
#define NV9X_D3DTS_TEXTURE0                   16u
#define NV9X_D3DTS_TEXTURE7                   23u
#define NV9X_D3DTS_WORLD                      256u
#define NV9X_D3DTS_WORLD1                     257u
#define NV9X_D3DTS_WORLD2                     258u
#define NV9X_D3DTS_WORLD3                     259u

/* Common Direct3D D3DRS_* render states. */
#define NV9X_D3DRS_ZENABLE                    7u
#define NV9X_D3DRS_ZWRITEENABLE               14u
#define NV9X_D3DRS_ALPHATESTENABLE            15u
#define NV9X_D3DRS_SRCBLEND                   19u
#define NV9X_D3DRS_DESTBLEND                  20u
#define NV9X_D3DRS_CULLMODE                   22u
#define NV9X_D3DRS_ZFUNC                      23u
#define NV9X_D3DRS_ALPHAREF                   24u
#define NV9X_D3DRS_ALPHAFUNC                  25u
#define NV9X_D3DRS_ALPHABLENDENABLE           27u
#define NV9X_D3DRS_FOGENABLE                  28u
#define NV9X_D3DRS_SPECULARENABLE             29u
#define NV9X_D3DRS_FOGCOLOR                   34u
#define NV9X_D3DRS_FOGTABLEMODE               35u
#define NV9X_D3DRS_FOGSTART                   36u
#define NV9X_D3DRS_FOGEND                     37u
#define NV9X_D3DRS_FOGDENSITY                 38u
#define NV9X_D3DRS_LIGHTING                   137u
#define NV9X_D3DRS_AMBIENT                    139u
#define NV9X_D3DRS_FOGVERTEXMODE              140u
#define NV9X_D3DRS_LOCALVIEWER                142u
#define NV9X_D3DRS_NORMALIZENORMALS           143u
#define NV9X_D3DRS_VERTEXBLEND                151u
#define NV9X_D3DRS_CLIPPLANEENABLE            152u
#define NV9X_D3DRS_INDEXEDVERTEXBLENDENABLE   167u

/* Common Direct3D D3DTSS_* texture stage states. */
#define NV9X_D3DTSS_TEXTUREMAP                0u
#define NV9X_D3DTSS_COLOROP                   1u
#define NV9X_D3DTSS_COLORARG1                 2u
#define NV9X_D3DTSS_COLORARG2                 3u
#define NV9X_D3DTSS_ALPHAOP                   4u
#define NV9X_D3DTSS_ALPHAARG1                 5u
#define NV9X_D3DTSS_ALPHAARG2                 6u
#define NV9X_D3DTSS_TEXCOORDINDEX             11u
#define NV9X_D3DTSS_ADDRESSU                  13u
#define NV9X_D3DTSS_ADDRESSV                  14u
#define NV9X_D3DTSS_MAGFILTER                 16u
#define NV9X_D3DTSS_MINFILTER                 17u
#define NV9X_D3DTSS_MIPFILTER                 18u
#define NV9X_D3DTSS_MIPMAPLODBIAS             19u
#define NV9X_D3DTSS_MAXMIPLEVEL               20u
#define NV9X_D3DTSS_MAXANISOTROPY             21u
#define NV9X_D3DTSS_TEXTURETRANSFORMFLAGS     24u

/* Direct3D D3DTEXF_* filter values. */
#define NV9X_D3DTEXF_NONE                     0u
#define NV9X_D3DTEXF_POINT                    1u
#define NV9X_D3DTEXF_LINEAR                   2u
#define NV9X_D3DTEXF_ANISOTROPIC              3u

/* Direct3D D3DCLEAR_* flags. */
#define NV9X_D3DCLEAR_TARGET                  0x00000001u
#define NV9X_D3DCLEAR_ZBUFFER                 0x00000002u
#define NV9X_D3DCLEAR_STENCIL                 0x00000004u

/* Direct3D capability structure populated by nv9x_d3d_fill_caps. */
typedef struct nv9x_d3d_caps {
    uint32_t dwSize;
    uint32_t dwDevCaps;
    uint32_t dwPrimitiveMiscCaps;
    uint32_t dwRasterCaps;
    uint32_t dwZCmpCaps;
    uint32_t dwSrcBlendCaps;
    uint32_t dwDestBlendCaps;
    uint32_t dwAlphaCmpCaps;
    uint32_t dwShadeCaps;
    uint32_t dwTextureCaps;
    uint32_t dwTextureFilterCaps;
    uint32_t dwTextureAddressCaps;
    uint32_t dwFVFCaps;
    uint32_t dwTextureOpCaps;
    uint32_t dwVertexProcessingCaps;
    uint32_t dwMaxTextureWidth;
    uint32_t dwMaxTextureHeight;
    uint32_t dwMaxAnisotropy;
    uint32_t dwMaxTextureBlendStages;
    uint32_t dwMaxSimultaneousTextures;
    uint32_t dwMaxActiveLights;
    uint32_t wMaxUserClipPlanes;
    uint32_t wMaxVertexBlendMatrices;
    uint32_t dwMaxVertexBlendMatrixIndex;
    uint32_t dwMaxStreams;
    uint32_t dwMaxStreamStride;
    uint32_t dwVertexShaderVersion;
    uint32_t dwPixelShaderVersion;
    uint32_t dwMaxVertexShaderConst;
    float    dvGuardBandLeft;
    float    dvGuardBandTop;
    float    dvGuardBandRight;
    float    dvGuardBandBottom;
    float    dvMaxPointSize;
    uint32_t dwMaxPrimitiveCount;
    uint32_t dwMaxVertexIndex;
} nv9x_d3d_caps_t;

/* 32-byte Texture Image Control (TIC) and Texture Sampler Control (TSC) pools. */
typedef struct nv9x_tic_desc {
    uint32_t word[8];
} nv9x_tic_desc_t;

typedef struct nv9x_tsc_desc {
    uint32_t word[8];
} nv9x_tsc_desc_t;

typedef struct nv9x_tic_pool {
    uint32_t        next_slot;
    uint32_t        valid_count;
    uint32_t        surface_id[NV9X_TIC_POOL_ENTRIES];
    uint8_t         valid[NV9X_TIC_POOL_ENTRIES];
    nv9x_tic_desc_t entries[NV9X_TIC_POOL_ENTRIES];
} nv9x_tic_pool_t;

typedef struct nv9x_tsc_pool {
    uint32_t        next_slot;
    uint32_t        valid_count;
    uint8_t         valid[NV9X_TSC_POOL_ENTRIES];
    nv9x_tsc_desc_t entries[NV9X_TSC_POOL_ENTRIES];
} nv9x_tsc_pool_t;

/* Packed ABI-compatible DP2 & DX3 command/payload structs (no <windows.h>). */
#pragma pack(push, 1)

typedef struct nv9x_dp2_cmd {
    uint8_t  bCommand;
    uint8_t  bReserved;
    uint16_t wCount; /* wPrimitiveCount / wStateCount */
} nv9x_dp2_cmd_t;

typedef struct nv9x_dp2_start_vertex {
    uint16_t wVStart;
} nv9x_dp2_start_vertex_t;

typedef struct nv9x_dp2_points {
    uint16_t wCount;
    uint16_t wVStart;
} nv9x_dp2_points_t;

typedef struct nv9x_dp2_idx_tri2 {
    uint16_t wV1;
    uint16_t wV2;
    uint16_t wV3;
} nv9x_dp2_idx_tri2_t;

typedef struct nv9x_dp2_idx_line2 {
    uint16_t wV1;
    uint16_t wV2;
} nv9x_dp2_idx_line2_t;

typedef struct nv9x_dp2_renderstate {
    uint32_t dwRenderState;
    uint32_t dwState;
} nv9x_dp2_renderstate_t;

typedef struct nv9x_dp2_tss {
    uint16_t wStage;
    uint16_t wTSState;
    uint32_t dwValue;
} nv9x_dp2_tss_t;

typedef struct nv9x_dp2_viewportinfo {
    uint32_t dwX;
    uint32_t dwY;
    uint32_t dwWidth;
    uint32_t dwHeight;
} nv9x_dp2_viewportinfo_t;

typedef struct nv9x_dp2_zrange {
    float dvMinZ;
    float dvMaxZ;
} nv9x_dp2_zrange_t;

typedef struct nv9x_dp2_winfo {
    float dvWNear;
    float dvWFar;
} nv9x_dp2_winfo_t;

typedef struct nv9x_d3d_colorvalue {
    float r;
    float g;
    float b;
    float a;
} nv9x_d3d_colorvalue_t;

typedef struct nv9x_d3d_vector {
    float x;
    float y;
    float z;
} nv9x_d3d_vector_t;

typedef struct nv9x_d3d_matrix {
    float m[4][4];
} nv9x_d3d_matrix_t;

typedef struct nv9x_dp2_settransform {
    uint32_t          xfrmType;
    nv9x_d3d_matrix_t matrix;
} nv9x_dp2_settransform_t;

typedef struct nv9x_dp2_setmaterial {
    nv9x_d3d_colorvalue_t diffuse;
    nv9x_d3d_colorvalue_t ambient;
    nv9x_d3d_colorvalue_t specular;
    nv9x_d3d_colorvalue_t emissive;
    float                 power;
} nv9x_dp2_setmaterial_t;

typedef struct nv9x_dp2_createlight {
    uint32_t dwIndex;
} nv9x_dp2_createlight_t;

typedef struct nv9x_dp2_setlight {
    uint32_t dwIndex;
    uint32_t dwDataType;
} nv9x_dp2_setlight_t;

typedef struct nv9x_d3d_light7 {
    uint32_t              dltType;
    nv9x_d3d_colorvalue_t dcvDiffuse;
    nv9x_d3d_colorvalue_t dcvSpecular;
    nv9x_d3d_colorvalue_t dcvAmbient;
    nv9x_d3d_vector_t     dvPosition;
    nv9x_d3d_vector_t     dvDirection;
    float                 dvRange;
    float                 dvFalloff;
    float                 dvAttenuation0;
    float                 dvAttenuation1;
    float                 dvAttenuation2;
    float                 dvTheta;
    float                 dvPhi;
} nv9x_d3d_light7_t;

typedef struct nv9x_dp2_setclipplane {
    uint32_t dwIndex;
    float    plane[4];
} nv9x_dp2_setclipplane_t;

typedef struct nv9x_dp2_stateset {
    uint32_t dwOperation;
    uint32_t dwParam;
    uint32_t sbType;
} nv9x_dp2_stateset_t;

typedef struct nv9x_dp2_setrendertarget {
    uint32_t hRenderTarget;
    uint32_t hZBuffer;
} nv9x_dp2_setrendertarget_t;

typedef struct nv9x_dp2_rect {
    int32_t left;
    int32_t top;
    int32_t right;
    int32_t bottom;
} nv9x_dp2_rect_t;

typedef struct nv9x_dp2_clear {
    uint32_t dwFlags;
    uint32_t dwFillColor;
    float    dvFillDepth;
    uint32_t dwFillStencil;
} nv9x_dp2_clear_t;

typedef struct nv9x_dp2_texblt {
    uint32_t        dwDDDestSurface;
    uint32_t        dwDDSrcSurface;
    int32_t         dst_x;
    int32_t         dst_y;
    nv9x_dp2_rect_t rSrc;
    uint32_t        dwFlags;
} nv9x_dp2_texblt_t;

typedef struct nv9x_dp2_create_vs {
    uint32_t dwHandle;
    uint32_t dwDeclSize;
    uint32_t dwCodeSize;
} nv9x_dp2_create_vs_t;

typedef struct nv9x_dp2_vs_handle {
    uint32_t dwHandle;
} nv9x_dp2_vs_handle_t;

typedef struct nv9x_dp2_set_shader_const {
    uint32_t dwRegister;
    uint32_t dwCount;
} nv9x_dp2_set_shader_const_t;

typedef struct nv9x_dp2_create_ps {
    uint32_t dwHandle;
    uint32_t dwCodeSize;
} nv9x_dp2_create_ps_t;

typedef struct nv9x_dp2_set_stream_source {
    uint32_t dwStream;
    uint32_t dwVBHandle;
    uint32_t dwStride;
} nv9x_dp2_set_stream_source_t;

typedef struct nv9x_dp2_set_indices {
    uint32_t dwVBHandle;
    uint32_t dwStride;
} nv9x_dp2_set_indices_t;

typedef struct nv9x_dp2_draw_prim {
    uint32_t primType;
    uint32_t VStart;
    uint32_t PrimitiveCount;
} nv9x_dp2_draw_prim_t;

typedef struct nv9x_dp2_draw_indexed_prim {
    uint32_t primType;
    uint32_t BaseVertexIndex;
    uint32_t MinIndex;
    uint32_t NumVertices;
    uint32_t startIndex;
    uint32_t PrimitiveCount;
} nv9x_dp2_draw_indexed_prim_t;

typedef struct nv9x_dp2_multiply_transform {
    uint32_t          xfrmType;
    nv9x_d3d_matrix_t matrix;
} nv9x_dp2_multiply_transform_t;

/* DX3 Execute buffer structs. */
typedef struct nv9x_d3d_instruction {
    uint8_t  bOpcode;
    uint8_t  bSize;
    uint16_t wCount;
} nv9x_d3d_instruction_t;

typedef struct nv9x_d3d_triangle {
    uint16_t v1;
    uint16_t v2;
    uint16_t v3;
    uint16_t wFlags;
} nv9x_d3d_triangle_t;

typedef struct nv9x_d3d_line {
    uint16_t v1;
    uint16_t v2;
} nv9x_d3d_line_t;

typedef struct nv9x_d3d_point {
    uint16_t wCount;
    uint16_t wFirst;
} nv9x_d3d_point_t;

typedef struct nv9x_d3d_state {
    uint32_t dwStateType;
    uint32_t dwArg;
} nv9x_d3d_state_t;

typedef struct nv9x_d3d_branch {
    uint32_t dwMask;
    uint32_t dwValue;
    int32_t  bNegate;
    uint32_t dwOffset;
} nv9x_d3d_branch_t;

typedef struct nv9x_d3d_process_vertices {
    uint32_t dwFlags;
    uint16_t wStart;
    uint16_t wDest;
    uint32_t dwCount;
    uint32_t dwReserved;
} nv9x_d3d_process_vertices_t;

typedef struct nv9x_d3d_matrix_load {
    uint32_t hDestMatrix;
    uint32_t hSrcMatrix;
} nv9x_d3d_matrix_load_t;

typedef struct nv9x_d3d_matrix_multiply {
    uint32_t hDestMatrix;
    uint32_t hSrcMatrix1;
    uint32_t hSrcMatrix2;
} nv9x_d3d_matrix_multiply_t;

typedef struct nv9x_d3d_texture_load {
    uint32_t hDestTexture;
    uint32_t hSrcTexture;
} nv9x_d3d_texture_load_t;

#pragma pack(pop)

/* Opaque forward declaration for sm8x_ir.h shader cache. */
struct nv9x_shader_cache;

typedef struct nv9x_d3d_stream_binding {
    uint32_t vb_handle;
    uint32_t stride;
} nv9x_d3d_stream_binding_t;

typedef struct nv9x_d3d_shader_slot {
    uint8_t   in_use;
    uint8_t   is_vs;
    uint8_t   sm_arch;
    uint8_t   num_gprs;
    uint8_t   kills_pixels;
    uint8_t   uses_rel_addr;
    uint8_t   pad[2];
    uint32_t  handle;
    uint32_t  insn_count;
    uint32_t  size_bytes;
    uint32_t  decl_size;
    uint32_t  code_count;
    uint32_t *code_tokens;
    uint64_t  cache_hash;
} nv9x_d3d_shader_slot_t;

typedef struct nv9x_d3d_stateblock nv9x_d3d_stateblock_t;

typedef struct nv9x_d3d_ctx {
    uint32_t                  initialized;
    uint32_t                  cls_3d;
    uint8_t                   sm_arch;
    uint8_t                   pad[3];
    uint32_t                  flags;

    nv9x_dd_surface_t        *render_target;
    nv9x_dd_surface_t        *depth_buffer;

    nv9x_dp2_viewportinfo_t   viewport;
    nv9x_dp2_zrange_t         zrange;
    nv9x_dp2_winfo_t          winfo;

    nv9x_d3d_matrix_t         world[NV9X_D3D_MAX_BLEND_MATRICES];
    nv9x_d3d_matrix_t         view;
    nv9x_d3d_matrix_t         projection;
    nv9x_d3d_matrix_t         tex_xfrm[NV9X_D3D_MAX_TSS_STAGES];
    nv9x_d3d_matrix_t         dx3_matrices[NV9X_D3D_MAX_DX3_MATRICES];

    nv9x_dp2_setmaterial_t    material;
    nv9x_d3d_light7_t         lights[NV9X_D3D_MAX_ACTIVE_LIGHTS];
    uint8_t                   light_created[NV9X_D3D_MAX_ACTIVE_LIGHTS];
    uint8_t                   light_enabled[NV9X_D3D_MAX_ACTIVE_LIGHTS];
    float                     clip_planes[NV9X_D3D_MAX_CLIP_PLANES][4];

    uint32_t                  render_states[NV9X_D3D_MAX_RS_INDEX];
    uint32_t                  tss_states[NV9X_D3D_MAX_TSS_STAGES][NV9X_D3D_MAX_TSS_INDEX];

    nv9x_d3d_stream_binding_t streams[NV9X_D3D_MAX_STREAMS];
    uint32_t                  index_buf_handle;
    uint32_t                  index_stride;

    uint32_t                  active_vs_handle;
    uint32_t                  active_ps_handle;
    uint8_t                   vs_is_programmable;
    uint8_t                   ps_is_programmable;
    uint8_t                   recording_active;
    uint8_t                   pad2;
    uint32_t                  recording_handle;

    float                     vs_consts[NV9X_D3D_MAX_VS_CONSTS][4];
    float                     ps_consts[NV9X_D3D_MAX_PS_CONSTS][4];

    nv9x_d3d_shader_slot_t    shaders[NV9X_D3D_MAX_SHADERS];
    nv9x_d3d_stateblock_t    *stateblocks[NV9X_D3D_MAX_STATEBLOCKS];

    struct nv9x_shader_cache *shader_cache;
    nv9x_tic_pool_t          *tic_pool;
    nv9x_tsc_pool_t          *tsc_pool;
    uint32_t                  last_bound_tic[NV9X_D3D_MAX_TSS_STAGES];
    uint32_t                  last_bound_tsc[NV9X_D3D_MAX_TSS_STAGES];

    uint32_t                  active_vs_num_gprs;
    uint32_t                  active_vs_insns;
    uint32_t                  active_ps_num_gprs;
    uint32_t                  active_ps_insns;
    uint32_t                  shader_compiles;
    uint32_t                  shader_cache_hits;

    uint32_t                  draw_count;
    uint32_t                  clear_count;
    uint32_t                  xyzrhw_draw_count;
    uint32_t                  dx3_execute_count;
    uint32_t                  active_tss_passes;

    uint64_t                  last_fence;
    uint32_t                  last_pb_dwords;
    uint32_t                 *last_pb;
} nv9x_d3d_ctx_t;

/* Win98 DDHAL_GETDRIVERINFODATA ABI layout (no <windows.h> dependency). */
typedef struct nv9x_guid {
    uint32_t Data1;
    uint16_t Data2;
    uint16_t Data3;
    uint8_t  Data4[8];
} nv9x_guid_t;

typedef struct nv9x_ddhal_getdriverinfodata {
    uint32_t    dwSize;
    uint32_t    dwFlags;
    nv9x_guid_t guidInfo;
    uint32_t    dwExpectedSize;
    void       *lpvData;
    uint32_t    dwActualSize;
    uint32_t    ddRVal;
    uintptr_t   dwContext;
} nv9x_ddhal_getdriverinfodata_t;

#if defined(UINTPTR_MAX) && UINTPTR_MAX == 0xFFFFFFFFu
NV9X_STATIC_ASSERT(sizeof(nv9x_ddhal_getdriverinfodata_t) == 44u,
                   "DDHAL_GETDRIVERINFODATA must be 44 bytes on 32-bit Win98");
#endif

#define NV9X_GUID_D3DEXTENDEDCAPS_INIT \
    { 0x7DE41F80u, 0x9D93u, 0x11D0u, \
      { 0x89u, 0xABu, 0x00u, 0xA0u, 0xC9u, 0x05u, 0x41u, 0x29u } }

#define NV9X_GUID_MISCELLANEOUSCALLBACKS_INIT \
    { 0xEFD60CC0u, 0x49E7u, 0x11D0u, \
      { 0x88u, 0x9Du, 0x00u, 0xAAu, 0x00u, 0xBBu, 0xB7u, 0x6Au } }

/* Direct3D 3-8.1 HAL public API (Task 12). */
void     nv9x_d3d_fill_caps(const nv9x_dd_ctx_t *ctx, nv9x_d3d_caps_t *out);
uint32_t nv9x_d3d_get_driver_info(nv9x_dd_ctx_t *ctx,
                                  nv9x_ddhal_getdriverinfodata_t *req);
uint32_t nv9x_d3d_context_create(nv9x_dd_ctx_t *ctx,
                                 nv9x_dd_surface_t *rt,
                                 nv9x_dd_surface_t *zb,
                                 uint32_t flags,
                                 nv9x_d3d_ctx_t **out_ctx);
uint32_t nv9x_d3d_context_destroy(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d);
uint32_t nv9x_d3d_validate_tss(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                               uint32_t *out_num_passes);
uint32_t nv9x_d3d_execute_dx3(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                              const void *exec_buf, uint32_t exec_bytes,
                              const void *vert_buf, uint32_t vert_bytes);
uint32_t nv9x_d3d_draw_primitives2(nv9x_dd_ctx_t *ctx, nv9x_d3d_ctx_t *d3d,
                                   const void *cmd_buf, uint32_t cmd_bytes,
                                   const void *vert_buf, uint32_t vert_bytes,
                                   uint32_t vertex_stride, uint32_t flags);
uint32_t nv9x_d3d_wait_surface_fence(nv9x_dd_ctx_t *ctx,
                                     nv9x_dd_surface_t *surf,
                                     uint32_t timeout_ms,
                                     uint32_t donotwait);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_DD32_SHARED_H */
