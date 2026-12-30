/* ferricfs_entry.S - Win98 SE static IFSMGR FSD (FERRICFS.VXD) DDB, control
 * dispatch, and cdecl thunks for VMM, IFSMGR, and IOS services.
 * Linked at offset 0 of Object 1 via ferricfs.ld. */
.intel_syntax noprefix

/* VMM service ordinals */
.equ SVC_Get_VMM_Version,       0x00010000
.equ SVC_Get_Cur_VM_Handle,     0x00010001
.equ SVC_Map_Flat,              0x0001001C
.equ SVC_Create_Semaphore,      0x00010025
.equ SVC_Wait_Semaphore,        0x00010027
.equ SVC_Signal_Semaphore,      0x00010028
.equ SVC_HeapAllocate,          0x0001004F
.equ SVC_HeapFree,              0x00010051
.equ SVC_LinPageLock,           0x00010063
.equ SVC_LinPageUnLock,         0x00010064
.equ SVC_BlockOnID,             0x000100FA
.equ SVC_Get_Cur_Thread,        0x00010108
.equ SVC_SignalID,              0x00010127

/* IFSMGR service ordinals */
.equ SVC_IFS_Get_Version,       0x00400000
.equ SVC_IFS_RegisterMount,     0x00400001
.equ SVC_IFS_Get_DOSTime,       0x00400007
.equ SVC_IFS_MetaMatch,         0x0040003D

/* IOS service ordinals */
.equ SVC_IOS_SendCommand,       0x00100004
.equ SVC_IOS_Register,          0x00100007

.section .ddb,"awx"
.globl _FERRICFS_DDB
_FERRICFS_DDB:
    .long 0                     /* +0x00 DDB_Next */
    .word 0x0400                /* +0x04 DDB_SDK_Version (Win95/98) */
    .word 0                     /* +0x06 DDB_Req_Device_Number (undefined) */
    .byte 0, 3                  /* +0x08 DDB_Dev_Major_Version, Minor */
    .word 0                     /* +0x0A DDB_Flags */
    .ascii "FERRICFS"           /* +0x0C DDB_Name (8 bytes) */
    .long 0xA0010100            /* +0x14 DDB_Init_Order (FSD_Init_Order, after IFSMGR) */
    .long _ferricfs_control     /* +0x18 DDB_Control_Proc */
    .long 0, 0                  /* +0x1C DDB_V86_API_Proc, DDB_PM_API_Proc */
    .long 0, 0                  /* +0x24 DDB_V86_API_CSIP, DDB_PM_API_CSIP */
    .long _g_fsdiag             /* +0x2C DDB_Reference_Data -> FerricFsDiag */
    .long 0, 0                  /* +0x30 DDB_Service_Table_Ptr, Size */
    .long 0                     /* +0x38 DDB_Win32_Service_Table */
    .long 0x50726576            /* +0x3C 'Prev' */
    .long 80                    /* +0x40 DDB_Size */
    .long 0x52737631, 0x52737632, 0x52737633 /* +0x44 'Rsv1' 'Rsv2' 'Rsv3' */

.text
.globl _ferricfs_control
_ferricfs_control:
    cmp eax, 0                  /* Sys_Critical_Init: zero BSS */
    jne 1f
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
    clc
    ret
1:
    cmp eax, 1                  /* Device_Init */
    jne 2f
    pushad
    cld
    call _ferricfs_vxd_init
    popad
    clc
    ret
2:
    cmp eax, 0x23               /* W32_DEVICEIOCONTROL (ESI -> DIOCParams) */
    jne 3f
    push ebx
    push ecx
    push edx
    push esi
    push edi
    push ebp
    cld
    push esi
    call _ferricfs_w32_ioctl
    add esp, 4
    pop ebp
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    clc
    ret
3:
    clc
    ret

/* u32 vx_get_ddb(const char name[8]): returns DDB ptr (0 if not loaded) */
.globl _vx_get_ddb
_vx_get_ddb:
    push ebx
    push ecx
    push edi
    xor eax, eax
    mov edi, [esp+16]
    int 0x20
    .long 0x00010146            /* SVC_Get_DDB */
    mov eax, ecx
    pop edi
    pop ecx
    pop ebx
    ret

