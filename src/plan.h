#ifndef HELPER_PLAN_H
#define HELPER_PLAN_H

#include "types.h"

bool plan_model(const hardware *hw, const model_entry *models, size_t nmodels, const bool *failed,
                long wanted_context, model_plan *out);

#endif
