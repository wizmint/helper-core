/* Finding a model in the app's registry by the identity in its GGUF header. Pure. */
#ifndef HELPER_REGISTRY_H
#define HELPER_REGISTRY_H

#include "types.h"

/* The entry for the model with this identity, or NULL when the registry does not know it. */
const registry_entry *registry_find(const registry_entry *entries, size_t n, const model_identity *id);

#endif
