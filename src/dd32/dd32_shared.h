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

#ifdef __cplusplus
}
#endif

#endif /* NV9X_DD32_SHARED_H */
