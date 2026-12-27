#include "hid.h"
#include "input.h"

typedef struct { uint8_t code, extended; } scan_code;
static uint8_t previous_keys[6], previous_modifiers;

static scan_code translate(uint8_t usage) {
    static const uint8_t letters[26] = {
        0x10,0x11,0x12,0x13,0x14,0x15,0x16,0x17,0x18,0x19,
        0x1e,0x1f,0x20,0x21,0x22,0x23,0x24,0x25,0x26,
        0x2c,0x2d,0x2e,0x2f,0x30,0x31,0x32
    };
    if (usage >= 0x04 && usage <= 0x1d) return (scan_code){letters[usage-0x04],0};
    if (usage >= 0x1e && usage <= 0x27) return (scan_code){(uint8_t)(usage-0x1c),0};
    switch (usage) {
    case 0x28: return (scan_code){0x1c,0}; /* enter */
    case 0x29: return (scan_code){0x01,0}; /* escape */
    case 0x2a: return (scan_code){0x0e,0}; /* backspace */
    case 0x2b: return (scan_code){0x0f,0}; /* tab */
    case 0x2c: return (scan_code){0x39,0}; /* space */
    case 0x2d: return (scan_code){0x0c,0}; /* - */
    case 0x2e: return (scan_code){0x0d,0}; /* = */
    case 0x2f: return (scan_code){0x1a,0}; /* [ */
    case 0x30: return (scan_code){0x1b,0}; /* ] */
    case 0x31: return (scan_code){0x2b,0}; /* backslash */
    case 0x33: return (scan_code){0x27,0}; /* ; */
    case 0x34: return (scan_code){0x28,0}; /* ' */
    case 0x35: return (scan_code){0x29,0}; /* ` */
    case 0x36: return (scan_code){0x33,0}; /* , */
    case 0x37: return (scan_code){0x34,0}; /* . */
    case 0x38: return (scan_code){0x35,0}; /* / */
    case 0x39: return (scan_code){0x3a,0}; /* caps lock */
    case 0x3a: return (scan_code){0x3b,0};
    case 0x3b: return (scan_code){0x3c,0};
    case 0x3c: return (scan_code){0x3d,0};
    case 0x3d: return (scan_code){0x3e,0};
    case 0x3e: return (scan_code){0x3f,0};
    case 0x3f: return (scan_code){0x40,0};
    case 0x40: return (scan_code){0x41,0};
    case 0x41: return (scan_code){0x42,0};
    case 0x42: return (scan_code){0x43,0};
    case 0x43: return (scan_code){0x44,0}; /* F10 */
    case 0x44: return (scan_code){0x57,0}; /* F11 */
    case 0x45: return (scan_code){0x58,0}; /* F12 */
    case 0x47: return (scan_code){0x46,0}; /* scroll lock */
    case 0x49: return (scan_code){0x52,1}; /* insert */
    case 0x4a: return (scan_code){0x47,1}; /* home */
    case 0x4b: return (scan_code){0x49,1}; /* page up */
    case 0x4c: return (scan_code){0x53,1}; /* delete */
    case 0x4d: return (scan_code){0x4f,1}; /* end */
    case 0x4e: return (scan_code){0x51,1}; /* page down */
    case 0x4f: return (scan_code){0x4d,1}; /* right */
    case 0x50: return (scan_code){0x4b,1}; /* left */
    case 0x51: return (scan_code){0x50,1}; /* down */
    case 0x52: return (scan_code){0x48,1}; /* up */
    case 0x53: return (scan_code){0x45,0}; /* num lock */
    case 0x54: return (scan_code){0x35,1}; /* keypad / */
    case 0x55: return (scan_code){0x37,0}; /* keypad * */
    case 0x56: return (scan_code){0x4a,0}; /* keypad - */
    case 0x57: return (scan_code){0x4e,0}; /* keypad + */
    case 0x58: return (scan_code){0x1c,1}; /* keypad enter */
    case 0x59: return (scan_code){0x4f,0};
    case 0x5a: return (scan_code){0x50,0};
    case 0x5b: return (scan_code){0x51,0};
    case 0x5c: return (scan_code){0x4b,0};
    case 0x5d: return (scan_code){0x4c,0};
    case 0x5e: return (scan_code){0x4d,0};
    case 0x5f: return (scan_code){0x47,0};
    case 0x60: return (scan_code){0x48,0};
    case 0x61: return (scan_code){0x49,0};
    case 0x62: return (scan_code){0x52,0};
    case 0x63: return (scan_code){0x53,0}; /* keypad . */
    case 0x64: return (scan_code){0x56,0}; /* non-US \ */
    case 0x65: return (scan_code){0x5d,1}; /* menu */
    default: return (scan_code){0,0};
    }
}

