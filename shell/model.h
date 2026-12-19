#ifndef HELPER_MODEL_H
#define HELPER_MODEL_H

#include <signal.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct helper_model helper_model;

typedef struct {
    unsigned given;
    double temperature;
    double top_p;
    long top_k;
    double min_p;
    double presence_penalty;
} model_sampling;

typedef struct {
    uint64_t bytes;
    long ctx_max;
    uint64_t kv_per_token;
    const char *kind;
    model_sampling sampling;
    char basename[128];
    char size_label[32];
    char finetune[64];
} model_info;

int model_inspect(const char *path, model_info *out);

helper_model *model_load(const char *path, int context, char *err, size_t errlen);
void model_free(helper_model *m);

void model_clear_cache(helper_model *m);

typedef enum { GENERATE_DONE, GENERATE_STOPPED, GENERATE_FAILED } generate_status;

typedef void (*generate_progress)(void *ctx, const char *reasoning, const char *text, int tokens, int read,
                                  int to_read);

typedef struct {
    int prompt_tokens;
    int too_long;
    int cut_off;
} generate_info;

generate_status model_generate(helper_model *m, const char *request_json, int max_tokens,
                               const model_sampling *sampling, int think, volatile sig_atomic_t *stop,
                               generate_progress progress, void *ctx, char **reply, generate_info *info, char *err,
                               size_t errlen);

#ifdef __cplusplus
}
#endif

#endif
