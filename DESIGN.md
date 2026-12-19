# helper-core: design

A small, portable core for running local language models as helpers. It finds out what hardware is there, decides
which model to load and how, and runs the helper loop. It decides; it never does. Everything it wants done (load a
model, call it, run a tool, save, show something) it returns as data for the platform's shell to carry out.

`helper-core` is a working name until the app has its own.

## 1. Goals

- **Bare and small.** Plain C (C11), on top of llama.cpp. No framework, no runtime, no dependency beyond llama.cpp
  and one small JSON library; the terminal shell also uses SQLite for the conversation it keeps (section 13). The core
  is about 3,050 lines today (`src`, `include`); the full orchestration about 3,500.
- **Runs everywhere.** iOS and iPadOS, macOS, Windows, Linux, Android: the same core on all of them.
- **Cannot be disturbed by side effects.** The core performs no I/O of any kind. `make check` proves it on every build (section 9).
- **Grows by adding, never by rebuilding.** Every later feature is new message kinds, new effect kinds and new
  cases in `update`. The interface, the existing cases, the shells and saved data never change for it (section 6).
- **Open source under the MIT licence,** as llama.cpp is. The core and its terminal shell are public. Graphical
  front ends are separate and private.
- **Local first.** The model runs on the device, and nothing leaves it unless the user asks. Connections to outside
  services (MCP servers, cloud models) are optional shell plumbing that the core never needs; how far to support MCP
  is still to be thought through (section 14).

## 2. The shape: functional core, imperative shell

```
            messages (JSON)                     effects (JSON)
  shell  ------------------->   helper-core   ------------------->  shell
 (does)                         (decides)                          (does)
   ^                                                                 |
   +-------- results of effects come back as new messages -----------+
```

The core is one pure function:

```c
update(state, message) -> (state, effects)
```

- It reads no clock, opens no file or socket, starts no thread, takes no lock, makes no random number. Time,
  token counts and results come in as messages; IDs come from a counter in the state.
- The same messages in the same order always give the same state and the same effects. That is what makes the
  log (rule 9) replayable and every behavior testable in milliseconds with a scripted fake model.
- The shell is single-threaded towards the core: it hands it one message at a time from one queue. All parallel
  work (several generations, tool calls, timers) happens in the shell and comes back as messages. A run is an actor:
  the core is its mailbox and logic, the shell its workers.

## 3. The C interface

The whole public interface, in `include/helper_core.h`:

```c
typedef struct helper_core helper_core;

helper_core *helper_core_new(const char *config_json, const char **why);
char *helper_core_send(helper_core *core, const char *message_json);  /* returns {"effects": [...]} */
void  helper_core_free_str(char *text);                               /* frees what helper_core_send returned */
void  helper_core_free(helper_core *core);
```

- Messages and effects cross the boundary as JSON. Adding a message kind, an effect kind or a field never changes
  these four functions, so it never breaks a shell or a binding.
- Every platform can call C: Swift directly, C# through P/Invoke, Kotlin through a small JNI shim, Rust and C
  shells directly. No binding generator.
- `helper_core_send` is called from one thread at a time. A message it cannot read gets an `error` effect, is not
  logged and changes nothing.

## 4. Memory

C without crashes, by rule:

- **Arenas.** The core never calls `malloc`; whoever makes an arena says where its blocks come from. There are two:
  the *keep* arena only grows and holds what states point at (turns, names), so an older state stays valid when a
  newer one is made from it; the *scratch* arena lives for one message and is given back whole when it is done. No
  piece-by-piece `free`, so no use-after-free and no leaks on error paths.
- **Reclaiming gives the keep arena back.** Over a long session most of the keep arena is dead: turns the context
  no longer sends, replaced inventories, ended runs. When it grows to twice what was live last time (and past
  4 MB), the core copies what the newest state uses into a fresh arena (`src/reclaim.c`, pure) and frees the old
  one; `helper_core_reclaim` does it on demand. The copy is the same state, and the tests run every session
  reclaiming after each message to prove the effects do not change. Ten thousand turns take the same 5 MB as one
  thousand.
