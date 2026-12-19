# helper-core

A small, portable C core for running local language models as helpers, on top of
[llama.cpp](https://github.com/ggml-org/llama.cpp). It detects the hardware, decides which model to load and how,
and runs the helper loop as one pure function: messages in, effects out. Each platform's shell carries out the
effects, so the core itself does no I/O and runs unchanged on iOS, macOS, Windows, Linux and Android.

The design is in [DESIGN.md](DESIGN.md). `helper-core` is a working name.

## Status

Version 0. The core, and the terminal shell's `chat` mode, which talks to a real model through llama.cpp with a
clock and a calculator as tools. Its `drive` and `replay` modes run the core with no model, from a file or by hand,
which is how every behavior is tested. CI is written but not running yet; Linux and Windows are untested.

The core:

- **Pure.** `helper_core_send(core, message)` returns effects as JSON; the shell carries them out. `make check`
  proves the core links against nothing that reaches the outside world.
- **Bounded.** Every limit refuses with a reason instead of silently cutting. A message too long for the model's
  context is refused, not truncated.
- **Reclaiming.** Memory lives in arenas; the core copies what is still live into a fresh one once it grows past
  twice that (4 MB at least). 10,000 turns: 43 MB before, 5 MB after.

## Build and try

Needs a C11 compiler and make.

```sh
make            # build/libhelpercore.a and the terminal shell, build/helper
make test       # the sessions in tests/cases, and replaying each one's log
make check      # the core links against nothing that reaches the outside world
make sanitize   # the tests under AddressSanitizer and UndefinedBehaviorSanitizer
make fuzz-run   # libFuzzer on the core for 10 minutes (FUZZ_TIME=seconds); uses LLVM's clang if found, or FUZZ_CC=.../bin/clang
make lint       # clang-tidy with the rules in .clang-tidy; any finding fails (TIDY=.../bin/clang-tidy)
make format     # clang-format every file to .clang-format; make format-check only reports (FORMAT=...)
```

`make test` runs 47 recorded sessions: 28 through the core alone (each also with memory reclaimed after every message,
and replayed from its log), and 19 through the chat on a scripted fake model. Then it checks every model call in them
keeps the start of the request the same, so llama.cpp's prompt cache keeps working.

Talk to a model: build the chat shell (needs CMake and a C++17 compiler; the first build compiles llama.cpp) and
point it at a folder of GGUF models. The core picks the largest one that fits this device. On an Intel Mac, Homebrew builds CMake from
source (over an hour); `python3 -m pip install cmake` gets a ready-made one in a minute.

```sh
git submodule update --init
make chat
./build-chat/helper chat --models ~/models
./build-chat/helper chat --models ~/models --log chat.log   # record it; ./build/helper replay chat.log
```

In the chat:

| Command | |
|---|---|
| `/help` | the list of commands, taken off the screen again when you send your next message |
| `/memory N` | send the model only your new message and the last N exchanges; `/memory 0` only the new message; `/memory auto` as much as fits (the default) |
| `/tools` | list the tools offered; `/tools off` and `/tools on` |
| `/compact` | `/compact` alone summarizes the conversation now, all but your last exchange; `/compact off` (the default) drops the oldest part of a conversation too long for the model; `/compact auto` has the model summarize it, starting in the background once the conversation is three quarters full, so you rarely wait |
| `/recall Q` | search the whole conversation, also what the model no longer sees, and answer Q from it; `/recall` alone says how much it can search |
| `/new` | a new conversation: deletes the old one from this computer and the model's cache, and clears the screen |
| `/forget`, `/remember` | the model forgets the conversation so far, or gets it back, as much as fits |
| `/summary` | show the summary compacting wrote, the text the model gets in place of the older messages |
| `/retry` | write the last reply again; after `/recall`, the search stays and only the reply is new |
| `/undo` | take back your last message and its reply, from the saved conversation too |
| `/quit` | quit; so do `/exit`, `quit`, `exit` and Ctrl-D. Ctrl-C stops a reply, or clears what you were typing; it never quits, and neither does an empty line |

Any line starting with `/` and a letter is a command and never reaches the model. `/memory`, `/tools` and `/compact`
are saved in `~/.config/helper/settings.json` (`$XDG_CONFIG_HOME/helper`; `%APPDATA%\helper` on Windows), or
`--settings FILE`. A settings file the chat cannot read is left alone and the defaults are used. The conversation is
kept beside it in `conversation.db`, readable only by you, until `/new` deletes it.

What you type is blue, commands and `/help` yellow, the model's thinking dark grey, and everything the chat itself
reports orange: notes, tool calls, "reading the conversation… 40%" while the model reads a long prompt, and
"compacting (5s)…". A message can be as long as you like up to 1 MB; a pasted one stays one message.

The prompt is a small line editor: Ctrl-J or Alt-Enter starts a new line (Shift-Enter too, in terminals that
send it apart from Enter, such as kitty, WezTerm or iTerm2 with its extended keys; macOS Terminal does not, and
needs "Use Option as Meta key" for Alt-Enter), Enter sends, ←/→ and Home/End
(Ctrl-A/Ctrl-E) move, Alt-←/→ by words, ↑/↓ move between the lines of a message and past it through what you sent
before, Ctrl-U/Ctrl-K/Ctrl-W delete, Ctrl-L clears the screen, Ctrl-C clears what you typed and Ctrl-D on an empty
prompt quits. A message taller than the window shows its last rows. What you type while a reply is written is not shown, and is dropped. When input is not a terminal, lines are read
as they are.

The model's sampling settings come from the app's model registry (`registry/models.json`, the makers'
recommendations for known models, so nothing is fetched while you chat), else from its GGUF file when it has them.
To set your own for a model, put a file beside it with the same name and `.json`, such as `Qwen3.5-2B-Q4_K_M.json`:

```json
{"sampling": {"temperature": 0.7, "top_p": 0.8, "top_k": 20, "min_p": 0, "presence_penalty": 1.5},
 "sampling_thinking": {"temperature": 1.0, "top_p": 0.95}}
```

`sampling_thinking` is optional: it applies in turns with reasoning (`--think`), over `sampling`.

A helper's configuration (`--config`) can set them too, under `profile.sampling`, and wins over all of these.

To add a model to the registry, add its GGUF repository to `registry/sources.json` (with what its model card says,
if it says more than `generation_config.json`) and run `python3 -I tools/build_registry.py`, online.

Drive a session by hand: type one JSON message per line and watch the effects.

```sh
./build/helper drive < tests/cases/04_tool_turn.jsonl
./build/helper drive --log session.log    # record a session
./build/helper replay session.log         # and replay it
```
