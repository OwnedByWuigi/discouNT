// kernel/arch/x86/isr.c
#include <stdint.h>
#include "core/bugcheck.h"
#include "core/ke.h"
#include "serial.h"
#include "../../../compat/dos/vdm/vdm.h"

int exception_handler_c(uint32_t vector, uint32_t error_code, uint32_t eip,
                        uint32_t cs, uint32_t eflags,
                        const uint32_t *raw_frame)
{
    uint32_t i;
    SerialPutString("[EXCEPTION] vector=");
    SerialPrintDec(vector);
    SerialPutString(" error=");
    SerialPrintHex(error_code);
    SerialPutString(" cs:eip=");
    SerialPrintHex(cs);
    SerialPutString(":");
    SerialPrintHex(eip);
    SerialPutString(" eflags=");
    SerialPrintHex(eflags);
    SerialPutString("\r\n");
    if (vector == 6) {
        THREAD *thread = KeGetCurrentThread();
        if (thread) {
            SerialPutString("[EXCEPTION] thread=");
            SerialPrintHex((uint32_t)(uintptr_t)thread);
            SerialPutString(" entry=");
            SerialPrintHex((uint32_t)thread->entry_point);
            SerialPutString(" stack=");
            SerialPrintHex((uint32_t)(uintptr_t)thread->stack);
            SerialPutString(" size=");
            SerialPrintHex(thread->stack_size);
            SerialPutString(" context=");
            SerialPrintHex((uint32_t)thread->context_esp);
            SerialPutString(" frame=");
            SerialPrintHex((uint32_t)(uintptr_t)raw_frame);
            SerialPutString("\r\n");
        }
    }
    if (raw_frame) {
        SerialPutString("[EXCEPTION] raw frame:");
        for (i = 0; i < 12; i++) {
            SerialPutString(" ");
            SerialPrintHex(raw_frame[i]);
        }
        SerialPutString("\r\n");
    }
    if (vector == 6 && vdm_is_in_vm86()) {
        vdm_host_exception_handler(vector, error_code, eip, cs, eflags);
        return 1;
    }
    KeBugCheckEx(0x0000007Eu, vector, error_code, eip, cs);
    return 0;
}

int exception_handler_gp(uint32_t *frame)
{
#if defined(__i386__)
    if (frame[11] & (1U << 17))
        return vdm_gp_handler(frame);
#else
    (void)frame;
#endif

    return exception_handler_c(13, frame[8], frame[9], frame[10], frame[11], 0);
}
