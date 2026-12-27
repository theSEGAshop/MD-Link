/* inc/string.h - <string.h> for the portable core modules (physics.c) under SGDK.
 *
 * SGDK puts its own string.h on the include path, and that header needs SGDK's types.h, which
 * clashes with the <stdbool.h> the core uses (SGDK typedefs its own bool). The core only needs
 * memset, which libmd provides (memory.h: void memset(void *to, u8 value, u16 len)), so a core
 * file gets just that declaration, with standard types.
 *
 * Project includes (-Iinc) are searched before SGDK's, so SGDK headers that include "string.h"
 * from a subdirectory (e.g. ext/console.h) can land here too: once SGDK's types.h has been seen
 * we simply hand over to SGDK's real string.h. */
#ifdef _TYPES_H_
#include_next <string.h>
#else
#ifndef MLT_CORE_STRING_H
#define MLT_CORE_STRING_H

#include <stdint.h>

void memset(void *to, uint8_t value, uint16_t len);
void memcpy(void *to, const void *from, uint16_t len);

#endif
#endif
