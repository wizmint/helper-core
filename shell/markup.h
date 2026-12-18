/* Showing a model's Markdown emphasis in the terminal as it streams: **bold**, *italic*, _underline_ and `code`,
 * drawn with the terminal's styles instead of the marks. Shell work: what it looks like, nothing the core decides. */
#ifndef HELPER_MARKUP_H
#define HELPER_MARKUP_H

#include <stdbool.h>
#include <stdio.h>

/* The terminal codes for each style, on and off; all "" to show the text as it is, marks and all. */
typedef struct {
    const char *bold, *unbold;
    const char *italic, *unitalic;
    const char *underline, *ununderline;
    const char *code, *uncode;
    bool reset_between_pieces;   /* the caller resets all styles after each piece: set them again at the next */
} markup_style;

/* Where a stream is: marks held back until the next character says what they are, and the styles that are on. */
typedef struct {
    char held;          /* '*', '_' or '`' being counted, or 0 */
    int count;          /* how many */
    char prev;          /* the last character shown; 0 at the start */
    int code_marks;     /* the backticks that opened the code span: the same number closes it */
    bool bold, italic, underline, code;
} markup;

/* One piece of the stream. A mark at its end waits for the next piece. */
void markup_print(markup *m, const char *text, const markup_style *s, FILE *out);

/* The end of the stream: marks still held are shown as they are, styles still on are turned off. */
void markup_end(markup *m, const markup_style *s, FILE *out);

/* Whether markup_end has anything to do. */
bool markup_pending(const markup *m);

#endif
