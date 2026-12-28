#include "vdm.h"

#if defined(__i386__)

#include "arch/x86/idt.h"
#include "core/ke.h"
#include "core/util.h"
#include "mm/mm.h"
#include "serial.h"

#define VDM_GATE_SEGMENT 0x0050u
#define VDM_GATE_PHYSICAL ((uint32_t)VDM_GATE_SEGMENT << 4)
#define VDM_GATE_SIZE 0x100u
#define VDM_HANDLE_COUNT 16
#define VDM_KEY_COUNT 32
#define VDM_DOS_VERSION 0x0005u
#define VDM_DISK_SECTORS 2880u
#define VDM_DISK_FAT_SECTORS 9u
#define VDM_DISK_ROOT_SECTORS 14u
#define VDM_DISK_ROOT_ENTRIES 224u
#define VDM_DISK_DATA_START 33u
#define VDM_DISK_CLUSTER_COUNT (VDM_DISK_SECTORS - VDM_DISK_DATA_START)
#define VDM_DISK_FILE_COUNT 8
#define VDM_VECTOR_COUNT 7
#define VDM_YIELD_INTERVAL 64u

#define EFLAGS_CF (1u << 0)
#define EFLAGS_ZF (1u << 6)
#define EFLAGS_TF (1u << 8)
#define EFLAGS_IF (1u << 9)
#define EFLAGS_VM (1u << 17)

typedef struct {
    uint32_t eip, cs, eflags, esp, ss, es, ds, fs, gs;
    uint32_t eax, ebx, ecx, edx, esi, edi, ebp;
} VDM_START_CONTEXT;

typedef struct {
    uint32_t edi, esi, ebp, saved_esp, ebx, edx, ecx, eax;
    uint32_t error, eip, cs, eflags, esp, ss, es, ds, fs, gs;
} VDM_EXCEPTION_FRAME;

typedef struct {
    uint8_t *data;
    uint32_t size;
    uint32_t position;
} VDM_FILE;

typedef struct {
    char ascii;
    uint8_t scancode;
} VDM_KEY;

typedef struct {
    char name[11];
    uint8_t *data;
    uint32_t size;
    uint16_t first_cluster;
    uint16_t cluster_count;
    uint8_t owned;
} VDM_DISK_FILE;

static struct {
    volatile int active;
    volatile int in_vm86;
    volatile int stop_requested;
    volatile int done;
    uint32_t guest_base;
    uint32_t guest_size;
    uint32_t exit_code;
    uint32_t error;
    uint32_t saved_vectors[VDM_VECTOR_COUNT];
    VDM_DISK_FILE disk_files[VDM_DISK_FILE_COUNT];
    uint16_t fat[VDM_DISK_CLUSTER_COUNT + 2];
    uint32_t disk_file_count;
    char screen[VDM_SCREEN_ROWS][VDM_SCREEN_COLUMNS];
    uint32_t cursor_x;
    uint32_t cursor_y;
    uint32_t screen_generation;
    VDM_KEY keys[VDM_KEY_COUNT];
    volatile uint32_t key_read;
    volatile uint32_t key_write;
    VDM_FILE files[VDM_HANDLE_COUNT];
} vdm;

uint32_t vdm_resume_esp;

extern void vdm_enter_vm86(const VDM_START_CONTEXT *context);
extern int CdfsReadFile(const char *path, uint8_t **out_buffer,
                        uint32_t *out_size);

static uint8_t vdm_initialized;
static uint8_t vdm_autoexec_data[256];
static uint8_t vdm_exception_stack[16384] __attribute__((aligned(16)));
static uint8_t vdm_io_ports[0x10000];
static uint32_t vdm_gp_trap_count;
static uint8_t vdm_virtual_if;

static int vdm_guest_range(uint32_t address, uint32_t size)
{
    if (address < vdm.guest_base || size > vdm.guest_size)
        return 0;
    return address - vdm.guest_base <= vdm.guest_size - size;
}

static uint32_t vdm_guest_address(uint32_t segment, uint32_t offset)
{
    return (segment << 4) + (offset & 0xFFFFu);
}

static void vdm_fat_set(uint32_t cluster, uint16_t value)
{
    vdm.fat[cluster] = value;
}

static void vdm_fat_refresh_bytes(uint8_t *fat_bytes)
{
    uint32_t cluster;
    memset(fat_bytes, 0, VDM_DISK_FAT_SECTORS * 512u);
    fat_bytes[0] = 0xF0;
    fat_bytes[1] = 0xFF;
    fat_bytes[2] = 0xFF;
    for (cluster = 2; cluster < VDM_DISK_CLUSTER_COUNT + 2; cluster++) {
        uint32_t offset = cluster + cluster / 2;
        uint16_t value = vdm.fat[cluster] & 0x0FFF;
        if (cluster & 1) {
            fat_bytes[offset] = (fat_bytes[offset] & 0x0F) |
                                (uint8_t)(value << 4);
            fat_bytes[offset + 1] = (uint8_t)(value >> 4);
        } else {
            fat_bytes[offset] = (uint8_t)value;
            fat_bytes[offset + 1] = (fat_bytes[offset + 1] & 0xF0) |
                                    (uint8_t)(value >> 8);
        }
    }
}

static int vdm_disk_add_file(const char *name, uint8_t *data, uint32_t size,
                             int owned)
{
    VDM_DISK_FILE *file;
    uint32_t clusters, first, i;

    if (vdm.disk_file_count >= VDM_DISK_FILE_COUNT ||
        strlen(name) != 11 || !data)
        return 0;
    clusters = (size + 511u) / 512u;
    first = 2;
    for (i = 0; i < vdm.disk_file_count; i++) {
        VDM_DISK_FILE *existing = &vdm.disk_files[i];
        uint32_t end = existing->first_cluster + existing->cluster_count;
        if (end > first) first = end;
    }
    if (first + clusters > VDM_DISK_CLUSTER_COUNT + 2)
        return 0;

    file = &vdm.disk_files[vdm.disk_file_count++];
    memset(file, 0, sizeof(*file));
    memcpy(file->name, name, 11);
    file->data = data;
    file->size = size;
    file->first_cluster = clusters ? (uint16_t)first : 0;
    file->cluster_count = (uint16_t)clusters;
    file->owned = owned ? 1 : 0;
    for (i = 0; i < clusters; i++) {
        uint32_t cluster = first + i;
        vdm_fat_set(cluster, i + 1 < clusters ?
                    (uint16_t)(cluster + 1) : 0x0FFF);
    }
    return 1;
}

static void vdm_disk_boot_sector(uint8_t *sector)
{
    memset(sector, 0, 512);
    sector[0] = 0xEB;
    sector[1] = 0x3C;
    sector[2] = 0x90;
    memcpy(sector + 3, "DISCOUNT", 8);
    *(uint16_t *)(sector + 11) = 512;
    sector[13] = 1;
    *(uint16_t *)(sector + 14) = 1;
    sector[16] = 2;
    *(uint16_t *)(sector + 17) = VDM_DISK_ROOT_ENTRIES;
    *(uint16_t *)(sector + 19) = VDM_DISK_SECTORS;
    sector[21] = 0xF0;
    *(uint16_t *)(sector + 22) = VDM_DISK_FAT_SECTORS;
    *(uint16_t *)(sector + 24) = 18;
    *(uint16_t *)(sector + 26) = 2;
    sector[36] = 0;
    sector[38] = 0x29;
    *(uint32_t *)(sector + 39) = 0x44495343;
    memcpy(sector + 43, "DISCOUNT   ", 11);
    memcpy(sector + 54, "FAT12   ", 8);
    sector[510] = 0x55;
    sector[511] = 0xAA;
}

static void vdm_disk_directory_entry(uint8_t *entry,
                                     const VDM_DISK_FILE *file)
{
    memset(entry, 0, 32);
    memcpy(entry, file->name, 11);
    entry[11] = 0x20;
    *(uint16_t *)(entry + 26) = file->first_cluster;
    *(uint32_t *)(entry + 28) = file->size;
}

