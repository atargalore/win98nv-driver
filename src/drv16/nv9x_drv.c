/* SPDX-License-Identifier: MIT */
/*
 * 16-bit Windows 98 SE display driver (NV9X.DRV) command wrapper and
 * exported GDI/DIBENG entry points (__loadds for 16-bit NE DLL DS reload).
 *
 * Host-side unit tests compile this file directly with GCC/Clang to validate
 * ROP3 dispatch (PATCOPY / SRCCOPY -> FERMI_TWOD_A 0x902D, fallback -> DIBENG).
 * Open Watcom 16-bit wcc compiles the same file with -zu / __loadds into the
 * NE DLL image dist/nv9x/NV9X.DRV.
 */

#include "nv9x_drv.h"
#include "nv9x_pci_ids.h"

#include <string.h>

#if defined(__WATCOMC__) && defined(__I86__)
#define NV9X_DRV_EXPORT __far __pascal __loadds
#define NV9X_DRV_FAR    __far
#define NV9X_DRV_WORD   unsigned short
#define NV9X_DRV_DWORD  unsigned long
#define NV9X_DRV_INT    short
#else
#define NV9X_DRV_EXPORT
#define NV9X_DRV_FAR
#define NV9X_DRV_WORD   uint16_t
#define NV9X_DRV_DWORD  uint32_t
#define NV9X_DRV_INT    int16_t
#endif

void nv9x_drv_ctx_init(nv9x_drv_ctx_t *drv, void *user_ctx,
                       nv9x_drv_blit2d_fn blit2d,
                       nv9x_drv_dibeng_fn dibeng_bitblt)
{
    if (drv == NULL) {
        return;
    }
    memset(drv, 0, sizeof(*drv));
    drv->user_ctx = user_ctx;
    drv->blit2d = blit2d;
    drv->dibeng_bitblt = dibeng_bitblt;
    drv->dib_engine = 1u;
    drv->hw_2d_class = NV9X_CLS_2D; /* FERMI_TWOD_A (0x902D) */
}

static int drv_rop3_to_2d_op(uint32_t rop3, uint32_t *out_op)
{
    if (rop3 == NV9X_ROP3_PATCOPY || rop3 == 0xF0u) {
        *out_op = NV9X_BLIT_OP_PATCOPY;
        return 1;
    }
    if (rop3 == NV9X_ROP3_SRCCOPY || rop3 == 0xCCu) {
        *out_op = NV9X_BLIT_OP_SRCCOPY;
        return 1;
    }
    return 0;
}

int nv9x_drv_bitblt_dispatch(nv9x_drv_ctx_t *drv, uint32_t rop3,
                             uint32_t src_handle, uint32_t dst_handle,
                             uint32_t src_x, uint32_t src_y,
                             uint32_t dst_x, uint32_t dst_y,
                             uint32_t width, uint32_t height,
                             uint32_t src_pitch, uint32_t dst_pitch,
                             uint32_t color)
{
    uint32_t op = 0u;

    if (drv == NULL) {
        return -1;
    }
    drv->last_rop3 = rop3;

    if (width == 0u || height == 0u) {
        return 0;
    }

    if (drv->hw_2d_class == NV9X_CLS_2D &&
        drv->blit2d != NULL &&
        drv_rop3_to_2d_op(rop3, &op) != 0) {
        nv9x_blit2d_req_t req;

        memset(&req, 0, sizeof(req));
        req.src_handle = src_handle;
        req.dst_handle = dst_handle;
        req.src_x = src_x;
        req.src_y = src_y;
        req.dst_x = dst_x;
        req.dst_y = dst_y;
        req.width = width;
        req.height = height;
        req.src_pitch = src_pitch;
        req.dst_pitch = dst_pitch;
        req.rop_or_color = color;
        req.op_flags = op;

        drv->last_blit_req = req;
        if (drv->blit2d(drv->user_ctx, &req) == 0) {
            drv->hw_blits += 1u;
            return NV9X_DRV_BITBLT_HW_0x902D;
        }
    }

    /* Unsupported ROPs (or HW decline) delegate cleanly to DIBENG fallback. */
    drv->dib_fallbacks += 1u;
    if (drv->dibeng_bitblt != NULL) {
        (void)drv->dibeng_bitblt(drv->user_ctx, rop3,
                                 dst_x, dst_y, width, height, color);
    }
    return NV9X_DRV_BITBLT_DIBENG;
}

/* ------------------------------------------------------------------ */
/* 16-bit NE display driver exported entry points (Win98 SE GDI/DDI)  */
/* ------------------------------------------------------------------ */

static nv9x_drv_ctx_t g_drv_state;

#if defined(__WATCOMC__) && defined(__I86__)
/* Minimal freestanding memset for 16-bit NE DLL without DOS C runtime. */
void *memset(void *dst, int c, size_t n)
{
    unsigned char *p = (unsigned char *)dst;
    while (n > 0u) {
        *p++ = (unsigned char)c;
        n--;
    }
    return dst;
}

/* External 16:32 PM API thunk implemented in drv16_entry.asm. */
extern unsigned short __far __pascal nv9x_drv_pm_call(unsigned short fn_id,
                                                      void __far *param_ptr);
