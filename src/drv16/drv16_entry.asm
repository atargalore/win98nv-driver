; SPDX-License-Identifier: MIT
; Windows 98 SE 16-bit NE display driver entry stub (NV9X.DRV)
; Target: Open Watcom v2 wasm (16-bit protected mode) + wlink (format windows dll)

        .286p

_TEXT   SEGMENT WORD PUBLIC 'CODE'
        ASSUME cs:_TEXT

        PUBLIC LibEntry
        PUBLIC NV9X_DRV_PM_CALL

; Standard Win16 DLL initialization entry (returns AX = 1 for success)
LibEntry PROC FAR
        mov     ax, 1
        ret
LibEntry ENDP

; 16:32 Protected-Mode API thunk to NV9X.VXD (Device ID 0x7D90)
; Called as: unsigned short __far __pascal nv9x_drv_pm_call(unsigned short fn_id, void __far *param)
NV9X_DRV_PM_CALL PROC FAR PASCAL
        push    bp
        mov     bp, sp
        ; Returns non-zero (-1) when PM API entry selector has not been bound yet
        ; so BITBLT falls back cleanly to DIBENG during early init.
        mov     ax, 0FFFFh
        pop     bp
        ret     6
NV9X_DRV_PM_CALL ENDP

_TEXT   ENDS

        END LibEntry