static int vdm_disk_read_sector(uint32_t lba, uint8_t *sector)
{
    static uint8_t fat_bytes[VDM_DISK_FAT_SECTORS * 512];
    uint32_t i;

    if (lba >= VDM_DISK_SECTORS) return 0;
    memset(sector, 0, 512);
    if (lba == 0) {
        vdm_disk_boot_sector(sector);
    } else if (lba < 1 + VDM_DISK_FAT_SECTORS ||
               (lba >= 1 + VDM_DISK_FAT_SECTORS &&
                lba < 1 + 2 * VDM_DISK_FAT_SECTORS)) {
        vdm_fat_refresh_bytes(fat_bytes);
        i = lba < 1 + VDM_DISK_FAT_SECTORS ? lba - 1 :
            lba - 1 - VDM_DISK_FAT_SECTORS;
        memcpy(sector, fat_bytes + i * 512, 512);
    } else if (lba < VDM_DISK_DATA_START) {
        uint32_t root_sector = lba - (1 + 2 * VDM_DISK_FAT_SECTORS);
        for (i = 0; i < 16; i++) {
            uint32_t root_index = root_sector * 16 + i;
            if (root_index == 0) {
                memcpy(sector, "DISCOUNT   ", 11);
                sector[11] = 0x08;
            } else if (root_index - 1 < vdm.disk_file_count) {
                vdm_disk_directory_entry(sector + i * 32,
                                         &vdm.disk_files[root_index - 1]);
            }
        }
    } else {
        uint32_t cluster = lba - VDM_DISK_DATA_START + 2;
        for (i = 0; i < vdm.disk_file_count; i++) {
            VDM_DISK_FILE *file = &vdm.disk_files[i];
            if (file->cluster_count &&
                cluster >= file->first_cluster &&
                cluster < file->first_cluster + file->cluster_count) {
                uint32_t offset = (cluster - file->first_cluster) * 512;
                uint32_t count = file->size - offset;
                if (count > 512) count = 512;
                if (count) memcpy(sector, file->data + offset, count);
                break;
            }
        }
    }
    return 1;
}

static int vdm_disk_write_sector(uint32_t lba, const uint8_t *sector)
{
    uint32_t i;
    if (lba >= VDM_DISK_SECTORS) return 0;
    if (lba < VDM_DISK_DATA_START) return 1;
    {
        uint32_t cluster = lba - VDM_DISK_DATA_START + 2;
        for (i = 0; i < vdm.disk_file_count; i++) {
            VDM_DISK_FILE *file = &vdm.disk_files[i];
            if (file->cluster_count &&
                cluster >= file->first_cluster &&
                cluster < file->first_cluster + file->cluster_count) {
                uint32_t offset = (cluster - file->first_cluster) * 512;
                uint32_t count = file->size - offset;
                if (count > 512) count = 512;
                if (count) memcpy(file->data + offset, sector, count);
                return 1;
            }
        }
    }
    return 1;
}

static uint16_t vdm_get16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t vdm_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int vdm_guest_read8(uint32_t segment, uint32_t offset, uint8_t *value)
{
    uint32_t address = vdm_guest_address(segment, offset);
    if (!vdm_guest_range(address, 1)) return 0;
    *value = *(uint8_t *)address;
    return 1;
}

static int vdm_guest_read16(uint32_t segment, uint32_t offset,
                            uint16_t *value)
{
    uint32_t address = vdm_guest_address(segment, offset);
    if (!vdm_guest_range(address, 2)) return 0;
    *value = vdm_get16((uint8_t *)address);
    return 1;
}

static int vdm_guest_write16(uint32_t segment, uint32_t offset,
                             uint16_t value)
{
    uint32_t address = vdm_guest_address(segment, offset);
    if (!vdm_guest_range(address, 2)) return 0;
    *(uint8_t *)address = (uint8_t)value;
    *((uint8_t *)address + 1) = (uint8_t)(value >> 8);
    return 1;
}

static int vdm_guest_push16(VDM_EXCEPTION_FRAME *frame, uint16_t value)
{
    uint16_t sp = (uint16_t)(frame->esp - 2);
    if (!vdm_guest_write16(frame->ss, sp, value)) return 0;
    frame->esp = (frame->esp & 0xFFFF0000u) | sp;
    return 1;
}

static int vdm_guest_pop16(VDM_EXCEPTION_FRAME *frame, uint16_t *value)
{
    uint16_t sp = (uint16_t)frame->esp;
    if (!vdm_guest_read16(frame->ss, sp, value)) return 0;
    frame->esp = (frame->esp & 0xFFFF0000u) | (uint16_t)(sp + 2);
    return 1;
}

static int vdm_guest_push32(VDM_EXCEPTION_FRAME *frame, uint32_t value)
{
    uint16_t sp = (uint16_t)(frame->esp - 4);
    uint32_t address = vdm_guest_address(frame->ss, sp);
    if (!vdm_guest_range(address, 4)) return 0;
    *(uint8_t *)address = (uint8_t)value;
    *((uint8_t *)address + 1) = (uint8_t)(value >> 8);
    *((uint8_t *)address + 2) = (uint8_t)(value >> 16);
    *((uint8_t *)address + 3) = (uint8_t)(value >> 24);
    frame->esp = (frame->esp & 0xFFFF0000u) | sp;
    return 1;
}

static int vdm_guest_pop32(VDM_EXCEPTION_FRAME *frame, uint32_t *value)
{
    uint16_t sp = (uint16_t)frame->esp;
    uint32_t address = vdm_guest_address(frame->ss, sp);
    if (!vdm_guest_range(address, 4)) return 0;
    *value = vdm_get32((uint8_t *)address);
    frame->esp = (frame->esp & 0xFFFF0000u) | (uint16_t)(sp + 4);
    return 1;
}

static void vdm_guest_set_flags(VDM_EXCEPTION_FRAME *frame, uint32_t flags)
{
    const uint32_t mutable_flags = 0x00000FD5u;
    frame->eflags = (frame->eflags & ~mutable_flags) |
                    (flags & mutable_flags) | 2;
}

static int vdm_reflect_interrupt(VDM_EXCEPTION_FRAME *frame, uint8_t vector)
{
    uint16_t target_ip, target_cs;
    uint32_t ivt_address = (uint32_t)vector * 4;
    uint16_t return_ip = (uint16_t)frame->eip;

    if (!vdm_guest_read16(0, ivt_address, &target_ip) ||
        !vdm_guest_read16(0, ivt_address + 2, &target_cs))
        return 0;
    if (!vdm_guest_push16(frame, (uint16_t)frame->eflags) ||
        !vdm_guest_push16(frame, (uint16_t)frame->cs) ||
        !vdm_guest_push16(frame, return_ip))
        return 0;
    frame->eflags &= ~(EFLAGS_IF | EFLAGS_TF);
    frame->cs = target_cs;
    frame->eip = target_ip;
    return 1;
}

static void vdm_set_cf(VDM_EXCEPTION_FRAME *frame, int set)
{
    if (set) frame->eflags |= EFLAGS_CF;
    else frame->eflags &= ~EFLAGS_CF;
}

static void vdm_console_scroll(void)
{
    uint32_t row, col;
    for (row = 1; row < VDM_SCREEN_ROWS; row++)
        for (col = 0; col < VDM_SCREEN_COLUMNS; col++)
            vdm.screen[row - 1][col] = vdm.screen[row][col];
    for (col = 0; col < VDM_SCREEN_COLUMNS; col++)
        vdm.screen[VDM_SCREEN_ROWS - 1][col] = ' ';
    vdm.cursor_y = VDM_SCREEN_ROWS - 1;
}

static void vdm_console_put(char ch)
{
    uint32_t old_x = vdm.cursor_x, old_y = vdm.cursor_y;
    if (ch == '\r') {
        vdm.cursor_x = 0;
    } else if (ch == '\n') {
        vdm.cursor_x = 0;
        if (++vdm.cursor_y >= VDM_SCREEN_ROWS) vdm_console_scroll();
    } else if (ch == '\b') {
        if (vdm.cursor_x) {
            vdm.cursor_x--;
            vdm.screen[vdm.cursor_y][vdm.cursor_x] = ' ';
        }
    } else if ((unsigned char)ch >= 0x20) {
        vdm.screen[vdm.cursor_y][vdm.cursor_x++] = ch;
        if (vdm.cursor_x >= VDM_SCREEN_COLUMNS) {
            vdm.cursor_x = 0;
            if (++vdm.cursor_y >= VDM_SCREEN_ROWS) vdm_console_scroll();
        }
    }
    if (old_x != vdm.cursor_x || old_y != vdm.cursor_y ||
        ch == '\b' || ch == '\n' || ch == '\r' ||
        (unsigned char)ch >= 0x20)
        vdm.screen_generation++;
}

static void vdm_console_write(const char *text, uint32_t count)
{
    uint32_t i;
    for (i = 0; i < count; i++) vdm_console_put(text[i]);
}

static void vdm_yield_from_trap(void)
{
    vdm.in_vm86 = 0;
    KeYield();
    IdtSetKernelStack((uint32_t)(uintptr_t)
                      (vdm_exception_stack + sizeof(vdm_exception_stack)));
    vdm.in_vm86 = 1;
}

