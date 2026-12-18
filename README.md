# agent-core

A small, portable C core for running local language models as agents, on top of
[llama.cpp](https://github.com/ggml-org/llama.cpp). It detects the hardware, decides which model to load and how,
and runs the agent loop as one pure function: messages in, effects out. Each platform's shell carries out the
effects, so the core itself does no I/O and runs unchanged on iOS, macOS, Windows, Linux and Android.

Status: design only. See [DESIGN.md](DESIGN.md).

`agent-core` is a working name.
