#include "chat_mode.h"

#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "chat_shell.h"
#include "commands.h"
#include "editor.h"
#include "helper_core.h"
#include "markup.h"
#include "messages.h"
#include "model.h"
#include "platform.h"
#include "screen.h"
#include "settings.h"
#include "tools.h"
#include "yyjson.h"

static volatile sig_atomic_t interrupted, generating, at_prompt;

static void on_interrupt(void)
{
    if (generating)
        interrupted = 1;
    else
        at_prompt = 1;
}

static void buf_add(text_buf *b, const char *text)
{
    size_t k = strlen(text);
    if (b->n + k + 1 > b->cap) {
        size_t bigger = (b->n + k + 1) * 2;
        char *p = realloc(b->p, bigger);
        if (p == NULL)
            return;
        b->p = p;
        b->cap = bigger;
    }
    memcpy(b->p + b->n, text, k + 1);
    b->n += k;
}

static const char *not_shown(text_buf *b, const char *text)
{
    size_t k = b->n;
    b->n = 0;
    if (k == 0 || strncmp(text, b->p, k) != 0)
        return text;
    text += k;
    while (*text == ' ' || *text == '\n')
        text++;
    return text;
}

static void add_sampling(yyjson_mut_doc *d, yyjson_mut_val *obj, const char *key, const model_sampling *sm)
{
    if (sm->given == 0)
        return;
    yyjson_mut_val *o = yyjson_mut_obj(d);
    if (sm->given & 1)
        yyjson_mut_obj_add_real(d, o, "temperature", sm->temperature);
    if (sm->given & 2)
        yyjson_mut_obj_add_real(d, o, "top_p", sm->top_p);
    if (sm->given & 4)
        yyjson_mut_obj_add_sint(d, o, "top_k", sm->top_k);
    if (sm->given & 8)
        yyjson_mut_obj_add_real(d, o, "min_p", sm->min_p);
    if (sm->given & 16)
        yyjson_mut_obj_add_real(d, o, "presence_penalty", sm->presence_penalty);
    yyjson_mut_obj_add_val(d, obj, key, o);
}

static model_sampling read_sampling(yyjson_val *o)
{
    static const char *keys[] = { "temperature", "top_p", "top_k", "min_p", "presence_penalty" };
    model_sampling sm = { 0 };
    double *fields[] = { &sm.temperature, &sm.top_p, NULL, &sm.min_p, &sm.presence_penalty };
    for (unsigned i = 0; i < 5; i++) {
        yyjson_val *v = yyjson_obj_get(o, keys[i]);
        if (v == NULL || !yyjson_is_num(v))
            continue;
        if (fields[i] != NULL)
            *fields[i] = yyjson_get_num(v);
        else
            sm.top_k = (long)yyjson_get_num(v);
        sm.given |= 1u << i;
    }
    return sm;
}

static void local_sampling(const char *gguf_path, model_sampling *sm, model_sampling *thinking)
{
    *sm = *thinking = (model_sampling){ 0 };
    char path[4096];
    size_t n = strlen(gguf_path);
    if (n < 5 || n >= sizeof path)
        return;
    snprintf(path, sizeof path, "%.*s.json", (int)(n - 5), gguf_path);
    FILE *f = fopen(path, "rb");
    if (f == NULL)
        return;
    char text[16384];
    size_t len = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    text[len] = '\0';
    yyjson_doc *doc = yyjson_read(text, len, 0);
    yyjson_val *root = doc != NULL ? yyjson_doc_get_root(doc) : NULL;
    yyjson_val *o = yyjson_obj_get(root, "sampling"), *t = yyjson_obj_get(root, "sampling_thinking");
    if (yyjson_is_obj(o))
        *sm = read_sampling(o);
    if (yyjson_is_obj(t))
        *thinking = read_sampling(t);
    if (!yyjson_is_obj(o) && !yyjson_is_obj(t))
        fprintf(stderr, "helper: %s has no \"sampling\" object; it is not used\n", path);
    yyjson_doc_free(doc);
}

