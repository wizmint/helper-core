/* Markdown emphasis in the terminal (markup.h).
 *
 * The marks:
 *
 *   **bold**     a pair of asterisks turns bold on or off, wherever it is
 *   ***both***   three turn bold and italic on or off
 *   *italic*     one asterisk, by Markdown's rule below
 *   _underline_  one underscore, by the same rule (Markdown would make this italic; here it underlines)
 *   `code`       a run of backticks opens a code span, and a run as long closes it; inside it nothing else is a mark,
 *                so code fences (```) work too
 *
 * The rule, for a single "*" or "_": it opens when the next character is not a space and the one before is not a
 * letter or digit, and closes when the one before is not a space and the next is not a letter or digit. Otherwise it
 * is just a character: "2 * 3", "* a bullet", "snake_case" and "a_b_c" stay as they are. Bytes above 127 (letters
 * of other scripts, in UTF-8) count as letters.
 *
 * A model streams its reply in pieces that can split a mark ("*" then "*bold"), so marks are held until the
 * character after them arrives. */
#include "markup.h"

static bool is_space(char c)
{
    return c == 0 || c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool is_word(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (unsigned char)c >= 128;
}

static void literal(markup *m, char c, int n, FILE *out)
{
    for (int i = 0; i < n; i++)
        fputc(c, out);
    m->prev = c;
}

/* A single "*" or "_": turns `on` on or off by the rule, or is shown as it is. */
static void flank(markup *m, bool *on, char c, char next, const char *start, const char *stop, FILE *out)
{
    if (!*on && !is_space(next) && !is_word(m->prev)) {
        *on = true;
        fputs(start, out);
    } else if (*on && !is_space(m->prev) && !is_word(next)) {
        *on = false;
        fputs(stop, out);
    } else {
        literal(m, c, 1, out);
    }
}

/* Decides what the held marks were, now that the character after them (`next`, 0 at the end) is known. */
static void resolve(markup *m, char next, const markup_style *s, FILE *out)
{
    char c = m->held;
    int n = m->count;
    m->held = 0;
    m->count = 0;
    if (c == '`') {
        if (!m->code) {
            m->code = true;
            m->code_marks = n;
            fputs(s->code, out);
        } else if (n == m->code_marks) {
            m->code = false;
            fputs(s->uncode, out);
        } else {
            literal(m, c, n, out);
        }
    } else if (c == '*' && (n == 2 || n == 3)) {
        m->bold = !m->bold;
        fputs(m->bold ? s->bold : s->unbold, out);
        if (n == 3) {
            m->italic = !m->italic;
            fputs(m->italic ? s->italic : s->unitalic, out);
        }
    } else if (c == '*' && n == 1) {
        flank(m, &m->italic, c, next, s->italic, s->unitalic, out);
    } else if (c == '_' && n == 1) {
        flank(m, &m->underline, c, next, s->underline, s->ununderline, out);
    } else {
        literal(m, c, n, out);
    }
}

static void resume(const markup *m, const markup_style *s, FILE *out)
{
    if (m->bold)
        fputs(s->bold, out);
    if (m->italic)
        fputs(s->italic, out);
    if (m->underline)
        fputs(s->underline, out);
    if (m->code)
        fputs(s->code, out);
}

void markup_print(markup *m, const char *text, const markup_style *s, FILE *out)
{
    if (*s->bold == '\0') {
        fputs(text, out);
        return;
    }
    if (s->reset_between_pieces)
        resume(m, s, out);
    for (const char *p = text; *p; p++) {
        char c = *p;
        if (m->held != 0 && c == m->held) {
            m->count++;
            continue;
        }
        if (m->held != 0)
            resolve(m, c, s, out);
        if (c == '`' || (!m->code && (c == '*' || c == '_'))) {
            m->held = c;
            m->count = 1;
            continue;
        }
        fputc(c, out);
        m->prev = c;
    }
}

bool markup_pending(const markup *m)
{
    return m->held != 0 || m->bold || m->italic || m->underline || m->code;
}

void markup_end(markup *m, const markup_style *s, FILE *out)
{
    if (*s->bold != '\0') {
        if (m->held != 0)
            resolve(m, 0, s, out);
        if (m->bold)
            fputs(s->unbold, out);
        if (m->italic)
            fputs(s->unitalic, out);
        if (m->underline)
            fputs(s->ununderline, out);
        if (m->code)
            fputs(s->uncode, out);
    }
    *m = (markup){ 0 };
}
