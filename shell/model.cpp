// Running a model through llama.cpp (see model.h). C++ because llama.cpp's chat helpers are: they render the
// model's own chat template with the tools, and parse its reply back into text, reasoning and tool calls.
#include "model.h"

#include <sys/stat.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "chat.h"
#include "common.h"
#include "gguf.h"
#include "llama.h"
#include "sampling.h"
#include "yyjson.h"

struct helper_model {
    llama_model *model = nullptr;
    llama_context *ctx = nullptr;
    common_chat_templates_ptr templates;
    // The tokens whose results are in the context's memory. A new prompt that starts the same way reuses them
    // (rule 10), unless the model keeps a recurrent state that cannot be rolled back.
    std::vector<llama_token> cached;
};

static void set_err(char *err, size_t errlen, const std::string &text)
{
    if (errlen > 0)
        std::snprintf(err, errlen, "%s", text.c_str());
}

static void quiet_log(ggml_log_level level, const char *text, void *)
{
    if (level >= GGML_LOG_LEVEL_ERROR)
        std::fputs(text, stderr);
}

// ---- the inventory ----

static uint64_t gguf_number(const gguf_context *g, const std::string &key)
{
    int64_t id = gguf_find_key(g, key.c_str());
    if (id < 0)
        return 0;
    switch (gguf_get_kv_type(g, id)) {
    case GGUF_TYPE_UINT32:
        return gguf_get_val_u32(g, id);
    case GGUF_TYPE_INT32:
        return gguf_get_val_i32(g, id) > 0 ? (uint64_t)gguf_get_val_i32(g, id) : 0;
    case GGUF_TYPE_ARRAY: {   // one value per layer: the largest counts
        gguf_type t = gguf_get_arr_type(g, id);
        if (t != GGUF_TYPE_UINT32 && t != GGUF_TYPE_INT32)
            return 0;
        const uint32_t *values = (const uint32_t *)gguf_get_arr_data(g, id);
        uint64_t largest = 0;
        for (size_t i = 0; i < gguf_get_arr_n(g, id); i++)
            if (values[i] < 0x80000000u && values[i] > largest)
                largest = values[i];
        return largest;
    }
    default:
        return 0;
    }
}

// A number from the header, whatever its type; false when the key is missing or not a number.
static bool gguf_real(const gguf_context *g, const char *key, double *out)
{
    int64_t id = gguf_find_key(g, key);
    if (id < 0)
        return false;
    switch (gguf_get_kv_type(g, id)) {
    case GGUF_TYPE_FLOAT32: *out = gguf_get_val_f32(g, id); return true;
    case GGUF_TYPE_FLOAT64: *out = gguf_get_val_f64(g, id); return true;
    case GGUF_TYPE_UINT32:  *out = gguf_get_val_u32(g, id); return true;
    case GGUF_TYPE_INT32:   *out = gguf_get_val_i32(g, id); return true;
    default:                return false;
    }
}

int model_inspect(const char *path, model_info *out)
{
    *out = model_info{};
    struct stat st;
    if (stat(path, &st) != 0)
        return 0;
    out->bytes = (uint64_t)st.st_size;
    gguf_init_params params = { /* no_alloc */ true, /* ctx */ nullptr };
    gguf_context *g = gguf_init_from_file(path, params);
    if (g == nullptr)
        return 0;
    int64_t arch_id = gguf_find_key(g, "general.architecture");
    std::string arch = arch_id >= 0 ? gguf_get_val_str(g, arch_id) : "";
    uint64_t layers = gguf_number(g, arch + ".block_count");
    uint64_t heads = gguf_number(g, arch + ".attention.head_count");
    uint64_t kv_heads = gguf_number(g, arch + ".attention.head_count_kv");
    uint64_t key_len = gguf_number(g, arch + ".attention.key_length");
    uint64_t value_len = gguf_number(g, arch + ".attention.value_length");
    if (kv_heads == 0)
        kv_heads = heads;
    if (key_len == 0 && heads > 0)
        key_len = gguf_number(g, arch + ".embedding_length") / heads;
    if (value_len == 0)
        value_len = key_len;
    out->kv_per_token = layers * kv_heads * (key_len + value_len) * 2;
    out->ctx_max = (long)gguf_number(g, arch + ".context_length");
    out->kind = arch.empty() || arch == "clip" ? "projector"
              : gguf_find_key(g, (arch + ".pooling_type").c_str()) >= 0 ? "embedding" : "chat";
    auto text = [&](const char *key, char *into, size_t size) {
        int64_t id = gguf_find_key(g, key);
        if (id >= 0 && gguf_get_kv_type(g, id) == GGUF_TYPE_STRING)
            std::snprintf(into, size, "%s", gguf_get_val_str(g, id));
    };
    text("general.basename", out->basename, sizeof out->basename);
    text("general.size_label", out->size_label, sizeof out->size_label);
    text("general.finetune", out->finetune, sizeof out->finetune);
    model_sampling &sm = out->sampling;
    double top_k = 0;
    if (gguf_real(g, "general.sampling.temp", &sm.temperature))
        sm.given |= 1;
    if (gguf_real(g, "general.sampling.top_p", &sm.top_p))
        sm.given |= 2;
    if (gguf_real(g, "general.sampling.top_k", &top_k)) {
        sm.top_k = (long)top_k;
        sm.given |= 4;
    }
    if (gguf_real(g, "general.sampling.min_p", &sm.min_p))
        sm.given |= 8;
    gguf_free(g);
    return 1;
}

