#include "editor.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ESC = 27, DEL = 127, HISTORY_MOST = 500, TAB_SPACES = 4, PROMPT_COLS = 2, LEAST_COLS = 4 };
enum { PLAIN_KEY, GOT_ESC, GOT_CSI, GOT_SS3 };

static int reserve(editor_text *t, size_t more)
{
    if (t->n + more + 1 <= t->cap)
        return 1;
    size_t cap = t->cap ? t->cap : 64;
    while (cap < t->n + more + 1)
        cap *= 2;
    char *p = realloc(t->p, cap);
    if (p == NULL)
        return 0;
    t->p = p;
    t->cap = cap;
    return 1;
}

static void add(editor_text *t, const char *s, size_t n)
{
    if (!reserve(t, n))
        return;
    memcpy(t->p + t->n, s, n);
    t->n += n;
    t->p[t->n] = '\0';
}

static void adds(editor_text *t, const char *s)
{
    add(t, s, strlen(s));
}

static void set_text(editor_text *t, const char *s, size_t n)
{
    t->n = 0;
    add(t, s, n);
    if (t->p == NULL && reserve(t, 0))
        t->p[0] = '\0';
}

static int follows(unsigned char c)
{
    return (c & 0xC0) == 0x80;
}

static void insert(editor *e, const char *s, size_t n)
{
    editor_text *t = &e->text;
    if (t->n + n > EDITOR_MOST) {
        e->too_long = 1;
        return;
    }
    if (!reserve(t, n))
        return;
    memmove(t->p + e->at + n, t->p + e->at, t->n - e->at);
    memcpy(t->p + e->at, s, n);
    t->n += n;
    t->p[t->n] = '\0';
    e->at += n;
}

static void cut(editor *e, size_t from, size_t to)
{
    editor_text *t = &e->text;
    if (from >= to)
        return;
    memmove(t->p + from, t->p + to, t->n - to);
    t->n -= to - from;
    t->p[t->n] = '\0';
    if (e->at > to)
        e->at -= to - from;
    else if (e->at > from)
        e->at = from;
}

static size_t before(const editor *e, size_t at)
{
    if (at == 0)
        return 0;
    at--;
    while (at > 0 && follows((unsigned char)e->text.p[at]))
        at--;
    return at;
}

static size_t after(const editor *e, size_t at)
{
    if (at >= e->text.n)
        return e->text.n;
    at++;
    while (at < e->text.n && follows((unsigned char)e->text.p[at]))
        at++;
    return at;
}

static size_t line_start(const editor *e, size_t at)
{
    while (at > 0 && e->text.p[at - 1] != '\n')
        at--;
    return at;
}

static size_t line_end(const editor *e, size_t at)
{
    while (at < e->text.n && e->text.p[at] != '\n')
        at++;
    return at;
}

static int is_space(char c)
{
    return c == ' ' || c == '\n' || c == '\t';
}

static size_t word_before(const editor *e, size_t at)
{
    while (at > 0 && is_space(e->text.p[at - 1]))
        at--;
    while (at > 0 && !is_space(e->text.p[at - 1]))
        at--;
    return at;
}

static size_t word_after(const editor *e, size_t at)
{
    while (at < e->text.n && is_space(e->text.p[at]))
        at++;
    while (at < e->text.n && !is_space(e->text.p[at]))
        at++;
    return at;
}

/* Characters, not bytes, from the start of the line to `at`. */
static size_t column(const editor *e, size_t at)
{
    size_t n = 0;
    for (size_t i = line_start(e, at); i < at; i++)
        if (!follows((unsigned char)e->text.p[i]))
            n++;
    return n;
}

static size_t to_column(const editor *e, size_t start, size_t col)
{
    size_t at = start;
    while (col > 0 && at < e->text.n && e->text.p[at] != '\n') {
        at = after(e, at);
        col--;
    }
    return at;
}

static void load(editor *e, const char *s, size_t n)
{
    set_text(&e->text, s, n);
    e->at = e->text.n;
}

static void history_back(editor *e)
{
    if (e->browsing == 0)
        return;
    if (e->browsing == e->nhistory)
        set_text(&e->kept, e->text.p != NULL ? e->text.p : "", e->text.n);
    e->browsing--;
    load(e, e->history[e->browsing], strlen(e->history[e->browsing]));
}

static void history_on(editor *e)
{
    if (e->browsing >= e->nhistory)
        return;
    e->browsing++;
    if (e->browsing == e->nhistory)
        load(e, e->kept.p != NULL ? e->kept.p : "", e->kept.n);
    else
        load(e, e->history[e->browsing], strlen(e->history[e->browsing]));
}

static void up(editor *e)
{
    size_t start = line_start(e, e->at);
    if (start == 0) {
        history_back(e);
        return;
    }
    size_t col = column(e, e->at);
    e->at = to_column(e, line_start(e, start - 1), col);
}

static void down(editor *e)
{
    size_t end = line_end(e, e->at);
    if (end == e->text.n) {
        history_on(e);
        return;
    }
    size_t col = column(e, e->at);
    e->at = to_column(e, end + 1, col);
}

