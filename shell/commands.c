#include "commands.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "messages.h"
#include "platform.h"
#include "screen.h"

int is_command(const char *line)
{
    while (*line == ' ' || *line == '\t')
        line++;
    return line[0] == '/' && ((line[1] >= 'a' && line[1] <= 'z') || (line[1] >= 'A' && line[1] <= 'Z'));
}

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

int is_quit(const char *line)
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

static int setting_command(shell *sh, helper_core *core, char *line, const char *kind, const char *field)
{
    const char *arg = argument(line);
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message(kind, &root);
    if (arg[0] != '\0')
        yyjson_mut_obj_add_strcpy(d, root, field, arg);
    return push(&sh->q, finish(d, root)) && drain(sh, core);
}

static char *rest_of(char *line)
{
    while (*line == ' ' || *line == '\t')
        line++;
    while (*line && *line != ' ' && *line != '\t')
        line++;
    while (*line == ' ' || *line == '\t')
        line++;
    return line;
}

static int recall_command(shell *sh, helper_core *core, char *line)
{
    const char *question = rest_of(line);
    if (question[0] == '\0') {
        long messages = 0;
        int64_t since = 0;
        char day[32] = "";
        struct tm tm;
        if (sh->store == NULL || !store_count(sh->store, "main", &messages, &since)) {
            printf("%sthe conversation is not being kept, so there is nothing to recall%s\n", NOTE, PLAIN);
            return 1;
        }
        if (messages == 0) {
            printf("%sthere is nothing to recall yet. Ask with %s/recall what is my name?%s\n", NOTE, COMMAND, PLAIN);
            return 1;
        }
        if (platform_local_time((time_t)since, &tm))
            strftime(day, sizeof day, "%Y-%m-%d", &tm);
        printf("%srecall searches %ld earlier message%s, from %s. Ask with %s/recall what is my name?%s\n", NOTE,
               messages, messages == 1 ? "" : "s", day, COMMAND, PLAIN);
        return 1;
    }
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message("recall", &root);
    yyjson_mut_obj_add_str(d, root, "run", "main");
    if (sh->think)
        yyjson_mut_obj_add_bool(d, root, "think", true);
    add_text_parts(d, root, question);
    return push(&sh->q, finish(d, root)) && drain(sh, core);
}

static int new_command(shell *sh, helper_core *core)
{
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message("end_run", &root);
    yyjson_mut_obj_add_str(d, root, "run", "main");
    int ok = push(&sh->q, finish(d, root)) && drain(sh, core);
    if (ok)
        clear_screen();
    return ok;
}

static int run_command(shell *sh, helper_core *core, const char *kind)
{
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message(kind, &root);
    yyjson_mut_obj_add_str(d, root, "run", "main");
    return push(&sh->q, finish(d, root)) && drain(sh, core);
}

static void help(void)
{
    help_entry("/help", "this list");
    help_entry("/memory N", "send the model only your new message and the last N exchanges (a question and its "
                            "answer). `/memory 0` sends only the new message, `/memory auto` as much as fits. "
                            "Kept for later sessions; `/memory` alone shows it.");
    help_entry("/tools", "list the tools the model is offered. `/tools off` stops offering them, which makes "
                         "each request smaller; `/tools on` brings them back. Kept for later sessions.");
    help_entry("/compact", "what happens when the conversation stops fitting the model's context: `/compact off` "
                           "drops its oldest part, `/compact auto` has the model summarize it first. Off unless you "
                           "turn it on; kept for later sessions; `/compact` alone shows it.");
    help_entry("/recall Q", "search everything said in this conversation, also what the model no longer sees, and "
                            "answer the question Q from what is found. `/recall` alone says how much it can search.");
    help_entry("/new", "start a new conversation: the old one is deleted for good, from this computer and from the "
                       "model's memory, and the screen is cleared. The conversation is otherwise kept when you quit.");
    help_entry("/forget", "the model forgets the conversation so far");
    help_entry("/remember", "it remembers it again, as much as fits");
    help_entry("/quit", "quit; so do `/exit`, `quit`, `exit`, an empty line and `Ctrl-D`");
    help_entry("Ctrl-C", "stop a reply; a second one quits");
}

int command(shell *sh, helper_core *core, char *line)
{
    int ok = 1;
    if (names(line, "/recall"))
        ok = recall_command(sh, core, line);
    else if (words_in(line) > 2)
        printf("%sa command takes at most one word after it; %s/help%s%s lists them%s\n", NOTE, COMMAND, PLAIN, NOTE,
               PLAIN);
    else if (words_in(line) == 2
             && (names(line, "/help") || names(line, "/new") || names(line, "/forget") || names(line, "/remember")
                 || names(line, "/quit") || names(line, "/exit"))) {
        char word[16];
        sscanf(line, " %15s", word);
        printf("%s%s%s%s takes nothing after it%s\n", COMMAND, word, PLAIN, NOTE, PLAIN);
    } else if (is_word(line, "/help"))
        help();
    else if (names(line, "/memory"))
        ok = setting_command(sh, core, line, "memory", "exchanges");
    else if (names(line, "/tools"))
        ok = setting_command(sh, core, line, "tools", "state");
    else if (names(line, "/compact"))
        ok = setting_command(sh, core, line, "compact", "state");
    else if (is_word(line, "/new"))
        ok = new_command(sh, core);
    else if (is_word(line, "/forget"))
        ok = run_command(sh, core, "forget");
    else if (is_word(line, "/remember"))
        ok = run_command(sh, core, "remember");
    else
        printf("%sno such command; %s/help%s%s lists them%s\n", NOTE, COMMAND, PLAIN, NOTE, PLAIN);
    return ok;
}
