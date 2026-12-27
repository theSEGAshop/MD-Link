/* inc/stdbool.h - <stdbool.h> for toolchains without the compiler's own (SGDK's Windows GCC).
 * Include it after <genesis.h> (the core headers are): SGDK's types.h typedefs its own bool, and
 * already defines true/false as TRUE/FALSE (1/0), which are left as they are. */
#ifndef MLT_STDBOOL_H
#define MLT_STDBOOL_H
#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 202311L
#define bool _Bool
#ifndef true
#define true 1
#endif
#ifndef false
#define false 0
#endif
#endif
#define __bool_true_false_are_defined 1
#endif
