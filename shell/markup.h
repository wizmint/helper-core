#ifndef HELPER_MARKUP_H
#define HELPER_MARKUP_H

#include <stdbool.h>
#include <stdio.h>

typedef struct {
    const char *bold, *unbold;
    const char *italic, *unitalic;
    const char *strike, *unstrike;
    const char *code, *uncode;
    const char *heading[3];
    const char *unheading;
    const char *faint, *unfaint;
    const char *bullet;
    const char *quote;
    const char *rule;
    bool reset_between_pieces;
} markup_style;

enum { MARKUP_LEAD_MAX = 40 };

typedef struct {
    char held;
    int count;
    bool escape;
    char prev;
    int code_marks;
    bool strong_star, strong_under, emph_star, emph_under, strike, code;
    bool mid_line;
    char lead[MARKUP_LEAD_MAX];
    int nlead;
    int heading;
    bool fence_line;
    int fence_info;
    bool block_line;
    bool block;
    char fence_char;
    int fence_len;
} markup;

void markup_print(markup *m, const char *text, const markup_style *s, FILE *out);

void markup_end(markup *m, const markup_style *s, FILE *out);

bool markup_pending(const markup *m);

#endif