// ---- loading ----

helper_model *model_load(const char *path, int context, char *err, size_t errlen)
{
    helper_model *m = nullptr;
    try {
        llama_log_set(quiet_log, nullptr);
        llama_backend_init();
        m = new helper_model();
        llama_model_params mp = llama_model_default_params();
        mp.progress_callback = [](float, void *) { return true; };   // the shell says "loading" itself
        m->model = llama_model_load_from_file(path, mp);
        if (m->model == nullptr) {
            set_err(err, errlen, "llama.cpp could not load the file");
            delete m;
            return nullptr;
        }
        llama_context_params cp = llama_context_default_params();
        cp.n_ctx = (uint32_t)context;
        unsigned cores = std::thread::hardware_concurrency();
        int threads = cores >= 4 ? (int)cores / 2 : (cores > 0 ? (int)cores : 2);   // one per physical core
        cp.n_threads = threads;
        cp.n_threads_batch = threads;
        m->ctx = llama_init_from_model(m->model, cp);
        if (m->ctx == nullptr) {
            set_err(err, errlen, "llama.cpp could not make a context of that size");
            model_free(m);
            return nullptr;
        }
        m->templates = common_chat_templates_init(m->model, "");
        return m;
    } catch (const std::exception &e) {
        set_err(err, errlen, e.what());
        model_free(m);
        return nullptr;
    }
}

void model_clear_cache(helper_model *m)
{
    if (m == nullptr)
        return;
    llama_memory_clear(llama_get_memory(m->ctx), true);
    m->cached.clear();
}

void model_free(helper_model *m)
{
    if (m == nullptr)
        return;
    m->templates.reset();
    if (m->ctx != nullptr)
        llama_free(m->ctx);
    if (m->model != nullptr)
        llama_model_free(m->model);
    delete m;
}

// ---- the request ----

static std::string text_of(yyjson_val *v)
{
    return v != nullptr && yyjson_is_str(v) ? std::string(yyjson_get_str(v), yyjson_get_len(v)) : std::string();
}

static std::string json_of(yyjson_val *v)
{
    if (v == nullptr)
        return "{}";
    if (yyjson_is_str(v))
        return text_of(v);
    size_t n = 0;
    char *text = yyjson_val_write(v, 0, &n);
    std::string out = text != nullptr ? std::string(text, n) : "{}";
    std::free(text);
    return out;
}

// The text of the parts of one type, joined.
static std::string parts_text(yyjson_val *parts, const char *type)
{
    std::string out;
    size_t i, max;
    yyjson_val *p;
    yyjson_arr_foreach(parts, i, max, p) {
        if (text_of(yyjson_obj_get(p, "type")) != type)
            continue;
        if (!out.empty())
            out += "\n";
        out += text_of(yyjson_obj_get(p, "text"));
    }
    return out;
}

