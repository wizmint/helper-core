/* The terminal shell's built-in tools: the clock and a calculator. */
#include "tools.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "platform.h"
#include "yyjson.h"

static int clock_tool(char *out, size_t outlen)
{
    time_t now = time(NULL);
    struct tm local;
    if (!platform_local_time(now, &local)) {
        snprintf(out, outlen, "the local time is not known");
        return 0;
    }
    strftime(out, outlen, "%A %Y-%m-%d %H:%M (local time, UTC%z)", &local);
    return 1;
}

/* ---- the calculator: + - * / % ^, parentheses and decimals, read by recursive descent ---- */

typedef struct {
    const char *at;
    const char *error;
    int depth;
} calc;

static double sum(calc *c);

static void skip_space(calc *c)
{
    while (isspace((unsigned char)*c->at))
        c->at++;
}

static double atom(calc *c)
{
    skip_space(c);
    if (++c->depth > 100) {
        c->error = "the expression is nested too deeply";
        return 0;
    }
    double v = 0;
    if (*c->at == '-' || *c->at == '+') {
        int negative = *c->at++ == '-';
        v = atom(c);
        v = negative ? -v : v;
    } else if (*c->at == '(') {
        c->at++;
        v = sum(c);
        skip_space(c);
        if (*c->at == ')')
            c->at++;
        else if (c->error == NULL)
            c->error = "a parenthesis is not closed";
    } else if (isdigit((unsigned char)*c->at) || *c->at == '.') {
        const char *start = c->at;
        while (isdigit((unsigned char)*c->at) || *c->at == '.' || *c->at == ',' || *c->at == '_')
            c->at++;
        char digits[64];
        size_t n = 0;
        for (const char *p = start; p < c->at && n < sizeof digits - 1; p++)
            if (*p != ',' && *p != '_')
                digits[n++] = *p;
        digits[n] = '\0';
        char *end = NULL;
        v = strtod(digits, &end);
        if (end == digits || *end != '\0')
            c->error = "a number is malformed";
    } else if (c->error == NULL) {
        c->error = *c->at ? "the expression has a character the calculator does not know"
                          : "the expression ends too soon";
    }
    c->depth--;
    return v;
}

static double power(calc *c)
{
    double base = atom(c);
    skip_space(c);
    if (*c->at == '^' || (c->at[0] == '*' && c->at[1] == '*')) {
        c->at += *c->at == '^' ? 1 : 2;
        return pow(base, power(c));   /* right to left: 2^3^2 is 2^9 */
    }
    return base;
}

static double product(calc *c)
{
    double v = power(c);
    for (;;) {
        skip_space(c);
        char op = *c->at;
        if ((op != '*' && op != '/' && op != '%') || (op == '*' && c->at[1] == '*'))
            return v;
        c->at++;
        double right = power(c);
        if (op != '*' && right == 0 && c->error == NULL)
            c->error = "division by zero";
        v = op == '*' ? v * right : op == '/' ? v / right : fmod(v, right);
    }
}

static double sum(calc *c)
{
    double v = product(c);
    for (;;) {
        skip_space(c);
        if (*c->at != '+' && *c->at != '-')
            return v;
        int adding = *c->at++ == '+';
        double right = product(c);
        v = adding ? v + right : v - right;
    }
}

static int calculator_tool(const char *args_json, char *out, size_t outlen)
{
    yyjson_doc *doc = yyjson_read(args_json, strlen(args_json), 0);
    yyjson_val *e = doc != NULL ? yyjson_obj_get(yyjson_doc_get_root(doc), "expression") : NULL;
    if (e == NULL || !yyjson_is_str(e)) {
        snprintf(out, outlen, "the calculator needs an expression, such as (2 + 3) * 4");
        yyjson_doc_free(doc);
        return 0;
    }
    calc c = { yyjson_get_str(e), NULL, 0 };
    double v = sum(&c);
    skip_space(&c);
    if (c.error == NULL && *c.at != '\0')
        c.error = "the expression has something left over after its end";
    if (c.error == NULL && !isfinite(v))
        c.error = "the result is too large";
    int ok = c.error == NULL;
    if (ok)
        snprintf(out, outlen, "%.15g", v);
    else
        snprintf(out, outlen, "%s", c.error);
    yyjson_doc_free(doc);
    return ok;
}

int tool_run(const char *name, const char *args_json, char *out, size_t outlen)
{
    if (strcmp(name, "clock") == 0)
        return clock_tool(out, outlen);
    if (strcmp(name, "calculator") == 0)
        return calculator_tool(args_json, out, outlen);
    return -1;
}
