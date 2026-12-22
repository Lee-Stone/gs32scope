#ifndef GS32SCOPE_RECORDER_H
#define GS32SCOPE_RECORDER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fixed ISR calling period in nanoseconds (50000 = 50 us / 20 kHz) */
#ifndef GS32SCOPE_REC_TIMEBASE_NS
#define GS32SCOPE_REC_TIMEBASE_NS    50000u
#endif

/* Target RAM capture buffer size in bytes */
#ifndef GS32SCOPE_REC_BUFFER_SIZE
#define GS32SCOPE_REC_BUFFER_SIZE    8192u
#endif

/* Maximum number of simultaneously recorded variables (1..16) */
#ifndef GS32SCOPE_REC_MAX_VARS
#define GS32SCOPE_REC_MAX_VARS       8u
#endif

/* Enable floating-point trigger comparison (1 = enabled, 0 = integer only) */
#ifndef GS32SCOPE_REC_FLOAT_SUPPORT
#define GS32SCOPE_REC_FLOAT_SUPPORT  1u
#endif

/* Call at the end of the fixed-period high-speed ISR (avoid preemption) */
void GS32Scope_recorderStep(void);

#ifdef __cplusplus
}
#endif

#endif