- **Limits refuse, never cut.** Lists from the shell (models, the registry) are sized to what arrives, up to a
  limit past which the message is refused with a reason; nothing is dropped silently. Runs are ended with
  `end_run`, which frees their place.
- **No bare C strings.** Text is a pointer and a length, bounds-checked where it is read. Model output is untrusted
  input.
- **One owner per allocation crossing the interface:** whatever `helper_core_send` returns, the caller frees
  with `helper_core_free_str`.
- **Checked:** AddressSanitizer and UndefinedBehaviorSanitizer on every test, and warnings as errors. Fuzzing
  through the public interface is written but has not run yet (section 9).

## 5. What is where

| Core (pure, decides) | Shell (per platform, does) | llama.cpp (used, never rebuilt) |
|---|---|---|
| The turn loop and every run's state | Feeding messages in, performing effects | Inference on CPU and GPU (Metal, CUDA, Vulkan) |
| The model plan: which model, quantization, context, slots | Probing hardware (ggml's device API, OS calls) | Loading GGUF files, memory-mapped |
| Context fitting and compaction | Files, network, timers, threads, notifications | Chat templates, each model's tool-call format |
| Tool specs, tool-call stages, limits | Running tools, MCP clients | Fitting layers and context to device memory |
| The slot scheduler | The UI | LoRA adapters at runtime |
| Policies: retries, the notification gate, memory | Tokenizing (reports counts to the core) | Per-sequence cache save and restore |

**The rule about llama.cpp:** never build what it does. If it ships something in the core's layer that works
in-process on an iPad, delete ours and use theirs. Today its tool features (`--tools`, `--agent`, MCP) live in
`llama-server` and its web page, which iOS cannot host; `libllama` stays at the inference level.

## 6. The fourteen rules

These are the places where later features plug in. Version 0 builds all of them into the types and fills only a few.

1. **Many runs at once.** The state holds runs keyed by ID, each with an optional parent. Every message and effect
   names its run. Stopping a run stops its children.
2. **Content is a list of parts:** text, image, file reference, reasoning. Never a bare string.
3. **Time is an input.** Messages carry `now`; timers are a `set_timer` effect and a `timer_fired` message.
4. **Helpers are data:** a profile of prompt, tools, limits, budgets, model role and adapter, passed in.
5. **The shell counts tokens** and reports the counts; the core budgets context with them.
6. **Everything carries a version:** messages, effects, saved logs. The schema only grows. An unknown message gets
   an error effect, never a crash.
7. **Feedback is recorded** from the first version: kept, dismissed, approved, corrected, rewritten.
8. **Every reply records the model and adapter that wrote it.**
9. **The message log is the record.** The state is the log run through `update`. Saving is `append_log`. Rewind,
   forking a conversation, crash recovery, debugging a bad session and training data all come from replaying it.
10. **The start of the context stays stable,** so the model's prompt cache stays valid: compaction is rare and in
    large chunks, the system prompt and tool list are never touched, and everything else is appended. `make test`
    checks it (`tools/check_prefix.c`): across every recorded session, the system prompt and tools change only after a
    setting, a summary, a forget or a restore, and a turn sent before is always sent again byte for byte, or not at all.
11. **A tool call moves through stages:** proposed, (hook), (approval), running, (progress), then done, failed or
    cancelled. Hooks, permission prompts, sandboxing and progress plug in at a stage.
12. **Models are called by role** (`main`, `fast`, `vision`, `embed`). The plan maps roles to loaded models, with
    fallbacks when a role's model is not installed.
13. **A run's tool set can change while it runs** (tools loaded on demand, MCP servers connecting and leaving).
14. **A scheduler hands out model slots:** foreground before background, runs kept on their slot so their cache stays
    warm, slots parked and restored when needed.

## 7. Messages and effects in version 0

| Messages (shell to core) | Effects (core to shell) |
|---|---|
| `inventory(models)`, `hardware_detected(profile)`, `registry(models)` | `probe_hardware` |
| `model_loaded`, `model_failed(reason)`; `model_failed(run, reason, prompt_tokens, too_long)` for a call | `load_model(plan)` |
| `user_said(run, parts, think)`, `recall(run, parts, think)` | `call_model(run, role, slot, sampling, think, purpose, request)` |
| `model_replied(run, parts, tool_calls, tokens, prompt_tokens, cut_off)` | `run_tool(run, call)` |
| `tool_finished(run, call, parts, passages)` | `show(run, event)` |
| `stop(run)`, `end_run(run)` | `append_log(messages)` |
| `memory(exchanges)`, `forget(run)`, `remember(run)`, `tools(state)`, `compact(state)`, `settings(file)` | `save_setting(key, value)`, `clear_cache(slot)` |
| `retry(run)`, `undo(run)` | `delete_turns(run, from)`, `call_model` |
| `restore(run, turns, summary, first)` | `save_turn(run, seq, searchable, turn)`, `save_summary(run, text, first)`, `delete_saved(run)` |
| `feedback(run, item, signal)` | `error(message, reason)` |

**What the model remembers is the user's choice.** By default each call sends as much of the conversation as fits
(rule 10). `memory(N)` sends only the new message and the last N exchanges (a user message and everything that
answered it), for every run; small models often do better with less. `forget(run)` hides the conversation so far
from the model and `remember(run)` brings it back: the turns are kept, only what is sent changes, and the cut always
lands on a user message, so no tool result loses its call. A short window slides every turn, so the model's cache
cannot be reused across turns; with a small window that costs little. The terminal shell has these as `/memory`,
`/forget` and `/remember`. It passes `/memory`'s argument through as typed: the core judges it, says what the
setting is, and asks for it to be kept with `save_setting`; the shell writes the settings file only then, and sends
the whole file as `settings` at the start: the core takes the settings it knows, leaves the rest alone, and saves
nothing for it. The shell never writes over a settings file it could not read.

**Taking turns back.** `retry(run)` writes the last reply again: the turns after the user's last message are taken
back and the model is called again, with the same settings. After `/recall`, the search and its result stay and only
the reply is written again. `undo(run)` takes back the user's last message and everything after it. Both are refused
while a reply is being written, and both take the turns back from the record too: `delete_turns(run, from)` tells
the shell to delete every saved turn numbered `from` or later, and the next turn is numbered `from`, so a number is
never used twice. Each conversation keeps the next number itself (`next_seq`) rather than working it out from the
last turn, which an undo may have taken back. The log keeps everything, as always: a replay takes the same turns back.
In the chat they are `/retry` and `/undo`.

**The tools are the user's to switch off.** `tools(off)` sends every call without tools, which also drops the
long tool instructions a model's chat template adds for them; a tool the model calls anyway gets a result saying
the user turned them off. `tools(on)` brings them back, and `tools` alone lists them. It is saved like `memory`;
the terminal shell has it as `/tools`.

**The prompt** (`shell/editor.c`) is a line editor of its own, in raw mode with bracketed paste: a terminal in its
usual mode cuts a line at 1,024 bytes and sends every pasted newline as Enter, so a paste would become many
messages. The editor is pure: it takes the bytes the terminal sends and keeps the message and cursor, and its
drawing is text it hands back, so `tests/editor` drives it with keys and checks what it draws; `make test` runs it.
Characters are taken as one column wide, so wide ones (CJK, most emoji) can put the cursor off. The terminal is raw
only while a message is being written, so Ctrl-C still stops a reply. History is kept for the session only.

**A new conversation leaves nothing behind.** `end_run` forgets the run, asks for what was saved of it to be deleted
(`delete_saved`, section 13), and when a model is loaded also asks for its cache to be emptied (`clear_cache`), so
nothing of the old conversation stays on the device or in the model's memory. The terminal shell's `/new` sends it
and wipes the screen and its scrollback. A `--log` file the user asked for is theirs and is left alone.

Every message carries `version`, `kind`, `run` (where it applies), `id` and `now`. Every effect carries `version`,
`kind`, `run` and `id`. A result whose effect ID is not pending (a tool that finished after Stop, a reply for a
turn already over) is ignored.

**The turn loop:**

```
READY          on user_said      -> build request, emit call_model           -> WAITING_MODEL
WAITING_MODEL  on model_replied  -> tool calls: check each, emit run_tool    -> WAITING_TOOLS
                                    text:       emit show, append_log        -> READY
WAITING_MODEL  on model_failed   -> too long, first time: send less          -> WAITING_MODEL
                                    otherwise: emit show(error)              -> READY
WAITING_TOOLS  on tool_finished  -> all in: emit call_model                  -> WAITING_MODEL
any            on stop           -> drop pending ids, emit show(stopped)     -> READY
any            on stale id       -> ignore
```

**Sampling** (how the model picks each token) is decided by the core and sent with every `call_model`, so the
shell only applies it and the log records it. Each setting (temperature, top_p, top_k, min_p, presence_penalty)
comes from the most specific layer that gives it:

1. the helper's profile;
2. what the user wrote down for the model (a `.json` file beside the `.gguf`, as `sampling_local` in the inventory);
3. the app's model registry (below);
4. what the model file says its makers recommend (the GGUF header's `general.sampling.*`, as `sampling`);
5. llama.cpp's defaults.

Some models are meant to sample differently while they reason, which neither the GGUF header nor the makers'
`generation_config.json` can say: in a turn the user asks to reason (`think` in `user_said`), a layer's thinking
settings (`sampling_thinking` in the profile, the registry and the file beside the model) go over its own.

**The model registry** (`registry/models.json`) holds the makers' recommendations for known models, so a computer
that never reaches Hugging Face has them too, and so do the many GGUF files whose headers carry none. It is built
when the app is released, online, by `tools/build_registry.py` from `registry/sources.json`: for each model, its
identity from a GGUF file's header (read from the file's first megabytes, not downloaded), then the sampling from the
header, the original repository's `generation_config.json`, and what the model card says (copied by hand, with the
card's address and the date it was checked, since cards are prose). Each entry lists its sources. The shell sends
the file to the core as a `registry` message once at start, so a log replays with the same registry.

The core finds a model's entry by the identity in its GGUF header (`general.basename`, `size_label`, `finetune`;
`src/registry.c`), never the file name. Packagers write it differently ("Qwen3.5-2B" and "2B", or "qwen3.5" and
"2B"), so case and separators are ignored, a size label or fine-tune repeated at the end of the basename is taken
off, and "instruct", "it" and "chat" count as no fine-tune. A fine-tune of a model (an abliterated or a merged one)
names a fine-tune or a basename of its own and does not take its base model's entry; `general.base_model.*` is not
used, because packagers name the original there too.

