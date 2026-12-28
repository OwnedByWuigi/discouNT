section .multiboot
align 4
    dd 0x1BADB002              ; Magic
    dd 0x00000007              ; Flags: 1(align) + 2(meminfo) + 4(video)
    dd -(0x1BADB002 + 0x00000007) ; Checksum
    
    dd 0    ; header_addr
    dd 0    ; load_addr  
    dd 0    ; load_end_addr
    dd 0    ; bss_end_addr
    dd 0    ; entry_addr
    
    dd 1    ; mode_type: 1 = graphics mode
    dd 1024 ; requested width
    dd 768  ; requested height
    dd 32   ; requested depth

section .text
global start
extern kmain

start:
    mov esp, kernel_boot_stack_top
    push ebx
    push eax
    call kmain
    
    cli
.hang:
    hlt
    jmp .hang

section .bss
align 16
kernel_boot_stack: resb 65536
kernel_boot_stack_top:
