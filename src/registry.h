#ifndef HELPER_REGISTRY_H
#define HELPER_REGISTRY_H

#include "types.h"

const registry_entry *registry_find(const registry_entry *entries, size_t n, const model_identity *id);

#endif
