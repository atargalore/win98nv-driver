/* SPDX-License-Identifier: MIT */
#ifndef NV9X_VBEAF_DRV_H
#define NV9X_VBEAF_DRV_H

#include <stddef.h>
#include <stdint.h>

#include "nv9x_abi.h"
#include "vxd_platform.h"

#ifdef __cplusplus
extern "C" {
#endif

/* VBE/AF 2.0 header constants. */
#define NV9X_VBEAF_SIG_STR              "VBEAF.DRV"
#define NV9X_VBEAF_SIG_LEN              12u
#define NV9X_VBEAF_VERSION_20           0x0200u
#define NV9X_VBEAF_DRIVER_REV           0x00010000u
#define NV9X_VBEAF_VENDOR_STR           "NV9X"
#define NV9X_VBEAF_COPYRIGHT_STR        "NV9X VBE/AF 2.0 Hardware 2D Driver (MIT)"
#define NV9X_VBEAF_MIN_VRAM_KB          8192u   /* 8 MB */
#define NV9X_VBEAF_MAX_VRAM_KB          32768u  /* 32 MB */
#define NV9X_VBEAF_BANK_SIZE_KB         64u
#define NV9X_VBEAF_BANKED_BASE          0x000A0000u
#define NV9X_VBEAF_DEFAULT_LFB_BASE     0xE2000000u
#define NV9X_VBEAF_MODE_COUNT           55u

/* VBE/AF 2.0 capability bits (Attributes). */
#define NV9X_VBEAF_ATTR_MULTI_BUFFER    (1u << 0)
#define NV9X_VBEAF_ATTR_VIRTUAL_SCROLL  (1u << 1)
#define NV9X_VBEAF_ATTR_BANKED_BUFFER   (1u << 2)
#define NV9X_VBEAF_ATTR_LINEAR_BUFFER   (1u << 3)
#define NV9X_VBEAF_ATTR_ACCEL_2D        (1u << 4)
#define NV9X_VBEAF_ATTR_HW_CURSOR       (1u << 5)

/* VBE/AF 2.0 mix modes. */
#define NV9X_VBEAF_MIX_REPLACE          0u
#define NV9X_VBEAF_MIX_AND              1u
#define NV9X_VBEAF_MIX_OR               2u
#define NV9X_VBEAF_MIX_XOR              3u
#define NV9X_VBEAF_MIX_NOP              4u

/* Return codes. */
#define NV9X_VBEAF_OK                   0
#define NV9X_VBEAF_ERR_DISABLED         (-1)    /* Unload / EnableVbeAf=0 */
#define NV9X_VBEAF_SW_FALLBACK          1       /* Graceful software fallback */
#define NV9X_VBEAF_ERR_NOENT            (-ENOENT)
#define NV9X_VBEAF_ERR_NOMEM            (-ENOMEM)
#define NV9X_VBEAF_ERR_INVALID          (-EINVAL)
#define NV9X_VBEAF_ERR_NOSPC            (-ENOSPC)
#define NV9X_VBEAF_ERR_RANGE            (-ERANGE)
#define NV9X_VBEAF_ERR_UNSUPPORTED      (-ENOSYS)

#define NV9X_VBEAF_PB_RING_DWORDS       256u

#pragma pack(push, 1)

/*
 * Flat VBE/AF 2.0 driver header placed at file offset 0x000 of VBEAF.DRV.
 * Layout matches src/dos/vbeaf_hdr.asm byte-for-byte.
 */
typedef struct nv9x_vbeaf_hdr {
    char     Signature[12];         /* +0x000: "VBEAF.DRV\0\0\0" */
    uint32_t Version;               /* +0x00C: 0x00000200 */
    uint32_t DriverRev;             /* +0x010: 0x00010000 */
    char     OemVendorName[80];     /* +0x014: NUL-padded vendor string */
    char     OemCopyright[80];      /* +0x064: NUL-padded copyright string */
    uint32_t AvailableModes;        /* +0x0B4: offset to 0xFFFF-terminated uint16_t list */
    uint32_t TotalMemory;           /* +0x0B8: KB (<= 32768) */
    uint32_t Attributes;            /* +0x0BC: NV9X_VBEAF_ATTR_* */
    uint32_t BankSize;              /* +0x0C0: 64 KB */
    uint32_t BankedBasePtr;         /* +0x0C4: 0x000A0000 */
    uint32_t LinearSize;            /* +0x0C8: KB (<= 32768) */
    uint32_t LinearBasePtr;         /* +0x0CC: BAR1_DOS base (default 0xE2000000) */
    uint32_t LinearGranularity;     /* +0x0D0: 64 bytes */
    uint32_t LinearStridePad;       /* +0x0D4: 64 bytes */
    uint16_t PCIVendorID;           /* +0x0D8: 0x10DE */
    uint16_t PCIDeviceID;           /* +0x0DA: GPU device ID */
    uint16_t PCISubSysVendorID;     /* +0x0DC: 0 */
    uint16_t PCISubSysID;           /* +0x0DE: 0 */
    uint32_t Checksum;              /* +0x0E0: 32-bit additive header checksum (sum == 0) */
    uint32_t IOMemoryBase[4];       /* +0x0E4: BAR bases */
    uint32_t IOMemoryLen[4];        /* +0x0F4: BAR sizes */
    uint32_t InitDriver;            /* +0x104 */
    uint32_t SetVideoMode;          /* +0x108 */
    uint32_t SetBank;               /* +0x10C */
    uint32_t SetDisplayStart;       /* +0x110 */
    uint32_t WaitTillIdle;          /* +0x114 */
    uint32_t DrawScan;              /* +0x118 */
    uint32_t DrawRect;              /* +0x11C */
    uint32_t DrawLine;              /* +0x120 */
    uint32_t BitBlt;                /* +0x124 */
    uint32_t BitBltSys;             /* +0x128 */
    uint32_t SrcTransBlt;           /* +0x12C */
    uint32_t SetCursor;             /* +0x130 */
    uint32_t MoveCursor;            /* +0x134 */
    uint32_t SetPaletteData;        /* +0x138 */
    uint32_t EnableDirectAccess;    /* +0x13C */
} nv9x_vbeaf_hdr_t;

#pragma pack(pop)

NV9X_STATIC_ASSERT(sizeof(nv9x_vbeaf_hdr_t) == 0x140u, "nv9x_vbeaf_hdr_t must be 320 bytes");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbeaf_hdr_t, Version) == 0x00Cu, "Version offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbeaf_hdr_t, OemVendorName) == 0x014u, "OemVendorName offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbeaf_hdr_t, AvailableModes) == 0x0B4u, "AvailableModes offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbeaf_hdr_t, TotalMemory) == 0x0B8u, "TotalMemory offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbeaf_hdr_t, Checksum) == 0x0E0u, "Checksum offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbeaf_hdr_t, InitDriver) == 0x104u, "InitDriver offset");
NV9X_STATIC_ASSERT(offsetof(nv9x_vbeaf_hdr_t, EnableDirectAccess) == 0x13Cu, "EnableDirectAccess offset");

