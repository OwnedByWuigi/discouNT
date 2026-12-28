// kernel/arch/x86/idt.c
#include <stdint.h>
#include "arch/x86/idt.h"
#include "core/util.h"
#include "io/port.h"

struct IDTEntry {
    uint16_t offset_lo;
    uint16_t selector;
    uint8_t zero;
    uint8_t type_attr;
    uint16_t offset_hi;
} __attribute__((packed));

struct IDTPtr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

#if defined(__i386__)
#define TSS_IO_BITMAP_OFFSET 104u
#define TSS_IO_BITMAP_SIZE 8192u

struct GDTPtr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

static uint64_t gdt[4];
static uint8_t tss[TSS_IO_BITMAP_OFFSET + TSS_IO_BITMAP_SIZE]
    __attribute__((aligned(16)));
#endif

extern void isr_stub_0();
extern void isr_stub_1();
extern void isr_stub_2();
extern void isr_stub_3();
extern void isr_stub_4();
extern void isr_stub_5();
extern void isr_stub_6();
extern void isr_stub_7();
extern void isr_stub_8();
extern void isr_stub_9();
extern void isr_stub_10();
extern void isr_stub_11();
extern void isr_stub_12();
extern void isr_stub_13();
extern void isr_stub_14();

static struct IDTEntry idt[256];

static void idt_set_gate(int num, uint32_t base, uint16_t sel, uint8_t flags) {
    idt[num].offset_lo = base & 0xFFFF;
    idt[num].selector = sel;
    idt[num].zero = 0;
    idt[num].type_attr = flags;
    idt[num].offset_hi = (base >> 16) & 0xFFFF;
}

void IdtSetKernelStack(uint32_t stack)
{
#if defined(__i386__)
    *(uint32_t *)(tss + 4) = stack;
#else
    (void)stack;
#endif
}

void IdtInitialize(void) {
    for (int i = 0; i < 256; i++) idt_set_gate(i, 0, 0x08, 0);
    idt_set_gate(0, (uint32_t)isr_stub_0, 0x08, 0x8E);
    idt_set_gate(1, (uint32_t)isr_stub_1, 0x08, 0x8E);
    idt_set_gate(2, (uint32_t)isr_stub_2, 0x08, 0x8E);
    idt_set_gate(3, (uint32_t)isr_stub_3, 0x08, 0x8E);
    idt_set_gate(4, (uint32_t)isr_stub_4, 0x08, 0x8E);
    idt_set_gate(5, (uint32_t)isr_stub_5, 0x08, 0x8E);
    idt_set_gate(6, (uint32_t)isr_stub_6, 0x08, 0x8E);
    idt_set_gate(7, (uint32_t)isr_stub_7, 0x08, 0x8E);
    idt_set_gate(8, (uint32_t)isr_stub_8, 0x08, 0x8E);
    idt_set_gate(9, (uint32_t)isr_stub_9, 0x08, 0x8E);
    idt_set_gate(10, (uint32_t)isr_stub_10, 0x08, 0x8E);
    idt_set_gate(11, (uint32_t)isr_stub_11, 0x08, 0x8E);
    idt_set_gate(12, (uint32_t)isr_stub_12, 0x08, 0x8E);
    idt_set_gate(13, (uint32_t)isr_stub_13, 0x08, 0x8E);
    idt_set_gate(14, (uint32_t)isr_stub_14, 0x08, 0x8E);

#if defined(__i386__)
    {
        struct GDTPtr gdt_ptr;
        uint32_t tss_base = (uint32_t)tss;
        uint64_t tss_desc = (uint64_t)(sizeof(tss) - 1) |
                            ((uint64_t)(tss_base & 0xFFFFFF) << 16) |
                            (0x89ULL << 40) |
                            ((uint64_t)(tss_base >> 24) << 56);

        gdt[0] = 0;
        gdt[1] = 0x00CF9A000000FFFFULL;
        gdt[2] = 0x00CF92000000FFFFULL;
        gdt[3] = tss_desc;
        memset(tss + TSS_IO_BITMAP_OFFSET, 0xFF, TSS_IO_BITMAP_SIZE);
        *(uint16_t *)(tss + 8) = 0x10;
        *(uint16_t *)(tss + 102) = TSS_IO_BITMAP_OFFSET;
        gdt_ptr.limit = sizeof(gdt) - 1;
        gdt_ptr.base = (uint32_t)gdt;
        __asm__ volatile (
            "lgdt %0\n\t"
            "ljmp $0x08, $1f\n\t"
            "1:\n\t"
            "movw $0x10, %%ax\n\t"
            "movw %%ax, %%ds\n\t"
            "movw %%ax, %%es\n\t"
            "movw %%ax, %%ss\n\t"
            "movw $0x18, %%ax\n\t"
            "ltr %%ax\n\t"
            : : "m"(gdt_ptr) : "eax", "memory"
        );
    }
#endif

    struct IDTPtr ptr = { sizeof(idt)-1, (uint32_t)&idt };
    __asm__ volatile("lidt %0" : : "m"(ptr));
}
