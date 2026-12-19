#ifndef HELPER_UPDATE_H
#define HELPER_UPDATE_H

#include "types.h"

typedef struct {
    arena *keep;
    arena *scratch;
} core_memory;

void core_init(core_state *state, const profile *p);

bool core_update(const core_state *state, const message *m, core_memory mem, core_state *out, effects *fx);

#endif
