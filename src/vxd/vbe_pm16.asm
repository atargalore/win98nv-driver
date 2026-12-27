; SPDX-License-Identifier: MIT
; Relocatable VESA VBE 2.0 / 3.0 Protected Mode Interface Table (INT 10h AX=4F0Ah)
; Assembled as a single source of truth by NASM into:
;   - OMF 32-bit object (nasm -f obj -DNV9X_OMF) linked into dist/nv9x/NV9X.VXD
;   - ELF64 object (nasm -f elf64 -DNV9X_ELF64) linked into host CTest test_m2_vbe30
;
; All offsets in the 8-byte header are relative to nv9x_vbe_pm_table_blob.
; The machine code body is strictly position-independent (zero relocations).

%ifdef NV9X_OMF
segment CONST2 public align=4 class=DATA use32
group DGROUP CONST2
%else
section .rodata align=4
%endif

global nv9x_vbe_pm_table_blob
global nv9x_vbe_pm_table_size

bits 32

nv9x_vbe_pm_table_blob:
vbe_pm_table_start:
    dw vbe_pm_set_window - vbe_pm_table_start            ; +0x00 SetWindow
    dw vbe_pm_set_display_start - vbe_pm_table_start     ; +0x02 SetDisplayStart
    dw vbe_pm_set_primary_palette - vbe_pm_table_start   ; +0x04 SetPrimaryPalette
    dw vbe_pm_io_ports - vbe_pm_table_start              ; +0x06 IO/Mem privilege list

;------------------------------------------------------------------------------
; SetWindow (VBE 2.0/3.0 PM entry)
;   In:  BH = 00h (set), BL = 00h (Window A), DX = bank index (64 KB units)
;   Out: AX = 004Fh on success, 014Fh on unsupported window/subfunction
;------------------------------------------------------------------------------
vbe_pm_set_window:
    test    bx, bx
    jnz     .fail
    push    dx
    mov     ax, dx
    mov     dx, 01CEh                   ; VBE DISPI index register
    push    ax
    mov     ax, 0005h                   ; VBE_DISPI_INDEX_BANK
    out     dx, ax
    pop     ax
    mov     dx, 01CFh                   ; VBE DISPI data register
    out     dx, ax
    pop     dx
    mov     ax, 004Fh
    ret
.fail:
    mov     ax, 014Fh
    ret

;------------------------------------------------------------------------------
; SetDisplayStart (VBE 2.0/3.0 PM entry)
;   In:  BL = 00h (immediate) or 80h (wait vertical retrace)
;        CX = bits [15:0] of display start address
;        DX = bits [31:16] of display start address
;   Out: AX = 004Fh
;------------------------------------------------------------------------------
vbe_pm_set_display_start:
    test    bl, 80h
    jz      .write_crtc
    push    dx
    mov     dx, 03DAh                   ; Input Status Register 1
.wait_end:
    in      al, dx
    test    al, 08h
    jnz     .wait_end
.wait_start:
    in      al, dx
    test    al, 08h
    jz      .wait_start
    pop     dx
.write_crtc:
    push    dx
    mov     dx, 03D4h                   ; CRTC index register
    mov     al, 0Ch                     ; Start Address High
    mov     ah, ch
    out     dx, ax
    mov     al, 0Dh                     ; Start Address Low
    mov     ah, cl
    out     dx, ax
    pop     dx
    mov     ax, 004Fh
    ret

;------------------------------------------------------------------------------
; SetPrimaryPalette (VBE 2.0/3.0 PM entry)
;   In:  BL = 00h (immediate) or 80h (wait vertical retrace)
;        CX = number of palette entries
;        DX = first palette entry index
;        ES:EDI = pointer to {Blue, Green, Red, Align} entries
;   Out: AX = 004Fh
;------------------------------------------------------------------------------
vbe_pm_set_primary_palette:
    push    ecx
    push    edx
    push    edi
    test    bl, 80h
    jz      .write_dac
    mov     dx, 03DAh
.wait_end:
    in      al, dx
    test    al, 08h
    jnz     .wait_end
.wait_start:
    in      al, dx
    test    al, 08h
    jz      .wait_start
.write_dac:
    pop     edi
    pop     edx
    push    edx
    push    edi
    mov     al, dl
    mov     dx, 03C8h                   ; DAC write index
    out     dx, al
    mov     dx, 03C9h                   ; DAC data port
    and     ecx, 0FFFFh
    jz      .done
.loop:
    mov     al, [es:edi + 2]            ; Red
    out     dx, al
    mov     al, [es:edi + 1]            ; Green
    out     dx, al
    mov     al, [es:edi + 0]            ; Blue
    out     dx, al
    add     edi, 4
    dec     ecx
    jnz     .loop
.done:
    pop     edi
    pop     edx
    pop     ecx
    mov     ax, 004Fh
    ret

;------------------------------------------------------------------------------
; I/O Port and Memory Privilege Table (terminated by 0xFFFF, 0xFFFF)
;------------------------------------------------------------------------------
vbe_pm_io_ports:
    dw 03C8h, 03C9h, 03D4h, 03D5h, 03DAh, 01CEh, 01CFh
    dw 0FFFFh                           ; End of I/O port list
    dw 0FFFFh                           ; End of memory region list

vbe_pm_table_end:

align 4
nv9x_vbe_pm_table_size:
    dd (vbe_pm_table_end - vbe_pm_table_start)

%ifdef NV9X_ELF64
section .note.GNU-stack noalloc noexec nowrite progbits
%endif
