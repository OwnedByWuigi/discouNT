/* minimal printf replacement
   Note: internally uses intdos to write output,
   Alternately,
   #define TNYPRNTF_EXTERNAL_WRITECHAR and provide your
   own void writechar(char c); implementation
*/

#ifdef NOPRNTF
/* Caller will need to include stdio.h */
#define PRINTF printf
#define VPRINTF vprintf
#define SPRINTF sprintf
#else
#include <stdarg.h>
int Tprintf(const char * fmt, ...);
int Tvprintf(const char * fmt, va_list arg);
int Tsprintf(char *, const char * fmt, ...);
#define PRINTF Tprintf
#define VPRINTF Tvprintf
#define SPRINTF Tsprintf
#endif
