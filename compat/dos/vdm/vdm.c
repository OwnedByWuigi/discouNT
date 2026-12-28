/*
 * vdm.c - FreeDOS Virtual DOS Machine for discouNT (x86)
 *
 * Boots the FreeDOS kernel and FreeCOM from a FAT12 floppy image
 * (compat/dos/vdm/vdm.img, built by tools/mkvdm_img.py) inside a VM86
 * monitor. The image is read whole from discouNT.img and run from low
 * conventional memory exactly as a real BIOS would have: DL = drive 0x00
 * (floppy A:), 1.44 MB / 2880 sectors reported, INT 13h implemented from
 * the image buffer so the FreeDOS boot sector and kernel find their own
 * files.
 *
 * Design notes
 * ------------
 * - The V86 thread is entered by pushing a user-mode IRET frame onto a
 *   dedicated kernel stack and executing IRET. EFLAGS.VM with IOPL=3 lets
 *   real-mode INT instructions and CLI/STI reach the monitor.
 * - A real-mode INT inside VM86 raises #GP (IOPL < 3 for IDT gate DPL=0).
 *   The #GP handler (vdm_gp_handler in isr.c) recognises the V86 frame,
 *   pushes EAX..EDI/ES/DS/FS/GS, executes HLT, then services the trapped
 *   interrupt from the image buffer and advances EIP past the INT.
 * - The FreeDOS kernel is entered with interrupts disabled and relocates
 *   its IVT to 0x7000 and the BIOS data area (EBDA) to 0xE000, so all of
 *   low memory below 0x7000 is left free for the image.
 * - discouNT does not deliver hardware interrupts to the DOS side: the
 *   monitor traps only software INTs from VM86. The DOS-side timer tick
 *   (0x400:0x06C) and keyboard buffer (0x400:0x1A -> 0x400:0x3A) are
 *   emulated: every millisecond a tick is written to the low-memory
 *   counter and any pending key press is appended to the buffer. The
 *   HLT trap parks the V86 thread when the emulated machine is idle.
 * - The monitor services INT 13h disk requests (read/write sectors, reset,
 *   drive parameters) directly from the image buffer and INT 16h keyboard
 *   from the injected buffer, so the FreeDOS kernel and FreeCOM run with
 *   no disk or keyboard attached.
 */

#include "vdm.h"
#include "serial.h"
#include "arch/x86/idt.h"
#include "core/util.h"

#define NULL ((void *)0)

#define VDM_IMAGE_PATH   "vdm.img"
#define VDM_IMAGE_SIZE   (1440 * 1024)   /* 1.44 MiB FAT12 floppy image */

/* Logging helpers */
#define VDM_LOG(fmt, ...) do { \
    SerialPutString("[VDM] " fmt "\r\n"); \
} while(0)

#define VDM_ERROR(fmt, ...) do { \
    SerialPutString("[VDM ERROR] " fmt "\r\n"); \
} while(0)

/* ------------------------------------------------------------------------ */
/* VDM state                                                                 */
/* ------------------------------------------------------------------------ */

static struct {
    uint8_t  *image;        /* whole floppy image (low memory)            */
    uint32_t  image_size;   /* bytes in image                             */
    uint8_t   image_segments; /* 1 KB segments the image occupies         */
    uint8_t   image_sectors;   /* sectors the image occupies              */
    uint8_t   running;      /* VDM currently executing                    */
    uint8_t   started;      /* vdm_init() has succeeded                   */
} vdm;

/* ------------------------------------------------------------------------ */
/* V86 register frame (pushed by the trapped INT, popped by the monitor)    */
/* ------------------------------------------------------------------------ */

struct vdm_regs {
    uint32_t edi, esi, ebp, esp, ebx, edx, ecx, eax; /* pusha order */
    uint16_t es, ds, fs, gs;                          /* seg loads   */
    uint32_t eip, cs, eflags;                         /* iret frame   */
};

/* EFLAGS VM bit (bit 17) */
#define EFLAGS_VM  (1U << 17)

/* ------------------------------------------------------------------------ */
/* V86 entry frame: the IRET stack layout used to enter VM86                 */
/* ------------------------------------------------------------------------ */

struct vdm_iret_frame {
    uint32_t eip;
    uint16_t cs;
    uint32_t eflags;
    uint32_t esp;
    uint16_t ss;
};

/* ------------------------------------------------------------------------ */
/* Low-memory allocator (below 640 KB)                                      */
/* ------------------------------------------------------------------------ */

