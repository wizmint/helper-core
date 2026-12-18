# helper-core

A small, portable C core for running local language models as helpers, on top of
[llama.cpp](https://github.com/ggml-org/llama.cpp). It detects the hardware, decides which model to load and how,
and runs the helper loop as one pure function: messages in, effects out. Each platform's shell carries out the
effects, so the core itself does no I/O and runs unchanged on iOS, macOS, Windows, Linux and Android.

The design is in [DESIGN.md](DESIGN.md). `helper-core` is a working name.

## Status

Version 0, milestone 1: the core and the terminal shell's `drive` and `replay` modes. No model runs yet; a session
is driven by hand or from a file, which is how every behavior is tested. Running real models through llama.cpp is
milestone 2.

## Build and try

Needs a C11 compiler and make.

```sh
make            # build/libhelpercore.a and the terminal shell, build/helper
make test       # the sessions in tests/cases, and replaying each one's log
make check      # the core links against nothing that reaches the outside world
make sanitize   # the tests under AddressSanitizer and UndefinedBehaviorSanitizer
```

Drive a session by hand: type one JSON message per line and watch the effects.

```sh
./build/helper drive < tests/cases/04_tool_turn.jsonl
./build/helper drive --log session.log    # record a session
./build/helper replay session.log         # and replay it
```