static int vdm_key_pop(VDM_KEY *key, int wait)
{
    while (vdm.key_read == vdm.key_write) {
        if (!wait || vdm.stop_requested) return 0;
        vdm_yield_from_trap();
    }
    *key = vdm.keys[vdm.key_read % VDM_KEY_COUNT];
    vdm.key_read++;
    return 1;
}

static int vdm_key_peek(VDM_KEY *key)
{
    if (vdm.key_read == vdm.key_write) return 0;
    *key = vdm.keys[vdm.key_read % VDM_KEY_COUNT];
    return 1;
}

static int vdm_guest_string(uint32_t segment, uint32_t offset,
                            char *out, uint32_t capacity,
                            char terminator)
{
    uint32_t i, address = vdm_guest_address(segment, offset);
    if (!capacity) return 0;
    for (i = 0; i + 1 < capacity; i++) {
        if (!vdm_guest_range(address + i, 1)) return 0;
        out[i] = ((const char *)address)[i];
        if (out[i] == terminator) {
            out[i] = 0;
            return 1;
        }
    }
    out[capacity - 1] = 0;
    return 0;
}

static int vdm_dos_path(const char *dos_path, char *path, uint32_t capacity)
{
    uint32_t src = 0, dst = 0;
    static const char prefix[] = "/DISCOUNT";

    if (!dos_path || !dos_path[0] || capacity <= sizeof(prefix))
        return 0;
    while (dos_path[src] == ' ' || dos_path[src] == '\t') src++;
    if (((dos_path[src] >= 'A' && dos_path[src] <= 'Z') ||
         (dos_path[src] >= 'a' && dos_path[src] <= 'z')) &&
        dos_path[src + 1] == ':')
        src += 2;
    while (dos_path[src] == '\\' || dos_path[src] == '/') src++;

    while (prefix[dst]) {
        if (dst >= capacity - 1) return 0;
        path[dst] = prefix[dst];
        dst++;
    }
    if (dst >= capacity - 1) return 0;
    path[dst++] = '/';
    while (dos_path[src]) {
        char ch = dos_path[src++];
        if (dst >= capacity - 1) return 0;
        path[dst++] = ch == '\\' ? '/' : ch;
    }
    path[dst] = 0;
    return 1;
}

static void vdm_dos_exit(uint32_t code)
{
    vdm.exit_code = code & 0xFF;
    vdm.stop_requested = 1;
    vdm.done = 1;
}

static int vdm_open_file(const char *dos_path)
{
    char path[260];
    uint8_t *data = 0;
    uint32_t size = 0, i;

    if (!vdm_dos_path(dos_path, path, sizeof(path)) ||
        !CdfsReadFile(path, &data, &size))
        return -1;
    for (i = 0; i < VDM_HANDLE_COUNT; i++) {
        if (!vdm.files[i].data) {
            vdm.files[i].data = data;
            vdm.files[i].size = size;
            vdm.files[i].position = 0;
            return (int)i + 5;
        }
    }
    kfree(data);
    return -1;
}

static VDM_FILE *vdm_file_handle(uint32_t handle)
{
    if (handle < 5 || handle >= 5 + VDM_HANDLE_COUNT) return 0;
    if (!vdm.files[handle - 5].data) return 0;
    return &vdm.files[handle - 5];
}

static void vdm_dos_read(VDM_EXCEPTION_FRAME *frame, int echo)
{
    VDM_KEY key;
    if (!vdm_key_pop(&key, 1)) {
        frame->eax = (frame->eax & 0xFFFFFF00u) | 3;
        return;
    }
    frame->eax = (frame->eax & 0xFFFFFF00u) | (uint8_t)key.ascii;
    if (echo) vdm_console_put(key.ascii);
}

static void vdm_int21(VDM_EXCEPTION_FRAME *frame)
{
    uint8_t ah = (frame->eax >> 8) & 0xFF;
    uint32_t address, count, i;
    char path[260];
    VDM_FILE *file;

    switch (ah) {
    case 0x00:
        vdm_dos_exit(0);
        break;
    case 0x01:
        vdm_dos_read(frame, 1);
        break;
    case 0x02:
        vdm_console_put((char)(frame->edx & 0xFF));
        frame->eax = (frame->eax & 0xFFFFFF00u) | (frame->edx & 0xFF);
        break;
    case 0x06:
        if ((frame->edx & 0xFF) == 0xFF) {
            VDM_KEY key;
            if (vdm_key_pop(&key, 0)) {
                frame->eax = (frame->eax & 0xFFFFFF00u) | (uint8_t)key.ascii;
                frame->eflags &= ~EFLAGS_ZF;
            } else {
                frame->eflags |= EFLAGS_ZF;
            }
        } else {
            vdm_console_put((char)(frame->edx & 0xFF));
        }
        break;
    case 0x07:
    case 0x08:
        vdm_dos_read(frame, 0);
        break;
    case 0x09:
        address = vdm_guest_address(frame->ds, frame->edx);
        for (i = 0; i < 0x1000 && vdm_guest_range(address + i, 1); i++) {
            char ch = ((const char *)address)[i];
            if (ch == '$') break;
            vdm_console_put(ch);
        }
        frame->eax = (frame->eax & 0xFFFFFF00u) | '$';
        break;
    case 0x0A:
        address = vdm_guest_address(frame->ds, frame->edx);
        if (!vdm_guest_range(address, 2)) break;
        count = ((uint8_t *)address)[0];
        if (count > 126) count = 126;
        i = 0;
        while (i < count) {
            VDM_KEY key;
            if (!vdm_key_pop(&key, 1)) break;
            if (key.ascii == '\r') {
                vdm_console_put('\r');
                vdm_console_put('\n');
                break;
            }
            if (key.ascii == '\b') {
                if (i) {
                    i--;
                    vdm_console_put('\b');
                }
                continue;
            }
            ((uint8_t *)address)[2 + i++] = (uint8_t)key.ascii;
            vdm_console_put(key.ascii);
        }
        ((uint8_t *)address)[1] = (uint8_t)i;
        ((uint8_t *)address)[2 + i] = '\r';
        break;
    case 0x30:
        frame->eax = (frame->eax & 0xFFFF0000u) | VDM_DOS_VERSION;
        break;
    case 0x3D:
        if (vdm_guest_string(frame->ds, frame->edx, path, sizeof(path), 0)) {
            int handle = vdm_open_file(path);
            frame->eax = (frame->eax & 0xFFFF0000u) |
                         (handle < 0 ? 0x0005u : (uint16_t)handle);
            vdm_set_cf(frame, handle < 0);
        } else {
            frame->eax = (frame->eax & 0xFFFF0000u) | 2;
            vdm_set_cf(frame, 1);
        }
        break;
    case 0x3E:
        file = vdm_file_handle(frame->ebx);
        if (file) {
            kfree(file->data);
            memset(file, 0, sizeof(*file));
            frame->eax &= 0xFFFF0000u;
            vdm_set_cf(frame, 0);
        } else {
            frame->eax = (frame->eax & 0xFFFF0000u) | 6;
            vdm_set_cf(frame, 1);
        }
        break;
    case 0x3F:
        file = vdm_file_handle(frame->ebx);
        count = frame->ecx & 0xFFFF;
        address = vdm_guest_address(frame->ds, frame->edx);
        if (!file || !vdm_guest_range(address, count)) {
            frame->eax = (frame->eax & 0xFFFF0000u) | 5;
            vdm_set_cf(frame, 1);
            break;
        }
        if (count > file->size - file->position)
            count = file->size - file->position;
        memcpy((void *)address, file->data + file->position, count);
        file->position += count;
        frame->eax = (frame->eax & 0xFFFF0000u) | (count & 0xFFFF);
        vdm_set_cf(frame, 0);
        break;
    case 0x40:
        count = frame->ecx & 0xFFFF;
        address = vdm_guest_address(frame->ds, frame->edx);
        if (!vdm_guest_range(address, count)) {
            frame->eax = (frame->eax & 0xFFFF0000u) | 5;
            vdm_set_cf(frame, 1);
            break;
        }
        if ((frame->ebx & 0xFFFF) == 1 || (frame->ebx & 0xFFFF) == 2) {
            vdm_console_write((const char *)address, count);
            frame->eax = (frame->eax & 0xFFFF0000u) | (count & 0xFFFF);
            vdm_set_cf(frame, 0);
        } else {
            frame->eax = (frame->eax & 0xFFFF0000u) | 5;
            vdm_set_cf(frame, 1);
        }
        break;
    case 0x42:
        file = vdm_file_handle(frame->ebx);
        if (!file) {
            frame->eax = (frame->eax & 0xFFFF0000u) | 6;
            vdm_set_cf(frame, 1);
            break;
        }
        {
            int32_t displacement = (int32_t)(((frame->ecx & 0xFFFF) << 16) |
                                              (frame->edx & 0xFFFF));
            int32_t next = (frame->eax & 0xFF) == 0 ? displacement :
                           (frame->eax & 0xFF) == 1 ?
                           (int32_t)file->position + displacement :
                           (int32_t)file->size + displacement;
            if (next < 0 || (uint32_t)next > file->size) {
                frame->eax = (frame->eax & 0xFFFF0000u) | 1;
                vdm_set_cf(frame, 1);
            } else {
                file->position = (uint32_t)next;
                frame->eax = (frame->eax & 0xFFFF0000u) |
                             (file->position & 0xFFFF);
                frame->edx = (frame->edx & 0xFFFF0000u) |
                             (file->position >> 16);
                vdm_set_cf(frame, 0);
            }
        }
        break;
    case 0x4C:
        vdm_dos_exit(frame->eax & 0xFF);
        break;
    case 0x4D:
        frame->eax = (frame->eax & 0xFFFF0000u) | (vdm.exit_code & 0xFF);
        break;
    case 0x4F:
    case 0x50:
    case 0x51:
    case 0x59:
        frame->eax &= 0xFFFF0000u;
        vdm_set_cf(frame, 0);
        break;
    default:
        frame->eax = (frame->eax & 0xFFFF0000u) | 1;
        vdm_set_cf(frame, 1);
        break;
    }
}

