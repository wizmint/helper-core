#include "screen.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "editor.h"
#include "platform.h"

markup_style REPLY_STYLE = { .bold = "" }, REASONING_STYLE = { .bold = "" };
#define RULE "────────────────────────────────────────"

const char *YOU = "", *COMMAND = "", *REASONING = "", *NOTE = "", *BOLD = "", *PLAIN = "";
static int clearable;

void use_colors(void)
{
    const char *no = getenv("NO_COLOR"), *force = getenv("CLICOLOR_FORCE");
    int forced = force != NULL && *force != '\0' && strcmp(force, "0") != 0;
    clearable = platform_stdout_is_terminal() || forced;
    if (!clearable || (no != NULL && *no != '\0'))
        return;
    REPLY_STYLE = (markup_style){
        .bold = "\033[1;97m",
        .unbold = "\033[22;39m",
        .italic = "\033[3m",
        .unitalic = "\033[23m",
        .strike = "\033[9m",
        .unstrike = "\033[29m",
        .code = "\033[48;5;236m",
        .uncode = "\033[49m",
        .heading = { "\033[1;4;97m", "\033[1;97m", "\033[1m" },
        .unheading = "\033[22;24;39m",
        .faint = "\033[38;5;242m",
        .unfaint = "\033[39m",
        .bullet = "•",
        .quote = "│",
        .rule = RULE,
    };
    REASONING_STYLE = (markup_style){
        .bold = "\033[1m",
        .unbold = "\033[22m",
        .italic = "\033[3m",
        .unitalic = "\033[23m",
        .strike = "\033[9m",
        .unstrike = "\033[29m",
        .code = "\033[48;5;236m",
        .uncode = "\033[49m",
        .heading = { "\033[1;4m", "\033[1m", "\033[1m" },
        .unheading = "\033[22;24m",
        .faint = "\033[2m",
        .unfaint = "\033[22m",
        .bullet = "•",
        .quote = "│",
        .rule = RULE,
        .reset_between_pieces = true,
    };
    YOU = "\033[38;5;75m";
    COMMAND = "\033[33m";
    REASONING = "\033[38;5;242m";
    NOTE = "\033[38;5;208m";
    BOLD = "\033[1m";
    PLAIN = "\033[0m";
}

int help_entry(const char *name, const char *text)
{
    int lines = 1;
    enum { NAME_WIDTH = 21, LEAST = 24 };
    int cols = platform_columns(), width = cols - NAME_WIDTH - 1;
    int indent = NAME_WIDTH;
    printf("%s%s%s", COMMAND, name, PLAIN);
    int used = (int)strlen(name);
    if (width < LEAST) {
        indent = 4;
        width = cols - indent - 1 > LEAST ? cols - indent - 1 : LEAST;
        printf("\n%*s", indent, "");
        lines++;
    } else if (used >= NAME_WIDTH) {
        printf("\n%*s", indent, "");
        lines++;
    } else {
        printf("%*s", NAME_WIDTH - used, "");
    }
    fputs(COMMAND, stdout);
    int column = 0;
    const char *p = text;
    while (*p) {
        while (*p == ' ')
            p++;
        if (*p == '\0')
            break;
        const char *start = p;
        int length = 0;
        if (*p == '`') {
            for (p++; *p && *p != '`'; p++)
                length++;
            if (*p == '`')
                p++;
            while (*p && *p != ' ') {
                p++;
                length++;
            }
        } else {
            for (; *p && *p != ' '; p++)
                length++;
        }
        if (column > 0 && column + 1 + length > width) {
            printf("%s\n%*s%s", PLAIN, indent, "", COMMAND);
            lines++;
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
            printf("%.*s", (int)(close - q - 1), q + 1);
            q = close;
        }
    }
    printf("%s\n", PLAIN);
    return lines;
}

static int rows_of(const char *line)
{
    return editor_rows(line, strlen(line), platform_columns());
}

int prompt_rows(const char *line)
{
    return rows_of(line);
}

void erase_above(int rows, const char *line)
{
    int line_rows = rows_of(line);
    if (!clearable || !platform_stdin_is_terminal() || rows <= 0 || line_rows >= platform_rows() - 1)
        return;
    printf("\033[%dA\r\033[J%s›%s %s", rows + line_rows, BOLD, PLAIN, YOU);
    for (const char *c = line; *c; c++)
        if (*c == '\n')
            fputs("\n  ", stdout);
        else
            putchar(*c);
    printf("%s\n", PLAIN);
}

void clear_screen(void)
{
    if (clearable)
        printf("\033[H\033[2J\033[3J");
}