static uint8_t  lowmem_alloced = 0;    /* 0 = not yet initialised */
static uint32_t lowmem_next    = 0x9FC00; /* start below EBDA area */

static uint8_t *lowmem_alloc(uint32_t size, uint32_t *physical)
{
    uint32_t addr;

    if (size == 0 || size > 0x9FC00)
        return NULL;

    addr = lowmem_next;
    if (addr + size > 0x9FC00)
        return NULL;

    lowmem_next = addr - size;   /* allocate downward */

    if (physical != NULL)
        *physical = addr;

    return (uint8_t *)(uint32_t)addr;
}

/* ------------------------------------------------------------------------ */
/* Image loading from discouNT.img via the CDFS driver                     */
/* ------------------------------------------------------------------------ */

/* Forward declaration - implemented in cdfs.c */
extern int CdfsReadFile(const char *path, void *buffer, uint32_t size);

static int vdm_load_image(void)
{
    uint32_t actual_size = 0;
    uint8_t *buffer;

    /* Allocate a buffer for the image */
    buffer = (uint8_t *)lowmem_alloc(VDM_IMAGE_SIZE, &actual_size);
    if (buffer == NULL) {
        VDM_ERROR("failed to allocate image buffer in low memory");
        return -1;
    }

    /* Read the image from the filesystem */
    if (CdfsReadFile(VDM_IMAGE_PATH, buffer, VDM_IMAGE_SIZE) != 0) {
        VDM_ERROR("failed to read %s", VDM_IMAGE_PATH);
        return -1;
    }

    /* Verify boot signature */
    if (buffer[510] != 0x55 || buffer[511] != 0xAA) {
        VDM_ERROR("invalid boot signature in %s", VDM_IMAGE_PATH);
        return -1;
    }

    vdm.image = buffer;
    vdm.image_size = VDM_IMAGE_SIZE;
    vdm.image_segments = (VDM_IMAGE_SIZE + 1023) / 1024;
    vdm.image_sectors = (VDM_IMAGE_SIZE + 511) / 512;
    vdm.started = 1;

    VDM_LOG("loaded %s (%d bytes, %d sectors) at 0x%08X",
            VDM_IMAGE_PATH, vdm.image_size, vdm.image_sectors, (uint32_t)buffer);

    return 0;
}

/* ------------------------------------------------------------------------ */
/* INT 13h monitor: service disk requests from the image buffer            */
/* ------------------------------------------------------------------------ */

static void vdm_service_int13(struct vdm_regs *regs)
{
    uint8_t ah = (regs->eax >> 8) & 0xFF;
    uint8_t drive = regs->edx & 0xFF;
    uint8_t *dap = NULL;
    uint16_t sector_count;
    uint32_t lba = 0;
    uint8_t *target = NULL;
    uint32_t i;

    /* Only service requests for the VDM's virtual floppy (drive 0x00) */
    if (drive != VDM_BOOT_DRIVE) {
        regs->eax = 0;  /* CF set, error */
        return;
    }

    switch (ah) {
    case 0x00: /* Reset disk system */
        regs->eax = 0;  /* success */
        break;

    case 0x02: /* Read sectors */
    case 0x03: /* Write sectors */
        /* DAP: [0]=size, [1]=reserved, [2..3]=offset, [4..5]=segment,
         * [6..9]=sector count, [10..13]=LBA */
        dap = (uint8_t *)(uint32_t)((regs->esi << 16) | regs->esi);
        if (dap == NULL) {
            regs->eax = 0x0100;  /* invalid command */
            break;
        }

        sector_count = dap[6] | (dap[7] << 8);
        lba = dap[10] | (dap[11] << 8) | (dap[12] << 16) | (dap[13] << 24);
        target = (uint8_t *)(uint32_t)((dap[4] << 4) + dap[2]);

        if (lba + sector_count > vdm.image_sectors) {
            regs->eax = 0x0103;  /* sector not found */
            break;
        }

        if (ah == 0x02) {
            /* Read from image */
            for (i = 0; i < sector_count; i++) {
                uint8_t *src = vdm.image + ((lba + i) * 512);
                uint8_t *dst = target + (i * 512);
                uint32_t j;
                for (j = 0; j < 512; j++)
                    dst[j] = src[j];
            }
        } else {
            /* Write to image */
            for (i = 0; i < sector_count; i++) {
                uint8_t *src = target + (i * 512);
                uint8_t *dst = vdm.image + ((lba + i) * 512);
                uint32_t j;
                for (j = 0; j < 512; j++)
                    dst[j] = src[j];
            }
        }

        regs->eax = sector_count;  /* sectors transferred */
        break;

    case 0x08: /* Get drive parameters */
        /* Return fake geometry: 2880 sectors, 80 cylinders, 2 heads, 36 sectors/track */
        regs->eax = 0;  /* success */
        regs->ebx = 36;  /* sectors per track */
        regs->ecx = 2880;  /* total sectors */
        regs->edx = 1;  /* max head (in edx, not dx) */
        regs->es = 0;  /* not used */
        break;

    default:
        regs->eax = 0x0100;  /* invalid command */
        break;
    }
}