static common_chat_templates_inputs read_request(yyjson_val *req, bool think)
{
    common_chat_templates_inputs inputs;
    std::string system = text_of(yyjson_obj_get(req, "system"));
    if (!system.empty()) {
        common_chat_msg msg;
        msg.role = "system";
        msg.content = system;
        inputs.messages.push_back(msg);
    }
    std::map<std::string, std::string> call_names;
    size_t i, max;
    yyjson_val *t;
    yyjson_arr_foreach(yyjson_obj_get(req, "turns"), i, max, t) {
        common_chat_msg msg;
        msg.role = text_of(yyjson_obj_get(t, "role"));
        yyjson_val *parts = yyjson_obj_get(t, "parts");
        msg.content = parts_text(parts, "text");
        if (msg.role == "assistant") {
            msg.reasoning_content = parts_text(parts, "reasoning");
            size_t j, jmax;
            yyjson_val *c;
            yyjson_arr_foreach(yyjson_obj_get(t, "tool_calls"), j, jmax, c) {
                common_chat_tool_call call;
                call.id = text_of(yyjson_obj_get(c, "id"));
                call.name = text_of(yyjson_obj_get(c, "name"));
                call.arguments = json_of(yyjson_obj_get(c, "args"));
                call_names[call.id] = call.name;
                msg.tool_calls.push_back(call);
            }
        } else if (msg.role == "tool") {
            msg.tool_call_id = text_of(yyjson_obj_get(t, "call"));
            msg.tool_name = call_names[msg.tool_call_id];
        }
        inputs.messages.push_back(msg);
    }
    yyjson_arr_foreach(yyjson_obj_get(req, "tools"), i, max, t) {
        common_chat_tool tool;
        tool.name = text_of(yyjson_obj_get(t, "name"));
        tool.description = text_of(yyjson_obj_get(t, "description"));
        tool.parameters = json_of(yyjson_obj_get(t, "schema"));
        inputs.tools.push_back(tool);
    }
    inputs.parallel_tool_calls = true;
    inputs.enable_thinking = think;
    inputs.reasoning_format = COMMON_REASONING_FORMAT_AUTO;
    return inputs;
}

// ---- running it ----

enum { RAN = 0, HALTED = 1, BROKE = -1 };

// Puts tokens through the model after the ones already in its memory, a batch at a time.
static int feed(helper_model *m, llama_batch_ext *batch, const llama_token *tokens, size_t n,
                volatile sig_atomic_t *stop)
{
    size_t step = llama_n_batch(m->ctx);
    for (size_t i = 0; i < n; i += step) {
        size_t k = n - i < step ? n - i : step;
        llama_batch_ext_clear(batch);
        for (size_t j = 0; j < k; j++) {
            int32_t idx = llama_batch_ext_add_token(batch, 0, tokens[i + j]);
            if (idx < 0)
                return BROKE;
            llama_pos pos = (llama_pos)(m->cached.size() + j);
            llama_batch_ext_set_pos(batch, idx, &pos);
        }
        llama_batch_ext_set_output_logits(batch, (int32_t)k - 1, true);
        if (llama_process(m->ctx, LLAMA_PROCESS_TYPE_DECODE, batch) != 0)
            return BROKE;
        m->cached.insert(m->cached.end(), tokens + i, tokens + i + k);
        if (*stop)
            return HALTED;
    }
    return RAN;
}

static char *write_reply(const common_chat_msg &msg, int tokens)
{
    yyjson_mut_doc *d = yyjson_mut_doc_new(nullptr);
    yyjson_mut_val *root = yyjson_mut_obj(d);
    yyjson_mut_val *parts = yyjson_mut_arr(d);
    auto add_part = [&](const char *type, const std::string &text) {
        if (text.empty())
            return;
        yyjson_mut_val *p = yyjson_mut_obj(d);
        yyjson_mut_obj_add_str(d, p, "type", type);
        yyjson_mut_obj_add_strncpy(d, p, "text", text.data(), text.size());
        yyjson_mut_arr_add_val(parts, p);
    };
    add_part("reasoning", msg.reasoning_content);
    add_part("text", msg.content);
    yyjson_mut_obj_add_val(d, root, "parts", parts);
    yyjson_mut_val *calls = yyjson_mut_arr(d);
    for (const auto &c : msg.tool_calls) {
        yyjson_mut_val *o = yyjson_mut_obj(d);
        if (!c.id.empty())
            yyjson_mut_obj_add_strncpy(d, o, "id", c.id.data(), c.id.size());
        yyjson_mut_obj_add_strncpy(d, o, "name", c.name.data(), c.name.size());
        yyjson_mut_obj_add_strncpy(d, o, "args", c.arguments.data(), c.arguments.size());
        yyjson_mut_arr_add_val(calls, o);
    }
    yyjson_mut_obj_add_val(d, root, "tool_calls", calls);
    yyjson_mut_obj_add_int(d, root, "tokens", tokens);
    yyjson_mut_doc_set_root(d, root);
    char *out = yyjson_mut_write(d, 0, nullptr);
    yyjson_mut_doc_free(d);
    return out;
}

// The part of `now` that `shown` did not have yet; nothing when the parse changed what came before.
static std::string added(std::string &shown, const std::string &now)
{
    if (now.size() <= shown.size() || now.compare(0, shown.size(), shown) != 0)
        return "";
    std::string more = now.substr(shown.size());
    shown = now;
    return more;
}

