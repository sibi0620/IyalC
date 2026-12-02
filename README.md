# IyalC — The Iyal Programming Language Compiler (v0.8.0)

Iyal is a statically typed, compiled programming language with a **Tanglish** vocabulary, built in C++17 and targeting **LLVM 17+** via `llvm::IRBuilder`.

## Features
- **Tanglish Keywords & Types:** `seyal`, `thodakkam`, `en`, `uen`, `thasam`, `ezhuthu`, `sorgal`, `alavu`, `ualavu`, `boolium` (`aam`/`illai`), `edu`, `maradha`, `maari`, `pattiyal`, `kattamaippu`, `vaguppu`, `oppu`, `pothu`, `thani`, `uruvakku`, `azhi`, `suya`, `enil`, `allathu enil`, `illayanil`, `@(cond) varai ... sei ... @(cond) varai`, `poruthu`, `nilai`, `matravai`, `vagai`, `thiruppu`, `veliyil`, `sothanai`.
- **Modular Compiler Toolchain:** `lexer`, `ast`, `parser`, `semantics`, `codegen`, `diagnostics`, project compiler driver (`iyalc`), Language Server (`iyal-lsp`), and source formatter (`iyal-fmt`).
- **Execution, Diagnostics & Optimization:** Native binaries (`clang`), LLVM ORC JIT (`--run`, `--repl`, `iyalc test`), DWARF debug info (`-g`), incremental object caching (`--cache`), semantic warnings (non-exhaustive `poruthu`, unused variables, unreachable statements), compile-time `maradha` constant folding, and `-O0`..`-O3` pipelines + `IyalEmptySeiEliminationPass`.
- **Modern Language Features:** Generic `pattiyal` & `vaguppu`/`kattamaippu`, `?` propagation (`Thervu<T>`, `Mudivu<T, E>`), RAII `azhi()` destructors, bounds-checked `[T]` slices & `a..b` ranges, closures with captures, string interpolation (`"{expr}"`) & `+` concatenation, `oppu` interfaces (generic constraints and dynamic trait-object vtable dispatch), default parameters & named arguments, native `sothanai` / `urudhi!` unit tests, and CLI `args : [sorgal]`.
- **Standard Library (`std/`):** Pure-Iyal modules with minimal C runtime bridges across `io`, `sorgal` (`SorgalValar`), `ninaivu`, `pattiyal`, `adukku`, `attavanai`, `mudivu`, `nool`, `json`, `kanitham`, `path`, `fs`, `http`, `os`, `syscalls`, and `net`.

## Building, Installing & Testing (Linux, macOS, Windows MSVC/MinGW)

```bash
cmake -B build -G Ninja -DIYAL_ENABLE_LLVM=ON
cmake --build build
ctest --test-dir build --output-on-failure
cmake --install build --prefix ./dist
```

## Usage & Project Workflow

```bash
# Single file compilation / JIT execution
./build/iyalc examples/target_program.iyal -O2 -o target_program
./build/iyalc main.iyal --run
./build/iyalc --repl

# Project management via iyal.toml
./build/iyalc init myapp
cd myapp
iyalc run
iyalc test
iyalc build

# Source formatting
iyal-fmt -w src/main.iyal
```

## Documentation
- [Language Specification & EBNF](docs/LANGUAGE_SPEC.md)
- [C/C++ FFI & Calling Convention](docs/FFI_CALLING_CONVENTION.md)