static void vdm_int10_scroll(VDM_EXCEPTION_FRAME *frame, int down)
{
    uint32_t top = (frame->ecx >> 8) & 0xFF;
    uint32_t left = frame->ecx & 0xFF;
    uint32_t bottom = (frame->edx >> 8) & 0xFF;
    uint32_t right = frame->edx & 0xFF;
    uint32_t lines = frame->eax & 0xFF;
    uint32_t row, col;

    if (top >= VDM_SCREEN_ROWS || left >= VDM_SCREEN_COLUMNS)
        return;
    if (bottom >= VDM_SCREEN_ROWS) bottom = VDM_SCREEN_ROWS - 1;
    if (right >= VDM_SCREEN_COLUMNS) right = VDM_SCREEN_COLUMNS - 1;
    if (bottom < top || right < left)
        return;

    if (!lines || lines > bottom - top)
        lines = bottom - top + 1;

    if (down) {
        row = bottom + 1;
        while (row-- > top) {
            for (col = left; col <= right; col++)
                vdm.screen[row][col] =
                    row >= top + lines ? vdm.screen[row - lines][col] : ' ';
        }
    } else {
        for (row = top; row <= bottom; row++) {
            for (col = left; col <= right; col++)
                vdm.screen[row][col] =
                    row + lines <= bottom ? vdm.screen[row + lines][col] : ' ';
        }
    }
    vdm.screen_generation++;
}

static void vdm_int10(VDM_EXCEPTION_FRAME *frame)
{
    uint8_t ah = (frame->eax >> 8) & 0xFF;
    uint8_t al = frame->eax & 0xFF;

    if (ah == 0x00) {
        uint32_t row, col;
        vdm.cursor_x = vdm.cursor_y = 0;
        for (row = 0; row < VDM_SCREEN_ROWS; row++)
            for (col = 0; col < VDM_SCREEN_COLUMNS; col++)
                vdm.screen[row][col] = ' ';
        vdm.screen_generation++;
    } else if (ah == 0x0E) {
        vdm_console_put((char)al);
    } else if (ah == 0x02) {
        vdm.cursor_y = (frame->edx >> 8) & 0xFF;
        vdm.cursor_x = frame->edx & 0xFF;
        if (vdm.cursor_y >= VDM_SCREEN_ROWS) vdm.cursor_y = VDM_SCREEN_ROWS - 1;
        if (vdm.cursor_x >= VDM_SCREEN_COLUMNS) vdm.cursor_x = VDM_SCREEN_COLUMNS - 1;
    } else if (ah == 0x03) {
        frame->edx = (frame->edx & 0xFFFF0000u) |
                     ((vdm.cursor_y & 0xFF) << 8) | (vdm.cursor_x & 0xFF);
    } else if (ah == 0x0F) {
        frame->eax = (frame->eax & 0xFFFF0000u) | 0x5003;
        frame->ebx &= 0xFFFF00FFu;
    } else if (ah == 0x06) {
        vdm_int10_scroll(frame, 0);
    } else if (ah == 0x07) {
        vdm_int10_scroll(frame, 1);
    } else if (ah == 0x09 || ah == 0x0A) {
        uint32_t count = frame->ecx & 0xFFFF;
        while (count--) vdm_console_put((char)al);
    }
}

static void vdm_int16(VDM_EXCEPTION_FRAME *frame)
{
    uint8_t ah = (frame->eax >> 8) & 0xFF;
    VDM_KEY key;

    if (ah == 0x01 || ah == 0x11) {
        if (vdm_key_peek(&key)) {
            frame->eax = (frame->eax & 0xFFFF0000u) |
                         ((uint32_t)key.scancode << 8) |
                         (uint8_t)key.ascii;
            frame->eflags &= ~EFLAGS_ZF;
        } else {
            frame->eflags |= EFLAGS_ZF;
        }
    } else if (vdm_key_pop(&key, 1)) {
        frame->eax = (frame->eax & 0xFFFF0000u) |
                     ((uint32_t)key.scancode << 8) |
                     (uint8_t)key.ascii;
    } else {
        frame->eax &= 0xFFFF0000u;
    }
}

static int vdm_int13_transfer(uint32_t lba, uint32_t count,
                             uint32_t address, int write)
{
    uint8_t sector[512];
    uint32_t i;
    if (!count || count > 127 ||
        !vdm_guest_range(address, count * sizeof(sector)))
        return 0;
    for (i = 0; i < count; i++) {
        uint8_t *guest_sector = (uint8_t *)(address + i * sizeof(sector));
        if (write) {
            if (!vdm_disk_write_sector(lba + i, guest_sector)) return 0;
        } else {
            if (!vdm_disk_read_sector(lba + i, sector)) return 0;
            memcpy(guest_sector, sector, sizeof(sector));
        }
    }
    return 1;
}

static void vdm_int13(VDM_EXCEPTION_FRAME *frame)
{
    uint8_t ah = (frame->eax >> 8) & 0xFF;
    uint8_t drive = frame->edx & 0xFF;
    uint32_t lba = 0, count = 0, address = 0;
    int write = 0, ok = 0;

    if (drive != 0 && drive != 0x80) goto failed;

    if (ah == 0x00) {
        ok = 1;
    } else if (ah == 0x02 || ah == 0x03) {
        uint32_t cylinder = (frame->ecx >> 8) & 0xFF;
        uint32_t sector = frame->ecx & 0x3F;
        uint32_t head = (frame->edx >> 8) & 0xFF;
        if (sector == 0 || sector > 18 || head > 1 || cylinder > 79)
            goto failed;
        count = frame->eax & 0xFF;
        lba = (cylinder * 2 + head) * 18 + sector - 1;
        address = vdm_guest_address(frame->es, frame->ebx);
        write = ah == 0x03;
        ok = vdm_int13_transfer(lba, count, address, write);
    } else if (ah == 0x08) {
        frame->ecx = (frame->ecx & 0xFFFF0000u) | 0x4F12;
        frame->edx = (frame->edx & 0xFFFF0000u) | 0x0101;
        frame->eax = (frame->eax & 0xFFFF00FFu);
        ok = 1;
    } else if (ah == 0x15) {
        frame->eax = (frame->eax & 0xFFFF00FFu) | 0x0100;
        ok = 1;
    } else if (ah == 0x41) {
        if ((frame->ebx & 0xFFFF) != 0x55AA) goto failed;
        frame->ebx = (frame->ebx & 0xFFFF0000u) | 0xAA55;
        frame->ecx = (frame->ecx & 0xFFFF0000u) | 1;
        frame->eax = (frame->eax & 0xFFFF00FFu) | 0x3000;
        ok = 1;
    } else if (ah == 0x42 || ah == 0x43) {
        uint32_t dap_address = vdm_guest_address(frame->ds, frame->esi);
        uint8_t *dap;
        if (!vdm_guest_range(dap_address, 16)) goto failed;
        dap = (uint8_t *)dap_address;
        if (dap[0] < 16 || vdm_get32(dap + 12) != 0) goto failed;
        count = vdm_get16(dap + 2);
        address = vdm_guest_address(vdm_get16(dap + 6),
                                    vdm_get16(dap + 4));
        lba = vdm_get32(dap + 8);
        write = ah == 0x43;
        ok = vdm_int13_transfer(lba, count, address, write);
        if (ok) *(uint16_t *)(dap + 2) = (uint16_t)count;
    } else if (ah == 0x48) {
        uint32_t parameter_address = vdm_guest_address(frame->ds, frame->esi);
        if (!vdm_guest_range(parameter_address, 26)) goto failed;
        *(uint16_t *)parameter_address = 26;
        *(uint16_t *)(parameter_address + 2) = 0;
        *(uint32_t *)(parameter_address + 4) = VDM_DISK_SECTORS;
        *(uint32_t *)(parameter_address + 8) = 0;
        *(uint32_t *)(parameter_address + 12) = 0;
        *(uint32_t *)(parameter_address + 16) = 0;
        *(uint32_t *)(parameter_address + 20) = VDM_DISK_SECTORS;
        *(uint16_t *)(parameter_address + 24) = 512;
        ok = 1;
    }

    if (!ok) goto failed;
    frame->eax &= 0xFFFF00FFu;
    if (ah == 0x02 || ah == 0x03 || ah == 0x42 || ah == 0x43)
        frame->eax = (frame->eax & 0xFFFFFF00u) | (count & 0xFF);
    vdm_set_cf(frame, 0);
    return;

failed:
    frame->eax = (frame->eax & 0xFFFF00FFu) | 0x0100;
    vdm_set_cf(frame, 1);
}

