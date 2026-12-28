// kernel/core/ke.h
#ifndef KE_H
#define KE_H
#include <stdint.h>
#include "ob/object.h"

typedef enum {
    THREAD_READY = 0,
    THREAD_RUNNING,
    THREAD_WAITING,
    THREAD_TERMINATED
} THREAD_STATE;

#define TARGET_CORE_ANY          0xFFFFFFFFU
#define TARGET_CORE_KERNEL       0U   /* Core 0: Kernel loops & services */
#define TARGET_CORE_USERAPP      1U   /* Core 1: Front-end applications */
#define TARGET_CORE_APP_THREADS  2U   /* Core 2+: App background threads */

typedef struct _THREAD {
    HANDLE handle;
    THREAD_STATE state;
    uint32_t priority;
    void *stack;
    uint32_t stack_size;
    uintptr_t entry_point;
    uintptr_t entry_arg;
    uintptr_t context_esp;
    uintptr_t context_ebx;
    uintptr_t context_esi;
    uintptr_t context_edi;
    uintptr_t context_ebp;
    uintptr_t context_r12;
    uintptr_t context_r13;
    uintptr_t context_r14;
    uintptr_t context_r15;
    uintptr_t context_r16;
    uintptr_t context_r17;
    uintptr_t context_ra;
    uint32_t wait_handle;
    uint32_t target_core;
    struct _THREAD *next;
} THREAD;

typedef struct _PROCESS {
    char name[MAX_NAME_LEN];
    HANDLE handle_table[32];
    uint32_t handle_count;
    THREAD *main_thread;
    THREAD *thread_list;
} PROCESS;

typedef struct _MUTEX {
    uint32_t locked;
    THREAD *owner;
} MUTEX;

typedef struct _EVENT {
    uint32_t signaled;
    uint32_t manual_reset;
} EVENT;

void KeInit(void);
void KeAttachCurrentThread(const char *name);
THREAD *KeGetCurrentThread(void);
HANDLE KeCreateThread(void (*entry)(void *), void *arg, uint32_t stack_size);
HANDLE KeCreateThreadEx(void (*entry)(void *), void *arg, uint32_t stack_size, uint32_t target_core);
uint32_t KeGetProcessorCount(void);
HANDLE KeCreateProcess(const char *name);
void KeTerminateThread(HANDLE thread_handle);
void KeYield(void);
HANDLE KeCreateMutex(void);
void KeWaitMutex(HANDLE mutex_handle);
void KeReleaseMutex(HANDLE mutex_handle);
HANDLE KeCreateEvent(uint32_t manual_reset);
void KeSetEventHandle(HANDLE event_handle);
void KeResetEventHandle(HANDLE event_handle);
void KeWaitEvent(HANDLE event_handle);
uint32_t KeGetSchedulerTicks(void);
void KeStartScheduler(void);
#endif
