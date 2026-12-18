/* The terminal shell's chat mode (DESIGN.md section 12): a conversation with a real model through the core.
 *
 *   helper chat [--config FILE] [--models DIR] [--registry FILE] [--settings FILE] [--log FILE] [--think]
 *
 * The shell does what the core's effects say and decides nothing: it reads the hardware and the model files, loads
 * the model the core picks, runs the model and the tools, and prints. With --log, the session is recorded and
 * `helper replay` runs it back.
 *
 * Ctrl-C stops a reply, and a second one before it has stopped quits at once. At the prompt, Ctrl-C, Ctrl-D, an
 * empty line, /quit, /exit, quit or exit quits. What was typed while a reply ran is dropped when the reply is
 * stopped, so it is not sent as new questions. /help lists the commands.
 *
 * Colors: what the user types is blue, commands yellow, the model's reasoning dark grey, the shell's own notes dim.
 * The model's Markdown (headings, lists, quotes, code, **bold** and the rest) is shown with styles (markup.c).
 * None when the output is not a terminal (unless CLICOLOR_FORCE is set) or NO_COLOR is set (no-color.org).
 */
#include "chat_mode.h"

#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>


#include "helper_core.h"
#include "markup.h"
#include "model.h"
#include "platform.h"
#include "tools.h"
#include "yyjson.h"

static volatile sig_atomic_t interrupted, generating;

/* Markdown (markup.h): in a reply, bold and headings are also white; in reasoning everything keeps its grey, and
 * the shell resets the color after each piece. Code is on a dark grey background in both. Without colors, the text
 * as the model wrote it. */
static markup_style REPLY_STYLE = { .bold = "" }, REASONING_STYLE = { .bold = "" };
#define RULE "────────────────────────────────────────"

/* The colors, as terminal escapes; all "" without color (use_colors). 256-color codes: 75 is a light sky blue, 242 a
 * dark grey that still reads on a black background. */
static const char *YOU = "", *COMMAND = "", *REASONING = "", *NOTE = "", *BOLD = "", *PLAIN = "";
static volatile sig_atomic_t colored;   /* colors are on: the terminal may be in one, put it back before quitting */
static int screen;   /* the output is a terminal (or the tests say to act as if), so it can be cleared */

static void use_colors(void)
{
    const char *no = getenv("NO_COLOR"), *force = getenv("CLICOLOR_FORCE");   /* force: for the shell's tests */
    int forced = force != NULL && *force != '\0' && strcmp(force, "0") != 0;
    screen = platform_stdout_is_terminal() || forced;
    if (!screen || (no != NULL && *no != '\0'))
        return;
    REPLY_STYLE = (markup_style){
        .bold = "\033[1;97m", .unbold = "\033[22;39m", .italic = "\033[3m", .unitalic = "\033[23m",
        .strike = "\033[9m", .unstrike = "\033[29m", .code = "\033[48;5;236m", .uncode = "\033[49m",
        .heading = { "\033[1;4;97m", "\033[1;97m", "\033[1m" }, .unheading = "\033[22;24;39m",
        .faint = "\033[38;5;242m", .unfaint = "\033[39m", .bullet = "•", .quote = "│", .rule = RULE,
    };
    REASONING_STYLE = (markup_style){
        .bold = "\033[1m", .unbold = "\033[22m", .italic = "\033[3m", .unitalic = "\033[23m",
        .strike = "\033[9m", .unstrike = "\033[29m", .code = "\033[48;5;236m", .uncode = "\033[49m",
        .heading = { "\033[1;4m", "\033[1m", "\033[1m" }, .unheading = "\033[22;24m",
        .faint = "\033[2m", .unfaint = "\033[22m", .bullet = "•", .quote = "│", .rule = RULE,
        .reset_between_pieces = true,
    };
    YOU = "\033[38;5;75m";
    COMMAND = "\033[33m";
    REASONING = "\033[38;5;242m";
    NOTE = "\033[2m";
    BOLD = "\033[1m";
    PLAIN = "\033[0m";
    colored = 1;
}

