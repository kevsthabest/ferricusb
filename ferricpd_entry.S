/* ferricpd_entry.S - Win98 SE IOS Port Driver (FERRICUS.PDR) DDB & VxD thunks.
 * Linked at offset 0 of Object 1 via ferricpd.ld. */
.intel_syntax noprefix

.section .ddb,"awx"
.globl _FERRICPD_DDB
_FERRICPD_DDB:
    .long 0                     /* +0x00 DDB_Next */
    .word 0x0400                /* +0x04 DDB_SDK_Version (Win95/98) */
    .word 0                     /* +0x06 DDB_Req_Device_Number (undefined) */
    .byte 0, 4                  /* +0x08 DDB_Dev_Major_Version, Minor */
    .word 0                     /* +0x0A DDB_Flags */
    .ascii "FERRICPD"           /* +0x0C DDB_Name (8 bytes) */
    .long 0x80000000            /* +0x14 DDB_Init_Order (undefined) */
    .long _ferr_control         /* +0x18 DDB_Control_Proc */
    .long 0, 0                  /* +0x1C DDB_V86_API_Proc, DDB_PM_API_Proc */
    .long 0, 0                  /* +0x24 DDB_V86_API_CSIP, DDB_PM_API_CSIP */
    .long _g_bundle             /* +0x2C DDB_Reference_Data -> DRP (+ Bridge) */
    .long 0, 0                  /* +0x30 DDB_Service_Table_Ptr, Size */
    .long 0                     /* +0x38 DDB_Win32_Service_Table */
    .long 0x50726576            /* +0x3C 'Prev' */
    .long 80                    /* +0x40 DDB_Size */
    .long 0x52737631, 0x52737632, 0x52737633 /* +0x44 'Rsv1' 'Rsv2' 'Rsv3' */

.text
.globl _ferr_control
_ferr_control:
    pushad
    cld
    push edx
    push ebx
    push eax
    call _pdr_control
    add esp, 12
    bt eax, 0                   /* bit 0 -> CF (1 = fail, 0 = ok) */
    popad
    ret

.globl _thk_aer
_thk_aer:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    cld
    push dword ptr [ebp+8]
    call _pdr_aer
    add esp, 4
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

.globl _thk_request
_thk_request:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    cld
    push dword ptr [ebp+8]
    call _pdr_request
    add esp, 4
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

.globl _ios_register
_ios_register:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword ptr [ebp+8]
    int 0x20
    .long 0x00100007            /* SVC_IOS_Register */
    add esp, 4
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

.globl _pdr_call1
_pdr_call1:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword ptr [ebp+12]
    call dword ptr [ebp+8]
    add esp, 4
    cld
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

.globl _pdr_zero_bss
_pdr_zero_bss:
    push edi
    push ecx
    push eax
    mov edi, offset __bss_begin
    mov ecx, offset __bss_end
    sub ecx, edi
    xor eax, eax
    cld
    rep stosb
    pop eax
    pop ecx
    pop edi
    ret
