#ifndef GS32SCOPE_H
#define GS32SCOPE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum variables per serial batch read request (3..255) */
#ifndef GS32SCOPE_MAX_VARIABLES
#define GS32SCOPE_MAX_VARIABLES 10u
#endif

typedef struct
{
	const volatile void *address;
	size_t size;
	bool writable;
} GS32Scope_Region;

/* Register memory regions accessible over serial (table must stay valid) */
void GS32Scope_init(const GS32Scope_Region *regions, size_t count);
void GS32Scope_resetReceiver(void);

/* Feed one received byte from the UART RX interrupt handler */
void GS32Scope_receiveByte(uint8_t byte);

/* User-implemented transmit callback (send or copy count bytes before returning) */
void GS32Scope_send(const uint8_t *data, size_t count);

#ifdef __cplusplus
}
#endif

#endif
