/* Running a model through llama.cpp, for the terminal shell (DESIGN.md section 5: shell work). The core never sees
 * this: the shell calls it to carry out load_model and call_model effects. */
#ifndef HELPER_MODEL_H
#define HELPER_MODEL_H

#include <signal.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct helper_model helper_model;

/* Sampling settings. In model_info, `given` says which ones the file has (1 temperature, 2 top_p, 4 top_k, 8 min_p,
 * 16 presence_penalty);
 * for model_generate, all four are set, as the core's call_model gives them. */
typedef struct {
    unsigned given;
    double temperature;
    double top_p;
    long top_k;
    double min_p;
    double presence_penalty;
} model_sampling;

/* What the inventory needs to know about a model file, read from its GGUF header without loading it. */
typedef struct {
    uint64_t bytes;          /* the file's size */
    long ctx_max;            /* the context it was trained for; 0 when unknown */
    uint64_t kv_per_token;   /* context memory per token at 16 bits, counting every layer as attention */
    const char *kind;        /* "chat", or "embedding" or "projector" for files that cannot hold a conversation */
    model_sampling sampling; /* what its makers recommend (general.sampling.*), as far as the file says */
    char basename[128];      /* which model it is: general.basename, size_label, finetune; "" when not given */
    char size_label[32];
    char finetune[64];
} model_info;

/* 0 when the file is not a GGUF model. */
int model_inspect(const char *path, model_info *out);

/* NULL on failure, with a reason in err. */
helper_model *model_load(const char *path, int context, char *err, size_t errlen);
void model_free(helper_model *m);

/* Empties the model's memory of what it was sent, so nothing of a finished conversation stays in it. */
void model_clear_cache(helper_model *m);

typedef enum { GENERATE_DONE, GENERATE_STOPPED, GENERATE_FAILED } generate_status;

/* What the reply has added since the last call, as it is generated, for showing only: tool calls are left out, and
 * the finished reply decides. Either text may be empty. */
typedef void (*generate_progress)(void *ctx, const char *reasoning, const char *text, int tokens);

/* Runs one call_model request: `request_json` is the effect's "request" object. On GENERATE_DONE, *reply is a JSON
 * object with "parts", "tool_calls" and "tokens" for a model_replied message, to free with free(). `stop` is checked
 * between tokens. `think` lets reasoning models reason. */
generate_status model_generate(helper_model *m, const char *request_json, int max_tokens,
                               const model_sampling *sampling, int think, volatile sig_atomic_t *stop,
                               generate_progress progress, void *ctx, char **reply, char *err, size_t errlen);

#ifdef __cplusplus
}
#endif

#endif