/* While a reply is generated, the first Ctrl-C asks it to stop; any other Ctrl-C quits at once. Deciding here, with
 * no flag for the prompt to clear, leaves no moment in which a press is lost. The log is written line by line, so
 * nothing recorded is lost by quitting this way. */
static void on_interrupt(void)
{
    if (!generating || interrupted) {
        if (colored)
            platform_write_now("\033[0m\n", 5);
        platform_quit_now(130);
    }
    interrupted = 1;
}

/* A command: any line starting with "/" and a letter, however many words follow; it is never sent to the model, so
 * a mistyped command cannot become a message ("/forget everything"). Also the quit words. */
static int is_command(const char *line)
{
    while (*line == ' ' || *line == '\t')
        line++;
    return line[0] == '/' && ((line[1] >= 'a' && line[1] <= 'z') || (line[1] >= 'A' && line[1] <= 'Z'));
}

/* The words on a command line, the command included. */
static int words_in(const char *line)
{
    int n = 0;
    while (*line) {
        while (*line == ' ' || *line == '\t')
            line++;
        if (*line == '\0')
            break;
        n++;
        while (*line && *line != ' ' && *line != '\t')
            line++;
    }
    return n;
}

/* The command's argument: its second word, NUL-ended in place; "" for none. */
static char *argument(char *line)
{
    while (*line == ' ' || *line == '\t')
        line++;
    while (*line && *line != ' ' && *line != '\t')
        line++;
    while (*line == ' ' || *line == '\t')
        line++;
    char *end = line;
    while (*end && *end != ' ' && *end != '\t')
        end++;
    *end = '\0';
    return line;
}

/* Whether a command line names `word`, with or without an argument. */
static int names(const char *line, const char *word)
{
    while (*line == ' ' || *line == '\t')
        line++;
    size_t n = strlen(word);
    return strncmp(line, word, n) == 0 && (line[n] == '\0' || line[n] == ' ' || line[n] == '\t');
}

static int is_word(const char *line, const char *word)
{
    while (*line == ' ' || *line == '\t')
        line++;
    size_t n = strlen(word);
    if (strncmp(line, word, n) != 0)
        return 0;
    for (line += n; *line == ' ' || *line == '\t'; line++)
        ;
    return *line == '\0';
}

static int is_quit(const char *line)
{
    static const char *words[] = { "/quit", "/exit", "quit", "exit" };
    for (size_t i = 0; i < sizeof words / sizeof *words; i++) {
        const char *w = words[i], *p = line;
        while (*p == ' ' || *p == '\t')
            p++;
        while (*w && (*p == *w || (*p >= 'A' && *p <= 'Z' && *p - 'A' + 'a' == *w))) {
            p++;
            w++;
        }
        while (*p == ' ' || *p == '\t')
            p++;
        if (*w == '\0' && *p == '\0')
            return 1;
    }
    return 0;
}

static int64_t now_ms(void)
{
    struct timespec ts;
    if (timespec_get(&ts, TIME_UTC) != TIME_UTC)
        return (int64_t)time(NULL) * 1000;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ---- messages to the core, waiting their turn ---- */

typedef struct {
    char **items;
    size_t head, n, cap;
} queue;

static int push(queue *q, char *message)
{
    if (message == NULL)
        return 0;
    if (q->head + q->n == q->cap) {
        if (q->head > 0) {
            memmove(q->items, q->items + q->head, q->n * sizeof *q->items);
            q->head = 0;
        } else {
            size_t bigger = q->cap ? q->cap * 2 : 16;
            char **p = realloc(q->items, bigger * sizeof *p);
            if (p == NULL) {
                free(message);
                return 0;
            }
            q->items = p;
            q->cap = bigger;
        }
    }
    q->items[q->head + q->n++] = message;
    return 1;
}

static char *pop(queue *q)
{
    if (q->n == 0)
        return NULL;
    q->n--;
    return q->items[q->head++];
}

/* A message: {"v":1,"kind":kind,"now":...} for the caller to fill in, then finish() writes and frees it. */
static yyjson_mut_doc *message(const char *kind, yyjson_mut_val **root)
{
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
    *root = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, *root);
    yyjson_mut_obj_add_int(d, *root, "v", 1);
    yyjson_mut_obj_add_str(d, *root, "kind", kind);
    return d;
}

