/* helper-core: the whole public interface (DESIGN.md section 3).
 *
 * Messages go in and effects come out as JSON text. The core decides and never does: every effect it returns is
 * for the caller (the shell) to carry out, and the result comes back as another message. Adding a message or an
 * effect kind never changes these functions. Call them from one thread at a time.
 */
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

/* Makes a core from its configuration: the helper profile (system prompt, tools, limits). Returns NULL when the
 * configuration is not valid; `why`, when given, then points at a reason that lives as long as the program. */
HELPER_CORE_API helper_core *helper_core_new(const char *config_json, const char **why);

/* Gives the core one message and returns {"effects": [...]}, the effects to carry out in order. A message that
 * cannot be read gets an "error" effect and changes nothing. NULL only when no memory at all is left. */
HELPER_CORE_API char *helper_core_send(helper_core *core, const char *message_json);

/* Gives back the memory the core no longer uses, now. The core also does this by itself as it grows; a shell can
 * call it at a quiet moment, such as after a turn. False when there was not enough memory to do it: nothing changed. */
HELPER_CORE_API int helper_core_compact(helper_core *core);

/* Frees what helper_core_send returned. */
HELPER_CORE_API void helper_core_free_str(char *text);

HELPER_CORE_API void helper_core_free(helper_core *core);

#ifdef __cplusplus
}
#endif

#endif
