#ifndef HELPER_RECLAIM_H
#define HELPER_RECLAIM_H

#include "types.h"

bool core_reclaim(const core_state *in, arena *into, core_state *out);

#endif