static char *finish(yyjson_mut_doc *d, yyjson_mut_val *root)
{
    yyjson_mut_obj_add_sint(d, root, "now", now_ms());
    char *text = yyjson_mut_write(d, 0, NULL);
    yyjson_mut_doc_free(d);
    return text;
}

static void add_text_parts(yyjson_mut_doc *d, yyjson_mut_val *root, const char *text)
{
    yyjson_mut_val *parts = yyjson_mut_arr(d), *p = yyjson_mut_obj(d);
    yyjson_mut_obj_add_str(d, p, "type", "text");
    yyjson_mut_obj_add_strcpy(d, p, "text", text);
    yyjson_mut_arr_add_val(parts, p);
    yyjson_mut_obj_add_val(d, root, "parts", parts);
}

/* ---- what the shell holds ---- */



typedef struct {
    char *p;
    size_t n, cap;
} text_buf;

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

/* The part of `text` the screen does not have yet: all of it, unless it starts with what was streamed. */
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

typedef struct {
    queue q;
    FILE *log;
    const char *models_dir;
    const char *settings_path;
    int think;
    helper_model *model;
    char model_name[256];
    /* What the model call under way has already put on the screen, so the finished reply is not shown twice. */
    text_buf streamed_reasoning, streamed_text;
    int counting;   /* the token count is on the screen's last line */
    markup reply_marks, reasoning_marks;   /* where the reply and its reasoning are in their styles */
    int stopped;    /* the last reply was stopped */
} shell;

static const char *str_of(yyjson_val *obj, const char *key)
{
    yyjson_val *v = yyjson_obj_get(obj, key);
    return v != NULL && yyjson_is_str(v) ? yyjson_get_str(v) : "";
}

static uint64_t id_of(yyjson_val *effect)
{
    return yyjson_get_uint(yyjson_obj_get(effect, "id"));
}

/* ---- the effects that do work ---- */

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

/* Settings from a sampling object; `given` says which were numbers. */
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

/* What the user wrote down for a model, in the file beside it with .json for .gguf: {"sampling": {...}}, and
 * optionally "sampling_thinking" for while it reasons. */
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
    sh->model = model_load(str_of(m, "path"), (int)yyjson_get_int(yyjson_obj_get(m, "context")), err, sizeof err);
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

