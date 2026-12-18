/* The core's records: the state, the messages it takes and the effects it returns (DESIGN.md sections 6 and 7).
 * Everything here is plain data. Pointers inside a state point at memory that only ever grows (the keep arena), so
 * an older state stays valid when a newer one is made from it. Nothing a state points at is ever changed: a change
 * is a new copy. compact.c copies a state's live part into fresh memory, so the old can be given back. */
#ifndef HELPER_TYPES_H
#define HELPER_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#include "arena.h"
#include "text.h"

enum {
    CORE_VERSION = 1,     /* of messages, effects and logs (rule 6) */
    CORE_MAX_RUNS = 16,
    CORE_MAX_CALLS = 16,  /* tool calls one model reply can make at once */
    CORE_MAX_MODELS = 1024,       /* model files in one inventory: more are refused, never cut short */
    CORE_MAX_REGISTRY = 65536,    /* entries in the model registry: the same */
    CORE_MAX_TOOLS = 32,
    CORE_MAX_EFFECTS = 64,
};

/* ---- content (rule 2) ---- */

typedef enum { PART_TEXT, PART_REASONING, PART_IMAGE, PART_FILE } part_kind;

typedef struct {
    part_kind kind;
    str text;   /* the words for text and reasoning; a reference (path, address, id) for an image or a file */
} part;

typedef struct {
    const part *at;
    size_t n;
} parts;

/* ---- tools ---- */

typedef struct {
    str id;
    str name;
    str args;      /* a JSON object as the core wrote it when args_ok; otherwise what the model sent */
    bool args_ok;
} tool_call;

typedef struct {
    const tool_call *at;
    size_t n;
} tool_calls;

typedef struct {
    str name;
    str description;
    str schema;    /* JSON Schema, as the core wrote it */
} tool_spec;

/* A tool call's stages (rule 11). Version 0 goes straight from proposed to running. */
typedef enum { CALL_PROPOSED, CALL_RUNNING, CALL_DONE, CALL_FAILED, CALL_CANCELLED } call_stage;

typedef struct {
    str call_id;
    str name;
    uint64_t effect;   /* the run_tool effect carrying it out; 0 when it never ran */
    call_stage stage;
    parts result;
} pending_call;

/* ---- history ---- */

typedef enum { TURN_USER, TURN_ASSISTANT, TURN_TOOL } turn_kind;

/* One turn of a conversation. A run's history is a list that only grows at its end, so turns are never changed. */
typedef struct turn turn;
struct turn {
    const turn *prev;
    turn_kind kind;
    parts content;
    tool_calls calls;   /* an assistant turn's requests */
    str call_id;        /* a tool turn: the call it answers */
    str model;          /* an assistant turn: the model and adapter that wrote it (rule 8) */
    str adapter;
    long tokens;        /* as the shell counted them (rule 5); -1 when it did not say */
};

/* ---- sampling: how the model picks each token ---- */

/* Each setting is given or not (`given`). The core layers them, the most specific winning: the profile's, then the
 * model's as the user wrote it down, the app's registry, the model file's header, then the defaults below, which
 * are llama.cpp's. While the model reasons, a layer's thinking settings, where it has them, go over its own. The shell
 * applies the result. */
enum { SAMPLE_TEMPERATURE = 1, SAMPLE_TOP_P = 2, SAMPLE_TOP_K = 4, SAMPLE_MIN_P = 8, SAMPLE_PRESENCE = 16, SAMPLE_ALL = 31 };

typedef struct {
    unsigned given;
    double temperature;
    double top_p;
    long top_k;
    double min_p;
    double presence_penalty;   /* against tokens already in the reply; some makers count on it against loops */
} sampling;

/* ---- the helper profile (rule 4) ---- */

typedef struct {
    str name;
    str system;
    str role;            /* the model role it asks for (rule 12) */
    str adapter;
    const tool_spec *tools;
    size_t ntools;
    long context;        /* the context it wants, in tokens */
    long max_reply_tokens;
    int max_rounds;      /* model calls in one turn */
    int max_repeats;     /* identical tool calls in a row before the turn ends */
    sampling sampling;   /* what the helper wants; settings it leaves out come from the model */
    sampling sampling_thinking;   /* the same while the model reasons, over `sampling` */
} profile;

/* ---- runs (rule 1) ---- */

typedef enum { RUN_IDLE, RUN_WAITING_MODEL, RUN_WAITING_TOOLS } run_phase;

typedef struct {
    str id;
    str parent;
    run_phase phase;
    const turn *last;      /* the newest turn */
    const turn *first;     /* the oldest turn still sent to the model: it moves only in large steps (rule 10) */
    uint64_t model_effect; /* the call_model being waited for */
    pending_call calls[CORE_MAX_CALLS];
    size_t ncalls;
    int rounds;
    uint64_t last_calls;   /* a hash of the previous reply's calls, to see a model repeating itself */
    int repeats;
    const tool_spec *tools;  /* the run's own tool set, which may change while it runs (rule 13) */
    size_t ntools;
    bool think;            /* the user asked for reasoning in this turn */
    const turn *forgotten; /* the newest turn the user asked the model to forget; NULL for none. The turns stay,
                              so remembering brings them back */
} run;

/* ---- models ---- */

typedef enum { MODEL_NONE, MODEL_PROBING, MODEL_LOADING, MODEL_READY, MODEL_FAILED } model_phase;

/* Which model a file holds, from its GGUF header (general.basename, size_label, finetune), as written there. Files
 * of the same model from different packagers write it differently; registry.c says when two are the same. */
typedef struct {
    str basename;
    str size_label;
    str finetune;
} model_identity;

