/* The model plan (DESIGN.md section 10): which installed model to load, and how, on this hardware. Pure. */
#ifndef HELPER_PLAN_H
#define HELPER_PLAN_H

#include "types.h"

/* The best model that fits, skipping the ones in `failed`; false when none does. */
bool plan_model(const hardware *hw, const model_entry *models, size_t nmodels, const bool *failed,
                long wanted_context, model_plan *out);

#endif
