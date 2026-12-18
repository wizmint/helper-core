/* Feeds the core arbitrary bytes, one message per line, through its public interface (DESIGN.md section 9). Any
 * crash, leak or undefined behavior the sanitizers see is a failure. */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "default_profile.h"
#include "helper_core.h"

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size)
{
    helper_core *core = helper_core_new(DEFAULT_CONFIG, NULL);
    char *text = malloc(size + 1);
    if (core == NULL || text == NULL)
        abort();
    memcpy(text, data, size);
    text[size] = '\0';
    char *line = text;
    for (;;) {
        char *end = strchr(line, '\n');
        if (end != NULL)
            *end = '\0';
        char *result = helper_core_send(core, line);
        if (result == NULL)
            abort();
        helper_core_free_str(result);
        if (end == NULL)
            break;
        line = end + 1;
    }
    free(text);
    helper_core_free(core);
    return 0;
}
