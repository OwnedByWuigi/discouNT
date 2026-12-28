#ifndef _ARCH_X86_COMPAT_DOS_VDM_VDM_H
#define _ARCH_X86_COMPAT_DOS_VDM_VDM_H

#include <stdint.h>

/*
 * VDM: FreeDOS virtual machine for discouNT (x86)
 *
 * Boots the FreeDOS kernel (compat/dos/kernel) inside a VM86 "virtual DOS
 * machine". A whole 1.44 MB floppy image (boot sector + KERNEL.SYS with
 * FreeCOM appended) is read from discouNT.img by the kernel and executed
 * from conventional memory as if it had been booted from real media.
 *
 * The DOS kernel is entered in real mode with interrupts disabled and with
 * the IVT relocated to 0x7000 and the BIOS data area (EBDA) relocated to
 * 0xE000, leaving all of low memory to itself. Because discouNT does not
 * deliver hardware interrupts to the DOS side (the monitor traps only
 * software INT instructions from VM86), the DOS-side tick counter and the
 * keyboard buffer are emulated: the monitor writes a timer tick to
 * 0x400:0x06C and key presses to 0x400:0x1A->0x400:0x3A every millisecond.
 * A HLT trap in the IDT (IOPL=3 VM86 -> #GP) parks the V86 thread; when a
 * real interrupt arrives the monitor resumes it with the right flags.
 *
 * Public entry points:
 *   vdm_init()     probe, read the image and install the #GP trap
 *                  (called from kernel_init during boot).
 *   vdm_start()    boot FreeDOS in the VDM (never returns).
 */

#define VDM_SUCCESS              0x00000000u
#define VDM_ERROR_NOT_FOUND      0x00000001u  /* vdm.img not on media    */
#define VDM_ERROR_MEDIA          0x00000002u  /* image unreadable        */
#define VDM_ERROR_MEMORY         0x00000003u  /* low memory alloc failed */
#define VDM_ERROR_SIGNATURE      0x00000004u  /* bad boot signature      */

/* Low-memory addresses reserved by the VDM when it boots. */
#define VDM_IVT_SEGMENT          0x0700       /* relocated interrupt table */
#define VDM_EBDA_SEGMENT         0x0E00       /* relocated BIOS data area  */
#define VDM_CONVS                600          /* conventional memory KB     */
#define VDM_KERNEL_SEGMENT       0x0060       /* FreeDOS load segment      */
#define VDM_FREECON_OFFSET       (128 * 1024) /* freecon.com after kernel  */
#define VDM_BOOT_DRIVE           0x00         /* floppy A:                  */

/* Interrupts the monitor intercepts and services itself. */
#define VDM_IRQ0                 0x08         /* timer tick                */
#define VDM_IRQ1                 0x09         /* keyboard                  */

uint32_t vdm_init(void);
void vdm_start(void);

#endif /* _ARCH_X86_COMPAT_DOS_VDM_VDM_H */
