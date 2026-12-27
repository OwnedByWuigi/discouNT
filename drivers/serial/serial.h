#ifndef SERIAL_H
#define SERIAL_H
#include <stdint.h>

#define COM1_PORT 0x3F8

void SerialInit(void);
void SerialSetDebugEnabled(int enabled);
int SerialIsDebugEnabled(void);
void SerialSetScreenDebugEnabled(int enabled);
int SerialIsScreenDebugEnabled(void);

/* Structured debug logging with prefixes.
 * Info:  ">> msg"
 * Warn:  "[Warn]: msg"
 * Error: "[ERR]: msg"
 * Sub-service lines go through SerialPutString directly (no prefix). */
void SerialDebugInfo(const char *msg);
void SerialDebugWarn(const char *msg);
void SerialDebugError(const char *msg);

/* Boot animation overlay callback — set by boot_anim to draw text on screen */
typedef void (*SerialScreenOverlayFn)(const char *line);
void SerialSetScreenOverlay(SerialScreenOverlayFn fn);

void SerialPutChar(char c);
void SerialPutString(const char *str);
void SerialPrintHex(uint32_t val);
void SerialPrintDec(uint32_t val);
#endif
