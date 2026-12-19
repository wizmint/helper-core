#include "store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "messages.h"
#include "platform.h"
#include "sqlite3.h"

enum { STORE_VERSION = 1, PASSAGES = 6, PASSAGE_BYTES = 500, QUERY_WORDS = 16 };

struct store {
    sqlite3 *db;
    char *path;
};

static const char SCHEMA[] =
    "PRAGMA secure_delete = ON;"
    "CREATE TABLE IF NOT EXISTS turns(run TEXT NOT NULL, seq INTEGER NOT NULL, at INTEGER NOT NULL,"
    " role TEXT NOT NULL, turn TEXT NOT NULL, text TEXT NOT NULL, PRIMARY KEY(run, seq));"
    "CREATE VIRTUAL TABLE IF NOT EXISTS turns_text USING fts5(text, content='turns', content_rowid='rowid',"
    " tokenize='porter unicode61 remove_diacritics 2');"
    "CREATE TRIGGER IF NOT EXISTS turns_added AFTER INSERT ON turns BEGIN"
    " INSERT INTO turns_text(rowid, text) VALUES (new.rowid, new.text); END;"
    "CREATE TRIGGER IF NOT EXISTS turns_deleted AFTER DELETE ON turns BEGIN"
    " INSERT INTO turns_text(turns_text, rowid, text) VALUES ('delete', old.rowid, old.text); END;"
    "CREATE TABLE IF NOT EXISTS summaries(run TEXT PRIMARY KEY, text TEXT NOT NULL, first INTEGER NOT NULL);";

