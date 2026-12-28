#ifndef _ARCH_X86_COMPAT_DOS_VDM_VDM_H
#define _ARCH_X86_COMPAT_DOS_VDM_VDM_H

#include <stdint.h>

#define VDM_SUCCESS          0u
#define VDM_ERROR_NOT_FOUND  1u
#define VDM_ERROR_MEDIA      2u
#define VDM_ERROR_MEMORY     3u
#define VDM_ERROR_FORMAT     4u
#define VDM_ERROR_BUSY       5u

#define VDM_SCREEN_COLUMNS 80
#define VDM_SCREEN_ROWS    25

uint32_t vdm_init(void);
void vdm_start(void);
int VdmExecuteFile(const char *path, const char *command_line);
int VdmIsDone(void);
int vdm_is_in_vm86(void);
void VdmRequestStop(void);
void VdmInjectKey(uint8_t scancode, char ascii, int pressed);
void VdmWriteConsole(const char *text);
void VdmReadConsole(char *buffer, uint32_t capacity);
uint32_t VdmGetConsoleGeneration(void);
int vdm_gp_handler(uint32_t *exception_frame);
void vdm_exception_handler(uint32_t vector, uint32_t error,
                           uint32_t eip, uint32_t cs);
void vdm_host_exception_handler(uint32_t vector, uint32_t error,
                               uint32_t eip, uint32_t cs, uint32_t eflags);

#endif
