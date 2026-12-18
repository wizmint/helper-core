/* The terminal shell's chat mode (DESIGN.md section 12): a conversation with a real model through the core.
 *
 *   helper chat [--config FILE] [--models DIR] [--registry FILE] [--log FILE] [--think]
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
 * None when the output is not a terminal (unless CLICOLOR_FORCE is set) or NO_COLOR is set (no-color.org).
 */
#include "chat_mode.h"

#include <dirent.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#if defined(__APPLE__)
#include <sys/sysctl.h>
#elif defined(_WIN32)
#include <windows.h>
#endif
#ifndef _WIN32
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

#include "helper_core.h"
#include "model.h"
#include "tools.h"
#include "yyjson.h"

static volatile sig_atomic_t interrupted, generating;

/* The colors, as terminal escapes; all "" without color (use_colors). 256-color codes: 75 is a light sky blue, 242 a
 * dark grey that still reads on a black background. */
static const char *STRONG = "", *UNSTRONG = "";   /* **bold** in a reply: bold white, and back */
static const char *THICK = "", *UNTHICK = "";     /* **bold** in reasoning: bold, in its own color */
static const char *YOU = "", *COMMAND = "", *REASONING = "", *NOTE = "", *BOLD = "", *PLAIN = "";
static volatile sig_atomic_t colored;   /* the terminal may be in a color now: put it back before quitting */

static void use_colors(void)
{
    const char *no = getenv("NO_COLOR"), *force = getenv("CLICOLOR_FORCE");   /* force: for the shell's tests */
    int forced = force != NULL && *force != '\0' && strcmp(force, "0") != 0;
#ifndef _WIN32
    if ((!isatty(STDOUT_FILENO) && !forced) || (no != NULL && *no != '\0'))
        return;
#else
    if (no != NULL && *no != '\0')
        return;
#endif
    THICK = "\033[1m";
    UNTHICK = "\033[22m";
    STRONG = "\033[1;97m";
    UNSTRONG = "\033[22;39m";
    YOU = "\033[38;5;75m";
    COMMAND = "\033[33m";
    REASONING = "\033[38;5;242m";
    NOTE = "\033[2m";
    BOLD = "\033[1m";
    PLAIN = "\033[0m";
}

/* While a reply is generated, the first Ctrl-C asks it to stop; any other Ctrl-C quits at once. Deciding here, with
 * no flag for the prompt to clear, leaves no moment in which a press is lost. The log is written line by line, so
 * nothing recorded is lost by quitting this way. */
static void on_interrupt(int sig)
{
    if (!generating || interrupted) {
#ifndef _WIN32
        if (colored)
            (void)!write(STDOUT_FILENO, "\033[0m\n", 5);
#endif
        _Exit(130);
    }
    interrupted = 1;
#ifdef _WIN32
    signal(sig, on_interrupt);   /* Windows puts the default back after each signal */
#else
    (void)sig;
#endif
}