static int open_db(store *s, char *err, size_t errlen)
{
    if (sqlite3_open_v2(s->path, &s->db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK) {
        snprintf(err, errlen, "%s", s->db != NULL ? sqlite3_errmsg(s->db) : "out of memory");
        sqlite3_close(s->db);
        s->db = NULL;
        return 0;
    }
    (void)platform_private_file(s->path);
    sqlite3_stmt *st = NULL;
    int version = -1;
    if (sqlite3_prepare_v2(s->db, "PRAGMA user_version", -1, &st, NULL) == SQLITE_OK && sqlite3_step(st) == SQLITE_ROW)
        version = sqlite3_column_int(st, 0);
    sqlite3_finalize(st);
    if (version > STORE_VERSION) {
        snprintf(err, errlen, "%s was written by a newer version of this app", s->path);
    } else if (version < 0 || sqlite3_exec(s->db, SCHEMA, NULL, NULL, NULL) != SQLITE_OK
               || sqlite3_exec(s->db, "PRAGMA user_version = 1", NULL, NULL, NULL) != SQLITE_OK) {
        snprintf(err, errlen, "%s", sqlite3_errmsg(s->db));
    } else {
        if (sqlite3_exec(s->db, "INSERT INTO turns_text(turns_text) VALUES ('integrity-check')", NULL, NULL, NULL)
            != SQLITE_OK)
            (void)sqlite3_exec(s->db, "INSERT INTO turns_text(turns_text) VALUES ('rebuild')", NULL, NULL, NULL);
        return 1;
    }
    sqlite3_close(s->db);
    s->db = NULL;
    return 0;
}

store *store_open(const char *path, char *err, size_t errlen)
{
    store *s = calloc(1, sizeof *s);
    size_t n = strlen(path) + 1;
    char *copy = s != NULL ? malloc(n) : NULL;
    if (copy == NULL) {
        snprintf(err, errlen, "out of memory");
        free(s);
        return NULL;
    }
    s->path = copy;
    memcpy(s->path, path, n);
    FILE *f = fopen(path, "rb");
    if (f != NULL)
        fclose(f);
    if (f != NULL && !open_db(s, err, errlen)) {
        free(s->path);
        free(s);
        return NULL;
    }
    return s;
}

void store_close(store *s)
{
    if (s == NULL)
        return;
    sqlite3_close(s->db);
    free(s->path);
    free(s);
}

static int ready(store *s)
{
    char err[256];
    return s != NULL && (s->db != NULL || open_db(s, err, sizeof err));
}

static void append(char **text, size_t *n, const char *more)
{
    size_t k = strlen(more);
    char *bigger = realloc(*text, *n + k + 2);
    if (bigger == NULL)
        return;
    *text = bigger;
    if (*n > 0)
        (*text)[(*n)++] = '\n';
    memcpy(*text + *n, more, k + 1);
    *n += k;
}

static char *spoken_text(yyjson_val *turn)
{
    char *text = calloc(1, 1);
    size_t n = 0, i, max;
    yyjson_val *p;
    const char *role = str_of(turn, "role");
    if (text == NULL || (strcmp(role, "user") != 0 && strcmp(role, "assistant") != 0))
        return text;
    yyjson_arr_foreach (yyjson_obj_get(turn, "parts"), i, max, p)
        if (strcmp(str_of(p, "type"), "text") == 0 && text != NULL)
            append(&text, &n, str_of(p, "text"));
    return text;
}

int store_save_turn(store *s, const char *run, long seq, yyjson_val *turn, int64_t at)
{
    if (!ready(s) || turn == NULL)
        return 0;
    char *json = yyjson_val_write(turn, 0, NULL), *text = spoken_text(turn);
    sqlite3_stmt *st = NULL;
    int ok = json != NULL && text != NULL
             && sqlite3_prepare_v2(
                    s->db, "INSERT OR IGNORE INTO turns(run, seq, at, role, turn, text) VALUES (?, ?, ?, ?, ?, ?)", -1,
                    &st, NULL)
                    == SQLITE_OK;
    if (ok) {
        sqlite3_bind_text(st, 1, run, -1, SQLITE_STATIC);
        sqlite3_bind_int64(st, 2, seq);
        sqlite3_bind_int64(st, 3, at);
        sqlite3_bind_text(st, 4, str_of(turn, "role"), -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 5, json, -1, SQLITE_STATIC);
        sqlite3_bind_text(st, 6, text, -1, SQLITE_STATIC);
        ok = sqlite3_step(st) == SQLITE_DONE;
    }
    sqlite3_finalize(st);
    free(json);
    free(text);
    return ok;
}

int store_save_summary(store *s, const char *run, const char *text, long first)
{
    sqlite3_stmt *st = NULL;
    if (!ready(s)
        || sqlite3_prepare_v2(s->db,
                              "INSERT INTO summaries(run, text, first) VALUES (?, ?, ?)"
                              " ON CONFLICT(run) DO UPDATE SET text = excluded.text, first = excluded.first",
                              -1, &st, NULL)
               != SQLITE_OK)
        return 0;
    sqlite3_bind_text(st, 1, run, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 2, text, -1, SQLITE_STATIC);
    sqlite3_bind_int64(st, 3, first);
    int ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

char *store_restore_message(store *s, const char *run)
{
    sqlite3_stmt *st = NULL;
    if (s == NULL || s->db == NULL
        || sqlite3_prepare_v2(s->db, "SELECT turn FROM turns WHERE run = ? ORDER BY seq", -1, &st, NULL) != SQLITE_OK)
        return NULL;
    sqlite3_bind_text(st, 1, run, -1, SQLITE_STATIC);
    yyjson_mut_val *root;
    yyjson_mut_doc *d = message("restore", &root);
    yyjson_mut_obj_add_strcpy(d, root, "run", run);
    yyjson_mut_val *turns = yyjson_mut_obj_add_arr(d, root, "turns");
    size_t n = 0;
    while (sqlite3_step(st) == SQLITE_ROW) {
        const char *json = (const char *)sqlite3_column_text(st, 0);
        yyjson_doc *t = json != NULL ? yyjson_read(json, strlen(json), 0) : NULL;
        if (t != NULL && yyjson_mut_arr_add_val(turns, yyjson_val_mut_copy(d, yyjson_doc_get_root(t))))
            n++;
        yyjson_doc_free(t);
    }
    sqlite3_finalize(st);
    if (n > 0
        && sqlite3_prepare_v2(s->db, "SELECT text, first FROM summaries WHERE run = ?", -1, &st, NULL) == SQLITE_OK) {
        sqlite3_bind_text(st, 1, run, -1, SQLITE_STATIC);
        if (sqlite3_step(st) == SQLITE_ROW) {
            yyjson_mut_obj_add_strcpy(d, root, "summary", (const char *)sqlite3_column_text(st, 0));
            yyjson_mut_obj_add_int(d, root, "first", sqlite3_column_int64(st, 1));
        }
        sqlite3_finalize(st);
    }
    if (n == 0) {
        yyjson_mut_doc_free(d);
        return NULL;
    }
    return finish(d, root);
}

static int run_sql(store *s, const char *sql, const char *run)
{
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db, sql, -1, &st, NULL) != SQLITE_OK)
        return 0;
    sqlite3_bind_text(st, 1, run, -1, SQLITE_STATIC);
    int ok = sqlite3_step(st) == SQLITE_DONE;
    sqlite3_finalize(st);
    return ok;
}

