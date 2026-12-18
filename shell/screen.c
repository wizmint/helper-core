/* The terminal chat's screen (screen.h): its colors and styles, and the few drawings that are more than printing. */
#include "screen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"

/* Markdown (markup.h): in a reply, bold and headings are also white; in reasoning everything keeps its grey, and
 * the shell resets the color after each piece. Code is on a dark grey background in both. Without colors, the text
 * as the model wrote it. */
markup_style REPLY_STYLE = { .bold = "" }, REASONING_STYLE = { .bold = "" };
#define RULE "────────────────────────────────────────"

/* The colors, as terminal escapes; all "" without color (use_colors). 256-color codes: 75 is a light sky blue, 242 a
 * dark grey that still reads on a black background. */
const char *YOU = "", *COMMAND = "", *REASONING = "", *NOTE = "", *BOLD = "", *PLAIN = "";
volatile sig_atomic_t colored;   /* colors are on: the terminal may be in one, put it back before quitting */
static int clearable;   /* the output is a terminal (or the tests say to act as if), so it can be cleared */

void use_colors(void)
{
    const char *no = getenv("NO_COLOR"), *force = getenv("CLICOLOR_FORCE");   /* force: for the shell's tests */
    int forced = force != NULL && *force != '\0' && strcmp(force, "0") != 0;
    clearable = platform_stdout_is_terminal() || forced;
    if (!clearable || (no != NULL && *no != '\0'))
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

/* Shows the line just typed again in the command color, over the blue it was typed in. */
void repaint_command(const char *line)
{
    if (*COMMAND == '\0' || !platform_stdin_is_terminal())
        return;
    size_t cols = (size_t)platform_columns();
    size_t rows = (2 + strlen(line) + cols - 1) / cols;   /* the prompt is 2 columns wide */
    printf("\033[%zuA\r\033[J%s›%s %s%s%s\n", rows ? rows : 1, BOLD, PLAIN, COMMAND, line, PLAIN);
}

/* One /help entry: the command, then what it does, wrapped to the terminal's width and kept in its own column, so
 * every line of a description starts under the first. In the description, `/memory 0` marks a command: shown in
 * the command color, never broken across lines. */
void help_entry(const char *name, const char *text)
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

void clear_screen(void)
{
    if (clearable)
        printf("\033[H\033[2J\033[3J");
}
