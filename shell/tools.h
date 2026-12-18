/* The terminal shell's built-in tools. Each takes the call's arguments as JSON and writes its answer into out. */
#ifndef HELPER_TOOLS_H
#define HELPER_TOOLS_H

#include <stddef.h>

/* Returns 1 when the tool worked, 0 when out holds what went wrong; -1 when there is no tool by that name. */
int tool_run(const char *name, const char *args_json, char *out, size_t outlen);

#endif
