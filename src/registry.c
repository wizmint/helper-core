/* Finding a model in the app's registry (registry.h).
 *
 * Packagers write the same model's identity differently: Unsloth's Qwen3.5 2B says basename "Qwen3.5-2B", size
 * label "2B"; another may say "qwen3.5", "2B"; the instruct model may or may not carry the fine-tune "Instruct". So
 * two identities are the same model when, ignoring case and taking "-", "_", " " and "." as one kind of separator...
 *
 *   - their basenames are the same once a fine-tune and then a size label repeated at the end are taken off
 *     ("Gemma-4-12B-It", "12B", "it" is "Gemma-4"),
 *   - their size labels are the same, and
 *   - their fine-tunes are the same, where none, "instruct", "it" and "chat" all count as none.
 *
 * A fine-tune of a model (an abliterated or a merged one) has a fine-tune or a basename of its own, so it never takes
 * its base model's entry: Unsloth's files name the original as their base_model, so that field cannot tell them
 * apart and is not used. A file with no basename matches nothing. */
#include "registry.h"

/* "-", "_", " " and "." count as one separator; letters are compared without case. */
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

/* The name without `end` when it ends with it after a separator: "Qwen3.5-2B", "2B" -> "Qwen3.5". */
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
