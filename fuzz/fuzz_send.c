#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "default_profile.h"
#include "helper_core.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    char *text = malloc(size + 1);
    if (text == NULL)
        abort();
    memcpy(text, data, size);
    text[size] = '\0';
    char *line = text;
    helper_core *core = NULL;
    if (strncmp(line, "#config ", 8) == 0) {
        char *end = strchr(line, '\n');
        if (end != NULL)
            *end = '\0';
        const char *why = NULL;
        core = helper_core_new(line + 8, &why);
        if (core == NULL && why == NULL)
            abort();
        line = end != NULL ? end + 1 : line + strlen(line);
    }
    if (core == NULL)
        core = helper_core_new(DEFAULT_CONFIG, NULL);
    if (core == NULL)
        abort();
    for (;;) {
        char *end = strchr(line, '\n');
        if (end != NULL)
            *end = '\0';
        char *result = helper_core_send(core, line);
        if (result == NULL)
            abort();
        helper_core_free_str(result);
        (void)helper_core_compact(core);
        if (end == NULL)
            break;
        line = end + 1;
    }
    free(text);
    helper_core_free(core);
    return 0;
}
