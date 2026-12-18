/* The files the shell reads and writes for the core (settings.h). */
#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "messages.h"
#include "screen.h"

/* A JSON file, to change; NULL when it is missing (and *missing is set) or unreadable. */
static yyjson_mut_doc *read_json(const char *path, int *missing)
{
    FILE *f = fopen(path, "rb");
    *missing = f == NULL;
    if (f == NULL)
        return NULL;
    size_t cap = 1 << 16, n = 0;
    char *text = malloc(cap);
    while (text != NULL && (n += fread(text + n, 1, cap - n, f)) == cap) {
        char *bigger = realloc(text, cap *= 2);
        if (bigger == NULL)
            free(text);
        text = bigger;
    }
    fclose(f);
    yyjson_doc *doc = text != NULL ? yyjson_read(text, n, 0) : NULL;
    free(text);
    yyjson_mut_doc *d = doc != NULL ? yyjson_doc_mut_copy(doc, NULL) : NULL;
    yyjson_doc_free(doc);
    return d;
}

/* The app's model registry as a message for the core: the file with "kind" and "now" added; NULL without one. */
char *registry_message(const char *path)
{
    int missing;
    yyjson_mut_doc *d = read_json(path, &missing);
    if (missing) {
        fprintf(stderr, "%sno model registry at %s: only what model files say about themselves%s\n", NOTE, path, PLAIN);
        return NULL;
    }
    yyjson_mut_val *root = d != NULL ? yyjson_mut_doc_get_root(d) : NULL;
    if (root == NULL || !yyjson_mut_is_obj(root)) {
        fprintf(stderr, "helper: the model registry %s is not a JSON object; it is not used\n", path);
        yyjson_mut_doc_free(d);
        return NULL;
    }
    yyjson_mut_obj_remove_key(root, "kind");
    yyjson_mut_obj_remove_key(root, "now");
    yyjson_mut_obj_add_str(d, root, "kind", "registry");
    return finish(d, root);
}

/* The settings kept from earlier sessions, for the core at the start: the whole file as it is (null when it could
 * not be read), for the core to take what it knows. NULL when there is no file. */
char *settings_message(const char *path)
{
    int missing = 1;
    yyjson_mut_doc *file = path != NULL ? read_json(path, &missing) : NULL;
    char *out = NULL;
    if (!missing) {
        yyjson_mut_val *root;
        yyjson_mut_doc *d = message("settings", &root);
        yyjson_mut_val *all = file != NULL ? yyjson_mut_doc_get_root(file) : NULL;
        yyjson_mut_obj_add_val(d, root, "settings", all != NULL ? yyjson_mut_val_mut_copy(d, all) : yyjson_mut_null(d));
        out = finish(d, root);
    }
    yyjson_mut_doc_free(file);
    return out;
}

save_result settings_save(const char *path, const char *key, yyjson_val *value)
{
    int missing;
    yyjson_mut_doc *d = read_json(path, &missing);
    yyjson_mut_val *root = d != NULL ? yyjson_mut_doc_get_root(d) : NULL;
    if (!missing && (root == NULL || !yyjson_mut_is_obj(root))) {   /* never write over what could not be read */
        yyjson_mut_doc_free(d);
        return SAVE_UNREADABLE;
    }
    if (root == NULL) {
        yyjson_mut_doc_free(d);
        d = yyjson_mut_doc_new(NULL);
        root = d != NULL ? yyjson_mut_obj(d) : NULL;
        if (d != NULL && root != NULL)
            yyjson_mut_doc_set_root(d, root);
    }
    int ok = 0;
    if (root != NULL) {
        yyjson_mut_obj_remove_key(root, key);
        yyjson_mut_val *k = yyjson_mut_strcpy(d, key), *v = yyjson_val_mut_copy(d, value);
        size_t n = 0;
        char *text = k != NULL && v != NULL && yyjson_mut_obj_add(root, k, v)
                         ? yyjson_mut_write(d, YYJSON_WRITE_PRETTY, &n) : NULL;
        FILE *f = text != NULL ? fopen(path, "wb") : NULL;
        ok = f != NULL && fwrite(text, 1, n, f) == n && fputc('\n', f) != EOF;
        if (f != NULL && fclose(f) != 0)
            ok = 0;
        free(text);
    }
    yyjson_mut_doc_free(d);
    return ok ? SAVED : SAVE_FAILED;
}
