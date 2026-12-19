#ifndef HELPER_CORE_H
#define HELPER_CORE_H

#ifdef __cplusplus
extern "C" {
#endif

#if defined(_WIN32) && defined(HELPER_CORE_DLL)
#  ifdef HELPER_CORE_BUILD
#    define HELPER_CORE_API __declspec(dllexport)
#  else
#    define HELPER_CORE_API __declspec(dllimport)
#  endif
#else
#  define HELPER_CORE_API
#endif

typedef struct helper_core helper_core;

HELPER_CORE_API helper_core *helper_core_new(const char *config_json, const char **why);

HELPER_CORE_API char *helper_core_send(helper_core *core, const char *message_json);

HELPER_CORE_API int helper_core_compact(helper_core *core);

HELPER_CORE_API void helper_core_free_str(char *text);

HELPER_CORE_API void helper_core_free(helper_core *core);

#ifdef __cplusplus
}
#endif

#endif
