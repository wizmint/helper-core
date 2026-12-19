#ifndef HELPER_CODEC_H
#define HELPER_CODEC_H

#include "types.h"

typedef enum { DECODED, NOT_JSON, WRONG_VERSION, UNKNOWN_KIND, BAD_FIELD } decode_status;

decode_status decode_message(arena *scratch, const char *json, size_t len, message *m, const char **why);

bool decode_config(arena *keep, arena *scratch, const char *json, size_t len, profile *p, const char **why);

char *encode_effects(arena *scratch, const effects *fx);

#endif