static void vdm_int1a(VDM_EXCEPTION_FRAME *frame)
{
    uint8_t ah = (frame->eax >> 8) & 0xFF;
    if (ah == 0) {
        frame->ecx = 0;
        frame->edx = 0;
        frame->eax &= 0xFFFF00FFu;
        frame->eflags &= ~EFLAGS_CF;
    } else {
        vdm_set_cf(frame, 1);
    }
}

static void vdm_service_interrupt(uint32_t vector,
                                  VDM_EXCEPTION_FRAME *frame)
{
    switch (vector) {
    case 0x13:
        vdm_int13(frame);
        break;
    case 0x10:
        vdm_int10(frame);
        break;
    case 0x11:
        frame->eax = (frame->eax & 0xFFFF0000u) | 1;
        break;
    case 0x12:
        frame->eax = (frame->eax & 0xFFFF0000u) | 640;
        break;
    case 0x16:
        vdm_int16(frame);
        break;
    case 0x1A:
        vdm_int1a(frame);
        break;
    case 0x20:
        vdm_dos_exit(0);
        break;
    case 0x21:
        vdm_int21(frame);
        break;
    case 0x29:
        vdm_console_put((char)(frame->eax & 0xFF));
        break;
    default:
        vdm_set_cf(frame, 1);
        break;
    }
}

static void vdm_install_interrupt_vectors(void)
{
    static const uint8_t vectors[] = {
        0x10, 0x11, 0x12, 0x13, 0x16, 0x1A, 0x29
    };
    volatile uint32_t *ivt = (volatile uint32_t *)0;
    uint8_t *gates = (uint8_t *)VDM_GATE_PHYSICAL;
    uint32_t i;

    for (i = 0; i < VDM_VECTOR_COUNT; i++) {
        uint8_t vector = vectors[i];
        uint16_t offset = (uint16_t)(vector * 4);
        vdm.saved_vectors[i] = ivt[vector];
        gates[offset] = 0xCD;
        gates[offset + 1] = 0xFF;
        gates[offset + 2] = 0xCF;
        gates[offset + 3] = 0x90;
        ivt[vector] = ((uint32_t)VDM_GATE_SEGMENT << 16) | offset;
    }
}

static void vdm_restore_interrupt_vectors(void)
{
    static const uint8_t vectors[] = {
        0x10, 0x11, 0x12, 0x13, 0x16, 0x1A, 0x29
    };
    volatile uint32_t *ivt = (volatile uint32_t *)0;
    uint32_t i;
    for (i = 0; i < VDM_VECTOR_COUNT; i++)
        ivt[vectors[i]] = vdm.saved_vectors[i];
}

static int vdm_is_command_com(const char *path)
{
    uint32_t length = strlen(path), start = length;
    while (start && path[start - 1] != '/' && path[start - 1] != '\\')
        start--;
    return length - start == 11 &&
           (path[start] == 'C' || path[start] == 'c') &&
           (path[start + 1] == 'O' || path[start + 1] == 'o') &&
           (path[start + 2] == 'M' || path[start + 2] == 'm') &&
           (path[start + 3] == 'M' || path[start + 3] == 'm') &&
           (path[start + 4] == 'A' || path[start + 4] == 'a') &&
           (path[start + 5] == 'N' || path[start + 5] == 'n') &&
           (path[start + 6] == 'D' || path[start + 6] == 'd') &&
           path[start + 7] == '.' &&
           (path[start + 8] == 'C' || path[start + 8] == 'c') &&
           (path[start + 9] == 'O' || path[start + 9] == 'o') &&
           (path[start + 10] == 'M' || path[start + 10] == 'm');
}

static int vdm_is_com(const char *path)
{
    uint32_t length = strlen(path), base = length, dot = length;
    while (base && path[base - 1] != '/' && path[base - 1] != '\\')
        base--;
    while (dot > base && path[dot - 1] != '.') dot--;
    return dot > base && path[dot - 1] == '.' && length - dot == 3 &&
           (path[dot] == 'C' || path[dot] == 'c') &&
           (path[dot + 1] == 'O' || path[dot + 1] == 'o') &&
           (path[dot + 2] == 'M' || path[dot + 2] == 'm');
}

static void vdm_disk_clear(void)
{
    uint32_t i;
    for (i = 0; i < vdm.disk_file_count; i++) {
        if (vdm.disk_files[i].owned && vdm.disk_files[i].data)
            kfree(vdm.disk_files[i].data);
    }
    memset(vdm.disk_files, 0, sizeof(vdm.disk_files));
    memset(vdm.fat, 0, sizeof(vdm.fat));
    vdm.disk_file_count = 0;
}

static int vdm_read_host_file(const char *path, uint8_t **data,
                              uint32_t *size)
{
    if (!CdfsReadFile(path, data, size)) {
        SerialPutString("[VDM] File not found: ");
        SerialPutString(path);
        SerialPutString("\r\n");
        return 0;
    }
    SerialPutString("[VDM] Loaded ");
    SerialPutString(path);
    SerialPutString(" bytes=");
    SerialPrintDec(*size);
    SerialPutString("\r\n");
    return 1;
}

