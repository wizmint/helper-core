/* Giving memory back: a copy of a state's live part in fresh memory. Pure. */
#ifndef HELPER_COMPACT_H
#define HELPER_COMPACT_H

#include "types.h"

/* Copies what `in` still uses into `into`, as *out: the same state, pointing only into `into`, so the arena `in`
 * pointed into can be given back. Turns older than what is sent to the model (cut by the context, rule 10) are left
 * behind. False when `into` ran out of memory; *out is then not to be used. */
bool core_compact(const core_state *in, arena *into, core_state *out);

#endif
