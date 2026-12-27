/* inc/stdarg.h - <stdarg.h> for toolchains without the compiler's own (SGDK's Windows GCC).
 * After <genesis.h> (SGDK's string.h already has va_list and va_start/va_arg/va_end when newlib is
 * off) this adds nothing; on its own it gives the compiler's builtin va_list. In this project it is
 * only included after <genesis.h> (src/minifmt.h). */
#ifndef MLT_STDARG_H
#define MLT_STDARG_H
#ifndef _STRING_H_
typedef __builtin_va_list va_list;
#define va_start(v,l) __builtin_va_start(v,l)
#define va_end(v) __builtin_va_end(v)
#define va_arg(v,l) __builtin_va_arg(v,l)
#define va_copy(d,s) __builtin_va_copy(d,s)
#endif
#endif