static int vdm_setup_dos_kernel(const char *path, const char *command_line,
                                uint8_t *target_data, uint32_t target_size,
                                VDM_START_CONTEXT *context)
{
    static const char kernel_path[] = "/DISCOUNT/SYSTEM32/DOS/KERNEL.SYS";
    static const char command_path[] = "/DISCOUNT/SYSTEM32/DOS/COMMAND.COM";
    static const char kernel_name[] = "KERNEL  SYS";
    static const char command_name[] = "COMMAND COM";
    static const char target_name[] = "VDMRUN  EXE";
    static const char config_name[] = "CONFIG  SYS";
    static const char autoexec_name[] = "AUTOEXECBAT";
    static const char config_line[] = "SHELL=A:\\COMMAND.COM /P\r\n";
    uint8_t *kernel = 0, *command = 0;
    uint32_t kernel_size = 0, command_size = 0;
    uint32_t autoexec_size = 0;
    int command_shell = vdm_is_command_com(path);
    int target_com = vdm_is_com(path);
    const char *target_name_used = target_com ?
        "VDMRUN  COM" : target_name;
    uint32_t i, n;

    vdm_disk_clear();
    if (!vdm_read_host_file(kernel_path, &kernel, &kernel_size)) {
        if (target_data) kfree(target_data);
        return VDM_ERROR_NOT_FOUND;
    }
    if (kernel_size > 128 * 1024) {
        kfree(kernel);
        if (target_data) kfree(target_data);
        return VDM_ERROR_FORMAT;
    }

    if (command_shell) {
        command = target_data;
        command_size = target_size;
        target_data = 0;
    } else if (!vdm_read_host_file(command_path, &command, &command_size)) {
        kfree(kernel);
        if (target_data) kfree(target_data);
        return VDM_ERROR_NOT_FOUND;
    }

    if (!vdm_disk_add_file(kernel_name, kernel, kernel_size, 1)) {
        kfree(kernel);
        if (command) kfree(command);
        if (target_data) kfree(target_data);
        return VDM_ERROR_MEMORY;
    }
    if (!vdm_disk_add_file(command_name, command, command_size, 1)) {
        if (command != target_data) kfree(command);
        else command = 0;
        if (target_data && command != target_data) kfree(target_data);
        vdm_disk_clear();
        return VDM_ERROR_MEMORY;
    }
    if (!command_shell &&
        !vdm_disk_add_file(target_name_used, target_data, target_size, 1)) {
        kfree(target_data);
        vdm_disk_clear();
        return VDM_ERROR_MEMORY;
    }
    if (!vdm_disk_add_file(config_name, (uint8_t *)config_line,
                           sizeof(config_line) - 1, 0)) {
        vdm_disk_clear();
        return VDM_ERROR_MEMORY;
    }

    vdm_autoexec_data[0] = 0;
    if (!command_shell) {
        const char exe_prefix[] = "@ECHO OFF\r\nA:\\VDMRUN.EXE";
        const char com_prefix[] = "@ECHO OFF\r\nA:\\VDMRUN.COM";
        const char *prefix = target_com ? com_prefix : exe_prefix;
        n = strlen(prefix);
        memcpy(vdm_autoexec_data, prefix, n);
        if (command_line && command_line[0] && n < sizeof(vdm_autoexec_data) - 3) {
            vdm_autoexec_data[n++] = ' ';
            for (i = 0; command_line[i] &&
                 n < sizeof(vdm_autoexec_data) - 3; i++)
                vdm_autoexec_data[n++] = command_line[i];
        }
        vdm_autoexec_data[n++] = '\r';
        vdm_autoexec_data[n++] = '\n';
        autoexec_size = n;
    }
    if (!vdm_disk_add_file(autoexec_name, vdm_autoexec_data,
                           autoexec_size, 0)) {
        vdm_disk_clear();
        return VDM_ERROR_MEMORY;
    }

    memset((void *)0x600, 0, 128 * 1024);
    memcpy((void *)0x600, kernel, kernel_size);
    vdm.guest_base = 0;
    vdm.guest_size = 0xA0000;
    *(uint16_t *)0x413 = 640;
    *(uint16_t *)0x410 = 1;
    memset(context, 0, sizeof(*context));
    context->eip = 0;
    context->cs = 0x60;
    context->eflags = EFLAGS_VM | 0x0002u;
    context->esp = 0x7BE0;
    context->ss = 0x1FE0;
    context->es = 0x60;
    context->ds = 0x1FE0;
    context->ebx = 0;
    context->edx = 0;
    context->ebp = 0x7C00;
    SerialPutString("[VDM] Starting FreeDOS kernel from KERNEL.SYS\r\n");
    return VDM_SUCCESS;
}

static int vdm_is_monitor_vector(uint8_t vector)
{
    return vector == 0x10 || vector == 0x11 || vector == 0x12 ||
           vector == 0x13 || vector == 0x16 || vector == 0x1A ||
           vector == 0x29;
}

static int vdm_match_instruction(VDM_EXCEPTION_FRAME *frame,
                                 const uint8_t *bytes, uint32_t length,
                                 uint16_t *instruction_ip, int *advanced)
{
    uint16_t ip = (uint16_t)frame->eip;
    uint32_t i;

    for (i = 0; i < length; i++) {
        uint8_t value;
        if (!vdm_guest_read8(frame->cs, ip + i, &value) ||
            value != bytes[i])
            return 0;
    }
    *instruction_ip = ip;
    *advanced = 0;
    return 1;
}

static int vdm_emulate_io(VDM_EXCEPTION_FRAME *frame,
                          uint16_t *instruction_ip, uint32_t *length)
{
    uint16_t ip = (uint16_t)frame->eip;
    uint32_t cursor = 0, width, value = 0, i;
    uint8_t opcode, byte, port_byte;
    uint16_t port;
    int operand32 = 0, input;

    while (cursor < 8) {
        if (!vdm_guest_read8(frame->cs, (uint16_t)(ip + cursor), &byte))
            return 0;
        if (byte == 0x66) {
            operand32 = 1;
        } else if (byte == 0x67 || byte == 0xF2 || byte == 0xF3 ||
                   byte == 0x26 || byte == 0x2E || byte == 0x36 ||
                   byte == 0x3E || byte == 0x64 || byte == 0x65) {
        } else {
            break;
        }
        cursor++;
    }
    if (cursor >= 8 ||
        !vdm_guest_read8(frame->cs, (uint16_t)(ip + cursor), &opcode))
        return 0;

    switch (opcode) {
    case 0xE4:
    case 0xE5:
    case 0xE6:
    case 0xE7:
        if (!vdm_guest_read8(frame->cs, (uint16_t)(ip + cursor + 1),
                             &port_byte))
            return 0;
        port = port_byte;
        *length = cursor + 2;
        input = opcode == 0xE4 || opcode == 0xE5;
        width = (opcode == 0xE4 || opcode == 0xE6) ? 1 :
                (operand32 ? 4 : 2);
        break;
    case 0xEC:
    case 0xED:
    case 0xEE:
    case 0xEF:
        port = (uint16_t)frame->edx;
        *length = cursor + 1;
        input = opcode == 0xEC || opcode == 0xED;
        width = (opcode == 0xEC || opcode == 0xEE) ? 1 :
                (operand32 ? 4 : 2);
        break;
    default:
        return 0;
    }

    if (input) {
        for (i = 0; i < width; i++)
            value |= (uint32_t)vdm_io_ports[(uint16_t)(port + i)] << (i * 8);
        if (width == 1)
            frame->eax = (frame->eax & 0xFFFFFF00u) | value;
        else if (width == 2)
            frame->eax = (frame->eax & 0xFFFF0000u) | value;
        else
            frame->eax = value;
    } else {
        value = frame->eax;
        for (i = 0; i < width; i++)
            vdm_io_ports[(uint16_t)(port + i)] =
                (uint8_t)(value >> (i * 8));
    }

    *instruction_ip = ip;
    return 1;
}

static void vdm_advance_instruction(VDM_EXCEPTION_FRAME *frame,
                                    uint16_t instruction_ip,
                                    uint32_t length, int advanced)
{
    if (!advanced)
        frame->eip = (frame->eip & 0xFFFF0000u) |
                     (uint16_t)(instruction_ip + length);
}

static void vdm_abort_gp(VDM_EXCEPTION_FRAME *frame)
{
    uint32_t i, instruction = 0;
    for (i = 0; i < 4; i++) {
        uint8_t byte;
        if (!vdm_guest_read8(frame->cs, (uint16_t)(frame->eip + i), &byte))
            break;
        instruction = (instruction << 8) | byte;
    }
    SerialPutString("[VDM] Unemulated VM86 #GP cs:eip=");
    SerialPrintHex(frame->cs);
    SerialPutString(":");
    SerialPrintHex(frame->eip);
    SerialPutString(" error=");
    SerialPrintHex(frame->error);
    SerialPutString(" ax=");
    SerialPrintHex(frame->eax & 0xFFFF);
    SerialPutString(" dx=");
    SerialPrintHex(frame->edx & 0xFFFF);
    SerialPutString(" bytes=");
    SerialPrintHex(instruction);
    SerialPutString("\r\n");
    vdm.error = VDM_ERROR_FORMAT;
    vdm_dos_exit(1);
}

static int vdm_emulate_iret(VDM_EXCEPTION_FRAME *frame, int operand32)
{
    uint16_t ip, cs, flags16;
    uint32_t eip32, cs32, flags32;

    if (operand32) {
        if (!vdm_guest_pop32(frame, &eip32) ||
            !vdm_guest_pop32(frame, &cs32) ||
            !vdm_guest_pop32(frame, &flags32))
            return 0;
        frame->eip = eip32 & 0xFFFFu;
        frame->cs = cs32 & 0xFFFFu;
        vdm_guest_set_flags(frame, flags32);
    } else {
        if (!vdm_guest_pop16(frame, &ip) ||
            !vdm_guest_pop16(frame, &cs) ||
            !vdm_guest_pop16(frame, &flags16))
            return 0;
        frame->eip = ip;
        frame->cs = cs;
        vdm_guest_set_flags(frame, flags16);
    }
    return 1;
}

