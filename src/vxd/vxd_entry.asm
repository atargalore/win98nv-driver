; SPDX-License-Identifier: MIT
; Windows 98 SE 32-bit LE VxD entry stub and Device Descriptor Block (DDB)
; Target: Open Watcom v2 wasm (386 flat) + wlink (format windows vxd)
; VxD Device ID: 0x7D90 (NV9X_VXD_ID), DDB_Name: "NV9X    "

        .386p

; Windows 98 VMM Control messages
SYS_CRITICAL_INIT       EQU 0000h
DEVICE_INIT             EQU 0001h
INIT_COMPLETE           EQU 0002h
SYSTEM_EXIT             EQU 0005h
DESTROY_PROCESS         EQU 0019h
SYS_DYNAMIC_DEVICE_INIT EQU 001Bh
SYS_DYNAMIC_DEVICE_EXIT EQU 001Ch
W32_DEVICEIOCONTROL     EQU 0023h

; Device Descriptor Block constants
NV9X_VXD_ID             EQU 7D90h
NV9X_SDK_VER            EQU 0400h
UNDEFINED_INIT_ORDER    EQU 80000000h

; DIOCParams offsets (W32_DEVICEIOCONTROL in ESI)
DIOC_Internal1          EQU 00h
DIOC_VMHandle           EQU 04h
DIOC_Internal2          EQU 08h
DIOC_dwIoControlCode    EQU 0Ch
DIOC_lpvInBuffer        EQU 10h
DIOC_cbInBuffer         EQU 14h
DIOC_lpvOutBuffer       EQU 18h
DIOC_cbOutBuffer        EQU 1Ch
DIOC_lpcbBytesReturned  EQU 20h

_TEXT   SEGMENT PARA PUBLIC USE32 'CODE'
_TEXT   ENDS

_DATA   SEGMENT PARA PUBLIC USE32 'DATA'
_DATA   ENDS

_BSS    SEGMENT PARA PUBLIC USE32 'BSS'
_BSS    ENDS

DGROUP  GROUP _DATA, _BSS

        ASSUME cs:FLAT, ds:FLAT, es:FLAT, ss:FLAT

        ; C core routines (wcc386 -3s stack calling convention, no underscore)
        EXTRN nv9x_vxd_init_device:NEAR
        EXTRN nv9x_vxd_init_to_stage:NEAR
        EXTRN nv9x_vxd_system_exit:NEAR
        EXTRN nv9x_vxd_ioctl:NEAR
        EXTRN nv9x_pid_cleanup:NEAR
        EXTRN nv9x_chan_pid_cleanup:NEAR

_DATA   SEGMENT

        PUBLIC NV9X_DDB
; Exact 80-byte Win95/98 VxD_Desc_Block (DDB) exported as ordinal 1.
NV9X_DDB LABEL BYTE
        DD 0                        ; +00h DDB_Next
        DW NV9X_SDK_VER             ; +04h DDB_SDK_Version (0x0400)
        DW NV9X_VXD_ID              ; +06h DDB_Req_Device_Number (0x7D90)
        DB 1                        ; +08h DDB_Dev_Major_Version
        DB 0                        ; +09h DDB_Dev_Minor_Version
        DW 0                        ; +0Ah DDB_Flags
        DB 'NV9X    '               ; +0Ch DDB_Name (exact 8-byte ASCII)
        DD UNDEFINED_INIT_ORDER     ; +14h DDB_Init_Order
        DD OFFSET nv9x_vxd_control_proc ; +18h DDB_Control_Proc
        DD 0                        ; +1Ch DDB_V86_API_Proc
        DD OFFSET nv9x_vxd_pm_api_proc  ; +20h DDB_PM_API_Proc
        DD 0                        ; +24h DDB_V86_API_CSIP
        DD 0                        ; +28h DDB_PM_API_CSIP
        DD 0                        ; +2Ch DDB_Reference_Data
        DD 0                        ; +30h DDB_Service_Table_Ptr
        DD 0                        ; +34h DDB_Service_Table_Size
        DD 0                        ; +38h DDB_Win32_Service_Table
        DD 76657250h                ; +3Ch DDB_Prev ('Prev')
        DD 00000050h                ; +40h DDB_Size (80 bytes)
        DD 0                        ; +44h DDB_Reserved1
        DD 0                        ; +48h DDB_Reserved2
        DD 0                        ; +4Ch DDB_Reserved3

_DATA   ENDS

_BSS    SEGMENT
        ALIGN 16
g_nv9x_dev_storage DB 1024 DUP (?)  ; Static Ring-0 device instance backing
_BSS    ENDS

_TEXT   SEGMENT

        PUBLIC nv9x_vxd_control_proc
        PUBLIC nv9x_vxd_pm_api_proc
        PUBLIC nv9x_vxd_entry_start
        PUBLIC _memset
        PUBLIC _memcpy
        PUBLIC _strcmp
        PUBLIC memset
        PUBLIC memcpy
        PUBLIC strcmp

; Minimal entry symbol for wlink format windows vxd
nv9x_vxd_entry_start PROC NEAR
        clc
        ret
