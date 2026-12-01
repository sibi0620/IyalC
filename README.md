# IyalC — The Iyal Programming Language Compiler

Iyal is a statically typed, compiled programming language with a **Tanglish** vocabulary, built in C++17 and targeting **LLVM 17+** via `llvm::IRBuilder`.

## Features
- **Tanglish Keywords & Types:** `seyal`, `thodakkam`, `en`, `uen`, `thasam`, `ezhuthu`, `sorgal`, `alavu`, `ualavu`, `boolium` (`aam`/`illai`), `edu`, `maradha`, `maari`, `pattiyal`, `kattamaippu`, `vaguppu`, `oppu`, `pothu`, `thani`, `uruvakku`, `azhi`, `suya`, `enil`, `allathu enil`, `illayanil`, `@(cond) varai ... sei ... @(cond) varai`, `poruthu`, `nilai`, `matravai`, `vagai`, `thiruppu`, `veliyil`.
- **Modular Compiler Architecture:** `lexer`, `ast`, `parser`, `semantics`, `codegen`, `diagnostics`, `driver` (`iyalc`), and Language Server (`iyal-lsp`).
- **Execution & Optimization:** Native binaries (`clang`), LLVM ORC JIT (`--run`, `--repl`), DWARF debug info (`-g`), incremental object caching (`--cache`), and `-O0`..`-O3` pipelines + `IyalEmptySeiEliminationPass`.
- **Modern Language Features:** Generic `pattiyal` & `vaguppu`/`kattamaippu`, `?` propagation (`Thervu<T>`, `Mudivu<T, E>`), RAII `azhi()` destructors, bounds-checked `[T]` slices, closures with captures, string interpolation (`"{expr}"`) & `+` concatenation, `oppu` interfaces with generic constraints, default parameters & named arguments, and CLI `args : [sorgal]`.
- **Standard Library (`std/`):** Pure-Iyal implementations with minimal OS/ABI externs across `io` (`std/io.iyal`), `sorgal` (`std/sorgal.iyal` incl. `SorgalValar`), `ninaivu` (`std/ninaivu.iyal`), `pattiyal` (`std/pattiyal.iyal`), `adukku` (`std/adukku.iyal`), `attavanai` (`std/attavanai.iyal`), `mudivu` (`std/mudivu.iyal`), `nool` (`std/nool.iyal` threads/mutex/channels), `json` (`std/json.iyal`), `os` (`std/os.iyal`), `syscalls` (`std/syscalls.iyal`), and `net` (`std/net.iyal`).

## Building & Testing (Linux, macOS, Windows MSVC/MinGW)

```bash
cmake -B build -G Ninja -DIYAL_ENABLE_LLVM=ON
cmake --build build
ctest --test-dir build --output-on-failure
```

## Usage

```bash
./build/iyalc examples/target_program.iyal -O2 -o target_program
./target_program
```

## Documentation
- [Language Specification & EBNF](docs/LANGUAGE_SPEC.md)
- [C/C++ FFI & Calling Convention](docs/FFI_CALLING_CONVENTION.md)