static void probe(shell *sh, uint64_t id)
{
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message("hardware_detected", &root);
    yyjson_mut_obj_add_uint(d, root, "re", id);
    yyjson_mut_obj_add_uint(d, root, "ram", platform_ram());
    push(&sh->q, finish(d, root));

    d = message("inventory", &root);
    yyjson_mut_obj_add_uint(d, root, "re", id);
    yyjson_mut_val *models = yyjson_mut_arr(d);
    platform_dir *dir = platform_dir_open(sh->models_dir);
    const char *file;
    while (dir != NULL && (file = platform_dir_next(dir)) != NULL) {
        size_t n = strlen(file);
        if (n <= 5 || strcmp(file + n - 5, ".gguf") != 0)
            continue;
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", sh->models_dir, file);
        model_info info;
        if (!model_inspect(path, &info))
            continue;
        yyjson_mut_val *m = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strncpy(d, m, "name", file, n - 5);
        yyjson_mut_obj_add_strcpy(d, m, "path", path);
        if (info.basename[0] != '\0') {
            yyjson_mut_val *ident = yyjson_mut_obj(d);
            yyjson_mut_obj_add_strcpy(d, ident, "basename", info.basename);
            if (info.size_label[0] != '\0')
                yyjson_mut_obj_add_strcpy(d, ident, "size_label", info.size_label);
            if (info.finetune[0] != '\0')
                yyjson_mut_obj_add_strcpy(d, ident, "finetune", info.finetune);
            yyjson_mut_obj_add_val(d, m, "identity", ident);
        }
        yyjson_mut_obj_add_str(d, m, "kind", info.kind);
        yyjson_mut_obj_add_uint(d, m, "bytes", info.bytes);
        yyjson_mut_obj_add_sint(d, m, "ctx_max", info.ctx_max);
        yyjson_mut_obj_add_uint(d, m, "kv_per_token", info.kv_per_token);
        add_sampling(d, m, "sampling", &info.sampling);
        model_sampling local, local_thinking;
        local_sampling(path, &local, &local_thinking);
        add_sampling(d, m, "sampling_local", &local);
        add_sampling(d, m, "sampling_local_thinking", &local_thinking);
        yyjson_mut_arr_add_val(models, m);
    }
    if (dir != NULL)
        platform_dir_close(dir);
    else
        fprintf(stderr, "helper: cannot read the model folder %s\n", sh->models_dir);
    yyjson_mut_obj_add_val(d, root, "models", models);
    push(&sh->q, finish(d, root));
}

static void load(shell *sh, yyjson_val *effect)
{
    yyjson_val *m = yyjson_obj_get(effect, "model");
    model_free(sh->model);
    sh->model = NULL;
    char err[512] = "";
    snprintf(sh->model_name, sizeof sh->model_name, "%s", str_of(m, "name"));
    sh->model = model_load(str_of(m, "path"), yyjson_get_int(yyjson_obj_get(m, "context")), err, sizeof err);
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message(sh->model != NULL ? "model_loaded" : "model_failed", &root);
    yyjson_mut_obj_add_uint(d, root, "re", id_of(effect));
    if (sh->model == NULL)
        yyjson_mut_obj_add_strcpy(d, root, "reason", err);
    push(&sh->q, finish(d, root));
}

static void print_reply(shell *sh, const char *text)
{
    markup_print(&sh->reply_marks, text, &REPLY_STYLE, stdout);
}

static void print_reasoning(shell *sh, const char *text)
{
    fputs(REASONING, stdout);
    markup_print(&sh->reasoning_marks, text, &REASONING_STYLE, stdout);
}

static void end_reasoning(shell *sh)
{
    if (!markup_pending(&sh->reasoning_marks))
        return;
    fputs(REASONING, stdout);
    markup_end(&sh->reasoning_marks, &REASONING_STYLE, stdout);
    fputs(PLAIN, stdout);
}

enum { READING_SHOWN = 512 };

static void compacting(shell *sh, int read, int to_read)
{
    fprintf(stderr, "\r\033[K  %scompacting (%lds)…", NOTE, (long)(time(NULL) - sh->compact_start));
    if (to_read > 0)
        fprintf(stderr, " %d%%", read * 100 / to_read);
    fputs(PLAIN, stderr);
    sh->counting = 1;
}

