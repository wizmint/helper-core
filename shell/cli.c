/* The terminal shell (DESIGN.md section 12). Built with `make chat`, it also has the chat mode (chat_mode.c):
 *
 *   helper chat [--config FILE] [--models DIR] [--registry FILE] [--settings FILE] [--log FILE] [--think]
 *
 * The modes that need no model:
 *
 *   helper drive [--config FILE] [--log FILE] [--compact]
 *       Reads messages from standard input, one JSON object per line, gives each to the core and prints what came
 *       in ("<") and every effect that came out (">"). Blank lines are skipped; lines starting with # are printed as
 *       they are. With --log, every append_log effect is written to FILE: that file is the session's record.
 *
 *   helper replay [--config FILE] LOG
 *       Runs a saved log through a new core and prints the effects, as drive does, leaving out append_log.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>


#include "default_profile.h"
#ifdef HELPER_CHAT
#include "chat_mode.h"
#endif
#include "helper_core.h"
#include "platform.h"
#include "yyjson.h"

static int usage(void)
{
    fputs(
#ifdef HELPER_CHAT
          "usage: helper chat [--config FILE] [--models DIR] [--registry FILE] [--settings FILE] [--log FILE]\n"
          "                   [--think]\n"
          "       helper drive [--config FILE] [--log FILE] [--compact]\n"
#else
          "usage: helper drive [--config FILE] [--log FILE] [--compact]\n"
#endif
          "       helper replay [--config FILE] LOG\n",
          stderr);
    return 2;
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return NULL;
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    while (buf != NULL) {
        n += fread(buf + n, 1, cap - n - 1, f);
        if (n < cap - 1)
            break;
        char *bigger = realloc(buf, cap * 2);
        if (bigger == NULL) {
            free(buf);
            buf = NULL;
            break;
        }
        buf = bigger;
        cap *= 2;
    }
    if (buf != NULL)
        buf[n] = '\0';
    fclose(f);
    return buf;
}

/* One line without its ending, in *buf; false at the end of the input. */
static int read_line(FILE *f, char **buf, size_t *cap)
{
    size_t n = 0;
    for (;;) {
        if (*cap - n < 2) {
            size_t bigger = *cap ? *cap * 2 : 4096;
            char *p = realloc(*buf, bigger);
            if (p == NULL)
                return 0;
            *buf = p;
            *cap = bigger;
        }
        if (fgets(*buf + n, (int)(*cap - n), f) == NULL) {
            if (n == 0)
                return 0;
            break;
        }
        n += strlen(*buf + n);
        if (n > 0 && (*buf)[n - 1] == '\n')
            break;
    }
    while (n > 0 && ((*buf)[n - 1] == '\n' || (*buf)[n - 1] == '\r' || (*buf)[n - 1] == ' '))
        n--;
    (*buf)[n] = '\0';
    return 1;
}

static int is_kind(yyjson_val *effect, const char *kind)
{
    yyjson_val *k = yyjson_obj_get(effect, "kind");
    return k != NULL && yyjson_is_str(k) && strcmp(yyjson_get_str(k), kind) == 0;
}

/* Prints each effect on its own line; writes append_log messages to `log` when there is one. */
static int show_effects(const char *result, int replaying, FILE *log)
{
    yyjson_doc *doc = yyjson_read(result, strlen(result), 0);
    yyjson_val *arr = doc != NULL ? yyjson_obj_get(yyjson_doc_get_root(doc), "effects") : NULL;
    if (arr == NULL || !yyjson_is_arr(arr)) {
        fprintf(stderr, "helper: the core returned something unreadable: %s\n", result);
        yyjson_doc_free(doc);
        return 0;
    }
    size_t i, max;
    yyjson_val *effect;
    yyjson_arr_foreach(arr, i, max, effect) {
        int logging = is_kind(effect, "append_log");
        if (logging && log != NULL) {
            char *message = yyjson_val_write(yyjson_obj_get(effect, "message"), 0, NULL);
            if (message != NULL) {
                fprintf(log, "%s\n", message);
                fflush(log);
                free(message);
            }
        }
        if (logging && replaying)
            continue;
        char *text = yyjson_val_write(effect, 0, NULL);
        if (text != NULL) {
            printf("> %s\n", text);
            free(text);
        }
    }
    yyjson_doc_free(doc);
    return 1;
}

