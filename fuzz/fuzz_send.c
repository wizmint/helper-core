/* Feeds the core arbitrary bytes through its public interface (DESIGN.md section 9). Any crash, leak or undefined
 * behavior the sanitizers see is a failure.
 *
 * An input is lines. When the first line starts with "#config ", the rest of it is the core's configuration (as a
 * --config file holds); a configuration the core refuses is fine, and the core then starts with the default one.
 * Every other line is a message. After each message the core's memory is compacted, as the tests do with
 * --compact: the core does it by itself only past 4 MB, which inputs this small never reach. */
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
            abort();   /* a refusal always says why */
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