static void progress(void *ctx, const char *reasoning, const char *text, int tokens, int read, int to_read)
{
    shell *sh = ctx;
    if (sh->quiet) {
        compacting(sh, tokens == 0 ? read : 0, tokens == 0 ? to_read : 0);
        return;
    }
    if (tokens == 0) {
        if (to_read >= READING_SHOWN) {
            fprintf(stderr, "\r\033[K  %sreading the conversation… %d%%%s", NOTE, read * 100 / to_read, PLAIN);
            sh->counting = 1;
        }
        return;
    }
    if (*reasoning == '\0' && *text == '\0') {
        if (sh->streamed_reasoning.n == 0 && sh->streamed_text.n == 0) {
            fprintf(stderr, "\r\033[K  %s… %d tokens%s", NOTE, tokens, PLAIN);
            sh->counting = 1;
        }
        return;
    }
    if (sh->counting) {
        fputs("\r\033[K", stderr);
        sh->counting = 0;
    }
    if (*reasoning) {
        print_reasoning(sh, reasoning);
        fputs(PLAIN, stdout);
        buf_add(&sh->streamed_reasoning, reasoning);
    }
    if (*text) {
        if (sh->streamed_reasoning.n > 0 && sh->streamed_text.n == 0) {
            end_reasoning(sh);
            printf("\n\n");
        }
        print_reply(sh, text);
        buf_add(&sh->streamed_text, text);
    }
    fflush(stdout);
}

static void report(shell *sh, const char *run, uint64_t id, generate_status status, char *reply,
                   const generate_info *info, const char *err);

/* A summary made ahead runs on a thread while the user reads and types. The chat finishes it, and tells the core,
   before it acts on the next line typed, so the model is only ever used by one thread at a time. */
struct background {
    platform_thread *thread;
    char *request;
    int max_tokens, think;
    model_sampling sampling;
    char run[64];
    uint64_t id;
    helper_model *model;
    volatile sig_atomic_t stop;
    atomic_int done, read, to_read;
    generate_status status;
    char *reply;
    generate_info info;
    char err[512];
    time_t start, end;
};

static void ahead_progress(void *ctx, const char *reasoning, const char *text, int tokens, int read, int to_read)
{
    (void)reasoning;
    (void)text;
    background *b = ctx;
    if (tokens == 0 && to_read > 0) {
        atomic_store(&b->read, read);
        atomic_store(&b->to_read, to_read);
    }
}

static void ahead_main(void *arg)
{
    background *b = arg;
    b->status = model_generate(b->model, b->request, b->max_tokens, &b->sampling, b->think, &b->stop, ahead_progress, b,
                               &b->reply, &b->info, b->err, sizeof b->err);
    b->end = time(NULL);
    atomic_store(&b->done, 1);
}

static int start_ahead(shell *sh, yyjson_val *effect)
{
    background *b = calloc(1, sizeof *b);
    if (b == NULL)
        return 0;
    b->request = yyjson_val_write(yyjson_obj_get(effect, "request"), 0, NULL);
    b->max_tokens = yyjson_get_int(yyjson_obj_get(effect, "max_tokens"));
    b->think = yyjson_get_bool(yyjson_obj_get(effect, "think"));
    b->sampling = read_sampling(yyjson_obj_get(effect, "sampling"));
    snprintf(b->run, sizeof b->run, "%s", str_of(effect, "run"));
    b->id = id_of(effect);
    b->model = sh->model;
    b->start = time(NULL);
    if (b->request != NULL && platform_stdin_is_terminal())
        b->thread = platform_thread_start(ahead_main, b);
    if (b->request == NULL || (b->thread == NULL && platform_stdin_is_terminal())) {
        free(b->request);
        free(b);
        return 0;
    }
    sh->ahead = b;
    return 1;
}

enum { AHEAD_QUIET_MS = 200, AHEAD_DRAW_MS = 200 };

/* Waits for the summary made ahead, showing it as compacting if it is still being written, and passes the result
   to the core. Ctrl-C while waiting stops it. Quitting stops it too, and keeps it only if it was finished. When
   input is not a terminal, nobody reads meanwhile: it is written here, so what the chat prints never depends on
   timing. */
