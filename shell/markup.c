/* Markdown in the terminal (markup.h). Where this and Markdown could differ, it does what Markdown does.
 *
 * Lines, by how they start (after up to a few spaces of indent, which is kept):
 *
 *   # Heading      one to six #s and a space: the marks are hidden, the line is styled by its level
 *   - item         -, * or + and a space: a bullet; nested lists keep their indent
 *   1. item        digits, then . or ) and a space: the number is kept, faint
 *   > quote        a bar instead of the >; the rest of the line can be a list or a heading too
 *   ---            three or more of -, * or _ (spaces allowed) and nothing else: a rule
 *   ```lang        three or more ` or ~: a code block until a fence as long; its lines are shown as they are,
 *                  on the code background, and the fences are hidden except for the language, shown faint
 *
 * Within a line:
 *
 *   **bold** __bold__   *italic* _italic_   ***both***   ~~strike~~   `code` (a run of backticks, closed by a run
 *   as long; nothing inside is a mark)   \* (a backslash shows the punctuation after it as it is)
 *
 * A single * or _ opens when the next character is not a space and the one before is not a letter or digit, and
 * closes when the one before is not a space and the next is not a letter or digit; a pair of them, or of ~, needs
 * only no space inside. Otherwise a mark is just a character: "2 * 3", "2 ** 3", "snake_case", "~5" stay as they
 * are. Bytes above 127 (letters of other scripts, in UTF-8) count as letters.
 *
 * Not understood, so shown as typed: links, images, tables, HTML, headings underlined with === or ---.
 *
 * A model streams in pieces that can split a mark ("*" then "*bold") or the start of a line ("#" then "# Title"),
 * so marks are held until the character after them arrives, and the start of each line until it says what the line
 * is. */
#include "markup.h"

#include <string.h>

