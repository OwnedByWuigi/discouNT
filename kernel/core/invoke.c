#include <stdint.h>
#include "core/invoke.h"

int KeInvokeMain(void *entry, void *stack, uint32_t stack_size) {
    typedef int (*ENTRY)(void);
    (void)stack;
    (void)stack_size;
    return entry ? ((ENTRY)entry)() : -1;
}

int KeInvokeMainArgs(void *entry, const char *image_path, const char *command_line,
                     void *stack, uint32_t stack_size) {
    typedef int (*ENTRY)(int, char **);
    char buffer[256];
    char *argv[32];
    int argc = 1;
    int i = 0;
    (void)stack;
    (void)stack_size;
    if (!entry) return -1;
    argv[0] = (char *)(image_path ? image_path : "");
    while (command_line && command_line[i] && i < (int)sizeof(buffer) - 1) {
        buffer[i] = command_line[i];
        i++;
    }
    buffer[i] = 0;
    i = 0;
    while (buffer[i] && argc < 31) {
        char quote = 0;
        while (buffer[i] == ' ' || buffer[i] == '\t') i++;
        if (!buffer[i]) break;
        if (buffer[i] == '\"' || buffer[i] == '\'') quote = buffer[i++];
        argv[argc++] = &buffer[i];
        while (buffer[i] && ((quote && buffer[i] != quote) ||
                             (!quote && buffer[i] != ' ' && buffer[i] != '\t'))) i++;
        if (buffer[i]) buffer[i++] = 0;
    }
    argv[argc] = 0;
    return ((ENTRY)entry)(argc, argv);
}

int KeInvokeWMain(void *entry, const char *image_path, const uint16_t *command_line,
                  void *stack, uint32_t stack_size) {
    typedef int (*ENTRY)(int, uint16_t **);
    uint16_t buffer[256];
    uint16_t *argv[32];
    uint16_t image[256];
    int argc = 1, i = 0, j;
    (void)stack;
    (void)stack_size;
    if (!entry) return -1;
    for (j = 0; j < 255 && image_path && image_path[j]; j++) image[j] = (uint8_t)image_path[j];
    image[j] = 0;
    argv[0] = image;
    while (command_line && command_line[i] && i < 255) { buffer[i] = command_line[i]; i++; }
    buffer[i] = 0;
    i = 0;
    while (buffer[i] && argc < 31) {
        while (buffer[i] == ' ' || buffer[i] == '\t') i++;
        if (!buffer[i]) break;
        if (buffer[i] == '"' || buffer[i] == '\'') {
            uint16_t quote = buffer[i++];
            argv[argc++] = &buffer[i];
            while (buffer[i] && buffer[i] != quote) i++;
        } else {
            argv[argc++] = &buffer[i];
            while (buffer[i] && buffer[i] != ' ' && buffer[i] != '\t') i++;
        }
        if (buffer[i]) buffer[i++] = 0;
    }
    argv[argc] = 0;
    return ((ENTRY)entry)(argc, argv);
}

int KeInvokeWinMain(void *entry, void *image, const char *command_line,
                    void *stack, uint32_t stack_size) {
    typedef int (*ENTRY)(void *, void *, char *, int);
    static char empty_command_line[1];
    (void)stack;
    (void)stack_size;
    return entry ? ((ENTRY)entry)(image, 0,
                                  (char *)(command_line ? command_line : empty_command_line),
                                  1) : -1;
}

int KeInvokeWWinMain(void *entry, void *image, const uint32_t *command_line,
                     void *stack, uint32_t stack_size) {
    /* discouNT userland (Explorer included) is compiled with -fshort-wchar,
       so wWinMain's lpCmdLine is a UTF-16LE buffer.  CSRSS stores the command
       line as one ASCII character per 32-bit slot; convert it here so wide
       switches such as /desktop are recognised. */
    typedef int (*ENTRY)(void *, void *, uint16_t *, int);
    uint16_t buffer[256];
    (void)stack;
    (void)stack_size;
    if (!entry) return -1;
    if (command_line) {
        int i;
        for (i = 0; command_line[i] && i < 255; i++) buffer[i] = (uint16_t)command_line[i];
        buffer[i] = 0;
    } else {
        buffer[0] = 0;
    }
    return ((ENTRY)entry)(image, 0, buffer, 1);
}