typedef struct nv9x_vbeaf_mono_cursor {
    uint32_t xor_mask[32];
    uint32_t and_mask[32];
    int32_t  hot_x;
    int32_t  hot_y;
} nv9x_vbeaf_mono_cursor_t;

typedef struct nv9x_vbeaf_palette_entry {
    uint8_t blue;
    uint8_t green;
    uint8_t red;
    uint8_t align;
} nv9x_vbeaf_palette_entry_t;

typedef struct nv9x_vbeaf_ctx {
    nv9x_vbeaf_hdr_t hdr;
    nv9x_device_t   *dev;
    uint32_t         pid;
    uint32_t         enabled;
    uint32_t         initialized;
    uint32_t         unloaded;
    uint32_t         direct_access_active;
    uint32_t         gamma_initialized;

    /* Active mode state. */
    uint16_t         cur_mode;
    uint16_t         cur_bank;
    uint32_t         width;
    uint32_t         height;
    uint32_t         bpp;
    uint32_t         bytes_per_pixel;
    uint32_t         pitch;
    uint32_t         num_buffers;
    uint32_t         display_start_x;
    uint32_t         display_start_y;
    uint32_t         display_start_off;
    uint32_t         total_vram_kb;

    /* Backing BOs when attached to NV9X.VXD memory manager. */
    uint32_t         fb_bo_handle;
    uint32_t         fb_bo_owned;
    uint64_t         fb_gpu_va;
    uint64_t         fb_bo_size;
    uint32_t         staging_bo_handle;
    uint64_t         staging_gpu_va;
    uint64_t         staging_bo_size;
    uint32_t         scratch_bo_handle;
    uint64_t         scratch_gpu_va;
    uint64_t         scratch_bo_size;
    uint32_t         chan_handle;
    uint64_t         pending_fence;

    /* Cursor state kept off stack. */
    int32_t          cursor_x;
    int32_t          cursor_y;
    int32_t          cursor_hot_x;
    int32_t          cursor_hot_y;
    uint32_t         cursor_visible;
    uint32_t         cursor_uploaded;
    uint32_t         cursor_argb[NV9X_CURSOR_DIM * NV9X_CURSOR_DIM];

    /* Palette / gamma LUT scratch kept off stack. */
    nv9x_gamma_lut_t gamma_lut;

    /* Standalone DOS pushbuffer ring (used when dev == NULL). */
    uint32_t         pb_ring[NV9X_VBEAF_PB_RING_DWORDS];
    uint32_t         pb_write_pos;
    uint32_t         pb_last_off;
    uint32_t         pb_last_dwords;
    uint32_t         pb_total_dwords;

    /* Observability counters. */
    uint32_t         hw_2d_cmds;
    uint32_t         hw_ce_cmds;
    uint32_t         cursor_cmds;
    uint32_t         palette_cmds;
    uint32_t         wait_idle_calls;
    uint32_t         enable_direct_access_calls;
    uint32_t         sw_fallback_count;
} nv9x_vbeaf_ctx_t;

