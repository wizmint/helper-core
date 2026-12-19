#include "registry.h"

static char fold(char c)
{
    if (c >= 'A' && c <= 'Z')
        return (char)(c - 'A' + 'a');
    if (c == '_' || c == ' ' || c == '.')
        return '-';
    return c;
}

static bool same(str a, str b)
{
    if (a.n != b.n)
        return false;
    for (size_t i = 0; i < a.n; i++)
        if (fold(a.p[i]) != fold(b.p[i]))
            return false;
    return true;
}

static str without(str name, str end)
{
    if (end.n == 0 || name.n <= end.n + 1)
        return name;
    str tail = { name.p + name.n - end.n, end.n };
    if (fold(name.p[name.n - end.n - 1]) != '-' || !same(tail, end))
        return name;
    return (str){ name.p, name.n - end.n - 1 };
}

static str short_name(const model_identity *id)
{
    return without(without(id->basename, id->finetune), id->size_label);
}

static bool plain_finetune(str f)
{
    return f.n == 0 || same(f, STR("instruct")) || same(f, STR("it")) || same(f, STR("chat"));
}

static bool same_model(const model_identity *a, const model_identity *b)
{
    if (a->basename.n == 0 || b->basename.n == 0)
        return false;
    if (!same(a->size_label, b->size_label))
        return false;
    if (!same(short_name(a), short_name(b)))
        return false;
    bool pa = plain_finetune(a->finetune), pb = plain_finetune(b->finetune);
    return pa && pb ? true : pa == pb && same(a->finetune, b->finetune);
}

const registry_entry *registry_find(const registry_entry *entries, size_t n, const model_identity *id)
{
    for (size_t i = 0; i < n; i++)
        if (same_model(&entries[i].identity, id))
            return &entries[i];
    return NULL;
}