static bool is_space(char c)
{
    return c == 0 || c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static bool is_word(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || (unsigned char)c >= 128;
}

static bool is_punct(char c)
{
    return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') || (c >= '{' && c <= '~');
}

/* Characters that can make up the start of a line that means something. */
static bool is_lead(char c)
{
    return c == ' ' || c == '\t' || c == '#' || c == '>' || c == '-' || c == '*' || c == '+' || c == '_' || c == '`'
        || c == '~' || c == '.' || c == ')' || (c >= '0' && c <= '9');
}

static void put(markup *m, char c, FILE *out)
{
    fputc(c, out);
    m->prev = c;
}

static void literal(markup *m, char c, int n, FILE *out)
{
    for (int i = 0; i < n; i++)
        put(m, c, out);
}

/* ---- within a line ---- */

static bool bold_on(const markup *m)
{
    return m->strong_star || m->strong_under;
}

static bool italic_on(const markup *m)
{
    return m->emph_star || m->emph_under;
}

/* Prints what changed between the styles before (`was_bold`, `was_italic`, `was_strike`) and now. */
static void restyle(const markup *m, bool was_bold, bool was_italic, bool was_strike, const markup_style *s,
                    FILE *out)
{
    if (was_bold != bold_on(m))
        fputs(bold_on(m) ? s->bold : s->unbold, out);
    if (was_italic != italic_on(m))
        fputs(italic_on(m) ? s->italic : s->unitalic, out);
    if (was_strike != m->strike)
        fputs(m->strike ? s->strike : s->unstrike, out);
    if (m->heading > 0 && (was_bold != bold_on(m) || was_strike != m->strike))
        fputs(s->heading[m->heading > 3 ? 2 : m->heading - 1], out);   /* turning bold off ends the heading's */
}

/* Whether a mark opens or closes `on` here. `single`: the stricter rule for one * or _. */
static bool flank(const markup *m, bool on, char next, bool single)
{
    if (!on)
        return !is_space(next) && (!single || !is_word(m->prev));
    return !is_space(m->prev) && (!single || !is_word(next));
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
        return;
    }
    bool was_bold = bold_on(m), was_italic = italic_on(m), was_strike = m->strike;
    bool *strong = c == '*' ? &m->strong_star : &m->strong_under;
    bool *emph = c == '*' ? &m->emph_star : &m->emph_under;
    if (c == '~' && n == 2 && flank(m, m->strike, next, false))
        m->strike = !m->strike;
    else if (c != '~' && n == 1 && flank(m, *emph, next, true))
        *emph = !*emph;
    else if (c != '~' && n == 2 && flank(m, *strong, next, c == '_'))
        *strong = !*strong;
    else if (c != '~' && n == 3 && flank(m, *strong, next, c == '_')) {
        *strong = !*strong;
        *emph = !*emph;
    } else {
        literal(m, c, n, out);
        return;
    }
    restyle(m, was_bold, was_italic, was_strike, s, out);
}

static void inline_char(markup *m, char c, const markup_style *s, FILE *out)
{
    if (m->escape) {
        m->escape = false;
        if (is_punct(c)) {
            put(m, c, out);
            return;
        }
        put(m, '\\', out);
    }
    if (m->held != 0 && c == m->held) {
        m->count++;
        return;
    }
    if (m->held != 0)
        resolve(m, c, s, out);
    if (c == '\\' && !m->code) {
        m->escape = true;
        return;
    }
    if (c == '`' || (!m->code && (c == '*' || c == '_' || c == '~'))) {
        m->held = c;
        m->count = 1;
        return;
    }
    put(m, c, out);
}

/* What is held at the end of a line or of the stream: shown as it is, or as the marks it turns out to be. */
static void settle(markup *m, const markup_style *s, FILE *out)
{
    if (m->held != 0)
        resolve(m, '\n', s, out);
    if (m->escape) {
        m->escape = false;
        put(m, '\\', out);
    }
}

/* ---- lines ---- */

static int indent_of(const char *l, int n)
{
    int i = 0;
    while (i < n && (l[i] == ' ' || l[i] == '\t'))
        i++;
    return i;
}

/* A rule: three or more of the same -, * or _, with spaces between, and nothing else. */
static bool is_rule(const char *l, int n)
{
    int i = indent_of(l, n), marks = 0;
    if (i >= n || (l[i] != '-' && l[i] != '*' && l[i] != '_'))
        return false;
    char r = l[i];
    for (; i < n; i++) {
        if (l[i] == r)
            marks++;
        else if (l[i] != ' ' && l[i] != '\t')
            return false;
    }
    return marks >= 3;
}

/* A fence as long as the one that opened the block, or longer, and nothing after it. */
static bool is_closing_fence(const markup *m, const char *l, int n)
{
    int i = indent_of(l, n), run = 0;
    while (i < n && l[i] == m->fence_char) {
        i++;
        run++;
    }
    return run >= m->fence_len && indent_of(l + i, n - i) == n - i;
}

/* Decides what the held start of a line is and prints it; what is left of it is the line's first text. */
static void start_line(markup *m, const markup_style *s, FILE *out)
{
    const char *l = m->lead;
    int n = m->nlead, i = 0;
    m->nlead = 0;
    m->mid_line = true;
    for (;;) {
        int indent = indent_of(l + i, n - i);
        int at = i + indent;
        if (at + 2 < n && (l[at] == '`' || l[at] == '~') && l[at + 1] == l[at] && l[at + 2] == l[at]) {
            m->fence_char = l[at];
            m->fence_len = 0;
            while (at < n && l[at] == m->fence_char) {
                at++;
                m->fence_len++;
            }
            m->block = true;
            m->fence_line = true;
            m->fence_info = 0;
            return;   /* the rest of the held start is spaces before the language */
        }
        int hashes = 0;
        while (at + hashes < n && l[at + hashes] == '#')
            hashes++;
        if (hashes >= 1 && hashes <= 6 && at + hashes < n && l[at + hashes] == ' ') {
            literal(m, ' ', indent, out);
            m->heading = hashes;
            fputs(s->heading[hashes > 3 ? 2 : hashes - 1], out);
            i = at + hashes;
            while (i < n && l[i] == ' ')
                i++;
            m->prev = ' ';
            break;
        }
        if (at < n && l[at] == '>') {
            literal(m, ' ', indent, out);
            fputs(s->faint, out);
            fputs(s->quote, out);
            fputs(s->unfaint, out);
            put(m, ' ', out);
            i = at + 1;
            if (i < n && l[i] == ' ')
                i++;
            continue;   /* a quote can hold a list or a heading */
        }
        if (at + 1 < n && (l[at] == '-' || l[at] == '*' || l[at] == '+') && l[at + 1] == ' ') {
            literal(m, ' ', indent, out);
            fputs(s->bullet, out);
            put(m, ' ', out);
            i = at + 2;
            break;
        }
        int digits = 0;
        while (at + digits < n && l[at + digits] >= '0' && l[at + digits] <= '9')
            digits++;
        if (digits >= 1 && digits <= 9 && at + digits + 1 < n && (l[at + digits] == '.' || l[at + digits] == ')')
            && l[at + digits + 1] == ' ') {
            literal(m, ' ', indent, out);
            fputs(s->faint, out);
            fwrite(l + at, 1, (size_t)digits + 1, out);
            fputs(s->unfaint, out);
            put(m, ' ', out);
            i = at + digits + 2;
            break;
        }
        break;
    }
    for (; i < n; i++)
        inline_char(m, l[i], s, out);
}

static void start_block_line(markup *m, const markup_style *s, FILE *out)
{
    m->mid_line = true;
    m->block_line = true;
    fputs(s->code, out);
    fputc(' ', out);
    fwrite(m->lead, 1, (size_t)m->nlead, out);
    m->nlead = 0;
}

/* The end of a line (`newline`) or of the stream. */
static void end_line(markup *m, bool newline, const markup_style *s, FILE *out)
{
    bool show_newline = newline;
    if (m->fence_line) {
        if (m->fence_info > 0)
            fputs(s->unfaint, out);
        else
            show_newline = false;   /* a fence with no language takes no line */
    } else if (m->block_line) {
        fputc(' ', out);
        fputs(s->uncode, out);
    } else {
        settle(m, s, out);
        if (m->heading > 0) {
            fputs(s->unheading, out);
            if (bold_on(m))
                fputs(s->bold, out);
            if (m->strike)
                fputs(s->strike, out);
        }
    }
    if (show_newline)
        put(m, '\n', out);
    m->mid_line = false;
    m->nlead = 0;
    m->heading = 0;
    m->fence_line = false;
    m->fence_info = 0;
    m->block_line = false;
    m->prev = '\n';
}

/* A whole line was held, as lines of only marks are: what it is. */
static void held_line(markup *m, bool newline, const markup_style *s, FILE *out)
{
    if (m->block) {
        if (is_closing_fence(m, m->lead, m->nlead)) {
            m->block = false;
            m->nlead = 0;   /* the fence takes no line */
            return;
        }
        start_block_line(m, s, out);
    } else if (is_rule(m->lead, m->nlead)) {
        m->nlead = 0;
        fputs(s->faint, out);
        fputs(s->rule, out);
        fputs(s->unfaint, out);
        m->mid_line = true;
    } else {
        start_line(m, s, out);
    }
    end_line(m, newline, s, out);
}

static void resume(const markup *m, const markup_style *s, FILE *out)
{
    if (m->heading > 0)
        fputs(s->heading[m->heading > 3 ? 2 : m->heading - 1], out);
    if (m->fence_line && m->fence_info > 0)
        fputs(s->faint, out);
    if (m->block_line || m->code)
        fputs(s->code, out);
    if (bold_on(m))
        fputs(s->bold, out);
    if (italic_on(m))
        fputs(s->italic, out);
    if (m->strike)
        fputs(s->strike, out);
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
        if (!m->mid_line) {
            if (c == '\n') {
                held_line(m, true, s, out);
                continue;
            }
            if (m->block) {
                /* hold only what could still be the closing fence */
                bool fence_so_far = m->nlead < MARKUP_LEAD_MAX - 1
                                 && (c == m->fence_char || ((c == ' ' || c == '\t') && m->nlead < 3));
                for (int i = 0; fence_so_far && i < m->nlead; i++)
                    if (m->lead[i] != m->fence_char && m->lead[i] != ' ' && m->lead[i] != '\t')
                        fence_so_far = false;
                if (fence_so_far) {
                    m->lead[m->nlead++] = c;
                    continue;
                }
                start_block_line(m, s, out);
            } else if (is_lead(c) && m->nlead < MARKUP_LEAD_MAX) {
                m->lead[m->nlead++] = c;
                continue;
            } else {
                start_line(m, s, out);
            }
        }
        if (c == '\n') {
            end_line(m, true, s, out);
        } else if (m->fence_line) {
            if (m->fence_info == 0 && (c == ' ' || c == '\t'))
                continue;
            if (m->fence_info++ == 0)
                fputs(s->faint, out);
            fputc(c, out);
        } else if (m->block_line) {
            fputc(c, out);
        } else {
            inline_char(m, c, s, out);
        }
    }
}

bool markup_pending(const markup *m)
{
    return m->held != 0 || m->escape || m->nlead > 0 || m->heading > 0 || m->fence_line || m->block_line || m->block
        || m->code || bold_on(m) || italic_on(m) || m->strike;
}

void markup_end(markup *m, const markup_style *s, FILE *out)
{
    if (*s->bold != '\0') {
        if (!m->mid_line && m->nlead > 0)
            held_line(m, false, s, out);
        else if (m->mid_line)
            end_line(m, false, s, out);
        settle(m, s, out);
        if (bold_on(m))
            fputs(s->unbold, out);
        if (italic_on(m))
            fputs(s->unitalic, out);
        if (m->strike)
            fputs(s->unstrike, out);
        if (m->code)
            fputs(s->uncode, out);
    }
    memset(m, 0, sizeof *m);
}
