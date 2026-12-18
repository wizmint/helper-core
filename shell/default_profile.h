/* The terminal shell's profile when none is given: a plain helper with the two version-0 tools. */
#ifndef HELPER_DEFAULT_PROFILE_H
#define HELPER_DEFAULT_PROFILE_H

static const char DEFAULT_CONFIG[] =
    "{\"v\":1,\"profile\":{"
    "\"name\":\"general\","
    "\"system\":\"You are a helpful assistant running on the user's own device.\","
    "\"role\":\"main\",\"context\":8192,\"max_reply_tokens\":1024,\"max_rounds\":8,\"max_repeats\":2,"
    "\"tools\":["
    "{\"name\":\"clock\",\"description\":\"The current date and time.\","
    "\"schema\":{\"type\":\"object\",\"properties\":{}}},"
    "{\"name\":\"calculator\",\"description\":\"Works out an arithmetic expression.\","
    "\"schema\":{\"type\":\"object\",\"properties\":{\"expression\":{\"type\":\"string\","
    "\"description\":\"For example (2 + 3) * 4\"}},\"required\":[\"expression\"]}}"
    "]}}";

#endif
