/* Version 0 of the plan: the largest installed model that can hold a conversation whose weights, context memory and working buffers fit in the
 * memory left to it, at the context the profile wants or, failing that, at a shorter one down to MIN_CONTEXT.
 * The reserves are the lab's (localai/models/fit.py); the rest of fit.py (GPU and RAM split, MoE and hybrid models,
 * speed) comes over in later passes. */
#include "plan.h"

#define GB ((uint64_t)1 << 30)

enum { MIN_CONTEXT = 2048 };

static const uint64_t BUFFERS = 3 * GB / 2;      /* llama.cpp's working buffers at their peak */
static const uint64_t GPU_RESERVE = 4 * GB / 5;  /* what the desktop and the driver keep of a separate GPU */

/* What the system and other programs keep of RAM: 2 GB + 12%, at least 2 GB and at most 8 GB (fit.py). */
static uint64_t ram_reserve(uint64_t ram)
{
    uint64_t reserve = 2 * GB + ram / 100 * 12;
    return reserve > 8 * GB ? 8 * GB : reserve;
}

static uint64_t room(const hardware *hw)
{
    if (hw->gpu > GPU_RESERVE)
        return hw->gpu - GPU_RESERVE;
    uint64_t reserve = ram_reserve(hw->ram);
    return hw->ram > reserve ? hw->ram - reserve : 0;
}

/* The longest context, at most `wanted`, at which the model fits in `space`; 0 when it does not fit at all. */
static long fitting_context(const model_entry *m, uint64_t space, long wanted)
{
    long ctx = wanted;
    if (m->ctx_max > 0 && ctx > m->ctx_max)
        ctx = m->ctx_max;
    long floor = ctx < MIN_CONTEXT ? ctx : MIN_CONTEXT;
    for (; ctx > 0 && ctx >= floor; ctx /= 2) {
        uint64_t context_bytes = (uint64_t)ctx * m->kv_per_token;
        if (m->bytes <= space && context_bytes <= space - m->bytes && BUFFERS <= space - m->bytes - context_bytes)
            return ctx;
    }
    return 0;
}

bool plan_model(const hardware *hw, const model_entry *models, size_t nmodels, const bool *failed,
                long wanted_context, model_plan *out)
{
    uint64_t space = room(hw);
    bool found = false;
    for (size_t i = 0; i < nmodels; i++) {
        if (failed[i] || models[i].cannot_chat)
            continue;
        long ctx = fitting_context(&models[i], space, wanted_context);
        if (ctx == 0)
            continue;
        if (!found || models[i].bytes > models[out->index].bytes) {
            *out = (model_plan){ .index = i, .name = models[i].name, .path = models[i].path, .context = ctx,
                                 .slots = 1 };
            found = true;
        }
    }
    return found;
}