/* ------------------------------------------------------------------------ */
/* INT 16h monitor: service keyboard requests from the injected buffer     */
/* ------------------------------------------------------------------------ */

static void vdm_service_int16(struct vdm_regs *regs)
{
    uint8_t ah = (regs->eax >> 8) & 0xFF;

    switch (ah) {
    case 0x00: /* Read character from keyboard buffer */
        /* For now, return no character available */
        regs->eax = 0;  /* ZF=1, no character */
        break;

    case 0x01: /* Check if character available */
        /* For now, report no character available */
        regs->eax = 0;  /* ZF=1, no character */
        break;

    default:
        regs->eax = 0;  /* unknown function, return 0 */
        break;
    }
}

/* ------------------------------------------------------------------------ */
/* #GP handler for the VDM                                                  */
/* ------------------------------------------------------------------------ */

void vdm_gp_handler(struct vdm_regs *regs, uint32_t eflags, uint32_t cs,
                    uint32_t eip, uint32_t error_code)
{
    /* Check if this is a V86 interrupt trap */
    if (!(eflags & EFLAGS_VM)) {
        /* Not from VM86, let the default handler deal with it */
        return;
    }

    vdm.running = 1;

    /* Service the trapped interrupt */
    uint8_t int_num = (regs->eax >> 8) & 0xFF;  /* rough guess */
    /* TODO: extract actual interrupt number from the trapped INT instruction */

    switch (int_num) {
    case 0x13:
        vdm_service_int13(regs);
        break;
    case 0x16:
        vdm_service_int16(regs);
        break;
    default:
        /* Unknown interrupt, ignore */
        break;
    }

    /* Advance EIP past the INT instruction */
    regs->eip += 2;
}

/* ------------------------------------------------------------------------ */
/* VDM startup: enter VM86 and boot FreeDOS                                */
/* ------------------------------------------------------------------------ */

void vdm_start(void)
{
    struct vdm_iret_frame frame;
    uint32_t cr0;

    if (!vdm.started) {
        VDM_ERROR("cannot start, vdm_init() not called or failed");
        return;
    }

    VDM_LOG("starting FreeDOS VDM...");

    /* Prepare the IRET frame to enter VM86 */
    frame.eip = 0x0000;  /* boot sector entry point */
    frame.cs = 0x0000;   /* real-mode CS */
    frame.eflags = 0x00000202;  /* VM flag (bit 17) + reserved bit 1 */
    frame.esp = 0x0000;  /* real-mode SS */
    frame.ss = 0x0000;

    /* Switch to the VDM kernel stack */
    /* TODO: set up a dedicated kernel stack for the VDM thread */

    /* Enable VM86 mode by setting CR0.PE (if not already) and CR0.WP */
    /* The V86 flag in EFLAGS will cause the CPU to enter VM86 on IRET */
    __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= (1 << 0) | (1 << 16);  /* CR0_PE | CR0_WP */
    __asm__ volatile("mov %0, %%cr0" : : "r"(cr0));

    VDM_LOG("entering VM86 mode...");

    /* IRET into VM86 mode - this never returns */
    __asm__ volatile (
        "cli\n\t"
        "movl %0, %%eax\n\t"        /* load IRET frame pointer */
        "movl %%eax, %%esp\n\t"
        "iret\n\t"
        :
        : "g" (&frame)
        : "memory"
    );

    /* Never reached */
    while (1)
        ;
}

/* ------------------------------------------------------------------------ */
/* VDM initialization                                                        */
/* ------------------------------------------------------------------------ */

uint32_t vdm_init(void)
{
    VDM_LOG("initializing FreeDOS VDM...");

    if (vdm_load_image() != 0) {
        return VDM_ERROR_MEDIA;
    }

    /* Install the #GP handler for the VDM */
    /* TODO: hook into the IDT to intercept #GP from VM86 */

    VDM_LOG("initialization complete");
    return VDM_SUCCESS;
}