static int finish_ahead(shell *sh, helper_core *core, int quitting)
{
    background *b = sh->ahead;
    if (b == NULL)
        return 1;
    if (quitting)
        b->stop = 1;
    if (b->thread == NULL) {
        b->status = GENERATE_STOPPED;
        if (!quitting) {
            sh->compact_start = b->start;
            compacting(sh, 0, 0);
            ahead_main(b);
            fputs("\r\033[K", stderr);
            sh->counting = 0;
        }
        atomic_store(&b->done, 1);
    }
    for (int waited = 0; !atomic_load(&b->done) && waited < AHEAD_QUIET_MS; waited += 10)
        platform_sleep_ms(10);
    if (!atomic_load(&b->done)) {
        interrupted = 0;
        generating = 1;
        while (!atomic_load(&b->done)) {
            if (interrupted)
                b->stop = 1;
            int to_read = atomic_load(&b->to_read), read = atomic_load(&b->read);
            fprintf(stderr, "\r\033[K  %scompacting (%lds)…", NOTE, (long)(time(NULL) - b->start));
            if (to_read > 0 && read < to_read)
                fprintf(stderr, " %d%%", read * 100 / to_read);
            fputs(PLAIN, stderr);
            fflush(stderr);
            platform_sleep_ms(AHEAD_DRAW_MS);
        }
        generating = 0;
        fputs("\r\033[K", stderr);
    }
    platform_thread_join(b->thread);
    sh->ahead = NULL;
    if (b->status == GENERATE_DONE && !quitting)
        printf("  %scompacted (%lds)%s\n", NOTE, (long)(b->end - b->start), PLAIN);
    if (!quitting || b->status == GENERATE_DONE)
        report(sh, b->run, b->id, b->status, b->reply, &b->info, b->err);
    free(b->reply);
    free(b->request);
    free(b);
    return drain(sh, core);
}

static void call(shell *sh, yyjson_val *effect)
{
    const char *run = str_of(effect, "run");
    if (yyjson_get_bool(yyjson_obj_get(effect, "background")) && sh->model != NULL && sh->ahead == NULL
        && start_ahead(sh, effect))
        return;
    char *request = yyjson_val_write(yyjson_obj_get(effect, "request"), 0, NULL);
    char *reply = NULL, err[512] = "";
    generate_info info = { 0, 0, 0 };
    model_sampling sampling = read_sampling(yyjson_obj_get(effect, "sampling"));
    generate_status status = GENERATE_FAILED;
    sh->streamed_reasoning.n = sh->streamed_text.n = 0;
    sh->quiet = strcmp(str_of(effect, "purpose"), "summary") == 0;
    int summary = sh->quiet;
    if (sh->model == NULL)
        snprintf(err, sizeof err, "no model is loaded");
    else if (request != NULL) {
        interrupted = 0;
        generating = 1;
        status = model_generate(sh->model, request, yyjson_get_int(yyjson_obj_get(effect, "max_tokens")), &sampling,
                                yyjson_get_bool(yyjson_obj_get(effect, "think")), &interrupted, progress, sh, &reply,
                                &info, err, sizeof err);
        generating = 0;
    }
    free(request);
    sh->quiet = 0;
    if (sh->counting)
        fputs("\r\033[K", stderr);
    sh->counting = 0;
    end_reasoning(sh);
    markup_end(&sh->reply_marks, &REPLY_STYLE, stdout);
    if (sh->streamed_reasoning.n > 0 || sh->streamed_text.n > 0)
        printf("\n");
    if (summary && status == GENERATE_DONE)
        printf("  %scompacted (%lds)%s\n", NOTE, (long)(time(NULL) - sh->compact_start), PLAIN);
    report(sh, run, id_of(effect), status, reply, &info, err);
    free(reply);
}