/* New text goes straight to the screen; while there is none (a tool call being written), a token count. */
static void progress(void *ctx, const char *reasoning, const char *text, int tokens)
{
    shell *sh = ctx;
    if (*reasoning == '\0' && *text == '\0') {
        if (sh->streamed_reasoning.n == 0 && sh->streamed_text.n == 0) {
            fprintf(stderr, "\r  %s… %d tokens%s", NOTE, tokens, PLAIN);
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

static void call(shell *sh, yyjson_val *effect)
{
    const char *run = str_of(effect, "run");
    char *request = yyjson_val_write(yyjson_obj_get(effect, "request"), 0, NULL);
    char *reply = NULL, err[512] = "";
    model_sampling sampling = read_sampling(yyjson_obj_get(effect, "sampling"));
    generate_status status = GENERATE_FAILED;
    sh->streamed_reasoning.n = sh->streamed_text.n = 0;
    if (sh->model == NULL)
        snprintf(err, sizeof err, "no model is loaded");
    else if (request != NULL) {
        interrupted = 0;
        generating = 1;
        status = model_generate(sh->model, request, (int)yyjson_get_int(yyjson_obj_get(effect, "max_tokens")),
                                &sampling, yyjson_get_bool(yyjson_obj_get(effect, "think")), &interrupted, progress, sh, &reply, err, sizeof err);
        generating = 0;
    }
    free(request);
    if (sh->counting)
        fputs("\r\033[K", stderr);
    sh->counting = 0;
    end_reasoning(sh);   /* before the line ends, so no style runs on past it */
    markup_end(&sh->reply_marks, &REPLY_STYLE, stdout);
    if (sh->streamed_reasoning.n > 0 || sh->streamed_text.n > 0)
        printf("\n");

    yyjson_mut_val *root;
    yyjson_mut_doc *d;
    if (status == GENERATE_STOPPED) {
        sh->stopped = 1;
        d = message("stop", &root);
        yyjson_mut_obj_add_strcpy(d, root, "run", run);
    } else if (status == GENERATE_FAILED) {
        d = message("model_failed", &root);
        yyjson_mut_obj_add_strcpy(d, root, "run", run);
        yyjson_mut_obj_add_uint(d, root, "re", id_of(effect));
        yyjson_mut_obj_add_strcpy(d, root, "reason", err);
    } else {
        d = message("model_replied", &root);
        yyjson_mut_obj_add_strcpy(d, root, "run", run);
        yyjson_mut_obj_add_uint(d, root, "re", id_of(effect));
        yyjson_mut_obj_add_strcpy(d, root, "model", sh->model_name);
        yyjson_doc *r = yyjson_read(reply, strlen(reply), 0);
        size_t i, max;
        yyjson_val *k, *v;
        yyjson_obj_foreach(yyjson_doc_get_root(r), i, max, k, v)
            yyjson_mut_obj_add(root, yyjson_val_mut_copy(d, k), yyjson_val_mut_copy(d, v));
        yyjson_doc_free(r);
    }
    free(reply);
    push(&sh->q, finish(d, root));
}

static void tool(shell *sh, yyjson_val *effect)
{
    yyjson_val *c = yyjson_obj_get(effect, "call");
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

/* ---- the effects that only tell ---- */

static void show(shell *sh, yyjson_val *effect)
{
    const char *event = str_of(effect, "event");
    if (strcmp(event, "text") == 0) {
        size_t i, max;
        yyjson_val *p;
        int newline = 0;
        yyjson_arr_foreach(yyjson_obj_get(effect, "parts"), i, max, p) {
            int reasoning = strcmp(str_of(p, "type"), "reasoning") == 0;
            const char *rest = not_shown(reasoning ? &sh->streamed_reasoning : &sh->streamed_text, str_of(p, "text"));
            if (*rest == '\0')
                continue;
            if (reasoning) {
                print_reasoning(sh, rest);
                end_reasoning(sh);
                printf("\n\n");
            }
            else {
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
    }
}

/* Hands one message to the core and carries out what comes back: first what only tells (the record, the screen),
 * then what does work, in order. Work queues the messages it leads to. */
static void save_setting(shell *sh, yyjson_val *effect);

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
    size_t i, max;
    yyjson_val *e;
    yyjson_arr_foreach(effects, i, max, e) {
        const char *kind = str_of(e, "kind");
        if (strcmp(kind, "append_log") == 0 && sh->log != NULL) {
            char *line = yyjson_val_write(yyjson_obj_get(e, "message"), 0, NULL);
            if (line != NULL)
                fprintf(sh->log, "%s\n", line);
            fflush(sh->log);
            free(line);
        } else if (strcmp(kind, "show") == 0) {
            show(sh, e);
        } else if (strcmp(kind, "error") == 0) {
            fprintf(stderr, "helper: the core refused a message: %s\n", str_of(e, "reason"));
        }
    }
    fflush(stdout);
    yyjson_arr_foreach(effects, i, max, e) {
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
        /* cancel: nothing here runs in the background, so there is nothing left to cancel */
    }
    yyjson_doc_free(doc);
    return 1;
}

static int drain(shell *sh, helper_core *core)
{
    char *msg;
    while ((msg = pop(&sh->q)) != NULL)
        if (!deliver(sh, core, msg))
            return 0;
    return 1;
}

/* A JSON file, to change; NULL when it is missing (and *missing is set) or unreadable. */
static yyjson_mut_doc *read_json(const char *path, int *missing)
{
    FILE *f = fopen(path, "rb");
    *missing = f == NULL;
    if (f == NULL)
        return NULL;
    size_t cap = 1 << 16, n = 0;
    char *text = malloc(cap);
    while (text != NULL && (n += fread(text + n, 1, cap - n, f)) == cap) {
        char *bigger = realloc(text, cap *= 2);
        if (bigger == NULL)
            free(text);
        text = bigger;
    }
    fclose(f);
    yyjson_doc *doc = text != NULL ? yyjson_read(text, n, 0) : NULL;
    free(text);
    yyjson_mut_doc *d = doc != NULL ? yyjson_doc_mut_copy(doc, NULL) : NULL;
    yyjson_doc_free(doc);
    return d;
}

/* The app's model registry as a message for the core: the file with "kind" and "now" added; NULL without one. */
static char *registry_message(const char *path)
{
    int missing;
    yyjson_mut_doc *d = read_json(path, &missing);
    if (missing) {
        fprintf(stderr, "%sno model registry at %s: only what model files say about themselves%s\n", NOTE, path, PLAIN);
        return NULL;
    }
    yyjson_mut_val *root = d != NULL ? yyjson_mut_doc_get_root(d) : NULL;
    if (root == NULL || !yyjson_mut_is_obj(root)) {
        fprintf(stderr, "helper: the model registry %s is not a JSON object; it is not used\n", path);
        yyjson_mut_doc_free(d);
        return NULL;
    }
    yyjson_mut_obj_remove_key(root, "kind");
    yyjson_mut_obj_remove_key(root, "now");
    yyjson_mut_obj_add_str(d, root, "kind", "registry");
    return finish(d, root);
}

/* Shows the line just typed again in the command color, over the blue it was typed in. */
static void repaint_command(const char *line)
{
    if (*COMMAND == '\0' || !platform_stdin_is_terminal())
        return;
    size_t cols = (size_t)platform_columns();
    size_t rows = (2 + strlen(line) + cols - 1) / cols;   /* the prompt is 2 columns wide */
    printf("\033[%zuA\r\033[J%s›%s %s%s%s\n", rows ? rows : 1, BOLD, PLAIN, COMMAND, line, PLAIN);
}

/* ---- settings, and what the model remembers: /memory, /forget, /remember ---- */

/* The settings kept from earlier sessions, for the core at the start: the whole file as it is (null when it could
 * not be read), for the core to take what it knows. NULL when there is no file. */
static char *settings_message(const char *path)
{
    int missing = 1;
    yyjson_mut_doc *file = path != NULL ? read_json(path, &missing) : NULL;
    char *out = NULL;
    if (!missing) {
        yyjson_mut_val *root;
        yyjson_mut_doc *d = message("settings", &root);
        yyjson_mut_val *all = file != NULL ? yyjson_mut_doc_get_root(file) : NULL;
        yyjson_mut_obj_add_val(d, root, "settings", all != NULL ? yyjson_mut_val_mut_copy(d, all) : yyjson_mut_null(d));
        out = finish(d, root);
    }
    yyjson_mut_doc_free(file);
    return out;
}

/* The core asked to keep a setting for later sessions: it goes in the settings file, beside the others there. */
static void save_setting(shell *sh, yyjson_val *effect)
{
    const char *key = str_of(effect, "key");
    yyjson_val *value = yyjson_obj_get(effect, "value");
    if (sh->settings_path == NULL || key[0] == '\0' || value == NULL)
        return;
    int missing;
    yyjson_mut_doc *d = read_json(sh->settings_path, &missing);
    yyjson_mut_val *root = d != NULL ? yyjson_mut_doc_get_root(d) : NULL;
    if (!missing && (root == NULL || !yyjson_mut_is_obj(root))) {   /* never write over what could not be read */
        yyjson_mut_doc_free(d);
        printf("%scould not save this setting: %s is not a JSON object, and is left as it is for you to fix; the "
               "setting holds until you quit%s\n", NOTE, sh->settings_path, PLAIN);
        return;
    }
    if (root == NULL) {
        yyjson_mut_doc_free(d);
        d = yyjson_mut_doc_new(NULL);
        root = d != NULL ? yyjson_mut_obj(d) : NULL;
        if (d != NULL && root != NULL)
            yyjson_mut_doc_set_root(d, root);
    }
    int ok = 0;
    if (root != NULL) {
        yyjson_mut_obj_remove_key(root, key);
        yyjson_mut_val *k = yyjson_mut_strcpy(d, key), *v = yyjson_val_mut_copy(d, value);
        size_t n = 0;
        char *text = k != NULL && v != NULL && yyjson_mut_obj_add(root, k, v)
                         ? yyjson_mut_write(d, YYJSON_WRITE_PRETTY, &n) : NULL;
        FILE *f = text != NULL ? fopen(sh->settings_path, "wb") : NULL;
        ok = f != NULL && fwrite(text, 1, n, f) == n && fputc('\n', f) != EOF;
        if (f != NULL && fclose(f) != 0)
            ok = 0;
        free(text);
    }
    yyjson_mut_doc_free(d);
    if (!ok)
        printf("%scould not save this setting in %s: it holds until you quit%s\n", NOTE, sh->settings_path, PLAIN);
}

/* "/memory" and "/tools" with what the user typed after them, if anything, for the core to judge and to answer. */
static int setting_command(shell *sh, helper_core *core, char *line, const char *kind, const char *field)
{
    const char *arg = argument(line);
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message(kind, &root);
    if (arg[0] != '\0')
        yyjson_mut_obj_add_strcpy(d, root, field, arg);
    return push(&sh->q, finish(d, root)) && drain(sh, core);
}

/* "/new": the conversation ends (the core forgets it, and has the model's cache emptied), and the screen and its
 * scrollback are wiped, so it starts from nothing. */
static int new_command(shell *sh, helper_core *core)
{
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message("end_run", &root);
    yyjson_mut_obj_add_str(d, root, "run", "main");
    int ok = push(&sh->q, finish(d, root)) && drain(sh, core);
    if (ok && screen)
        printf("\033[H\033[2J\033[3J");
    return ok;
}

/* "/forget" and "/remember": for the conversation, which is the run "main". */
static int run_command(shell *sh, helper_core *core, const char *kind)
{
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message(kind, &root);
    yyjson_mut_obj_add_str(d, root, "run", "main");
    return push(&sh->q, finish(d, root)) && drain(sh, core);
}

/* One /help entry: the command, then what it does, wrapped to the terminal's width and kept in its own column, so
 * every line of a description starts under the first. In the description, `/memory 0` marks a command: shown in
 * the command color, never broken across lines. */
static void help_entry(const char *name, const char *text)
{
    enum { NAME_WIDTH = 15, LEAST = 24 };
    int cols = platform_columns(), width = cols - NAME_WIDTH - 1;
    int indent = NAME_WIDTH;
    printf("%s%s%s", COMMAND, name, PLAIN);
    int used = (int)strlen(name);
    if (width < LEAST) {   /* too narrow for two columns: the description goes under the name, indented a little */
        indent = 4;
        width = cols - indent - 1 > LEAST ? cols - indent - 1 : LEAST;
        printf("\n%*s", indent, "");
    } else if (used >= NAME_WIDTH) {
        printf("\n%*s", indent, "");
    } else {
        printf("%*s", NAME_WIDTH - used, "");
    }
    int column = 0;
    const char *p = text;
    while (*p) {
        while (*p == ' ')
            p++;
        if (*p == '\0')
            break;
        /* a word, or a `marked` span with its spaces, as one piece; its length on screen leaves out the marks */
        const char *start = p;
        int length = 0;
        if (*p == '`') {
            for (p++; *p && *p != '`'; p++)
                length++;
            if (*p == '`')
                p++;
            while (*p && *p != ' ') {   /* punctuation right after the span */
                p++;
                length++;
            }
        } else {
            for (; *p && *p != ' '; p++)
                length++;
        }
        if (column > 0 && column + 1 + length > width) {
            printf("\n%*s", indent, "");
            column = 0;
        } else if (column > 0) {
            putchar(' ');
            column++;
        }
        column += length;
        for (const char *q = start; q < p; q++) {
            if (*q != '`') {
                putchar(*q);
                continue;
            }
            const char *close = strchr(q + 1, '`');
            if (close == NULL || close > p)
                continue;
            printf("%s%.*s%s", COMMAND, (int)(close - q - 1), q + 1, PLAIN);
            q = close;
        }
    }
    putchar('\n');
}

static void help(void)
{
    help_entry("/help", "this list");
    help_entry("/memory N", "send the model only your new message and the last N exchanges (a question and its "
                            "answer). `/memory 0` sends only the new message, `/memory auto` as much as fits. "
                            "Kept for later sessions; `/memory` alone shows it.");
    help_entry("/tools", "list the tools the model is offered. `/tools off` stops offering them, which makes "
                         "each request smaller; `/tools on` brings them back. Kept for later sessions.");
    help_entry("/new", "start a new conversation: the old one is gone for good, from the model's memory too, and "
                       "the screen is cleared");
    help_entry("/forget", "the model forgets the conversation so far");
    help_entry("/remember", "it remembers it again, as much as fits");
    help_entry("/quit", "quit; so do `/exit`, `quit`, `exit`, an empty line and `Ctrl-D`");
    help_entry("Ctrl-C", "stop a reply; a second one quits");
}

int chat_main(helper_core *core, const char *models_dir, const char *registry_path, const char *settings_path,
              FILE *log, int think)
{
    use_colors();
    shell sh = { .models_dir = models_dir, .settings_path = settings_path, .log = log, .think = think };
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
    char line[8192];
    while (ok) {
        if (sh.stopped)
            platform_drop_typed_ahead();
        sh.stopped = 0;
        printf("\n%s›%s %s", BOLD, PLAIN, YOU);
        fflush(stdout);
        char *got = fgets(line, sizeof line, stdin);
        printf("%s", PLAIN);
        if (got == NULL)
            break;
        size_t n = strlen(line);
        while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r'))
            line[--n] = '\0';
        if (n == 0)
            break;
        if (is_quit(line) || is_command(line))
            repaint_command(line);
        if (is_quit(line))
            break;
        if (is_command(line)) {
            if (words_in(line) > 2)
                printf("%sa command takes at most one word after it; %s/help%s%s lists them%s\n", NOTE, COMMAND, PLAIN,
                       NOTE, PLAIN);
            else if (words_in(line) == 2 && (names(line, "/help") || names(line, "/new") || names(line, "/forget")
                                             || names(line, "/remember") || names(line, "/quit") || names(line, "/exit"))) {
                char word[16];
                sscanf(line, " %15s", word);
                printf("%s%s%s%s takes nothing after it%s\n", COMMAND, word, PLAIN, NOTE, PLAIN);
            } else if (is_word(line, "/help"))
                help();
            else if (names(line, "/memory"))
                ok = setting_command(&sh, core, line, "memory", "exchanges");
            else if (names(line, "/tools"))
                ok = setting_command(&sh, core, line, "tools", "state");
            else if (is_word(line, "/new"))
                ok = new_command(&sh, core);
            else if (is_word(line, "/forget"))
                ok = run_command(&sh, core, "forget");
            else if (is_word(line, "/remember"))
                ok = run_command(&sh, core, "remember");
            else
                printf("%sno such command; %s/help%s%s lists them%s\n", NOTE, COMMAND, PLAIN, NOTE, PLAIN);
            continue;
        }
        d = message("user_said", &root);
        yyjson_mut_obj_add_str(d, root, "run", "main");
        if (sh.think)
            yyjson_mut_obj_add_bool(d, root, "think", true);
        add_text_parts(d, root, line);
        ok = push(&sh.q, finish(d, root)) && drain(&sh, core);
    }
    printf("\n");
    model_free(sh.model);
    free(sh.q.items);
    free(sh.streamed_reasoning.p);
    free(sh.streamed_text.p);
    return ok ? 0 : 1;
}