static void spaces(editor *e)
{
    insert(e, "    ", TAB_SPACES);
}

static int number(const char *s, size_t n, size_t *i)
{
    int v = 0;
    while (*i < n && s[*i] >= '0' && s[*i] <= '9')
        v = v * 10 + (s[(*i)++] - '0');
    return v;
}

static editor_status sequence(editor *e, char final)
{
    size_t i = 0;
    int a = number(e->seq, e->nseq, &i), b = 0, c = 0;
    if (i < e->nseq && e->seq[i] == ';') {
        i++;
        b = number(e->seq, e->nseq, &i);
    }
    if (i < e->nseq && e->seq[i] == ';') {
        i++;
        c = number(e->seq, e->nseq, &i);
    }
    int word = b == 3 || b == 5;
    /* Shift-Enter, or Ctrl-Enter, where the terminal tells them from Enter: kitty's keys (13;2u) and xterm's
       modifyOtherKeys (27;2;13~). */
    int new_line = (final == 'u' && a == '\r') || (final == '~' && a == 27 && c == '\r');
    if (final == '~' && a == 200)
        e->pasting = 1;
    else if (final == '~' && a == 201) {
        e->pasting = 0;
        e->after_cr = 0;
    } else if (e->pasting)
        return EDITOR_GOING;
    else if (new_line)
        insert(e, "\n", 1);
    else if (final == '~' && a == 3)
        cut(e, e->at, after(e, e->at));
    else if ((final == '~' && (a == 1 || a == 7)) || final == 'H')
        e->at = line_start(e, e->at);
    else if ((final == '~' && (a == 4 || a == 8)) || final == 'F')
        e->at = line_end(e, e->at);
    else if (final == 'A')
        up(e);
    else if (final == 'B')
        down(e);
    else if (final == 'C')
        e->at = word ? word_after(e, e->at) : after(e, e->at);
    else if (final == 'D')
        e->at = word ? word_before(e, e->at) : before(e, e->at);
    return EDITOR_GOING;
}

static editor_status escaped(editor *e, unsigned char c)
{
    if (e->escape == GOT_ESC) {
        e->escape = PLAIN_KEY;
        if (c == '[' || c == 'O') {
            e->escape = c == '[' ? GOT_CSI : GOT_SS3;
            e->nseq = 0;
        } else if (e->pasting)
            return EDITOR_GOING;
        else if (c == '\r')
            insert(e, "\n", 1);
        else if (c == 'b')
            e->at = word_before(e, e->at);
        else if (c == 'f')
            e->at = word_after(e, e->at);
        else if (c == DEL)
            cut(e, word_before(e, e->at), e->at);
        return EDITOR_GOING;
    }
    if (e->escape == GOT_SS3) {
        e->escape = PLAIN_KEY;
        e->nseq = 0;
        return e->pasting ? EDITOR_GOING : sequence(e, (char)c);
    }
    if (c >= 0x20 && c <= 0x3F) {
        if (e->nseq < sizeof e->seq)
            e->seq[e->nseq++] = (char)c;
        return EDITOR_GOING;
    }
    e->escape = PLAIN_KEY;
    return c >= 0x40 && c <= 0x7E ? sequence(e, (char)c) : EDITOR_GOING;
}

static editor_status pasted(editor *e, unsigned char c)
{
    int cr = e->after_cr;
    e->after_cr = c == '\r';
    if (c == '\r' || (c == '\n' && !cr))
        insert(e, "\n", 1);
    else if (c == '\t')
        spaces(e);
    else if (c >= 0x20 && c != DEL) {
        char b = (char)c;
        insert(e, &b, 1);
    }
    return EDITOR_GOING;
}

editor_status editor_key(editor *e, unsigned char c)
{
    if (e->escape != PLAIN_KEY)
        return escaped(e, c);
    if (c == ESC) {
        e->escape = GOT_ESC;
        return EDITOR_GOING;
    }
    if (e->pasting)
        return pasted(e, c);
    switch (c) {
    case '\r': return EDITOR_SUBMIT;
    case '\n': insert(e, "\n", 1); break;
    case 3: return EDITOR_CLEAR;
    case 4:
        if (e->text.n == 0)
            return EDITOR_END;
        cut(e, e->at, after(e, e->at));
        break;
    case DEL:
    case 8: cut(e, before(e, e->at), e->at); break;
    case 1: e->at = line_start(e, e->at); break;
    case 5: e->at = line_end(e, e->at); break;
    case 2: e->at = before(e, e->at); break;
    case 6: e->at = after(e, e->at); break;
    case 11: cut(e, e->at, line_end(e, e->at)); break;
    case 21: cut(e, line_start(e, e->at), e->at); break;
    case 23: cut(e, word_before(e, e->at), e->at); break;
    case 12: return EDITOR_REDRAW_ALL;
    case 16: up(e); break;
    case 14: down(e); break;
    case '\t': spaces(e); break;
    default:
        if (c >= 0x20) {
            char b = (char)c;
            insert(e, &b, 1);
        }
    }
    return EDITOR_GOING;
}