static void report(shell *sh, const char *run, uint64_t id, generate_status status, char *reply,
                   const generate_info *info, const char *err)
{
    yyjson_mut_val *root;
    yyjson_mut_doc *d;
    if (status == GENERATE_STOPPED) {
        sh->stopped = 1;
        d = message("stop", &root);
        yyjson_mut_obj_add_strcpy(d, root, "run", run);
    } else if (status == GENERATE_FAILED) {
        d = message("model_failed", &root);
        yyjson_mut_obj_add_strcpy(d, root, "run", run);
        yyjson_mut_obj_add_uint(d, root, "re", id);
        yyjson_mut_obj_add_strcpy(d, root, "reason", err);
        if (info->too_long)
            yyjson_mut_obj_add_bool(d, root, "too_long", true);
    } else {
        d = message("model_replied", &root);
        yyjson_mut_obj_add_strcpy(d, root, "run", run);
        yyjson_mut_obj_add_uint(d, root, "re", id);
        yyjson_mut_obj_add_strcpy(d, root, "model", sh->model_name);
        yyjson_doc *r = reply != NULL ? yyjson_read(reply, strlen(reply), 0) : NULL;
        yyjson_val *got = yyjson_doc_get_root(r);
        size_t i, max;
        yyjson_val *k, *v;
        if (yyjson_is_obj(got))
            yyjson_obj_foreach (got, i, max, k, v)
                yyjson_mut_obj_add(root, yyjson_val_mut_copy(d, k), yyjson_val_mut_copy(d, v));
        yyjson_doc_free(r);
        if (info->cut_off)
            yyjson_mut_obj_add_bool(d, root, "cut_off", true);
    }
    if (status != GENERATE_STOPPED && info->prompt_tokens > 0)
        yyjson_mut_obj_add_int(d, root, "prompt_tokens", info->prompt_tokens);
    push(&sh->q, finish(d, root));
}

static void recall(shell *sh, yyjson_val *effect)
{
    yyjson_val *a = yyjson_obj_get(yyjson_obj_get(effect, "call"), "args");
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message("tool_finished", &root);
    yyjson_mut_obj_add_strcpy(d, root, "run", str_of(effect, "run"));
    yyjson_mut_obj_add_uint(d, root, "re", id_of(effect));
    yyjson_mut_val *passages = yyjson_mut_arr(d);
    int ok = store_search(sh->store, str_of(effect, "run"), yyjson_obj_get(a, "terms"),
                          (long)yyjson_get_sint(yyjson_obj_get(a, "before")),
                          (long)yyjson_get_sint(yyjson_obj_get(a, "limit")), d, passages);
    if (ok)
        yyjson_mut_obj_add_val(d, root, "passages", passages);
    else
        add_text_parts(d, root,
                       sh->store == NULL ? "the conversation is not being kept, so there is nothing to search"
                                         : "the search failed");
    yyjson_mut_obj_add_bool(d, root, "ok", ok);
    push(&sh->q, finish(d, root));
}

static void tool(shell *sh, yyjson_val *effect)
{
    yyjson_val *c = yyjson_obj_get(effect, "call");
    if (strcmp(str_of(c, "name"), "recall") == 0) {
        recall(sh, effect);
        return;
    }
    char *args = yyjson_val_write(yyjson_obj_get(c, "args"), 0, NULL);
    char out[1024];
    int ok = tool_run(str_of(c, "name"), args != NULL ? args : "{}", out, sizeof out);
    free(args);
    if (ok < 0)
        snprintf(out, sizeof out, "this shell has no tool called %s", str_of(c, "name"));
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message("tool_finished", &root);
    yyjson_mut_obj_add_strcpy(d, root, "run", str_of(effect, "run"));
    yyjson_mut_obj_add_uint(d, root, "re", id_of(effect));
    add_text_parts(d, root, out);
    yyjson_mut_obj_add_bool(d, root, "ok", ok > 0);
    push(&sh->q, finish(d, root));
}

