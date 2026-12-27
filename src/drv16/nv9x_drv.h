/* SPDX-License-Identifier: MIT */
#ifndef NV9X_DRV16_H
#define NV9X_DRV16_H

#include <stdint.h>

#include "nv9x_abi.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Standard Win16/Win32 ternary raster operations accelerated by FERMI_TWOD_A (0x902D). */
#define NV9X_ROP3_PATCOPY           0x00F00021u
#define NV9X_ROP3_SRCCOPY           0x00CC0020u
#define NV9X_ROP3_SRCINVERT         0x00660046u
#define NV9X_ROP3_NOTSRCCOPY        0x00330008u
#define NV9X_ROP3_DSTINVERT         0x00550009u

/* Dispatch return values for nv9x_drv_bitblt_dispatch(). */
#define NV9X_DRV_BITBLT_HW_0x902D   1
#define NV9X_DRV_BITBLT_DIBENG      2

typedef int (*nv9x_drv_blit2d_fn)(void *user_ctx, const nv9x_blit2d_req_t *req);
typedef int (*nv9x_drv_dibeng_fn)(void *user_ctx, uint32_t rop3,
                                  uint32_t dst_x, uint32_t dst_y,
                                  uint32_t width, uint32_t height,
                                  uint32_t color);

typedef struct nv9x_drv_ctx {
    void               *user_ctx;
    nv9x_drv_blit2d_fn  blit2d;
    nv9x_drv_dibeng_fn  dibeng_bitblt;
    uint32_t            dib_engine;
    uint32_t            hw_2d_class;
    uint32_t            hw_blits;
    uint32_t            dib_fallbacks;
    uint32_t            last_rop3;
    int32_t             cursor_x;
    int32_t             cursor_y;
    uint8_t             cursor_visible;
    uint8_t             enabled;
    uint8_t             pad[2];
    nv9x_blit2d_req_t   last_blit_req;
} nv9x_drv_ctx_t;

void nv9x_drv_ctx_init(nv9x_drv_ctx_t *drv, void *user_ctx,
                       nv9x_drv_blit2d_fn blit2d,
                       nv9x_drv_dibeng_fn dibeng_bitblt);

int nv9x_drv_bitblt_dispatch(nv9x_drv_ctx_t *drv, uint32_t rop3,
                             uint32_t src_handle, uint32_t dst_handle,
                             uint32_t src_x, uint32_t src_y,
                             uint32_t dst_x, uint32_t dst_y,
                             uint32_t width, uint32_t height,
                             uint32_t src_pitch, uint32_t dst_pitch,
                             uint32_t color);

#ifdef __cplusplus
}
#endif

#endif /* NV9X_DRV16_H */
