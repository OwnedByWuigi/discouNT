// kernel/arch/x86/isr.c
#include <stdint.h>
#include "serial.h"
#include "core/bugcheck.h"
#include "arch/x86/idt.h"
#include "vdm.h"

/* Called by isr_stubs.asm for #GP exceptions */
void exception_handler_c(uint32_t vector, uint32_t error_code, uint32_t eip) {
    /* VDM: #GP from VM86 mode is our INT trap - handled in vdm.c */
    KeBugCheckEx(0x0000007Eu, vector, error_code, eip, 0);
}

/* Install VDM #GP handler during kernel init */
void vdm_install_gp_handler(void) {
    /* TODO: modify IDT to handle #GP specially for VDM */
}
