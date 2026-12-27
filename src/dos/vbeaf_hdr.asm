; SPDX-License-Identifier: MIT
; Flat VBE/AF 2.0 header and mode list for dist/nv9x/VBEAF.DRV.
; Assembled by NASM into OMF 32-bit object and linked at offset 0 by wlink
; (format raw bin, option offset=0) ahead of _TEXT from src/dos/vbeaf_drv.c.
;
; Header layout matches nv9x_vbeaf_hdr_t in src/dos/vbeaf_drv.h (0x140 bytes).

bits 32

segment _HDR public align=16 class=CODE use32

extern nv9x_af_InitDriver
extern nv9x_af_SetVideoMode
extern nv9x_af_SetBank
extern nv9x_af_SetDisplayStart
extern nv9x_af_WaitTillIdle
extern nv9x_af_DrawScan
extern nv9x_af_DrawRect
extern nv9x_af_DrawLine
extern nv9x_af_BitBlt
extern nv9x_af_BitBltSys
extern nv9x_af_SrcTransBlt
extern nv9x_af_SetCursor
extern nv9x_af_MoveCursor
extern nv9x_af_SetPaletteData
extern nv9x_af_EnableDirectAccess

global nv9x_vbeaf_hdr_start
global nv9x_vbeaf_out8

nv9x_vbeaf_hdr_start:
    ; +0x000: Signature[12] ("VBEAF.DRV\0\0\0")
    db 'VBEAF.DRV', 0, 0, 0
    ; +0x00C: Version (0x0200)
    dd 00000200h
    ; +0x010: DriverRev
    dd 00010000h
    ; +0x014: OemVendorName[80]
    db 'NV9X'
    times (80 - 4) db 0
    ; +0x064: OemCopyright[80]
    db 'NV9X VBE/AF 2.0 Hardware 2D Driver (MIT)'
    times (80 - 40) db 0
    ; +0x0B4: AvailableModes offset
    dd nv9x_vbeaf_mode_list
    ; +0x0B8: TotalMemory in KB (32 MB clamp = 32768 KB)
    dd 32768
    ; +0x0BC: Attributes (MULTI|SCROLL|BANKED|LINEAR|ACCEL_2D|HW_CURSOR)
    dd 0000003Fh
    ; +0x0C0: BankSize in KB
    dd 64
    ; +0x0C4: BankedBasePtr
    dd 000A0000h
    ; +0x0C8: LinearSize in KB
    dd 32768
    ; +0x0CC: LinearBasePtr (BAR1_DOS default physical base)
    dd 0E2000000h
    ; +0x0D0: LinearGranularity
    dd 64
    ; +0x0D4: LinearStridePad
    dd 64
    ; +0x0D8: PCIVendorID (NVIDIA 0x10DE), PCIDeviceID (GA102 default 0x2206)
    dw 10DEh
    dw 2206h
    ; +0x0DC: PCISubSysVendorID, PCISubSysID
    dw 0000h
    dw 0000h
    ; +0x0E0: Checksum (patched post-link so 32-bit additive sum == 0)
    dd 00000000h
    ; +0x0E4: IOMemoryBase[4]
    dd 0FC000000h, 0E2000000h, 0, 0
    ; +0x0F4: IOMemoryLen[4]
    dd 01000000h, 02000000h, 0, 0
    ; +0x104..+0x13C: All 15 required VBE/AF 2.0 entry-point offsets
    dd nv9x_af_InitDriver
    dd nv9x_af_SetVideoMode
    dd nv9x_af_SetBank
    dd nv9x_af_SetDisplayStart
    dd nv9x_af_WaitTillIdle
    dd nv9x_af_DrawScan
    dd nv9x_af_DrawRect
    dd nv9x_af_DrawLine
    dd nv9x_af_BitBlt
    dd nv9x_af_BitBltSys
    dd nv9x_af_SrcTransBlt
    dd nv9x_af_SetCursor
    dd nv9x_af_MoveCursor
    dd nv9x_af_SetPaletteData
    dd nv9x_af_EnableDirectAccess

; +0x140: 55-mode VBE/AF list matching src/vxd/vbe30.c (0xFFFF terminated)
nv9x_vbeaf_mode_list:
    dw 0120h, 010Dh, 010Eh, 010Fh, 0121h ; 320x200
    dw 0122h, 0123h, 0124h, 0125h, 0126h ; 320x240
    dw 0127h, 0128h, 0129h, 012Ah, 012Bh ; 320x400
    dw 012Ch, 012Dh, 012Eh, 012Fh, 0134h ; 512x384
    dw 0100h, 0130h, 0131h, 0132h, 0133h ; 640x400
    dw 0101h, 0110h, 0111h, 0112h, 0140h ; 640x480
    dw 0103h, 0113h, 0114h, 0115h, 0141h ; 800x600
    dw 0105h, 0116h, 0117h, 0118h, 0142h ; 1024x768
    dw 0135h, 0136h, 0137h, 0138h, 0139h ; 1280x960
    dw 0107h, 0119h, 011Ah, 011Bh, 0143h ; 1280x1024
    dw 013Ah, 013Bh, 013Ch, 013Dh, 013Eh ; 1600x1200
    dw 0FFFFh

segment _TEXT public align=16 class=CODE use32

; void nv9x_vbeaf_out8(uint16_t port, uint8_t val)  (wcc386 -3s cdecl)
nv9x_vbeaf_out8:
    mov dx, [esp + 4]
    mov al, [esp + 8]
    out dx, al
    ret