static int remove_files(const char *path)
{
    char side[4096];
    int ok = remove(path) == 0;
    snprintf(side, sizeof side, "%s-journal", path);
    (void)remove(side);
    snprintf(side, sizeof side, "%s-wal", path);
    (void)remove(side);
    snprintf(side, sizeof side, "%s-shm", path);
    (void)remove(side);
    return ok;
}

int store_delete(store *s, const char *run)
{
    if (s == NULL)
        return 0;
    if (s->db == NULL)
        return 1;
    int ok =
        run_sql(s, "DELETE FROM turns WHERE run = ?", run) && run_sql(s, "DELETE FROM summaries WHERE run = ?", run);
    long left = 1;
    int64_t since;
    if (ok && store_count(s, NULL, &left, &since) && left == 0) {
        sqlite3_close(s->db);
        s->db = NULL;
        ok = remove_files(s->path);
    }
    return ok;
}

static int stop_word(const char *w, size_t n)
{
    static const char *const words[] = {
        "a",     "about", "an",       "and",    "are",     "as",     "at",    "be",   "but",  "by",
        "can",   "could", "did",      "do",     "does",    "for",    "from",  "had",  "has",  "have",
        "how",   "i",     "if",       "in",     "is",      "it",     "its",   "me",   "my",   "of",
        "on",    "or",    "our",      "so",     "that",    "the",    "their", "them", "then", "there",
        "these", "they",  "this",     "to",     "was",     "we",     "were",  "what", "when", "where",
        "which", "who",   "why",      "will",   "with",    "would",  "you",   "your", "tell", "said",
        "say",   "again", "remember", "recall", "earlier", "before", "ever",  "any",  "know", "mentioned",
    };
    for (size_t i = 0; i < sizeof words / sizeof *words; i++)
        if (strlen(words[i]) == n && strncmp(words[i], w, n) == 0)
            return 1;
    return 0;
}

static int word_byte(unsigned char c)
{
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c >= 0x80;
}

static size_t query_of(const char *question, int skip_common, char *out, size_t outlen)
{
    size_t used = 0, words = 0;
    char word[128];
    for (const char *p = question; *p && words < QUERY_WORDS;) {
        size_t n = 0;
        while (*p) {
            unsigned char c = (unsigned char)*p;
            if (c >= 'A' && c <= 'Z')
                c = (unsigned char)(c - 'A' + 'a');
            if (!word_byte(c))
                break;
            if (n + 1 < sizeof word)
                word[n++] = (char)c;
            p++;
        }
        word[n] = '\0';
        if (n == 0) {
            p++;
            continue;
        }
        if (skip_common && stop_word(word, n))
            continue;
        int k = snprintf(out + used, outlen - used, "%s\"%s\"", words > 0 ? " OR " : "", word);
        if (k < 0 || (size_t)k >= outlen - used)
            break;
        used += (size_t)k;
        words++;
    }
    return words;
}

