#ifndef HELPER_TYPES_H
#define HELPER_TYPES_H

#include <stdbool.h>
#include <stdint.h>

#include "arena.h"
#include "text.h"

enum {
    CORE_VERSION = 1,
    CORE_MAX_RUNS = 16,
    CORE_MAX_CALLS = 16,
    CORE_MAX_MODELS = 1024,
    CORE_MAX_REGISTRY = 65536,
    CORE_MAX_TOOLS = 32,
    CORE_MAX_EFFECTS = 64,
    CORE_MAX_RESTORED = 1 << 20,
    CORE_MAX_PASSAGES = 64,
};

typedef enum { PART_TEXT, PART_REASONING, PART_IMAGE, PART_FILE } part_kind;

typedef struct {
    part_kind kind;
    str text;
} part;

typedef struct {
    const part *at;
    size_t n;
} parts;

typedef struct {
    str query;
    const str *terms;
    size_t nterms;
    long before;
    long limit;
} recall_args;

typedef struct {
    str id;
    str name;
    str args;
    bool args_ok;
    const recall_args *recall;
} tool_call;

typedef struct {
    long seq;
    str role;
    str day;
    str text;
    bool match;
} passage;

typedef struct {
    const tool_call *at;
    size_t n;
} tool_calls;

typedef struct {
    str name;
    str description;
    str schema;
} tool_spec;

typedef enum { CALL_PROPOSED, CALL_RUNNING, CALL_DONE, CALL_FAILED, CALL_CANCELLED } call_stage;

typedef struct {
    str call_id;
    str name;
    uint64_t effect;
    call_stage stage;
    parts result;
} pending_call;

typedef enum { TURN_USER, TURN_ASSISTANT, TURN_TOOL } turn_kind;

typedef struct turn turn;
struct turn {
    const turn *prev;
    turn_kind kind;
    parts content;
    tool_calls calls;
    str call_id;
    str model;
    str adapter;
    long tokens;
    long seq;
    bool unsearchable;
};

enum {
    SAMPLE_TEMPERATURE = 1,
    SAMPLE_TOP_P = 2,
    SAMPLE_TOP_K = 4,
    SAMPLE_MIN_P = 8,
    SAMPLE_PRESENCE = 16,
    SAMPLE_ALL = 31
};

typedef struct {
    unsigned given;
    double temperature;
    double top_p;
    long top_k;
    double min_p;
    double presence_penalty;
} sampling;

typedef struct {
    str name;
    str system;
    str role;
    str adapter;
    const tool_spec *tools;
    size_t ntools;
    long context;
    long max_reply_tokens;
    int max_rounds;
    int max_repeats;
    sampling sampling;
    sampling sampling_thinking;
} profile;

typedef enum { RUN_IDLE, RUN_WAITING_MODEL, RUN_WAITING_TOOLS, RUN_SUMMARIZING } run_phase;

typedef struct {
    str id;
    str parent;
    run_phase phase;
    const turn *last;
    const turn *first;
    uint64_t model_effect;
    pending_call calls[CORE_MAX_CALLS];
    size_t ncalls;
    int rounds;
    uint64_t last_calls;
    int repeats;
    const tool_spec *tools;
    size_t ntools;
    bool think;
    const turn *forgotten;
    parts summary;
    uint64_t summary_effect;
    long sent_estimate;
    long next_seq;
    const turn *sent_from;
    const turn *compact_to;
    bool ahead;
    bool answer_after;
    bool ahead_failed;
    bool retried;
    bool shrink;
} run;

typedef enum { MODEL_NONE, MODEL_PROBING, MODEL_LOADING, MODEL_READY, MODEL_FAILED } model_phase;

typedef struct {
    str basename;
    str size_label;
    str finetune;
} model_identity;

typedef struct {
    str name;
    str path;
    model_identity identity;
    uint64_t bytes;
    long ctx_max;
    uint64_t kv_per_token;
    bool cannot_chat;
    sampling sampling;
    sampling sampling_local;
    sampling sampling_local_thinking;
} model_entry;

typedef struct {
    model_identity identity;
    sampling sampling;
    sampling sampling_thinking;
} registry_entry;

typedef struct {
    uint64_t ram;
    uint64_t gpu;
} hardware;

typedef struct {
    size_t index;
    str name;
    str path;
    long context;
    int slots;
} model_plan;

typedef struct {
    uint64_t next_id;
    int64_t now;
    model_phase model;
    uint64_t probe_effect;
    uint64_t load_effect;
    bool have_hardware;
    bool have_inventory;
    hardware hw;
    const model_entry *models;
    size_t nmodels;
    const bool *failed;
    const registry_entry *registry;
    size_t nregistry;
    model_plan plan;
    sampling sampling;
    sampling sampling_thinking;
    run runs[CORE_MAX_RUNS];
    size_t nruns;
    profile profile;
    long memory;
    bool tools_off;
    bool compact_auto;
    long scale;
} core_state;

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
    MSG_RETRY,
    MSG_UNDO,
    MSG_SETTINGS,
    MSG_TOOLS,
    MSG_COMPACT,
    MSG_RECALL,
    MSG_RESTORE,
} message_kind;

typedef struct {
    message_kind kind;
    int64_t now;
    str run;
    str parent;
    uint64_t re;
    parts content;
    tool_calls calls;
    long tokens;
    long prompt_tokens;
    bool too_long;
    bool cut_off;
    bool ok;
    bool think;
    str setting;
    str tools_setting;
    str compact_setting;
    bool settings_wrong;
    str model;
    str adapter;
    str reason;
    hardware hw;
    const model_entry *models;
    size_t nmodels;
    const registry_entry *registry;
    size_t nregistry;
    const turn *restored;
    size_t nrestored;
    const passage *passages;
    size_t npassages;
    bool has_passages;
    str summary;
    long first;
    str logged;
} message;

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
    EFFECT_CLEAR_CACHE,
    EFFECT_SAVE_TURN,
    EFFECT_SAVE_SUMMARY,
    EFFECT_DELETE_SAVED,
    EFFECT_DELETE_TURNS,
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
    SHOW_NOTE,
    SHOW_COMPACTING,
} show_event;

typedef struct {
    effect_kind kind;
    uint64_t id;
    str run;
    model_plan plan;
    const turn *first;
    const turn *last;
    str system;
    const tool_spec *tools;
    size_t ntools;
    str role;
    str adapter;
    long max_tokens;
    sampling sampling;
    bool think;
    bool summarize;
    bool background;
    int slot;
    tool_call call;
    uint64_t cancel[CORE_MAX_CALLS + 1];
    size_t ncancel;
    show_event event;
    parts content;
    str text;
    bool ok;
    str logged;
    long value;
    str value_text;
} effect;

typedef struct {
    effect at[CORE_MAX_EFFECTS];
    size_t n;
} effects;

#endif