static void show(shell *sh, yyjson_val *effect)
{
    const char *event = str_of(effect, "event");
    if (strcmp(event, "text") == 0) {
        size_t i, max;
        yyjson_val *p;
        int newline = 0;
        yyjson_arr_foreach (yyjson_obj_get(effect, "parts"), i, max, p) {
            int reasoning = strcmp(str_of(p, "type"), "reasoning") == 0;
            const char *rest = not_shown(reasoning ? &sh->streamed_reasoning : &sh->streamed_text, str_of(p, "text"));
            if (*rest == '\0')
                continue;
            if (reasoning) {
                print_reasoning(sh, rest);
                end_reasoning(sh);
                printf("\n\n");
            } else {
                print_reply(sh, rest);
                newline = 1;
            }
        }
        end_reasoning(sh);
        markup_end(&sh->reply_marks, &REPLY_STYLE, stdout);
        if (newline)
            putchar('\n');
    } else if (strcmp(event, "tool_started") == 0) {
        printf("%s  · %s%s\n", NOTE, str_of(effect, "tool"), PLAIN);
    } else if (strcmp(event, "tool_done") == 0) {
        if (!yyjson_get_bool(yyjson_obj_get(effect, "ok")))
            printf("%s  · %s did not work%s\n", NOTE, str_of(effect, "tool"), PLAIN);
    } else if (strcmp(event, "loading") == 0) {
        printf("%sloading %s…%s\n", NOTE, str_of(effect, "model"), PLAIN);
    } else if (strcmp(event, "ready") == 0) {
        printf("%sready: %s. Ctrl-C stops a reply; %s/help%s%s lists the commands.%s\n", NOTE, str_of(effect, "model"),
               COMMAND, PLAIN, NOTE, PLAIN);
    } else if (strcmp(event, "stopped") == 0) {
        printf("%s(stopped)%s\n", NOTE, PLAIN);
    } else if (strcmp(event, "error") == 0) {
        printf("! %s\n", str_of(effect, "reason"));
    } else if (strcmp(event, "note") == 0) {
        printf("%s%s%s\n", NOTE, str_of(effect, "text"), PLAIN);
    } else if (strcmp(event, "compacting") == 0) {
        sh->compact_start = time(NULL);
        compacting(sh, 0, 0);
    }
}

static void save_setting(shell *sh, yyjson_val *effect)
{
    const char *key = str_of(effect, "key");
    yyjson_val *value = yyjson_obj_get(effect, "value");
    if (sh->settings_path == NULL || key[0] == '\0' || value == NULL)
        return;
    save_result r = settings_save(sh->settings_path, key, value);
    if (r == SAVE_UNREADABLE)
        printf("%scould not save this setting: %s is not a JSON object, and is left as it is for you to fix; the "
               "setting holds until you quit%s\n",
               NOTE, sh->settings_path, PLAIN);
    else if (r == SAVE_FAILED)
        printf("%scould not save this setting in %s: it holds until you quit%s\n", NOTE, sh->settings_path, PLAIN);
}

static int deliver(shell *sh, helper_core *core, char *msg)
{
    char *result = helper_core_send(core, msg);
    free(msg);
    if (result == NULL) {
        fputs("helper: out of memory\n", stderr);
        return 0;
    }
    yyjson_doc *doc = yyjson_read(result, strlen(result), 0);
    helper_core_free_str(result);
    yyjson_val *effects = doc != NULL ? yyjson_obj_get(yyjson_doc_get_root(doc), "effects") : NULL;
    if (!yyjson_is_arr(effects)) {
        fputs("helper: the core's answer could not be read\n", stderr);
        yyjson_doc_free(doc);
        return 0;
    }
    size_t i, max;
    yyjson_val *e;
    yyjson_arr_foreach (effects, i, max, e) {
        const char *kind = str_of(e, "kind");
        if (strcmp(kind, "append_log") == 0 && sh->log != NULL) {
            char *line = yyjson_val_write(yyjson_obj_get(e, "message"), 0, NULL);
            if (line != NULL)
                fprintf(sh->log, "%s\n", line);
            fflush(sh->log);
            free(line);
        } else if (strcmp(kind, "save_turn") == 0) {
            if (sh->store != NULL
                && !store_save_turn(sh->store, str_of(e, "run"), (long)yyjson_get_sint(yyjson_obj_get(e, "seq")),
                                    yyjson_obj_get(e, "turn"), !yyjson_is_false(yyjson_obj_get(e, "searchable")),
                                    (int64_t)time(NULL)))
                fprintf(stderr, "helper: could not save the conversation\n");
        } else if (strcmp(kind, "save_summary") == 0) {
            if (sh->store != NULL
                && !store_save_summary(sh->store, str_of(e, "run"), str_of(e, "text"),
                                       (long)yyjson_get_sint(yyjson_obj_get(e, "first"))))
                fprintf(stderr, "helper: could not save the summary\n");
        } else if (strcmp(kind, "delete_turns") == 0) {
            if (sh->store != NULL
                && !store_delete_turns(sh->store, str_of(e, "run"), (long)yyjson_get_sint(yyjson_obj_get(e, "from"))))
                fprintf(stderr, "helper: could not take back the saved messages\n");
        } else if (strcmp(kind, "delete_saved") == 0) {
            if (sh->store != NULL && !store_delete(sh->store, str_of(e, "run")))
                fprintf(stderr, "helper: could not delete the saved conversation\n");
        } else if (strcmp(kind, "show") == 0) {
            show(sh, e);
        } else if (strcmp(kind, "error") == 0) {
            fprintf(stderr, "helper: the core refused a message: %s\n", str_of(e, "reason"));
        }
    }
    fflush(stdout);
    yyjson_arr_foreach (effects, i, max, e) {
        const char *kind = str_of(e, "kind");
        if (strcmp(kind, "probe_hardware") == 0)
            probe(sh, id_of(e));
        else if (strcmp(kind, "load_model") == 0)
            load(sh, e);
        else if (strcmp(kind, "call_model") == 0)
            call(sh, e);
        else if (strcmp(kind, "run_tool") == 0)
            tool(sh, e);
        else if (strcmp(kind, "save_setting") == 0)
            save_setting(sh, e);
        else if (strcmp(kind, "clear_cache") == 0 && sh->model != NULL)
            model_clear_cache(sh->model);
    }
    yyjson_doc_free(doc);
    return 1;
}

