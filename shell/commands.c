/* The chat's commands (commands.h): which lines are commands, and what each one sends the core. The core decides
 * what they mean; here they are only recognised and passed on. */
#include "commands.h"

#include <stdio.h>
#include <string.h>

#include "messages.h"
#include "screen.h"

/* A command: any line starting with "/" and a letter, however many words follow; it is never sent to the model, so
 * a mistyped command cannot become a message ("/forget everything"). Also the quit words. */
int is_command(const char *line)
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
    if (ok)
        clear_screen();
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

int command(shell *sh, helper_core *core, char *line)
{
    int ok = 1;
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
        ok = setting_command(sh, core, line, "memory", "exchanges");
    else if (names(line, "/tools"))
        ok = setting_command(sh, core, line, "tools", "state");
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
