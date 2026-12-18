/* The core: update(state, message) -> (state, effects) (DESIGN.md section 2). */
#ifndef HELPER_UPDATE_H
#define HELPER_UPDATE_H

#include "types.h"

typedef struct {
    arena *keep;      /* only grows: what states point at lives here */
    arena *scratch;   /* lives for one message */
} core_memory;

/* A state for a profile, before any message. */
void core_init(core_state *state, const profile *p);

/* The state after `m`, in *out, and the effects to carry out, in *fx. Pure: no I/O, no clock, no threads, no
 * randomness; the same state and message always give the same result. False when memory ran out, and *out and *fx
 * are then not to be used: the caller keeps `state`. */
bool core_update(const core_state *state, const message *m, core_memory mem, core_state *out, effects *fx);

#endif