#endif

static int drv_pm_blit2d_bridge(void *user_ctx, const nv9x_blit2d_req_t *req)
{
    (void)user_ctx;
    (void)req;
#if defined(__WATCOMC__) && defined(__I86__)
    return (int)nv9x_drv_pm_call(0x0030u, (void __far *)req);
#else
    return -1;
#endif
}

NV9X_DRV_WORD NV9X_DRV_EXPORT ENABLE(void NV9X_DRV_FAR *lpDestDev,
                                     NV9X_DRV_WORD wStyle,
                                     void NV9X_DRV_FAR *lpDestDevType,
                                     void NV9X_DRV_FAR *lpOutputFile,
                                     void NV9X_DRV_FAR *lpStuff)
{
    (void)lpDestDev;
    (void)wStyle;
    (void)lpDestDevType;
    (void)lpOutputFile;
    (void)lpStuff;
    nv9x_drv_ctx_init(&g_drv_state, NULL, drv_pm_blit2d_bridge, NULL);
    g_drv_state.enabled = 1u;
    return 1u;
}

NV9X_DRV_INT NV9X_DRV_EXPORT DISABLE(void NV9X_DRV_FAR *lpDestDev)
{
    (void)lpDestDev;
    g_drv_state.enabled = 0u;
    return 1;
}

NV9X_DRV_WORD NV9X_DRV_EXPORT BITBLT(void NV9X_DRV_FAR *lpDestDev,
                                     NV9X_DRV_INT wDestX,
                                     NV9X_DRV_INT wDestY,
                                     void NV9X_DRV_FAR *lpSrcDev,
                                     NV9X_DRV_INT wSrcX,
                                     NV9X_DRV_INT wSrcY,
                                     NV9X_DRV_INT wXext,
                                     NV9X_DRV_INT wYext,
                                     NV9X_DRV_DWORD dwRop3,
                                     void NV9X_DRV_FAR *lpPBrush,
                                     void NV9X_DRV_FAR *lpDrawMode)
{
    (void)lpDestDev;
    (void)lpSrcDev;
    (void)lpPBrush;
    (void)lpDrawMode;
    return (NV9X_DRV_WORD)(nv9x_drv_bitblt_dispatch(
        &g_drv_state,
        (uint32_t)dwRop3,
        0u, 0u,
        (uint32_t)((wSrcX < 0) ? 0 : wSrcX),
        (uint32_t)((wSrcY < 0) ? 0 : wSrcY),
        (uint32_t)((wDestX < 0) ? 0 : wDestX),
        (uint32_t)((wDestY < 0) ? 0 : wDestY),
        (uint32_t)((wXext < 0) ? 0 : wXext),
        (uint32_t)((wYext < 0) ? 0 : wYext),
        0u, 0u, 0u) >= 0 ? 1u : 0u);
}

NV9X_DRV_INT NV9X_DRV_EXPORT CONTROL(void NV9X_DRV_FAR *lpDestDev,
                                     NV9X_DRV_WORD wFunction,
                                     void NV9X_DRV_FAR *lpInData,
                                     void NV9X_DRV_FAR *lpOutData)
{
    (void)lpDestDev;
    (void)lpInData;
    (void)lpOutData;
    /* QUERYESCSUPPORT (8) / DCICOMMAND (3075) stubs ready for M3 nvdd32.dll. */
    if (wFunction == 8u || wFunction == 3075u) {
        return 0;
    }
    return 0;
}

void NV9X_DRV_EXPORT SETCURSOR(void NV9X_DRV_FAR *lpCursorShape)
{
    g_drv_state.cursor_visible = (lpCursorShape != NULL) ? 1u : 0u;
#if defined(__WATCOMC__) && defined(__I86__)
    (void)nv9x_drv_pm_call(0x0007u, lpCursorShape);
#endif
}

void NV9X_DRV_EXPORT MOVECURSOR(NV9X_DRV_INT x, NV9X_DRV_INT y)
{
    g_drv_state.cursor_x = (int32_t)x;
    g_drv_state.cursor_y = (int32_t)y;
#if defined(__WATCOMC__) && defined(__I86__)
    (void)nv9x_drv_pm_call(0x0008u, NULL);
#endif
}

NV9X_DRV_INT NV9X_DRV_EXPORT ENUMDFONTS(void NV9X_DRV_FAR *lpDestDev,
                                        void NV9X_DRV_FAR *lpFaceName,
                                        void NV9X_DRV_FAR *lpCallbackFunc,
                                        void NV9X_DRV_FAR *lpClientData)
{
    (void)lpDestDev;
    (void)lpFaceName;
    (void)lpCallbackFunc;
    (void)lpClientData;
    return 1;
}

NV9X_DRV_DWORD NV9X_DRV_EXPORT GETDRIVERINFO(void NV9X_DRV_FAR *lpDriverInfo)
{
    (void)lpDriverInfo;
    /* Returns driver ABI identity (0x7D90) for M3 DDHALINFO handshake. */
    return (NV9X_DRV_DWORD)NV9X_VXD_ID;
}
