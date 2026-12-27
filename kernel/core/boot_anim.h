#ifndef BOOT_ANIM_H
#define BOOT_ANIM_H

typedef enum {
    BOOT_ANIM_STATE_OPENING = 0,
    BOOT_ANIM_STATE_LOADING,
    BOOT_ANIM_STATE_CLOSING,
    BOOT_ANIM_STATE_DONE
} BOOT_ANIM_STATE;

void BootAnimSetDebugMode(int enabled);
void BootAnimInit(void *mb_info_ptr);
void BootAnimStep(BOOT_ANIM_STATE state);
void BootAnimWaitCompletion(void);

#endif