int vdm_gp_handler(uint32_t *raw_frame)
{
    VDM_EXCEPTION_FRAME *frame = (VDM_EXCEPTION_FRAME *)raw_frame;
    static const uint8_t int3_opcode[] = { 0xCC };
    static const uint8_t into_opcode[] = { 0xCE };
    static const uint8_t cli_opcode[] = { 0xFA };
    static const uint8_t sti_opcode[] = { 0xFB };
    static const uint8_t pushf_opcode[] = { 0x9C };
    static const uint8_t popf_opcode[] = { 0x9D };
    static const uint8_t iret_opcode[] = { 0xCF };
    static const uint8_t hlt_opcode[] = { 0xF4 };
    static const uint8_t pushfd_opcode[] = { 0x66, 0x9C };
    static const uint8_t popfd_opcode[] = { 0x66, 0x9D };
    static const uint8_t iretd_opcode[] = { 0x66, 0xCF };
    uint16_t instruction_ip, ip;
    uint8_t vector, opcode, immediate;
    uint32_t instruction_length;
    int advanced, int_found = 0, gate_found = 0;

    if (!(frame->eflags & EFLAGS_VM)) return 0;
    if (vdm.stop_requested) {
        vdm.done = 1;
        return 1;
    }
    if (vdm_virtual_if) frame->eflags |= EFLAGS_IF;
    else frame->eflags &= ~EFLAGS_IF;
    if (vdm_gp_trap_count < 8) {
        uint8_t before0 = 0, before1 = 0, current0 = 0, current1 = 0;
        uint16_t ip = (uint16_t)frame->eip;
        vdm_guest_read8(frame->cs, (uint16_t)(ip - 2), &before0);
        vdm_guest_read8(frame->cs, (uint16_t)(ip - 1), &before1);
        vdm_guest_read8(frame->cs, ip, &current0);
        vdm_guest_read8(frame->cs, (uint16_t)(ip + 1), &current1);
        SerialPutString("[VDM] #GP cs:eip=");
        SerialPrintHex(frame->cs);
        SerialPutString(":");
        SerialPrintHex(frame->eip);
        SerialPutString(" error=");
        SerialPrintHex(frame->error);
        SerialPutString(" ax=");
        SerialPrintHex(frame->eax & 0xFFFF);
        SerialPutString(" bytes=");
        SerialPrintHex(((uint32_t)before0 << 24) |
                       ((uint32_t)before1 << 16) |
                       ((uint32_t)current0 << 8) | current1);
        SerialPutString("\r\n");
    }
    vdm_gp_trap_count++;

    if (frame->cs == VDM_GATE_SEGMENT) {
        ip = (uint16_t)frame->eip;
        uint8_t *gate = (uint8_t *)VDM_GATE_PHYSICAL;
        if (ip < VDM_GATE_SIZE - 1 && gate[ip] == 0xCD &&
            gate[ip + 1] == 0xFF) {
            instruction_ip = ip;
            advanced = 0;
            gate_found = 1;
        }
        if (gate_found) {
            vector = instruction_ip / 4;
            if (!vdm_is_monitor_vector(vector)) {
                vdm_abort_gp(frame);
                return 1;
            }
            vdm_advance_instruction(frame, instruction_ip, 2, advanced);
            vdm_service_interrupt(vector, frame);
            goto vm86_handled;
        }
    }

    ip = (uint16_t)frame->eip;
    if (vdm_guest_read8(frame->cs, ip, &opcode) && opcode == 0xCD &&
        vdm_guest_read8(frame->cs, ip + 1, &immediate)) {
        instruction_ip = ip;
        advanced = 0;
        int_found = 1;
    }

    if (int_found) {
        vdm_advance_instruction(frame, instruction_ip, 2, advanced);
        if (vdm_gp_trap_count <= 8) {
            SerialPutString("[VDM] Emulating INT ");
            SerialPrintHex(immediate);
            SerialPutString(" at ");
            SerialPrintHex(instruction_ip);
            SerialPutString(" resume=");
            SerialPrintHex(frame->eip);
            SerialPutString("\r\n");
        }
        if (vdm_is_monitor_vector(immediate))
            vdm_service_interrupt(immediate, frame);
        else if (!vdm_reflect_interrupt(frame, immediate)) {
            vdm_abort_gp(frame);
            return 1;
        }
    } else if (vdm_match_instruction(frame, int3_opcode, 1,
                                     &instruction_ip, &advanced)) {
        vdm_advance_instruction(frame, instruction_ip, 1, advanced);
        if (!vdm_reflect_interrupt(frame, 3)) {
            vdm_abort_gp(frame);
            return 1;
        }
    } else if (vdm_match_instruction(frame, into_opcode, 1,
                                     &instruction_ip, &advanced) &&
               (frame->eflags & (1u << 11))) {
        vdm_advance_instruction(frame, instruction_ip, 1, advanced);
        if (!vdm_reflect_interrupt(frame, 4)) {
            vdm_abort_gp(frame);
            return 1;
        }
    } else if (vdm_match_instruction(frame, cli_opcode, 1,
                                     &instruction_ip, &advanced)) {
        vdm_advance_instruction(frame, instruction_ip, 1, advanced);
        frame->eflags &= ~EFLAGS_IF;
    } else if (vdm_match_instruction(frame, sti_opcode, 1,
                                     &instruction_ip, &advanced)) {
        vdm_advance_instruction(frame, instruction_ip, 1, advanced);
        frame->eflags |= EFLAGS_IF;
    } else if (vdm_match_instruction(frame, pushfd_opcode, 2,
                                     &instruction_ip, &advanced)) {
        vdm_advance_instruction(frame, instruction_ip, 2, advanced);
        if (!vdm_guest_push32(frame, frame->eflags)) {
            vdm_abort_gp(frame);
            return 1;
        }
    } else if (vdm_match_instruction(frame, popfd_opcode, 2,
                                     &instruction_ip, &advanced)) {
        uint32_t flags;
        vdm_advance_instruction(frame, instruction_ip, 2, advanced);
        if (!vdm_guest_pop32(frame, &flags)) {
            vdm_abort_gp(frame);
            return 1;
        }
        vdm_guest_set_flags(frame, flags);
    } else if (vdm_match_instruction(frame, iretd_opcode, 2,
                                     &instruction_ip, &advanced)) {
        vdm_advance_instruction(frame, instruction_ip, 2, advanced);
        if (!vdm_emulate_iret(frame, 1)) {
            vdm_abort_gp(frame);
            return 1;
        }
    } else if (vdm_match_instruction(frame, pushf_opcode, 1,
                                     &instruction_ip, &advanced)) {
        vdm_advance_instruction(frame, instruction_ip, 1, advanced);
        if (!vdm_guest_push16(frame, (uint16_t)frame->eflags)) {
            vdm_abort_gp(frame);
            return 1;
        }
    } else if (vdm_match_instruction(frame, popf_opcode, 1,
                                     &instruction_ip, &advanced)) {
        uint16_t flags;
        vdm_advance_instruction(frame, instruction_ip, 1, advanced);
        if (!vdm_guest_pop16(frame, &flags)) {
            vdm_abort_gp(frame);
            return 1;
        }
        vdm_guest_set_flags(frame, flags);
    } else if (vdm_match_instruction(frame, iret_opcode, 1,
                                     &instruction_ip, &advanced)) {
        vdm_advance_instruction(frame, instruction_ip, 1, advanced);
        if (!vdm_emulate_iret(frame, 0)) {
            vdm_abort_gp(frame);
            return 1;
        }
    } else if (vdm_match_instruction(frame, hlt_opcode, 1,
                                     &instruction_ip, &advanced)) {
        vdm_advance_instruction(frame, instruction_ip, 1, advanced);
    } else if (vdm_emulate_io(frame, &instruction_ip, &instruction_length)) {
        vdm_advance_instruction(frame, instruction_ip, instruction_length, 0);
    } else {
        vdm_abort_gp(frame);
        return 1;
    }

vm86_handled:
    vdm_virtual_if = (frame->eflags & EFLAGS_IF) ? 1 : 0;
    frame->eflags &= ~EFLAGS_IF;
    if (vdm_gp_trap_count <= 8) {
        SerialPutString("[VDM] Resume frame cs:eip=");
        SerialPrintHex(frame->cs);
        SerialPutString(":");
        SerialPrintHex(frame->eip);
        SerialPutString(" flags=");
        SerialPrintHex(frame->eflags);
        SerialPutString(" ss:sp=");
        SerialPrintHex(frame->ss);
        SerialPutString(":");
        SerialPrintHex(frame->esp);
        SerialPutString(" done=");
        SerialPrintDec(vdm.done);
        SerialPutString(" stop=");
        SerialPrintDec(vdm.stop_requested);
        SerialPutString(" kernel-ret=");
        SerialPrintHex(*(uint32_t *)(uintptr_t)(vdm_resume_esp + 20));
        SerialPutString("\r\n");
    }
    if (vdm.done || vdm.stop_requested) {
        vdm.done = 1;
        return 1;
    }
    if ((vdm_gp_trap_count % VDM_YIELD_INTERVAL) == 0)
        vdm_yield_from_trap();
    return 0;
}

