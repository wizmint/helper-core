/* Showing a model's Markdown in the terminal as it streams, with the terminal's styles instead of the marks:
 * headings, lists, quotes, rules, code blocks, and **bold**, *italic*, ~~strike~~ and `code` within a line.
 * Shell work: what it looks like, nothing the core decides. markup.c lists exactly what is understood. */
#ifndef HELPER_MARKUP_H
#define HELPER_MARKUP_H

#include <stdbool.h>
#include <stdio.h>

/* What to print for each part, as terminal codes and characters. With `bold` "", the text is shown as it is,
 * marks and all. */
typedef struct {
    const char *bold, *unbold;
    const char *italic, *unitalic;
    const char *strike, *unstrike;
    const char *code, *uncode;          /* code spans and code blocks */
    const char *heading[3];             /* #, ##, ### and deeper */
    const char *unheading;
    const char *faint, *unfaint;        /* list numbers, quote bars, rules, a code block's language */
    const char *bullet;                 /* for -, * and + list items */
    const char *quote;                  /* for > */
    const char *rule;                   /* for ---, *** and ___ */
    bool reset_between_pieces;          /* the caller resets all styles after each piece: set them again */
} markup_style;

enum { MARKUP_LEAD_MAX = 40 };

/* Where a stream is. Zero it to start. */
typedef struct {
    /* within a line */
    char held;              /* '*', '_', '~' or '`' being counted, or 0 */
    int count;
    bool escape;            /* a backslash, waiting for the next character */
    char prev;              /* the last character shown; 0 at the start */
    int code_marks;         /* the backticks that opened the code span */
    bool strong_star, strong_under, emph_star, emph_under, strike, code;
    /* the line */
    bool mid_line;          /* the start of the line has been decided */
    char lead[MARKUP_LEAD_MAX];   /* the start of the line, held until it says what the line is */
    int nlead;
    int heading;            /* this line's heading level; 0 for none */
    bool fence_line;        /* this line opened a code block: the rest is its language */
    int fence_info;         /* characters of that language shown */
    bool block_line;        /* this line is a line of a code block */
    /* across lines */
    bool block;             /* inside a fenced code block */
    char fence_char;
    int fence_len;
} markup;

/* One piece of the stream. What decides the meaning of a mark or a line waits for the next piece. */
void markup_print(markup *m, const char *text, const markup_style *s, FILE *out);

/* The end of the stream: what is held is shown, styles still on are turned off, and the state starts over. */
void markup_end(markup *m, const markup_style *s, FILE *out);

/* Whether markup_end has anything to do. */
bool markup_pending(const markup *m);

#endif
