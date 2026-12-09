# Iyal Documentation

Welcome to the official documentation for **Iyal (இயல்)** and the **IyalC** compiler toolchain (`v0.16.0`).

Iyal is a statically typed, LLVM-compiled systems and application programming language using a **Tanglish** (Tamil-transliterated + English) keyword vocabulary with zero-cost abstractions, RAII destructors, built-in C/C++ FFI modules (`veliyil thoguppu`), hardware SIMD/atomics, and a batteries-included standard library.

---

## Documentation Map

| Guide | What It Covers |
|---|---|
| **[Getting Started & Toolchain](GETTING_STARTED.md)** | Building IyalC from source, Hello World, `iyalc` CLI flags, `iyal.toml` projects, JIT `--run`/`--repl`, `sothanai` tests, `iyal-fmt`, `iyal-lsp`, and editor plugins |
| **[Language Specification](LANGUAGE_SPEC.md)** | Complete reference: lexical rules, keywords, types, tuples, `|>` pipelines, `=>` short functions, print & string interpolation, control flow, structs/classes/extensions (`virivu`), traits (`oppu`), generics, pattern guards, RAII (`azhi`/`mudivil`), SIMD, comptime (`maradha seyal`), attributes, intrinsics, `asm!`, and formal EBNF |
| **[Standard Library Reference](STDLIB_REFERENCE.md)** | Complete API reference for all `.iyal` standard library modules including `std/ffi.iyal` (I/O, strings, arenas/pools, collections, math, atomics, time, FS/paths, OS/syscalls, TCP/UDP, epoll/poll Reactor, HTTP, JSON, concurrency) |
| **[C/C++ FFI & ABI Guide](FFI_CALLING_CONVENTION.md)** | Single & block `veliyil "C"` externs, `desiredName = cFunc` aliasing, `veliyil thoguppu` FFI modules, `iyalc bindgen` header generator, type marshalling, `c_sorgal!`/`sorgal!`, C callbacks, and exporting C libraries (`--lib`/`--shared`/`--emit-header`) |

---

## Learning Path & Examples

Explore the progressive example programs included in the repository:

1. [`examples/01_core_language_tour.iyal`](../examples/01_core_language_tour.iyal) — Variables (`edu`, `edu maari`, `maradha`), `achidu` / `achiduVari`, `$"..."` interpolation, conditionals, loops, arrays, and functions.
2. [`examples/02_types_oop_and_ergonomics.iyal`](../examples/02_types_oop_and_ergonomics.iyal) — Structs (`kattamaippu`), classes (`vaguppu`), extensions (`virivu`), interfaces (`oppu`), generics, `Thervu<T>` / `Mudivu<T, E>`, `?` / `??`, lambdas, and `sothanai` unit tests.
3. [`examples/03_systems_simd_game_net.iyal`](../examples/03_systems_simd_game_net.iyal) — Arenas/pools, SIMD vectors (`v4f32`), atomics, `veliyil "C"` / FFI interop, TCP sockets, `Reactor`, and channels (`Vaaykal<T>`).
4. [`examples/target_program.iyal`](../examples/target_program.iyal) — End-to-end smoke test linking standard library modules.