void editor_start(editor *e)
{
    set_text(&e->text, "", 0);
    e->kept.n = 0;
    e->at = 0;
    e->pasting = e->after_cr = e->too_long = 0;
    e->escape = PLAIN_KEY;
    e->nseq = 0;
    e->browsing = e->nhistory;
    e->drawn_row = 0;
}

void editor_remember(editor *e, const char *line)
{
    size_t n = strlen(line);
    if (n == 0 || (e->nhistory > 0 && strcmp(e->history[e->nhistory - 1], line) == 0))
        return;
    if (e->nhistory == HISTORY_MOST) {
        free(e->history[0]);
        memmove(e->history, e->history + 1, (e->nhistory - 1) * sizeof *e->history);
        e->nhistory--;
    }
    if (e->nhistory == e->history_cap) {
        size_t cap = e->history_cap ? e->history_cap * 2 : 16;
        char **h = realloc(e->history, cap * sizeof *h);
        if (h == NULL)
            return;
        e->history = h;
        e->history_cap = cap;
    }
    char *copy = malloc(n + 1);
    if (copy == NULL)
        return;
    memcpy(copy, line, n + 1);
    e->history[e->nhistory++] = copy;
}

void editor_free(editor *e)
{
    for (size_t i = 0; i < e->nhistory; i++)
        free(e->history[i]);
    free(e->history);
    free(e->text.p);
    free(e->kept.p);
    memset(e, 0, sizeof *e);
}

typedef struct {
    int row, col;
} spot;

/* Where each character goes: after the prompt on the first row, after two spaces on each new line, wrapping at the
   edge. A position just past the edge is the start of the next row. */
static spot next_spot(spot s, unsigned char c, int cols)
{
    if (c == '\n')
        return (spot){ s.row + 1, PROMPT_COLS };
    if (s.col >= cols)
        s = (spot){ s.row + 1, 0 };
    return (spot){ s.row, s.col + 1 };
}

static spot settled(spot s, int cols)
{
    return s.col >= cols ? (spot){ s.row + 1, 0 } : s;
}

static spot spot_of(const char *p, size_t n, size_t at, int cols, spot *end)
{
    spot s = { 0, PROMPT_COLS }, cursor = s;
    for (size_t i = 0; i < n; i++) {
        if (i == at)
            cursor = settled(s, cols);
        if (!follows((unsigned char)p[i]))
            s = next_spot(s, (unsigned char)p[i], cols);
    }
    if (at >= n)
        cursor = settled(s, cols);
    *end = settled(s, cols);
    return cursor;
}

int editor_rows(const char *text, size_t n, int cols)
{
    spot end;
    spot_of(text, n, n, cols < LEAST_COLS ? LEAST_COLS : cols, &end);
    return end.row + 1;
}

static void move(editor_text *out, int up, int right)
{
    char b[32];
    if (up > 0) {
        snprintf(b, sizeof b, "\033[%dA", up);
        adds(out, b);
    }
    adds(out, "\r");
    if (right > 0) {
        snprintf(b, sizeof b, "\033[%dC", right);
        adds(out, b);
    }
}

void editor_draw(editor *e, int cols, int rows, const char *prompt_style, const char *text_style, const char *plain,
                 editor_text *out)
{
    if (cols < LEAST_COLS)
        cols = LEAST_COLS;
    if (rows < 1)
        rows = 1;
    const char *p = e->text.p != NULL ? e->text.p : "";
    size_t n = e->text.n;
    spot end, cursor = spot_of(p, n, e->at, cols, &end);
    int top = end.row + 1 > rows ? end.row + 1 - rows : 0;
    if (cursor.row < top)
        top = cursor.row;
    move(out, e->drawn_row, 0);
    adds(out, "\033[J");
    if (top == 0) {
        adds(out, prompt_style);
        adds(out, "›");
        adds(out, plain);
        adds(out, " ");
    }
    adds(out, text_style);
    spot s = { 0, PROMPT_COLS }, last = { top, 0 };
    int begun = top == 0;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)p[i];
        if (follows(c)) {
            if (begun && s.row >= top && s.row < top + rows)
                add(out, &p[i], 1);
            continue;
        }
        spot next = next_spot(s, c, cols);
        if (next.row >= top + rows)
            break;
        if (next.row >= top) {
            if (c == '\n') {
                adds(out, begun ? "\r\n  " : "  ");
            } else {
                if (!begun && next.col > 1) {
                    char pad[16];
                    snprintf(pad, sizeof pad, "%*s", next.col - 1, "");
                    adds(out, pad);
                }
                add(out, &p[i], 1);
            }
            begun = 1;
            last = next;
        }
        s = next;
    }
    if (!begun)
        last = (spot){ top, top == 0 ? PROMPT_COLS : 0 };
    adds(out, plain);
    if (last.col >= cols) {
        adds(out, "\r\n");
        last = (spot){ last.row + 1, 0 };
    }
    move(out, last.row - cursor.row, cursor.col);
    e->drawn_row = cursor.row - top;
}