int drain(shell *sh, helper_core *core)
{
    char *msg;
    while ((msg = pop(&sh->q)) != NULL)
        if (!deliver(sh, core, msg))
            return 0;
    return 1;
}

enum { READ_LINE, READ_NONE, READ_TOO_LONG, READ_FAILED, READ_CLEARED };
enum { LINE_MOST = 1 << 20 };

/* One whole line, however long, so a long pasted message is never split in two. A line over LINE_MOST is read to
   its end and dropped. */
static int read_line(char **line, size_t *cap)
{
    size_t n = 0, total = 0;
    for (;;) {
        if (*cap - n < 4096) {
            size_t more = *cap ? *cap * 2 : 8192;
            char *grown = realloc(*line, more);
            if (grown == NULL)
                return READ_FAILED;
            *line = grown;
            *cap = more;
        }
        if (fgets(*line + n, (int)(*cap - n), stdin) == NULL)
            break;
        size_t got = strlen(*line + n);
        n += got;
        total += got;
        if (n > 0 && (*line)[n - 1] == '\n')
            break;
        if (n > LINE_MOST)
            n = 0;
    }
    if (total > LINE_MOST)
        return READ_TOO_LONG;
    if (n == 0) {
        if (*line != NULL)
            (*line)[0] = '\0';
        return READ_NONE;
    }
    return READ_LINE;
}

static void draw(editor *e, editor_text *out)
{
    out->n = 0;
    editor_draw(e, platform_columns(), platform_rows() - 1, BOLD, YOU, PLAIN, out);
    if (out->p != NULL)
        fwrite(out->p, 1, out->n, stdout);
    fflush(stdout);
}

/* The prompt at a terminal: the line editor, in raw mode with bracketed paste, so a pasted message stays one
   message and a line can be as long as needed. Ctrl-C clears what was typed; Ctrl-D on nothing quits. */
static int edit_line(editor *e, char **line, size_t *cap)
{
    if (!platform_raw(true))
        return READ_FAILED;
    static editor_text out;
    editor_start(e);
    fputs("\033[?2004h", stdout);
    draw(e, &out);
    int result = READ_LINE;
    for (;;) {
        char buf[4096];
        long k = platform_read_input(buf, sizeof buf);
        if (k <= 0) {
            result = READ_NONE;
            break;
        }
        editor_status st = EDITOR_GOING;
        for (long i = 0; i < k && st == EDITOR_GOING; i++) {
            st = editor_key(e, (unsigned char)buf[i]);
            if (st == EDITOR_REDRAW_ALL) {
                fputs("\033[H\033[2J", stdout);
                e->drawn_row = 0;
                st = EDITOR_GOING;
            }
        }
        if (st == EDITOR_END) {
            result = READ_NONE;
            break;
        }
        if (st == EDITOR_SUBMIT || st == EDITOR_CLEAR) {
            e->at = e->text.n;
            draw(e, &out);
            result = st == EDITOR_CLEAR ? READ_CLEARED : e->too_long ? READ_TOO_LONG : READ_LINE;
            break;
        }
        draw(e, &out);
    }
    fputs("\r\n\033[?2004l", stdout);
    fflush(stdout);
    platform_raw(false);
    size_t n = e->text.n;
    if (*cap < n + 1) {
        char *grown = realloc(*line, n + 1);
        if (grown == NULL)
            return READ_FAILED;
        *line = grown;
        *cap = n + 1;
    }
    if (n > 0)
        memcpy(*line, e->text.p, n);
    (*line)[n] = '\0';
    return result;
}

