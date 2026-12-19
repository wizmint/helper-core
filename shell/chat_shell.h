#ifndef HELPER_CHAT_H
#define HELPER_CHAT_H

#include <stdio.h>

#include <time.h>

#include "helper_core.h"
#include "markup.h"
#include "messages.h"
#include "model.h"
#include "store.h"

typedef struct {
    char *p;
    size_t n, cap;
} text_buf;

typedef struct background background;

typedef struct {
    queue q;
    FILE *log;
    const char *models_dir;
    const char *settings_path;
    int think;
    helper_model *model;
    char model_name[256];
    text_buf streamed_reasoning, streamed_text;
    int counting;
    markup reply_marks, reasoning_marks;
    int stopped;
    int help_rows;
    int quiet;
    time_t compact_start;
    store *store;
    background *ahead;
} shell;

int drain(shell *sh, helper_core *core);

#endif
