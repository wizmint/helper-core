/* What the parts of the terminal chat share (chat_mode.c, commands.c): the shell's state, and handing messages to
 * the core. */
#ifndef HELPER_CHAT_H
#define HELPER_CHAT_H

#include <stdio.h>

#include "helper_core.h"
#include "markup.h"
#include "messages.h"
#include "model.h"

typedef struct {
    char *p;
    size_t n, cap;
} text_buf;

typedef struct {
    queue q;
    FILE *log;
    const char *models_dir;
    const char *settings_path;
    int think;
    helper_model *model;
    char model_name[256];
    /* What the model call under way has already put on the screen, so the finished reply is not shown twice. */
    text_buf streamed_reasoning, streamed_text;
    int counting;   /* the token count is on the screen's last line */
    markup reply_marks, reasoning_marks;   /* where the reply and its reasoning are in their styles */
    int stopped;    /* the last reply was stopped */
} shell;

/* Hands the queued messages to the core one by one and carries out the effects, until the queue is empty. */
int drain(shell *sh, helper_core *core);

#endif