int chat_main(helper_core *core, const char *models_dir, const char *registry_path, const char *settings_path,
              const char *store_path, FILE *log, int think)
{
    use_colors();
    shell sh = { .models_dir = models_dir, .settings_path = settings_path, .log = log, .think = think };
    char err[512];
    sh.store = store_path != NULL ? store_open(store_path, err, sizeof err) : NULL;
    if (store_path != NULL && sh.store == NULL)
        printf("%sthe conversation will not be kept after you quit: %s%s\n", NOTE, err, PLAIN);
    platform_on_interrupt(on_interrupt);
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message("start", &root);
    int ok = push(&sh.q, finish(d, root));
    char *registry = registry_message(registry_path);
    if (ok && registry != NULL)
        ok = push(&sh.q, registry);
    char *settings = settings_message(settings_path);
    if (ok && settings != NULL)
        ok = push(&sh.q, settings);
    ok = ok && drain(&sh, core);
    if (ok && sh.model == NULL) {
        fprintf(stderr, "helper: no model could be loaded from %s\n", models_dir);
        ok = 0;
    }
    char *saved = ok ? store_restore_message(sh.store, "main") : NULL;
    if (saved != NULL)
        ok = push(&sh.q, saved) && drain(&sh, core);
    char *line = NULL;
    size_t cap = 0;
    editor ed = { 0 };
    int editing = platform_stdin_is_terminal() && platform_stdout_is_terminal();
    while (ok) {
        if (sh.stopped)
            platform_drop_typed_ahead();
        sh.stopped = 0;
        printf("\n");
        int got;
        if (editing) {
            got = edit_line(&ed, &line, &cap);
            if (got == READ_CLEARED)
                continue;
        } else {
            printf("%s›%s %s", BOLD, PLAIN, YOU);
            fflush(stdout);
            at_prompt = 0;
            got = read_line(&line, &cap);
            printf("%s", PLAIN);
        }
        if (got == READ_NONE && at_prompt) {
            clearerr(stdin);
            putchar('\n');
            continue;
        }
        if (got == READ_NONE || got == READ_FAILED)
            break;
        if (got == READ_TOO_LONG) {
            printf("%sthat message is over 1 MB, so it was not sent%s\n", NOTE, PLAIN);
            continue;
        }
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';
        if (n == 0) {
            if (sh.help_rows > 0)
                sh.help_rows += prompt_rows("") + 1;
            continue;
        }
        if (editing)
            editor_remember(&ed, line);
        erase_above(sh.help_rows, line);
        sh.help_rows = 0;
        if (is_quit(line))
            break;
        ok = finish_ahead(&sh, core, 0);
        if (!ok)
            break;
        if (is_command(line)) {
            ok = command(&sh, core, line);
            continue;
        }
        d = message("user_said", &root);
        yyjson_mut_obj_add_str(d, root, "run", "main");
        if (sh.think)
            yyjson_mut_obj_add_bool(d, root, "think", true);
        add_text_parts(d, root, line);
        ok = push(&sh.q, finish(d, root)) && drain(&sh, core);
    }
    finish_ahead(&sh, core, 1);
    printf("\n");
    free(line);
    editor_free(&ed);
    model_free(sh.model);
    store_close(sh.store);
    free(sh.q.items);
    free(sh.streamed_reasoning.p);
    free(sh.streamed_text.p);
    return ok ? 0 : 1;
}