.macro CSVC0 name, svc
.globl \name
\name:
    push ebx
    push esi
    push edi
    int 0x20
    .long \svc
    pop edi
    pop esi
    pop ebx
    ret
.endm

.macro CSVC1 name, svc
.globl \name
\name:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword ptr [ebp+8]
    int 0x20
    .long \svc
    add esp, 4
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret
.endm

.macro CSVC2 name, svc
.globl \name
\name:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword ptr [ebp+12]
    push dword ptr [ebp+8]
    int 0x20
    .long \svc
    add esp, 8
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret
.endm

.macro CSVC3 name, svc
.globl \name
\name:
    push ebp
    mov ebp, esp
    push ebx
    push esi
    push edi
    push dword ptr [ebp+16]
    push dword ptr [ebp+12]
    push dword ptr [ebp+8]
    int 0x20
    .long \svc
    add esp, 12
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret
.endm

CSVC0 _vx_dostime,        SVC_IFS_Get_DOSTime
CSVC1 _vx_signal,         SVC_SignalID
CSVC1 _vx_ios_register,   SVC_IOS_Register
CSVC2 _vx_heap_alloc,     SVC_HeapAllocate
CSVC2 _vx_heap_free,      SVC_HeapFree
CSVC2 _vx_block,          SVC_BlockOnID
CSVC3 _vx_register_mount, SVC_IFS_RegisterMount
CSVC3 _vx_metamatch,      SVC_IFS_MetaMatch
CSVC3 _vx_pagelock,       SVC_LinPageLock
CSVC3 _vx_pageunlock,     SVC_LinPageUnLock

.globl _vx_ifs_version
_vx_ifs_version:
    push ebx
    push ecx
    push edx
    push esi
    push edi
    int 0x20
    .long SVC_IFS_Get_Version
    jnc 1f
    xor eax, eax
1:
    pop edi
    pop esi
    pop edx
    pop ecx
    pop ebx
    ret

.globl _vx_sem_create
_vx_sem_create:
    push ebx
    push esi
    push edi
    mov ecx, 1
    int 0x20
    .long SVC_Create_Semaphore
    jnc 1f
    xor eax, eax
1:
    pop edi
    pop esi
    pop ebx
    ret

.globl _vx_sem_wait
_vx_sem_wait:
    push ebx
    push esi
    push edi
    mov eax, [esp+16]
    mov ecx, 1                  /* BLOCK_SVC_INTS */
    int 0x20
    .long SVC_Wait_Semaphore
    pop edi
    pop esi
    pop ebx
    ret

.globl _vx_sem_signal
_vx_sem_signal:
    push ebx
    push esi
    push edi
    mov eax, [esp+16]
    int 0x20
    .long SVC_Signal_Semaphore
    pop edi
    pop esi
    pop ebx
    ret

.globl _vx_thread
_vx_thread:
    push edi
    int 0x20
    .long SVC_Get_Cur_Thread
    mov eax, edi
    pop edi
    ret

.globl _vx_map_flat
_vx_map_flat:
    push ebp
    push ebx
    push esi
    push edi
    mov ebp, [esp+20]           /* client_regs */
    mov eax, [esp+24]           /* seg:ofs register offsets */
    push eax
    int 0x20
    .long SVC_Get_Cur_VM_Handle
    pop eax
    int 0x20
    .long SVC_Map_Flat
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

.globl _vx_ios_send
_vx_ios_send:
    push ebp
    push ebx
    push esi
    push edi
    mov esi, [esp+20]           /* ior */
    mov edi, [esp+24]           /* dcb */
    int 0x20
    .long SVC_IOS_SendCommand
    cld
    pop edi
    pop esi
    pop ebx
    pop ebp
    ret

.globl _vx_call1
_vx_call1:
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

/* IOR completion callback (ESI = IOR): clear pending flag at IOR+0x58 and wake waiter */
.globl _vx_iorcb
_vx_iorcb:
    push eax
    push ecx
    push edx
    mov dword ptr [esi+0x58], 0
    push esi
    int 0x20
    .long SVC_SignalID
    add esp, 4
    pop edx
    pop ecx
    pop eax
    ret

.globl _vx_cli
_vx_cli:
    cli
    ret

.globl _vx_sti
_vx_sti:
    sti
    ret
