/* JSON at the boundary (DESIGN.md section 3): messages and the configuration in, effects out. It allocates and
 * computes but does no I/O. */
#ifndef HELPER_CODEC_H
#define HELPER_CODEC_H

#include "types.h"

typedef enum { DECODED, NOT_JSON, WRONG_VERSION, UNKNOWN_KIND, BAD_FIELD } decode_status;

/* Reads one message into *m, its text in `scratch`. On BAD_FIELD, *why names the field. */
decode_status decode_message(arena *scratch, const char *json, size_t len, message *m, const char **why);

/* Reads the configuration into *p, keeping what it needs in `keep`. False with a reason in *why. */
bool decode_config(arena *keep, arena *scratch, const char *json, size_t len, profile *p, const char **why);

/* {"effects": [...]}, written with malloc for the caller to free; NULL when memory runs out. */
char *encode_effects(arena *scratch, const effects *fx);

#endif