int main(int argc, char **argv)
{
    platform_setup();
    if (argc < 2)
        return usage();
    int replaying = strcmp(argv[1], "replay") == 0, chatting = 0, think = 0;
#ifdef HELPER_CHAT
    chatting = strcmp(argv[1], "chat") == 0;
#endif
    if (!replaying && !chatting && strcmp(argv[1], "drive") != 0)
        return usage();
    const char *config_path = NULL, *log_path = NULL, *replay_path = NULL, *models_dir = "models";
    const char *registry_path = NULL, *settings_path = NULL;
    int compact = 0;
    for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--config") == 0 && i + 1 < argc)
            config_path = argv[++i];
        else if (chatting && strcmp(argv[i], "--models") == 0 && i + 1 < argc)
            models_dir = argv[++i];
        else if (chatting && strcmp(argv[i], "--registry") == 0 && i + 1 < argc)
            registry_path = argv[++i];
        else if (chatting && strcmp(argv[i], "--settings") == 0 && i + 1 < argc)
            settings_path = argv[++i];
        else if (chatting && strcmp(argv[i], "--think") == 0)
            think = 1;
        else if (strcmp(argv[i], "--compact") == 0)
            compact = 1;   /* compact after every message: for the tests, to check it changes nothing */
        else if (!replaying && strcmp(argv[i], "--log") == 0 && i + 1 < argc)
            log_path = argv[++i];
        else if (replaying && replay_path == NULL && argv[i][0] != '-')
            replay_path = argv[i];
        else
            return usage();
    }
    if (replaying && replay_path == NULL)
        return usage();

    char *config = NULL;
    if (config_path != NULL && (config = read_file(config_path)) == NULL) {
        fprintf(stderr, "helper: cannot read %s\n", config_path);
        return 1;
    }
    const char *why = NULL;
    helper_core *core = helper_core_new(config != NULL ? config : DEFAULT_CONFIG, &why);
    free(config);
    if (core == NULL) {
        fprintf(stderr, "helper: the configuration was refused: %s\n", why);
        return 1;
    }
    FILE *in = stdin, *log = NULL;
    if (replaying && (in = fopen(replay_path, "rb")) == NULL) {
        fprintf(stderr, "helper: cannot read %s\n", replay_path);
        helper_core_free(core);
        return 1;
    }
    if (log_path != NULL && (log = fopen(log_path, "ab")) == NULL) {
        fprintf(stderr, "helper: cannot write %s\n", log_path);
        helper_core_free(core);
        return 1;
    }

#ifdef HELPER_CHAT
    if (chatting) {
        /* By default, registry/models.json in the folder above the program's: the repository's, for a build. */
        char beside[4096];
        if (registry_path == NULL) {
            const char *slash = strrchr(argv[0], '/');
            int dir = slash != NULL ? (int)(slash - argv[0]) : 1;
            snprintf(beside, sizeof beside, "%.*s/../registry/models.json", dir, slash != NULL ? argv[0] : ".");
            registry_path = beside;
        }
        char settings[4096];
        if (settings_path == NULL && platform_settings_path(settings, sizeof settings))
            settings_path = settings;
        int status = chat_main(core, models_dir, registry_path, settings_path, log, think);
        if (log != NULL)
            fclose(log);
        helper_core_free(core);
        return status;
    }
#endif
    (void)think;
    (void)models_dir;
    (void)registry_path;
    (void)settings_path;
    int ok = 1;
    char *line = NULL;
    size_t cap = 0;
    while (ok && read_line(in, &line, &cap)) {
        if (line[0] == '\0')
            continue;
        if (line[0] == '#') {
            printf("%s\n", line);
            continue;
        }
        printf("< %s\n", line);
        char *result = helper_core_send(core, line);
        if (result == NULL) {
            fputs("helper: out of memory\n", stderr);
            ok = 0;
            break;
        }
        ok = show_effects(result, replaying, log);
        helper_core_free_str(result);
        if (ok && compact && !helper_core_compact(core)) {
            fputs("helper: out of memory\n", stderr);
            ok = 0;
        }
        fflush(stdout);
    }
    free(line);
    if (log != NULL)
        fclose(log);
    if (in != stdin)
        fclose(in);
    helper_core_free(core);
    return ok ? 0 : 1;
}
