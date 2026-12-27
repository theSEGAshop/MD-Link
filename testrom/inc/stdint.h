/* inc/stdint.h - <stdint.h> for toolchains without one (SGDK's Windows GCC ships no C library headers).
 *
 * Same types as GCC's own m68k-elf stdint (int32_t = long, like SGDK's s32). It also defines the
 * __intN_t_defined guards that SGDK's types.h checks, so types.h doesn't add its int8_t/int32_t
 * fallback macros. If types.h was somehow seen first, its macros are left alone (no clash).
 * Project includes (-Iinc) are searched before the compiler's, so this one is used everywhere. */
#ifndef MLT_STDINT_H
#define MLT_STDINT_H

#ifndef int8_t
typedef signed char int8_t;
typedef unsigned char uint8_t;
#endif
#ifndef int16_t
typedef short int16_t;
typedef unsigned short uint16_t;
#endif
#ifndef int32_t
typedef long int32_t;
typedef unsigned long uint32_t;
#endif
typedef long long int64_t;
typedef unsigned long long uint64_t;
typedef long intptr_t;
typedef unsigned long uintptr_t;
typedef long long intmax_t;
typedef unsigned long long uintmax_t;

#define __int8_t_defined 1
#define __int16_t_defined 1
#define __int32_t_defined 1

#define INT8_MIN   (-128)
#define INT8_MAX   127
#define UINT8_MAX  255
#define INT16_MIN  (-32767 - 1)
#define INT16_MAX  32767
#define UINT16_MAX 65535
#define INT32_MIN  (-2147483647L - 1)
#define INT32_MAX  2147483647L
#define UINT32_MAX 4294967295UL
#define INT64_MIN  (-9223372036854775807LL - 1)
#define INT64_MAX  9223372036854775807LL
#define UINT64_MAX 18446744073709551615ULL
#define INT8_C(c)   c
#define INT16_C(c)  c
#define INT32_C(c)  c ## L
#define INT64_C(c)  c ## LL
#define UINT8_C(c)  c
#define UINT16_C(c) c
#define UINT32_C(c) c ## UL
#define UINT64_C(c) c ## ULL

#ifdef __m68k__
_Static_assert(sizeof(int32_t) == 4 && sizeof(int16_t) == 2 && sizeof(int64_t) == 8, "stdint shim sizes");
#endif

#endif
