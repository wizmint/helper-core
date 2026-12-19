/* The prompt's line editor, fed keys as a terminal sends them. */
#include "editor.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failed;

static editor_status feed(editor *e, const char *keys)
{
    editor_status st = EDITOR_GOING;
    for (size_t i = 0; keys[i] != '\0' && st == EDITOR_GOING; i++)
        st = editor_key(e, (unsigned char)keys[i]);
    return st;
}

static void expect(const char *name, editor *e, const char *keys, editor_status want, const char *text, size_t at)
{
    editor_start(e);
    editor_status got = feed(e, keys);
    const char *t = e->text.p != NULL ? e->text.p : "";
    if (got != want || strcmp(t, text) != 0 || e->at != at) {
        printf("FAIL editor: %s: got status %d, text \"%s\", cursor %zu\n", name, (int)got, t, e->at);
        failed = 1;
    }
}

static void expect_draw(const char *name, editor *e, const char *keys, int cols, int rows, const char *want)
{
    editor_start(e);
    feed(e, keys);
    editor_text out = { 0 };
    editor_draw(e, cols, rows, "", "", "", &out);
    if (strcmp(out.p != NULL ? out.p : "", want) != 0) {
        printf("FAIL editor: %s: drew \"", name);
        for (const char *c = out.p; c != NULL && *c; c++)
            printf(*c == '\033' ? "\\e" : *c == '\r' ? "\\r" : *c == '\n' ? "\\n" : "%c", *c);
        printf("\"\n");
        failed = 1;
    }
    free(out.p);
}

int main(void)
{
    editor e = { 0 };
    expect("typing", &e, "hello\r", EDITOR_SUBMIT, "hello", 5);
    expect("backspace", &e, "helo\177lo\r", EDITOR_SUBMIT, "hello", 5);
    expect("left and insert", &e, "hllo\033[D\033[D\033[De\r", EDITOR_SUBMIT, "hello", 2);
    expect("home and end", &e, "ello\001h\005!\r", EDITOR_SUBMIT, "hello!", 6);
    expect("alt-enter starts a line", &e, "one\033\rtwo\r", EDITOR_SUBMIT, "one\ntwo", 7);
    expect("shift-enter, where the terminal tells it apart", &e, "one\033[13;2utwo\033[27;2;13~three\r", EDITOR_SUBMIT,
           "one\ntwo\nthree", 13);
    expect("ctrl-j starts a line", &e, "one\ntwo\r", EDITOR_SUBMIT, "one\ntwo", 7);
    expect("a paste stays one message", &e, "\033[200~line one\rline two\r\nline three\033[201~\r", EDITOR_SUBMIT,
           "line one\nline two\nline three", 28);
    expect("a paste's tabs and controls", &e, "\033[200~\tx\001y\033[201~\r", EDITOR_SUBMIT, "    xy", 6);
    expect("keys in a paste are text", &e, "\033[200~a\033[Db\177\033[201~\r", EDITOR_SUBMIT, "ab", 2);
    expect("ctrl-c clears", &e, "half typed\003", EDITOR_CLEAR, "half typed", 10);
    expect("ctrl-d on nothing ends", &e, "\004", EDITOR_END, "", 0);
    expect("ctrl-d deletes forward", &e, "ab\001\004\r", EDITOR_SUBMIT, "b", 0);
    expect("delete key", &e, "ab\033[D\033[3~\r", EDITOR_SUBMIT, "a", 1);
    expect("ctrl-u and ctrl-k", &e, "abcdef\033[D\033[D\025\005\033[D\013\r", EDITOR_SUBMIT, "e", 1);
    expect("ctrl-w", &e, "one two\027\r", EDITOR_SUBMIT, "one ", 4);
    expect("utf-8 moves by character", &e, "a\xc3\xa9\033[D\033[Db\r", EDITOR_SUBMIT, "ba\xc3\xa9", 1);
    expect("up and down move between lines", &e, "abc\ndef\033[A\033[D\033[A\033[B!\r", EDITOR_SUBMIT, "abc\nde!f", 7);
    expect("word moves", &e, "one two\033[1;5D\033[1;5D!\r", EDITOR_SUBMIT, "!one two", 1);

    editor_start(&e);
    editor_remember(&e, "first");
    editor_remember(&e, "second");
    editor_remember(&e, "second");
    expect("history", &e, "draft\033[A\033[A\r", EDITOR_SUBMIT, "first", 5);
    expect("history back to the draft", &e, "draft\033[A\033[A\033[B\033[B\r", EDITOR_SUBMIT, "draft", 5);
    expect("history stops at the oldest", &e, "\033[A\033[A\033[A\r", EDITOR_SUBMIT, "first", 5);

    expect_draw("one line", &e, "hi", 20, 10, "\r\033[J› hi\r\033[4C");
    expect_draw("wraps at the edge", &e, "abcdefgh", 6, 10, "\r\033[J› abcdefgh\r\033[4C");
    expect_draw("only the last rows of a long message", &e, "a\nb\nc\nd", 20, 2, "\r\033[J  c\r\n  d\r\033[3C");
    expect_draw("a full row moves to the next", &e, "abcd", 6, 10, "\r\033[J› abcd\r\n\r");

    editor_text out = { 0 };
    editor_start(&e);
    feed(&e, "abcdefgh\033[D");
    editor_draw(&e, 6, 10, "", "", "", &out);
    out.n = 0;
    editor_draw(&e, 6, 10, "", "", "", &out);
    if (strcmp(out.p, "\033[1A\r\033[J› abcdefgh\r\033[3C") != 0) {
        printf("FAIL editor: a redraw starts where the last one began\n");
        failed = 1;
    }
    free(out.p);
    editor_free(&e);
    return failed;
}
