#ifndef GS32SCOPE_FIRMWARE_H
#define GS32SCOPE_FIRMWARE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef GS32SCOPE_MAX_VARIABLES
#define GS32SCOPE_MAX_VARIABLES 10
#endif

typedef struct
{
	const volatile void *address;
	size_t size;
	bool writable;
} GS32Scope_Region;

/* The region table must remain valid while receiving bytes. */
void GS32Scope_init(const GS32Scope_Region *regions, size_t count);
void GS32Scope_resetReceiver(void);
void GS32Scope_receiveByte(uint8_t byte);

/* Implement in the project. Send or copy the data before returning. */
void GS32Scope_send(const uint8_t *data, size_t count);

#ifdef __cplusplus
}
#endif

#endif