Limits: tool rounds per turn, and a model repeating the same call ends the turn cleanly. An unknown tool or bad
arguments go back to the model as an error result, never a crash.

**Version 0 does:** one run, one model with every role pointing at it, one slot, a clock and a calculator as tools in
the terminal shell (section 12), which comes before any other shell. **It defines but does not fill:** everything else in section 6.

## 8. How later features fit

| Feature | Added as |
|---|---|
| Streaming | `model_delta` messages |
| Conversations (load, list, resume) | replaying the log (rule 9); the terminal chat keeps one (section 13) |
| Approval before risky tools | the approval stage (rule 11): `need_approval` effect, `user_answered` message |
| Constrained output for small models | a grammar or JSON schema in `call_model` |
| Steering mid-turn | a message to a running run |
| MCP (optional, see section 14) | `tools_available` messages (rule 13); the shell routes `run_tool` to the server |
| Several models, swapping | roles and fallbacks (rule 12), plan and scheduler, with a guard against thrashing |
| Slots and background tasks | runs (rule 1), timers (rule 3), the scheduler (rule 14); restart is log replay |
| Memory notes and consolidation | a background run with its own profile, plus pure policies |
| Monitors and the notification gate | background runs reporting to a pure gate policy fed by feedback (rule 7) |
| Summarizing old context | `compact(auto)`, off by default: a model call at the context cut (rule 10, section 13) |
| Finding what the model no longer sees | the built-in `recall` tool over a search index the shell keeps (section 13) |
| Sub-helpers, research | child runs (rule 1) |
| Clarifying questions, citations | one more model call; a pure function over reply and passages |
| LoRA adapters | an adapter in the helper profile (rule 4), `load_adapter` effect |
| A learning loop | pure decisions on what to learn, when, and whether the result is better; training is a long-running effect; switching to a new adapter waits for the user's approval |
| Vision, files, images in results | content parts (rule 2) |