typedef struct {
    str name;
    str path;
    model_identity identity;
    uint64_t bytes;          /* the weights */
    long ctx_max;            /* the longest context it was trained for */
    uint64_t kv_per_token;   /* context memory per token; 0 when the shell does not know */
    bool cannot_chat;        /* an embedding model or a vision projector: "kind" in the inventory is not "chat" */
    sampling sampling;       /* what its makers recommend, from the model file */
    sampling sampling_local; /* what the user wrote down for it, beside the file; above the makers' */
    sampling sampling_local_thinking;   /* the same while the model reasons, over `sampling_local` */
} model_entry;

/* What the app's model registry says of a model: its makers' recommendations as gathered and checked when the app
 * was built, so a computer that never reaches the internet has them too. */
typedef struct {
    model_identity identity;
    sampling sampling;
    sampling sampling_thinking;
} registry_entry;

typedef struct {
    uint64_t ram;
    uint64_t gpu;   /* memory of a separate GPU; 0 for none or for memory shared with the CPU */
} hardware;

typedef struct {
    size_t index;   /* into the inventory */
    str name;
    str path;
    long context;
    int slots;
} model_plan;

/* ---- the state ---- */

typedef struct {
    uint64_t next_id;
    int64_t now;            /* the latest time a message brought (rule 3) */
    model_phase model;
    uint64_t probe_effect;
    uint64_t load_effect;
    bool have_hardware;
    bool have_inventory;
    hardware hw;
    const model_entry *models;
    size_t nmodels;
    const bool *failed;     /* models that would not load; copied, never changed in place */
    const registry_entry *registry;
    size_t nregistry;
    model_plan plan;
    sampling sampling;           /* for the loaded model, all layers but the moment's: worked out when it loads */
    sampling sampling_thinking;  /* the same for turns with reasoning */
    run runs[CORE_MAX_RUNS];
    size_t nruns;
    profile profile;
    long memory;            /* past exchanges sent with each new message; -1 for as many as fit (rule 10) */
    bool tools_off;         /* the user turned the tools off: calls go without them, and the model is told they
                               are off if it calls one anyway */
} core_state;

/* ---- messages (shell to core) ---- */

typedef enum {
    MSG_START,
    MSG_HARDWARE,
    MSG_INVENTORY,
    MSG_MODEL_LOADED,
    MSG_MODEL_FAILED,
    MSG_USER_SAID,
    MSG_MODEL_REPLIED,
    MSG_TOOL_FINISHED,
    MSG_STOP,
    MSG_FEEDBACK,
    MSG_REGISTRY,
    MSG_END_RUN,
    MSG_MEMORY,
    MSG_FORGET,
    MSG_REMEMBER,
    MSG_SETTINGS,
    MSG_TOOLS,
} message_kind;

typedef struct {
    message_kind kind;
    int64_t now;
    str run;
    str parent;
    uint64_t re;          /* the effect this answers; 0 for none */
    parts content;
    tool_calls calls;
    long tokens;          /* -1 when not given */
    bool ok;
    bool think;           /* user_said: the user asks the model to reason */
    str setting;          /* memory, tools: what the user asked for, as typed ("5", "auto", "off"); settings: the
                             saved memory setting. NULL .p when not given */
    str tools_setting;    /* settings: the saved tools setting; NULL .p when not given */
    bool settings_wrong;  /* settings: the file was there but was not a JSON object */
    str model;
    str adapter;
    str reason;
    hardware hw;
    const model_entry *models;
    size_t nmodels;
    const registry_entry *registry;
    size_t nregistry;
    str logged;           /* the message as the core writes it to the log (rule 9) */
} message;

/* ---- effects (core to shell) ---- */

typedef enum {
    EFFECT_PROBE_HARDWARE,
    EFFECT_LOAD_MODEL,
    EFFECT_CALL_MODEL,
    EFFECT_RUN_TOOL,
    EFFECT_CANCEL,
    EFFECT_SHOW,
    EFFECT_APPEND_LOG,
    EFFECT_ERROR,
    EFFECT_SAVE_SETTING,
    EFFECT_CLEAR_CACHE,   /* the model's memory of what it was sent, for `slot`, holds nothing of an ended run */
} effect_kind;

typedef enum {
    SHOW_LOADING,
    SHOW_READY,
    SHOW_TEXT,
    SHOW_TOOL_STARTED,
    SHOW_TOOL_DONE,
    SHOW_STOPPED,
    SHOW_DONE,
    SHOW_ERROR,
    SHOW_NOTE,      /* the core telling the user what changed, such as what the model remembers */
} show_event;

typedef struct {
    effect_kind kind;
    uint64_t id;
    str run;
    /* load_model */
    model_plan plan;
    /* call_model: the turns from first to last, with the profile's prompt and the run's tools */
    const turn *first;
    const turn *last;
    str system;
    const tool_spec *tools;
    size_t ntools;
    str role;
    str adapter;
    long max_tokens;
    sampling sampling;   /* every setting given */
    bool think;          /* the model is to reason */
    int slot;
    /* run_tool */
    tool_call call;
    /* cancel */
    uint64_t cancel[CORE_MAX_CALLS + 1];
    size_t ncancel;
    /* show */
    show_event event;
    parts content;
    str text;     /* a tool's name, a model's name or a reason */
    bool ok;
    /* append_log, error */
    str logged;
    /* save_setting: text is the setting's name; its value is value_text when that is given, else this number */
    long value;
    str value_text;
} effect;

typedef struct {
    effect at[CORE_MAX_EFFECTS];
    size_t n;
} effects;

#endif
