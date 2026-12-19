#ifndef HELPER_EDITOR_H
#define HELPER_EDITOR_H

#include <stddef.h>

/* The prompt's line editor. It takes the bytes the terminal sends, one at a time, and keeps the message being
   written, which may run over many lines: a paste arrives whole (bracketed paste), and Alt-Enter or Ctrl-J starts
   a new line. It never reads or writes the terminal itself: editor_draw writes what to show into a buffer, so it
   can be tested by feeding it keys. */

typedef struct {
    char *p;
    size_t n, cap;
} editor_text;

typedef struct {
    editor_text text;
    size_t at;
    int pasting, after_cr, too_long;
    int escape;
    char seq[16];
    size_t nseq;
    char **history;
    size_t nhistory, history_cap, browsing;
    editor_text kept;
    int drawn_row;
} editor;

typedef enum { EDITOR_GOING, EDITOR_SUBMIT, EDITOR_END, EDITOR_CLEAR, EDITOR_REDRAW_ALL } editor_status;

enum { EDITOR_MOST = 1 << 20 };

void editor_start(editor *e);
editor_status editor_key(editor *e, unsigned char c);
void editor_remember(editor *e, const char *line);
void editor_free(editor *e);

/* What to write to show the prompt and the message, with the cursor where it is, from wherever the last draw
   left it. Shows at most `rows` rows, keeping the cursor's in view. */
void editor_draw(editor *e, int cols, int rows, const char *prompt_style, const char *text_style, const char *plain,
                 editor_text *out);

/* How many rows a message takes after the prompt, at this width. */
int editor_rows(const char *text, size_t n, int cols);

#endif