generate_status model_generate(helper_model *m, const char *request_json, int max_tokens,
                               const model_sampling *sampling, int think, volatile sig_atomic_t *stop,
                               generate_progress progress, void *pctx, char **reply, char *err, size_t errlen)
{
    *reply = nullptr;
    yyjson_doc *doc = yyjson_read(request_json, std::strlen(request_json), 0);
    if (doc == nullptr) {
        set_err(err, errlen, "the request is not JSON");
        return GENERATE_FAILED;
    }
    common_sampler *smpl = nullptr;
    llama_batch_ext *batch = nullptr;
    generate_status status = GENERATE_FAILED;
    try {
        const llama_vocab *vocab = llama_model_get_vocab(m->model);
        common_chat_session session(m->templates.get(), vocab, read_request(yyjson_doc_get_root(doc), think != 0));

        // The prompt: template text may hold special tokens, the user's words may not.
        std::vector<llama_token> tokens;
        if (llama_vocab_get_add_bos(vocab))
            tokens.push_back(llama_vocab_bos(vocab));
        for (const auto &part : session.prompt().parts) {
            auto t = common_tokenize(vocab, part.text, false, !part.is_input());
            tokens.insert(tokens.end(), t.begin(), t.end());
        }
        int room = (int)llama_n_ctx(m->ctx) - (int)tokens.size();
        if (room < 16)
            throw std::runtime_error("the conversation does not fit the model's context");
        if (max_tokens > room)
            max_tokens = room;

        // Reuse the memory of the prompt's unchanged start; one token at least is run again for its prediction.
        size_t keep = 0;
        while (keep < m->cached.size() && keep < tokens.size() && m->cached[keep] == tokens[keep])
            keep++;
        if (keep == tokens.size())
            keep--;
        llama_memory_t mem = llama_get_memory(m->ctx);
        if (!llama_memory_seq_rm(mem, 0, (llama_pos)keep, -1)) {
            llama_memory_clear(mem, true);
            keep = 0;
        }
        m->cached.resize(keep);

        batch = llama_batch_ext_init(m->ctx);
        int fed = feed(m, batch, tokens.data() + keep, tokens.size() - keep, stop);
        if (fed == BROKE)
            throw std::runtime_error("llama.cpp could not process the prompt");

        common_params_sampling sp;   // as the core decided, in the call_model effect
        sp.temp = (float)sampling->temperature;
        sp.top_p = (float)sampling->top_p;
        sp.top_k = (int32_t)sampling->top_k;
        sp.min_p = (float)sampling->min_p;
        sp.penalty_present = (float)sampling->presence_penalty;
        session.apply_sampling(sp);
        smpl = common_sampler_init(m->model, sp);
        if (smpl == nullptr)
            throw std::runtime_error("llama.cpp could not set up sampling");

        // `preview` parses the reply as it grows, for showing; `session` parses it once, whole, at the end.
        common_chat_session preview = session;
        std::string shown_reasoning, shown_text;
        common_chat_input out;
        std::string text;
        int n = 0;
        status = fed == HALTED ? GENERATE_STOPPED : GENERATE_DONE;
        while (status == GENERATE_DONE && n < max_tokens) {
            if (*stop) {
                status = GENERATE_STOPPED;
                break;
            }
            llama_token tok = common_sampler_sample(smpl, m->ctx, -1);
            common_sampler_accept(smpl, tok, true);
            if (llama_vocab_is_eog(vocab, tok))
                break;
            std::string piece = common_token_to_piece(m->ctx, tok, true);
            out.append(piece, tok);
            text += piece;
            n++;
            if (progress != nullptr) {
                common_chat_input chunk;
                chunk.append(piece, tok);
                const common_chat_msg &partial = preview.feed(chunk);
                std::string r = added(shown_reasoning, partial.reasoning_content);
                std::string t = added(shown_text, partial.content);
                progress(pctx, r.c_str(), t.c_str(), n);
            }
            bool stopped_by_text = false;
            for (const auto &s : session.additional_stops()) {
                if (!s.empty() && text.size() >= s.size() && text.compare(text.size() - s.size(), s.size(), s) == 0) {
                    out.truncate(out.size() - s.size());
                    stopped_by_text = true;
                    break;
                }
            }
            if (stopped_by_text)
                break;
            int r = feed(m, batch, &tok, 1, stop);
            if (r == BROKE)
                throw std::runtime_error("llama.cpp failed while generating");
            if (r == HALTED)
                status = GENERATE_STOPPED;
        }
        if (status == GENERATE_DONE) {
            common_chat_msg msg = session.finish(out);
            *reply = write_reply(msg, n);
            if (*reply == nullptr)
                throw std::runtime_error("out of memory");
        }
    } catch (const std::exception &e) {
        set_err(err, errlen, e.what());
        status = GENERATE_FAILED;
    }
    if (smpl != nullptr)
        common_sampler_free(smpl);
    if (batch != nullptr)
        llama_batch_ext_free(batch);
    yyjson_doc_free(doc);
    return status;
}