/* A command: a line of one word starting with "/", or a quit word. */
static int is_command(const char *line)
{
    while (*line == ' ' || *line == '\t')
        line++;
    if (*line != '/')
        return 0;
    while (*line && *line != ' ' && *line != '\t')
        line++;
    while (*line == ' ' || *line == '\t')
        line++;
    return *line == '\0';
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

/* Drops what was typed in the terminal and not read yet. */
static void drop_typed_ahead(void)
{
#ifndef _WIN32
    if (isatty(STDIN_FILENO))
        tcflush(STDIN_FILENO, TCIFLUSH);
#endif
}

/* Ctrl-C goes to on_interrupt. */
static void catch_interrupts(void)
{
#ifdef _WIN32
    signal(SIGINT, on_interrupt);
#else
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_interrupt;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
#endif
}

static int64_t now_ms(void)
{
    struct timespec ts;
    if (timespec_get(&ts, TIME_UTC) != TIME_UTC)
        return (int64_t)time(NULL) * 1000;
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static uint64_t ram_bytes(void)
{
#if defined(__APPLE__)
    uint64_t bytes = 0;
    size_t len = sizeof bytes;
    return sysctlbyname("hw.memsize", &bytes, &len, NULL, 0) == 0 ? bytes : 0;
#elif defined(_WIN32)
    MEMORYSTATUSEX status;
    status.dwLength = sizeof status;
    return GlobalMemoryStatusEx(&status) ? (uint64_t)status.ullTotalPhys : 0;
#else
    long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGE_SIZE);
    return pages > 0 && size > 0 ? (uint64_t)pages * (uint64_t)size : 0;
#endif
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

/* Where a stream of text is in its **bold**: a "*" held back (it may start a "**"), and inside a bold part. */
typedef struct {
    int star;
    int bold;
} markup;

typedef struct {
    queue q;
    FILE *log;
    const char *models_dir;
    int think;
    helper_model *model;
    char model_name[256];
    /* What the model call under way has already put on the screen, so the finished reply is not shown twice. */
    text_buf streamed_reasoning, streamed_text;
    int counting;   /* the token count is on the screen's last line */
    markup reply_marks, reasoning_marks;   /* where the reply and its reasoning are in their **bold** */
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
    yyjson_mut_obj_add_uint(d, root, "ram", ram_bytes());
    push(&sh->q, finish(d, root));

    d = message("inventory", &root);
    yyjson_mut_obj_add_uint(d, root, "re", id);
    yyjson_mut_val *models = yyjson_mut_arr(d);
    DIR *dir = opendir(sh->models_dir);
    struct dirent *entry;
    while (dir != NULL && (entry = readdir(dir)) != NULL) {
        size_t n = strlen(entry->d_name);
        if (n <= 5 || strcmp(entry->d_name + n - 5, ".gguf") != 0)
            continue;
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", sh->models_dir, entry->d_name);
        model_info info;
        if (!model_inspect(path, &info))
            continue;
        yyjson_mut_val *m = yyjson_mut_obj(d);
        yyjson_mut_obj_add_strncpy(d, m, "name", entry->d_name, n - 5);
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
        closedir(dir);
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

/* A piece of text with its **bold** shown by `on` and `off` instead of by the asterisks: bold white in a reply, bold
 * in reasoning. A "*" at the end of a piece is held until the next one says whether it starts a "**". Without
 * colors, the text as it is. */
static void print_marked(markup *m, const char *text, const char *on, const char *off)
{
    if (*on == '\0') {
        fputs(text, stdout);
        return;
    }
    if (m->bold)
        fputs(on, stdout);   /* the piece before ended with a reset */
    for (const char *p = text; *p; p++) {
        if (*p != '*') {
            if (m->star)
                putchar('*');
            m->star = 0;
            putchar(*p);
        } else if (!m->star) {
            m->star = 1;
        } else {
            m->star = 0;
            m->bold = !m->bold;
            fputs(m->bold ? on : off, stdout);
        }
    }
}

/* The end of a stream: show a "*" still held, and end bold an unclosed "**" began. Nothing when neither. */
static void end_marked(markup *m, const char *off)
{
    if (!m->star && !m->bold)
        return;
    if (m->star)
        putchar('*');
    if (m->bold)
        fputs(off, stdout);
    m->star = m->bold = 0;
}

static void print_reply(shell *sh, const char *text)
{
    print_marked(&sh->reply_marks, text, STRONG, UNSTRONG);
}

static void print_reasoning(shell *sh, const char *text)
{
    fputs(REASONING, stdout);
    print_marked(&sh->reasoning_marks, text, THICK, UNTHICK);
}

static void end_reasoning(shell *sh)
{
    if (!sh->reasoning_marks.star && !sh->reasoning_marks.bold)
        return;
    fputs(REASONING, stdout);
    end_marked(&sh->reasoning_marks, UNTHICK);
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
    end_marked(&sh->reply_marks, UNSTRONG);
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
        end_marked(&sh->reply_marks, UNSTRONG);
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
    }
}

/* Hands one message to the core and carries out what comes back: first what only tells (the record, the screen),
 * then what does work, in order. Work queues the messages it leads to. */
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

/* The app's model registry as a message for the core: the file with "kind" and "now" added; NULL without one. */
static char *registry_message(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        fprintf(stderr, "%sno model registry at %s: only what model files say about themselves%s\n", NOTE, path, PLAIN);
        return NULL;
    }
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
#ifndef _WIN32
    if (*COMMAND == '\0' || !isatty(STDIN_FILENO))
        return;
    struct winsize ws;
    size_t cols = ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 ? ws.ws_col : 80;
    size_t rows = (2 + strlen(line) + cols - 1) / cols;   /* the prompt is 2 columns wide */
    printf("\033[%zuA\r\033[J%s›%s %s%s%s\n", rows ? rows : 1, BOLD, PLAIN, COMMAND, line, PLAIN);
#else
    (void)line;
#endif
}

static void help(void)
{
    printf("%s/help%s          this list\n", COMMAND, PLAIN);
    printf("%s/quit%s          quit; so do %s/exit%s, %squit%s, %sexit%s, an empty line and Ctrl-D\n", COMMAND, PLAIN,
           COMMAND, PLAIN, COMMAND, PLAIN, COMMAND, PLAIN);
    printf("%sCtrl-C%s         stop a reply; a second one quits\n", COMMAND, PLAIN);
}

int chat_main(helper_core *core, const char *models_dir, const char *registry_path, FILE *log, int think)
{
    use_colors();
    shell sh = { .models_dir = models_dir, .log = log, .think = think };
    catch_interrupts();
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message("start", &root);
    int ok = push(&sh.q, finish(d, root));
    char *registry = registry_message(registry_path);
    if (ok && registry != NULL)
        ok = push(&sh.q, registry);
    ok = ok && drain(&sh, core);
    if (ok && sh.model == NULL) {
        fprintf(stderr, "helper: no model could be loaded from %s\n", models_dir);
        ok = 0;
    }
    char line[8192];
    while (ok) {
        if (sh.stopped)
            drop_typed_ahead();
        sh.stopped = 0;
        printf("\n%s›%s %s", BOLD, PLAIN, YOU);
        fflush(stdout);
        colored = *YOU != '\0';
        char *got = fgets(line, sizeof line, stdin);
        printf("%s", PLAIN);
        colored = 0;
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
            if (is_word(line, "/help"))
                help();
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