nv9x_vxd_entry_start ENDP

; VMM control dispatch (EAX = control msg, ESI = DIOCParams for W32_DEVICEIOCONTROL)
nv9x_vxd_control_proc PROC NEAR
        cmp     eax, SYS_CRITICAL_INIT
        je      ctrl_ok
        cmp     eax, DEVICE_INIT
        je      ctrl_device_init
        cmp     eax, SYS_DYNAMIC_DEVICE_INIT
        je      ctrl_device_init
        cmp     eax, INIT_COMPLETE
        je      ctrl_init_complete
        cmp     eax, SYSTEM_EXIT
        je      ctrl_exit
        cmp     eax, SYS_DYNAMIC_DEVICE_EXIT
        je      ctrl_exit
        cmp     eax, DESTROY_PROCESS
        je      ctrl_destroy_pid
        cmp     eax, W32_DEVICEIOCONTROL
        je      ctrl_ioctl
ctrl_ok:
        xor     eax, eax
        clc
        ret

ctrl_device_init:
        push    0                           ; ops = NULL until Win98 ConfigMg/VMM shim attaches
        push    OFFSET g_nv9x_dev_storage
        call    nv9x_vxd_init_device
        add     esp, 8
        jmp     ctrl_ok

ctrl_init_complete:
        ; BringupStage=7 target invoked once Win98 IFSMgr/ConfigMg ops table is bound.
        jmp     ctrl_ok

ctrl_exit:
        push    OFFSET g_nv9x_dev_storage
        call    nv9x_vxd_system_exit
        add     esp, 4
        jmp     ctrl_ok

ctrl_destroy_pid:
        ; EDX holds dying process handle/PID token under Win98 VMM.
        ; wcc386 -3s treats EAX/ECX/EDX as caller-saved; preserve via callee-saved EBX.
        push    ebx
        mov     ebx, edx
        push    ebx
        push    OFFSET g_nv9x_dev_storage
        call    nv9x_chan_pid_cleanup
        add     esp, 8
        push    ebx
        push    OFFSET g_nv9x_dev_storage
        call    nv9x_pid_cleanup
        add     esp, 8
        mov     edx, ebx
        pop     ebx
        jmp     ctrl_ok

ctrl_ioctl:
        test    esi, esi
        jz      ctrl_ioctl_null
        ; TODO(win98-bringup): translate DIOC_VMHandle into a real Win98 process
        ; handle/PID token via VMM Get_Cur_Thread_Handle before multi-process Win32 bring-up.
        push    DWORD PTR [esi+DIOC_lpcbBytesReturned]
        push    DWORD PTR [esi+DIOC_cbOutBuffer]
        push    DWORD PTR [esi+DIOC_lpvOutBuffer]
        push    DWORD PTR [esi+DIOC_cbInBuffer]
        push    DWORD PTR [esi+DIOC_lpvInBuffer]
        push    DWORD PTR [esi+DIOC_dwIoControlCode]
        push    DWORD PTR [esi+DIOC_VMHandle]
        push    OFFSET g_nv9x_dev_storage
        call    nv9x_vxd_ioctl
        add     esp, 32
        test    eax, eax
        jz      ctrl_ok
ctrl_ioctl_fail:
        neg     eax
        stc
        ret
ctrl_ioctl_null:
        mov     eax, 87                 ; Win32 ERROR_INVALID_PARAMETER
        stc
        ret
nv9x_vxd_control_proc ENDP

; 16:32 PM API entry point invoked by NV9X.DRV (AX = fn_id, ES:DI = Client_Reg_Struc)
nv9x_vxd_pm_api_proc PROC NEAR
        xor     eax, eax
        clc
        ret
nv9x_vxd_pm_api_proc ENDP

; Freestanding Ring-0 byte memory routines (zero DOS/CRT dependencies)
memset:
_memset:
        push    edi
        mov     edi, [esp+8]        ; dst
        mov     al,  [esp+12]       ; val
        mov     ecx, [esp+16]       ; len
        mov     edx, edi
        cld
        rep     stosb
        mov     eax, edx
        pop     edi
        ret

memcpy:
_memcpy:
        push    esi
        push    edi
        mov     edi, [esp+12]       ; dst
        mov     esi, [esp+16]       ; src
        mov     ecx, [esp+20]       ; len
        mov     eax, edi
        cld
        rep     movsb
        pop     edi
        pop     esi
        ret

strcmp:
_strcmp:
        push    esi
        push    edi
        mov     esi, [esp+12]
        mov     edi, [esp+16]
strcmp_loop:
        mov     al, [esi]
        mov     dl, [edi]
        cmp     al, dl
        jne     strcmp_diff
        test    al, al
        jz      strcmp_eq
        inc     esi
        inc     edi
        jmp     strcmp_loop
strcmp_diff:
        movzx   eax, al
        movzx   edx, dl
        sub     eax, edx
        pop     edi
        pop     esi
        ret
strcmp_eq:
        xor     eax, eax
        pop     edi
        pop     esi
        ret

_TEXT   ENDS

        END nv9x_vxd_entry_start
