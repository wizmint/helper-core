# helper-core

A small, portable C core for running local language models as helpers, on top of
[llama.cpp](https://github.com/ggml-org/llama.cpp). It detects the hardware, decides which model to load and how,
and runs the helper loop as one pure function: messages in, effects out. Each platform's shell carries out the
effects, so the core itself does no I/O and runs unchanged on iOS, macOS, Windows, Linux and Android.

The design is in [DESIGN.md](DESIGN.md). `helper-core` is a working name.

## Status

Version 0, milestone 2: the core, and the terminal shell's `chat` mode, which talks to a real model through
llama.cpp with a clock and a calculator as tools. Its `drive` and `replay` modes run the core with no model, from a
file or by hand, which is how every behavior is tested.

## Build and try

Needs a C11 compiler and make.

```sh
make            # build/libhelpercore.a and the terminal shell, build/helper
make test       # the sessions in tests/cases, and replaying each one's log
make check      # the core links against nothing that reaches the outside world
make sanitize   # the tests under AddressSanitizer and UndefinedBehaviorSanitizer
```

Talk to a model: build the chat shell (needs CMake and a C++17 compiler; the first build compiles llama.cpp) and
point it at a folder of GGUF models. The core picks the largest one that fits this device. On an Intel Mac, Homebrew builds CMake from
source (over an hour); `python3 -m pip install cmake` gets a ready-made one in a minute.

```sh
git submodule update --init
make chat
./build-chat/helper chat --models ~/models
./build-chat/helper chat --models ~/models --log chat.log   # record it; ./build/helper replay chat.log
```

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