static void inject_scancode(scan_code scan, int pressed) {
    if (!scan.code) return;
    if (scan.extended) InputInjectKeyboardByte(0xE0);
    InputInjectKeyboardByte((uint8_t)(scan.code | (pressed ? 0x00 : 0x80)));
}

static void update_modifiers(uint8_t modifiers) {
    static const struct {
        uint8_t bit, code, extended;
    } modifier_keys[] = {
        { 0x01, 0x1d, 0 }, /* left control */
        { 0x02, 0x2a, 0 }, /* left shift */
        { 0x04, 0x38, 0 }, /* left alt */
        { 0x08, 0x5b, 1 }, /* left gui */
        { 0x10, 0x1d, 1 }, /* right control */
        { 0x20, 0x36, 0 }, /* right shift */
        { 0x40, 0x38, 1 }, /* right alt */
        { 0x80, 0x5c, 1 }  /* right gui */
    };
    uint8_t changed = (uint8_t)(modifiers ^ previous_modifiers);
    if (!changed) return;
    for (uint32_t i = 0; i < sizeof(modifier_keys) / sizeof(modifier_keys[0]); ++i) {
        uint8_t mask = modifier_keys[i].bit;
        if (!(changed & mask)) continue;
        inject_scancode((scan_code){modifier_keys[i].code, modifier_keys[i].extended},
                        (modifiers & mask) != 0);
    }
    previous_modifiers = modifiers;
}

static void submit_key(uint8_t usage, int pressed) {
    scan_code scan = translate(usage);
    inject_scancode(scan, pressed);
}

void usb_hid_reset(void) {
    for (uint32_t i=0;i<6;i++) previous_keys[i]=0;
    previous_modifiers=0;
}

int usb_hid_keyboard_report(const uint8_t *report, uint32_t length) {
    if (!report || length < 8) return 0;
    for (uint32_t i=2;i<8;i++) if (report[i] == 1) return 0; /* rollover */
    update_modifiers(report[0]);
    for (uint32_t i=0;i<6;i++) {
        uint8_t old=previous_keys[i];
        if (old) {
            int found=0;for(uint32_t j=2;j<8;j++)if(report[j]==old){found=1;break;}
            if(!found)submit_key(old,0);
        }
    }
    for (uint32_t i=2;i<8;i++) {
        uint8_t usage=report[i];if(!usage)continue;int found=0;
        for(uint32_t j=0;j<6;j++)if(previous_keys[j]==usage){found=1;break;}
        if(!found)submit_key(usage,1);
    }
    for(uint32_t i=0;i<6;i++)previous_keys[i]=report[i+2];
    return 1;
}

int usb_hid_mouse_report(const uint8_t *report, uint32_t length) {
    if(!report||length<3)return 0;
    /* Feed the shared PS/2 mouse decoder using standard 3-byte packets. */
    uint8_t buttons=(uint8_t)(report[0]&7u);
    uint8_t dx=report[1];
    uint8_t dy=(uint8_t)(-(int8_t)report[2]); /* PS/2 Y is positive up */
    InputInjectMouseByte((uint8_t)(0x08u|buttons));
    InputInjectMouseByte(dx);
    InputInjectMouseByte(dy);
    return 1;
}
