; SPDX-License-Identifier: MIT
; Relocatable VESA VBE 2.0 / 3.0 Protected Mode Interface Table (INT 10h AX=4F0Ah)
; Assembled as a single source of truth by NASM into:
;   - OMF 32-bit object (nasm -f obj -DNV9X_OMF) linked into dist/nv9x/NV9X.VXD
;   - ELF64 object (nasm -f elf64 -DNV9X_ELF64) linked into host CTest test_m2_vbe30
;
; All offsets in the 8-byte header are relative to nv9x_vbe_pm_table_blob.
; The machine code body is strictly position-independent (zero relocations) and
; uses byte-wide trapped virtual VBE ports 0x01CE (index) / 0x01CF (data):
;   0x05 BANK_LO      - bits [7:0]   of 16-bit 64 KB Window A bank index
;   0x06 BANK_HI      - bits [15:8]  of bank index (commits bank)
;   0x07 START_B0     - bits [7:0]   of 32-bit display start address
;   0x08 START_B1     - bits [15:8]  of 32-bit display start address
;   0x09 START_B2     - bits [23:16] of 32-bit display start address
;   0x0A START_B3     - bits [31:24] of 32-bit display start address
;   0x0B START_COMMIT - commits full 32-bit start address (bit 7 = wait retrace)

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
    push    ebx
    push    edx
    mov     bx, dx                      ; BL = bank bits [7:0], BH = [15:8]
    mov     dx, 01CEh                   ; Virtual VBE index port
    mov     al, 05h                     ; NV9X_VBE_IO_INDEX_BANK_LO
    out     dx, al
    mov     dx, 01CFh                   ; Virtual VBE data port
    mov     al, bl
    out     dx, al
    mov     dx, 01CEh
    mov     al, 06h                     ; NV9X_VBE_IO_INDEX_BANK_HI (commit)
    out     dx, al
    mov     dx, 01CFh
    mov     al, bh
    out     dx, al
    pop     edx
    pop     ebx
    mov     ax, 004Fh
    ret
.fail:
    mov     ax, 014Fh
    ret

;------------------------------------------------------------------------------
; SetDisplayStart (VBE 2.0/3.0 PM entry)
;   In:  BL = 00h (immediate) or 80h (wait vertical retrace)
;        CX = bits [15:0]  of 32-bit display start address
;        DX = bits [31:16] of 32-bit display start address
;   Out: AX = 004Fh
;------------------------------------------------------------------------------
vbe_pm_set_display_start:
    push    ebx
    push    ecx
    push    edx
    mov     eax, ebx                    ; AL = flags (bit 7 = vsync)
    mov     ah, dl                      ; AH = start bits [23:16]
    mov     bl, dh                      ; BL = start bits [31:24]
    push    eax
    test    al, 80h
    jz      .write_start
    mov     dx, 03DAh                   ; Input Status Register 1
.wait_end:
    in      al, dx
    test    al, 08h
    jnz     .wait_end
.wait_start:
    in      al, dx
    test    al, 08h
    jz      .wait_start
.write_start:
    pop     eax                         ; AL = flags, AH = bits [23:16]
    mov     bh, al                      ; BH = flags, BL = bits [31:24]
    mov     dx, 01CEh
    mov     al, 07h                     ; NV9X_VBE_IO_INDEX_START_B0
    out     dx, al
    mov     dx, 01CFh
    mov     al, cl                      ; bits [7:0]
    out     dx, al
    mov     dx, 01CEh
    mov     al, 08h                     ; NV9X_VBE_IO_INDEX_START_B1
    out     dx, al
    mov     dx, 01CFh
    mov     al, ch                      ; bits [15:8]
    out     dx, al
    mov     dx, 01CEh
    mov     al, 09h                     ; NV9X_VBE_IO_INDEX_START_B2
    out     dx, al
    mov     dx, 01CFh
    mov     al, ah                      ; bits [23:16]
    out     dx, al
    mov     dx, 01CEh
    mov     al, 0Ah                     ; NV9X_VBE_IO_INDEX_START_B3
    out     dx, al
    mov     dx, 01CFh
    mov     al, bl                      ; bits [31:24]
    out     dx, al
    mov     dx, 01CEh
    mov     al, 0Bh                     ; NV9X_VBE_IO_INDEX_START_COMMIT
    out     dx, al
    mov     dx, 01CFh
    mov     al, bh                      ; flags (bit 7 = vsync)
    out     dx, al
    pop     edx
    pop     ecx
    pop     ebx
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
