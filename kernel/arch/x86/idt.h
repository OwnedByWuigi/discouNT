// kernel/arch/x86/idt.h
#ifndef IDT_H
#define IDT_H
#include <stdint.h>

void IdtInitialize(void);
void IdtSetKernelStack(uint32_t stack);
#endif