## 9. Checks

**Where this stands:** everything below runs today, by hand, on macOS (`make test`, `make sanitize`, `make check`;
fuzzing only once so far). CI is written (macOS, Linux, Windows on every push) but not running yet: it needs GitHub's `workflow`
permission for the repository. Until it runs, Linux and Windows are untested, and the Windows platform file has never
been compiled.

- **No side effects, by symbol** (`make check`, `tools/check_symbols.sh`). It lists every symbol the compiled objects
  need from elsewhere. The pure core (`arena`, `plan`, `registry`, `reclaim`, `update`) may use only memory copying and the compiler's stack
  checks: no I/O, clock, threads, randomness or `malloc`. The boundary (`codec`, `abi`, the vendored yyjson built
  without its file functions) may also allocate memory, and nothing else.
- **Sessions as tests** (`make test`). Each file in `tests/cases` is a session of messages with comments; the
  terminal shell's `drive` mode runs it and the output must match `tests/expected`. Every session is also recorded
  with `--log` and replayed, and the effects must match. The cases cover startup and model fallback, plain and tool
  turns, parallel calls finishing out of order, Stop at each stage with late results, bad input, a model repeating
  itself and the context cut.
- **Sanitizers** (`make sanitize`): the same tests under AddressSanitizer and UndefinedBehaviorSanitizer.
- **Fuzzing** (`make fuzz-run`, meant for Linux CI; on a Mac it needs LLVM's own clang, as Apple's has no libFuzzer; the Makefile looks for Homebrew's `llvm` and `~/.local/share/llvm-*`, and `FUZZ_CC` overrides it):
  arbitrary bytes through the public interface, one message per line, starting from the test sessions and a
  dictionary of the core's message words (`fuzz/messages.dict`). The core's memory is reclaimed after every message,
  and an input may start with a configuration. What it finds is kept in `build/fuzz/corpus`, so each run goes on from
  the last. **Run once so far:** 10 minutes, 250,283 inputs, no crash, leak or undefined behavior. That run never
  reached reclaiming or the reading of a configuration; the target now does both, but has not run since. Fuzzing is
  meant to run a few minutes in CI on every push and for longer overnight, not while someone waits.
- Warnings as errors.

## 10. The model plan

Ported from the lab's `localai/models/fit.py`: weights plus context memory (from the model's attention layout)
plus buffers, against GPU memory and RAM, with the lab's reserves and its handling of MoE and hybrid models. Not
ported: reading GGUF headers (ggml's `gguf` reader does it) and hardware detection by running commands (the shell
uses ggml's device API). Layer placement is left to llama.cpp's fitting where the shell can reach it. Constants
change for unified memory and iOS's per-app limit.

## 11. The Python lab as a shell

The desktop lab (the Python app) can use this core instead of deciding for itself: it loads the library through
`ctypes`, sends messages and performs the effects with the code it already has (`llama-server`, its tools, its
store, its page). The lab's decisions move into the core one at a time, each move deleting the Python that decided
it, each checked by replaying recorded sessions through both. The lab keeps Python for what is still an experiment;
a feature moves into the core once it is proven.

## 12. The terminal shell comes first

Everything is built and tested from the terminal before any graphical shell exists. A feature counts as done when
it works in the terminal; the iOS shell then only maps effects to iOS's APIs and adds the screen. The terminal shell
(`shell/cli.c`) is also the reference shell: the one the others are compared against.

It has three modes:

- **`chat`** (`make chat`): talk to a real model through llama.cpp, with the clock and the calculator as tools.
  Replies show as they are generated: the shell displays the text so far, and the core still decides on the finished
  reply alone. Ctrl-C stops a reply (and what was typed meanwhile is dropped), or at the prompt clears the line; it never quits,
  and an empty line does nothing. `/quit`, `/exit`, `quit`, `exit` or Ctrl-D quits. `--log` records the session for `replay`; `--think` lets reasoning models reason. Commands:
  `/help`, `/memory`, `/tools`, `/compact`, `/recall`, `/new`, `/forget`, `/remember`, `/retry`, `/undo`, `/summary` (sections 7 and 13 say what
  they do). Later:
  `/feedback <signal>`, `/state` (print the core's state), `/model`.  `--registry FILE` uses another model registry than `registry/models.json` beside the build.
- **`drive`**: read messages as JSON lines from a file or stdin and print each effect as a JSON line. This tests the
  core with no model at all, and it is how the tests and the fuzzer drive it. A scripted fake model (replies, tool
  calls, broken output, errors) exercises every path, Stop at every stage included.
- **`replay`**: run a saved log through the core and print the effects, to check a change against recorded
  sessions (section 11) or debug a bad one.

**One console program for every system.** Everything the shell needs from the operating system that differs
between systems (listing a folder, the RAM, whether it talks to a terminal and how wide it is, Ctrl-C, the console's
UTF-8 and colors on Windows) is behind `shell/platform.h`, with one file for POSIX systems and one for Windows; the
rest of the shell has no system-specific code. A feature is written once and is on every system, and the same test
sessions, byte for byte, are to check it on each once CI runs; until then only the POSIX side is tested (section 9).

**The shell is tested too, without a model.** `shell/fake_model.c` implements the same interface as the llama.cpp
code (`shell/model.h`) from a script: a fake model file is JSON naming its replies, streamed in pieces, with tool
calls, failures and a Ctrl-C at a chosen point. `make test` builds the real chat mode against it
(`build/helper-fake`) and runs the sessions in `tests/shell`, comparing everything printed, colors included, in
well under a second. Only `model.cpp` itself is left to trying with a real model.

**It builds on an Intel Mac with no Xcode:** the core and the terminal shell need only clang and make, which the
command-line tools include. llama.cpp's build needs CMake (Homebrew). Inference there is CPU-only, so a model of
about 1B parameters is slow but real, which is enough to check the loop end to end. CI is to build and test the same
on macOS, Linux and Windows; it is not running yet (section 9).

**The chat's files, by job.** `shell/chat_mode.c` runs the conversation and the effects that do work (loading and
calling the model, tools); `commands.c` recognises commands and passes them to the core; `screen.c` holds the colors
and the drawing (the wrapped `/help`, taken off the screen again when the next line is sent; clearing); `messages.c` builds the JSON for the core and reads its effects;
`settings.c` reads and writes the files the shell keeps for the core; `store.c` keeps the conversation and searches
it (section 13). `chat_shell.h` is what they share.

## 13. One conversation, compaction and recall

**One conversation, kept until `/new`.** The terminal chat keeps a single conversation, `main`, and it outlives
quitting. Each turn the core adds is also given to the shell as a `save_turn(run, seq, turn)` effect, numbered from 0,
and the shell writes it to `conversation.db` beside `settings.json` (`~/.config/helper` or `%APPDATA%\helper`; on
POSIX systems readable by the user alone, and created only once there is something to save). At start the shell sends
everything saved back as one `restore` message, and the core rebuilds the run from it; restored turns are not saved
again, and a tool call the app was closed before running gets a result saying so. Each restored turn keeps the number
it was saved with, so a turn whose save failed leaves a gap rather than shifting the ones after it, and a new turn never
takes a number already saved. `/new` ends the run, and the core's
`delete_saved` has the shell delete its rows; once nothing is left the file itself is removed. SQLite deletes
securely (`secure_delete`). More than one conversation is for a later front end. The `--log` message log stays
separate and opt-in.

The store is a cache of the core's own decisions, not a second record: it holds the turns as the core wrote them,
so the shell never works out what the conversation was. The `restore` message is logged like any other, so a session
replays (rule 9).

**Measured, not guessed.** The core estimates tokens at four bytes each, but only the model's tokenizer knows the
real count, and the chat template adds its own. So the shell measures every prompt it sends and says so in the reply
(`prompt_tokens`). The core compares that with its own estimate of the same request and scales what fits by the
difference (between a quarter and eight times), until the next measurement; a newly loaded model starts over. The
measurement is a message, so a replay makes the same choices (rule 9).

- A prompt that still does not fit comes back as `model_failed` with `too_long`. The core scales by the measurement
  and sends the turn once more with less of the conversation: as much as fits, or only the latest message if that is
  all that can be dropped. If even that is no smaller, or it fails again, it gives up and says so.
- Any other failure is not retried: llama.cpp's errors do not go away on a second try, and a retry costs a small
  machine time. The turn ends with "(this reply failed)".
- A reply that reaches the reply limit (`cut_off`) is kept and noted: "the reply was cut off at the limit of 1024
  tokens". A turn already stops at `max_rounds` model calls and at `max_repeats` identical rounds of tool calls.

**When the conversation stops fitting.** `fit_context` (`src/update.c`) cuts the oldest turns in one large step, down
to half of what fits, at the start of a user turn (rule 10). What happens to the turns before the cut is the user's
choice, `compact(off | auto)`. It is saved like `memory`; the terminal shell has it as `/compact`. `compact(run)`,
with no state, compacts now, whatever the setting (`/compact` alone): everything before the user's last message is
summarized, that message and its reply stay, and the model is not called after. Nothing moves until the summary is
in, so a summary that fails or is stopped loses nothing, and the user is told. It is refused while a reply is being
written, while `memory` or `forget` keeps the model from the whole conversation, and when there is only one exchange.
`compact` with neither says what the setting is.

- `off`, the default: the turns are no longer sent. They stay saved, where `/recall` finds them. The app is designed
  for small models, which summarize unreliably, and a wrong summary is worse than a gap.
- `auto`: before the call that would cut, the core asks for a summary of the cut turns and the previous summary, if
  any, so there is only one summary and its size is bounded. That is a `call_model` with `purpose: summary` on role
  `fast` (every role is the one model in version 0), capped at an eighth of what fits, between 64 and 1,024 tokens;
  the core shows `compacting` first, and the chat draws it in orange as "compacting (5s)… 40%", counting up while the
  model reads (the percentage) and writes, then "compacted (12s)", instead of streaming the summary. A long prompt
  of an ordinary call shows "reading the conversation… 40%" the same way: `model_generate` reports after every 512
  tokens it reads. The summary is sent appended to the system prompt,
  as chat templates expect user and assistant turns to alternate; it only changes when the start of the context moves
  anyway. It is saved with `save_summary(run, text, first)`, `first` being the turn it ends before, and comes back with
  `restore`. If the call fails or the model writes nothing, the cut turns are dropped as with `off`, the earlier summary
  stays, and the user is told. Stop during it stops the turn.
- The summary is sent only while `memory` is `auto` and nothing is forgotten: `forget` hides it with the turns, and
  `remember` brings both back.
- Ahead of time: when a reply leaves what is sent past three quarters of what fits, the core summarizes the cut a
  full context would make right away, while the user reads (`compact_ahead`). It is the same summary call, marked
  `background: true` and with no `compacting` shown. The turns move only when the summary is in. A `user_said` that
  arrives meanwhile waits behind it and is answered once the summary is in; commands that change the turns are
  refused until then; `stop` stops it, and the waiting message's turn with it. One that fails is not tried again
  until the context is full, where the summary is made as before. The chat runs it on a thread while you read and
  type, and finishes it before acting on your next line, showing "compacting (5s)… 40%" only if it is still being
  written; so the model is only ever used by one thread. Quitting stops it, and keeps it only if it was finished.
  With input that is not a terminal it is written at the next line instead, so tests never depend on timing. So the
  conversation goes from full to half, fills to three quarters, is summarized while you read, and only waits if you
  answer faster than the model summarizes (MemGPT, Packer et al. 2023, flushes about half the same way).

**`/recall <question>` finds what was said earlier.** The `recall(run, parts)` message adds the question as a
user turn and, without asking the model, a call to a built-in tool `recall`. The model then answers the question from
the result, in the conversation, so follow-up questions work. The tool is not offered to the model (small models
choose tools unreliably), and it runs when the tools are off, since the user asked for it.

The core decides the search and the shell only runs it:

- The core picks the words to search for: the question's words, lowercased, less the common ones like "what" and
  "my" (all of them when nothing else is left), at most 16. It asks for at most 6 matches, among all the turns before
  `before`, the question itself. That includes turns the model can still see: a small model can miss a fact it was
  given long ago, and the match is put right next to the question. The arguments are
  data in the core (`recall_args`), written as JSON by the codec: `{"query", "terms", "before", "limit"}`.
- The shell runs them on its index, SQLite FTS5 over the text of the user's and the assistant's turns, with porter
  stemming and BM25 ranking, the words joined with OR. It returns `passages` in `tool_finished`: each match, best
  first, and the turns just before and after it, each with its number, who said it, its day and its text. Turns the
  core marks `searchable: false` are kept but never indexed: the recall questions themselves, and the core's own
  placeholders such as "(the user stopped this reply)".
- The core writes the passages up for the model: each match with the question it answers or the answer it got, in
  order, under its day. Together they take at most a fifth of what fits (400 to 8,000 bytes), shared between the
  matches, two thirds to the match; a long turn is cut to the part around its first matching word. With no match,
  the model is told so, and to answer from what it sees or say it does not know.
- `/recall` alone says how much it can search and since when ("recall can search 1,240 earlier messages, from
  2026-03-03. Ask with /recall what is my name?"): a count, with no model call.
- Not yet, on purpose: search by meaning (an embedding model with the `embed` role, rule 12, and `sqlite-vec` in
  the same file), rewriting the question with the model first, and facts written down as they are said. Each needs
  more of a small model, or a second one, and the single model comes first. Keyword search misses paraphrases ("what
  is my job" does not find "I work as a nurse") until then.

**Tested:** `tests/cases/22_compact`, `23_recall` and `24_restore` in the core; `tests/shell/kept` (a conversation
kept across a restart, `/recall`, `/new` deleting it) and `tests/shell/compact` (a summary made, sent, kept and restored)
in the chat. SQLite is vendored as its official amalgamation (`vendor/sqlite`, version and hash in its `README.md`).

## 14. Open questions

- Whether llama.cpp's memory fitting is reachable from the library or only from its helper code.
- Whether loading larger models on an 8 GB iPad needs Apple's increased-memory-limit entitlement, and whether a free
  Apple ID can use it.
- How iOS builds are installed: SideStore with a free Apple ID, or TestFlight with a paid account.
- How far to support MCP. Its modular tools fit rule 13, but its focus on server connections serves data collection
  more than the user. Decide before building it; the core does not depend on the answer.
