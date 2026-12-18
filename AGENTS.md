# AGENTS.md

Quick workspace guide for Coding Agents working on `lazplot`:

- **Architecture & Spec**: Read [doc/设计文档.md](doc/设计文档.md) first before creating or editing any source file or `.lfm` layout.
- **Core Separation Rule**: Keep `src/core/`, `src/transport/`, and `src/parser/` 100% pure standard C++17 with **zero GUI / `lazcpp` dependency** so all business logic can be unit-tested headlessly.
- **UI & `.lfm` Rule**: Follow `lazcpp`'s AI guide (pure-text `.lfm` layouts under `forms/`, zero-recompile inspection with `--inspect` confirming `issues=0`, fixed-rate 60 Hz UI refresh pulling snapshots rather than per-byte `postToUI`).
- **Sibling SDK**: Consume prebuilt `lazcpp` v1.0.2 SDK (via local `../lazcpp/build/sdk` or official GitHub Release download); never modify sibling repositories (`../lazcpp` or `../liblcl-maintained`).