static size_t cut_utf8(const char *text, size_t max)
{
    size_t n = strlen(text);
    if (n <= max)
        return n;
    while (max > 0 && ((unsigned char)text[max] & 0xC0) == 0x80)
        max--;
    return max;
}

static void day_of(int64_t at, char *out, size_t n)
{
    struct tm tm;
    if (!platform_local_time((time_t)at, &tm) || strftime(out, n, "%Y-%m-%d", &tm) == 0)
        snprintf(out, n, "an earlier day");
}

int store_recall(store *s, const char *run, const char *query, long before, char *out, size_t outlen)
{
    char match[2048];
    if (s == NULL) {
        snprintf(out, outlen, "the conversation is not being kept, so there is nothing to search");
        return 0;
    }
    if (s->db == NULL) {
        snprintf(out, outlen, "Nothing earlier in this conversation matches the question.");
        return 1;
    }
    if (query_of(query, 1, match, sizeof match) == 0 && query_of(query, 0, match, sizeof match) == 0) {
        snprintf(out, outlen, "the question has no words to search for");
        return 0;
    }
    sqlite3_stmt *st = NULL;
    if (sqlite3_prepare_v2(s->db,
                           "SELECT t.role, t.text, t.at FROM turns_text JOIN turns t ON t.rowid = turns_text.rowid"
                           " WHERE turns_text MATCH ? AND t.run = ? AND t.seq < ?"
                           " ORDER BY bm25(turns_text) LIMIT ?",
                           -1, &st, NULL)
        != SQLITE_OK) {
        snprintf(out, outlen, "the search failed: %s", sqlite3_errmsg(s->db));
        return 0;
    }
    sqlite3_bind_text(st, 1, match, -1, SQLITE_STATIC);
    sqlite3_bind_text(st, 2, run, -1, SQLITE_STATIC);
    sqlite3_bind_int64(st, 3, before);
    sqlite3_bind_int(st, 4, PASSAGES);
    size_t used = (size_t)snprintf(out, outlen, "Passages from earlier in this conversation, best match first:");
    int found = 0;
    while (sqlite3_step(st) == SQLITE_ROW && used < outlen) {
        const char *role = (const char *)sqlite3_column_text(st, 0), *text = (const char *)sqlite3_column_text(st, 1);
        char day[32];
        day_of(sqlite3_column_int64(st, 2), day, sizeof day);
        size_t keep = cut_utf8(text != NULL ? text : "", PASSAGE_BYTES);
        int k = snprintf(out + used, outlen - used, "\n- On %s the %s said: %.*s%s", day,
                         role != NULL && strcmp(role, "user") == 0 ? "user" : "assistant", (int)keep,
                         text != NULL ? text : "", text != NULL && text[keep] != '\0' ? "…" : "");
        if (k < 0 || (size_t)k >= outlen - used) {
            out[used] = '\0';
            break;
        }
        used += (size_t)k;
        found++;
    }
    sqlite3_finalize(st);
    if (found == 0)
        snprintf(out, outlen, "Nothing earlier in this conversation matches the question.");
    return 1;
}

int store_count(store *s, const char *run, long *messages, int64_t *since)
{
    sqlite3_stmt *st = NULL;
    *messages = 0;
    *since = 0;
    if (s != NULL && s->db == NULL)
        return 1;
    if (s == NULL
        || sqlite3_prepare_v2(s->db,
                              run != NULL ? "SELECT count(*), min(at) FROM turns WHERE text != '' AND run = ?"
                                          : "SELECT count(*), min(at) FROM turns",
                              -1, &st, NULL)
               != SQLITE_OK)
        return 0;
    if (run != NULL)
        sqlite3_bind_text(st, 1, run, -1, SQLITE_STATIC);
    int ok = sqlite3_step(st) == SQLITE_ROW;
    if (ok) {
        *messages = (long)sqlite3_column_int64(st, 0);
        *since = sqlite3_column_int64(st, 1);
    }
    sqlite3_finalize(st);
    return ok;
}