/* VBE/AF 2.0 core driver API (15 entry points + clean shutdown). */
int  nv9x_vbeaf_init_driver(nv9x_vbeaf_ctx_t *ctx, nv9x_device_t *dev, uint32_t pid);
void nv9x_vbeaf_shutdown(nv9x_vbeaf_ctx_t *ctx);

int  nv9x_vbeaf_set_video_mode(nv9x_vbeaf_ctx_t *ctx, uint16_t mode,
                               uint32_t virtual_x, uint32_t virtual_y,
                               uint32_t bytes_per_line, uint32_t num_buffers,
                               uint32_t crtc_flags);
int  nv9x_vbeaf_set_bank(nv9x_vbeaf_ctx_t *ctx, uint32_t bank);
int  nv9x_vbeaf_set_display_start(nv9x_vbeaf_ctx_t *ctx, uint32_t x, uint32_t y,
                                  uint32_t wait_vblank);
int  nv9x_vbeaf_wait_till_idle(nv9x_vbeaf_ctx_t *ctx);
int  nv9x_vbeaf_draw_scan(nv9x_vbeaf_ctx_t *ctx, uint32_t color, uint32_t y,
                          uint32_t x1, uint32_t x2);
int  nv9x_vbeaf_draw_rect(nv9x_vbeaf_ctx_t *ctx, uint32_t color,
                          uint32_t left, uint32_t top,
                          uint32_t width, uint32_t height);
int  nv9x_vbeaf_draw_line(nv9x_vbeaf_ctx_t *ctx, uint32_t color,
                          int32_t x1, int32_t y1, int32_t x2, int32_t y2,
                          uint32_t draw_last_pixel);
int  nv9x_vbeaf_bitblt(nv9x_vbeaf_ctx_t *ctx,
                       uint32_t left, uint32_t top,
                       uint32_t width, uint32_t height,
                       uint32_t dst_left, uint32_t dst_top,
                       uint32_t mix);
int  nv9x_vbeaf_bitblt_sys(nv9x_vbeaf_ctx_t *ctx,
                           const void *src_addr, uint32_t src_pitch,
                           uint32_t src_left, uint32_t src_top,
                           uint32_t width, uint32_t height,
                           uint32_t dst_left, uint32_t dst_top,
                           uint32_t mix);
int  nv9x_vbeaf_src_trans_blt(nv9x_vbeaf_ctx_t *ctx,
                              uint32_t left, uint32_t top,
                              uint32_t width, uint32_t height,
                              uint32_t dst_left, uint32_t dst_top,
                              uint32_t transparent_color, uint32_t mix);
int  nv9x_vbeaf_set_cursor(nv9x_vbeaf_ctx_t *ctx,
                           const nv9x_vbeaf_mono_cursor_t *cursor,
                           int32_t hot_x, int32_t hot_y);
int  nv9x_vbeaf_move_cursor(nv9x_vbeaf_ctx_t *ctx, int32_t x, int32_t y);
int  nv9x_vbeaf_set_palette_data(nv9x_vbeaf_ctx_t *ctx,
                                 const nv9x_vbeaf_palette_entry_t *pal,
                                 uint32_t num, uint32_t index,
                                 uint32_t wait_vblank);
int  nv9x_vbeaf_enable_direct_access(nv9x_vbeaf_ctx_t *ctx);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_VBEAF_DRV_H */