void vdm_exception_handler(uint32_t vector, uint32_t error,
                          uint32_t eip, uint32_t cs)
{
    SerialPutString("[VDM] Guest exception vector=");
    SerialPrintDec(vector);
    SerialPutString(" error=");
    SerialPrintHex(error);
    SerialPutString(" cs:eip=");
    SerialPrintHex(cs);
    SerialPutString(":");
    SerialPrintHex(eip);
    SerialPutString("\r\n");
    vdm.error = VDM_ERROR_FORMAT;
    vdm_dos_exit(1);
}

int vdm_is_in_vm86(void)
{
    return vdm.in_vm86;
}

void vdm_host_exception_handler(uint32_t vector, uint32_t error,
                                uint32_t eip, uint32_t cs, uint32_t eflags)
{
    SerialPutString("[VDM] Host #UD during DOS session error=");
    SerialPrintHex(error);
    SerialPutString(" cs:eip=");
    SerialPrintHex(cs);
    SerialPutString(":");
    SerialPrintHex(eip);
    SerialPutString(" eflags=");
    SerialPrintHex(eflags);
    SerialPutString("\r\n");
    vdm.error = VDM_ERROR_FORMAT;
    vdm_dos_exit(vector);
}

uint32_t vdm_init(void)
{
    memset(&vdm, 0, sizeof(vdm));
    vdm.done = 1;
    vdm_initialized = 1;
    return VDM_SUCCESS;
}

void vdm_start(void)
{
    SerialPutString("[VDM] Start DOS images through the process executor\r\n");
}

int VdmExecuteFile(const char *path, const char *command_line)
{
    uint8_t *file = 0;
    uint32_t file_size = 0;
    uint32_t error;
    VDM_START_CONTEXT context;
    uint32_t i;

    if (!vdm_initialized && vdm_init() != VDM_SUCCESS)
        return -(int)VDM_ERROR_FORMAT;
    if (!path || !*path) return -(int)VDM_ERROR_NOT_FOUND;
    if (vdm.active) return -(int)VDM_ERROR_BUSY;

    SerialPutString("[VDM] Launch requested: ");
    SerialPutString(path);
    SerialPutString("\r\n");
    vdm.active = 1;
    vdm.done = 0;
    vdm.stop_requested = 0;
    vdm.exit_code = 0;
    vdm.error = VDM_SUCCESS;
    vdm_gp_trap_count = 0;
    vdm_virtual_if = 1;
    memset(vdm_io_ports, 0, sizeof(vdm_io_ports));
    vdm.key_read = vdm.key_write = 0;
    memset(vdm.files, 0, sizeof(vdm.files));
    for (i = 0; i < VDM_SCREEN_ROWS; i++)
        memset(vdm.screen[i], ' ', VDM_SCREEN_COLUMNS);
    vdm.cursor_x = vdm.cursor_y = 0;
    vdm.screen_generation++;

    if (!CdfsReadFile(path, &file, &file_size)) {
        SerialPutString("[VDM] DOS executable not found\r\n");
        error = VDM_ERROR_NOT_FOUND;
        goto finish;
    }
    {
        uint8_t *target_data = file;
        file = 0;
        error = vdm_setup_dos_kernel(path, command_line, target_data,
                                     file_size, &context);
    }
    if (error != VDM_SUCCESS) {
        SerialPutString("[VDM] Could not initialize FreeDOS kernel, error=");
        SerialPrintDec(error);
        SerialPutString("\r\n");
        goto finish;
    }
    file = 0;

    vdm_install_interrupt_vectors();
    IdtSetKernelStack((uint32_t)(uintptr_t)
                      (vdm_exception_stack + sizeof(vdm_exception_stack)));
    vdm_resume_esp = 0;
    vdm.in_vm86 = 1;
    vdm_enter_vm86(&context);
    vdm.in_vm86 = 0;
    vdm_resume_esp = 0;
    SerialPutString("[VDM] Returned from VM86 entry\r\n");
    vdm_restore_interrupt_vectors();
    if (vdm.error != VDM_SUCCESS) {
        error = vdm.error;
        SerialPutString("[VDM] FreeDOS stopped with VDM error=");
        SerialPrintDec(error);
        SerialPutString("\r\n");
    } else {
        SerialPutString("[VDM] FreeDOS kernel returned, exit code=");
        SerialPrintDec(vdm.exit_code);
        SerialPutString("\r\n");
    }

finish:
    if (file) kfree(file);
    vdm_disk_clear();
    for (i = 0; i < VDM_HANDLE_COUNT; i++) {
        if (vdm.files[i].data) kfree(vdm.files[i].data);
        memset(&vdm.files[i], 0, sizeof(vdm.files[i]));
    }
    vdm.guest_base = 0;
    vdm.guest_size = 0;
    vdm.done = 1;
    vdm.in_vm86 = 0;
    vdm.active = 0;
    return error == VDM_SUCCESS ? (int)vdm.exit_code : -(int)error;
}

int VdmIsDone(void)
{
    return vdm.done;
}

void VdmRequestStop(void)
{
    vdm.stop_requested = 1;
}

void VdmInjectKey(uint8_t scancode, char ascii, int pressed)
{
    uint32_t next;
    if (!pressed || !vdm.active) return;
    if (ascii == '\n') ascii = '\r';
    next = vdm.key_write + 1;
    if (next - vdm.key_read > VDM_KEY_COUNT) return;
    vdm.keys[vdm.key_write % VDM_KEY_COUNT].ascii = ascii;
    vdm.keys[vdm.key_write % VDM_KEY_COUNT].scancode = scancode;
    vdm.key_write = next;
}

void VdmWriteConsole(const char *text)
{
    if (!text) return;
    while (*text) vdm_console_put(*text++);
}

void VdmReadConsole(char *buffer, uint32_t capacity)
{
    uint32_t row, amount;
    if (!buffer || !capacity) return;
    amount = capacity < VDM_SCREEN_ROWS * (VDM_SCREEN_COLUMNS + 1) ?
             capacity : VDM_SCREEN_ROWS * (VDM_SCREEN_COLUMNS + 1);
    for (row = 0; row < VDM_SCREEN_ROWS && row * (VDM_SCREEN_COLUMNS + 1) < amount; row++) {
        uint32_t start = row * (VDM_SCREEN_COLUMNS + 1);
        uint32_t count = amount - start;
        if (count > VDM_SCREEN_COLUMNS) count = VDM_SCREEN_COLUMNS;
        memcpy(buffer + start, vdm.screen[row], count);
        if (start + VDM_SCREEN_COLUMNS < amount)
            buffer[start + VDM_SCREEN_COLUMNS] = '\0';
    }
    if (amount < capacity) buffer[amount] = 0;
}

uint32_t VdmGetConsoleGeneration(void)
{
    return vdm.screen_generation;
}

#else

uint32_t vdm_init(void) { return VDM_ERROR_FORMAT; }
void vdm_start(void) {}
int VdmExecuteFile(const char *path, const char *command_line)
{
    (void)path;
    (void)command_line;
    return -VDM_ERROR_FORMAT;
}
int VdmIsDone(void) { return 1; }
int vdm_is_in_vm86(void) { return 0; }
void VdmRequestStop(void) {}
void VdmInjectKey(uint8_t scancode, char ascii, int pressed)
{
    (void)scancode;
    (void)ascii;
    (void)pressed;
}
void VdmWriteConsole(const char *text) { (void)text; }
void VdmReadConsole(char *buffer, uint32_t capacity)
{
    if (buffer && capacity) buffer[0] = 0;
}
uint32_t VdmGetConsoleGeneration(void) { return 0; }
int vdm_gp_handler(uint32_t *frame)
{
    (void)frame;
    return 0;
}
void vdm_exception_handler(uint32_t vector, uint32_t error,
                           uint32_t eip, uint32_t cs)
{
    (void)vector;
    (void)error;
    (void)eip;
    (void)cs;
}
void vdm_host_exception_handler(uint32_t vector, uint32_t error,
                                uint32_t eip, uint32_t cs, uint32_t eflags)
{
    (void)vector;
    (void)error;
    (void)eip;
    (void)cs;
    (void)eflags;
}

#endif
