section .text

global exception_handler
global isr_stub_0, isr_stub_1, isr_stub_2, isr_stub_3
global isr_stub_4, isr_stub_5, isr_stub_6, isr_stub_7
global isr_stub_8, isr_stub_9, isr_stub_10, isr_stub_11
global isr_stub_12, isr_stub_13, isr_stub_14

extern exception_handler_c
extern exception_handler_gp
extern vdm_exception_handler
extern vdm_resume_esp
global vdm_enter_vm86
global vdm_vm86_resume

; Common exception handler
exception_handler:
    test dword [esp+16], 0x20000
    jnz .vm86_exception
    cmp dword [esp], 8
    jne .kernel_exception
    test dword [esp+12], 0x20000
    jnz .vm86_double_fault
.kernel_exception:
    pusha
    lea esi, [esp+32]
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    push esi             ; Raw exception frame for diagnostics
    push dword [esi+16]  ; EFLAGS
    push dword [esi+12]  ; CS
    push dword [esi+8]   ; EIP
    push dword [esi+4]   ; Error code
    push dword [esi]     ; Exception number
    call exception_handler_c
    add esp, 24
    test eax, eax
    jnz .vdm_exit
    popa
    add esp, 8
    iret

.vdm_exit:
    mov ax, 0x10
    mov ss, ax
    mov esp, [vdm_resume_esp]
    jmp vdm_vm86_resume

.vm86_exception:
    mov esi, esp
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    push dword [esi+12]  ; CS
    push dword [esi+8]   ; EIP
    push dword [esi+4]   ; Error code
    push dword [esi]     ; Exception number
    call vdm_exception_handler
    add esp, 16
    mov esp, [vdm_resume_esp]
    jmp vdm_vm86_resume

.vm86_double_fault:
    mov esi, esp
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    push dword 0
    push dword [esi+8]
    push dword [esi+4]
    push dword [esi]
    call vdm_exception_handler
    add esp, 16
    mov esp, [vdm_resume_esp]
    jmp vdm_vm86_resume

; Stubs for exceptions with error code
%macro STUB_ERR 1
isr_stub_%1:
    push dword %1
    jmp exception_handler
%endmacro

; Stubs for exceptions without error code
%macro STUB_NOERR 1
isr_stub_%1:
    push dword 0         ; Dummy error code
    push dword %1
    jmp exception_handler
%endmacro

STUB_NOERR 0
STUB_NOERR 1
STUB_NOERR 2
STUB_NOERR 3
STUB_NOERR 4
STUB_NOERR 5
STUB_NOERR 6
STUB_NOERR 7
STUB_ERR   8
STUB_NOERR 9
STUB_ERR   10
STUB_ERR   11
STUB_ERR   12
STUB_ERR   14

; #GP can arrive from VM86 with an extended CPU frame containing the guest
; segment registers. The C handler either resumes that frame or exits the VDM.
isr_stub_13:
    pushad
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov fs, ax
    mov gs, ax
    push esp
    call exception_handler_gp
    add esp, 4
    test eax, eax
    jnz .vdm_exit
    popad
    add esp, 4
    iretd
.vdm_exit:
    mov ax, 0x10
    mov ss, ax
    mov esp, [vdm_resume_esp]
    jmp vdm_vm86_resume

; Enter a VM86 frame supplied by C. The saved kernel stack is restored when
; the VDM trap handler requests process termination.
vdm_enter_vm86:
    pushfd
    push ebp
    push ebx
    push esi
    push edi
    mov [vdm_resume_esp], esp
    mov esi, [esp + 24]
    push dword [esi + 32]
    push dword [esi + 28]
    push dword [esi + 24]
    push dword [esi + 20]
    push dword [esi + 16]
    push dword [esi + 12]
    push dword [esi + 8]
    push dword [esi + 4]
    push dword [esi]
    mov eax, [esi + 36]
    mov ebx, [esi + 40]
    mov ecx, [esi + 44]
    mov edx, [esi + 48]
    mov edi, [esi + 56]
    mov ebp, [esi + 60]
    mov esi, [esi + 52]
    iretd

vdm_vm86_resume:
    pop edi
    pop esi
    pop ebx
    pop ebp
    popfd
    ret
