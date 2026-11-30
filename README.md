# IyalC — The Iyal Programming Language Compiler

Iyal is a statically typed, compiled programming language with a **Tanglish** vocabulary, built in C++17 and targeting **LLVM 17+** via `llvm::IRBuilder`.

## Features
- **Tanglish Keywords & Types:** `seyal`, `thodakkam`, `en`, `uen`, `thasam`, `ezhuthu`, `sorgal`, `alavu`, `ualavu`, `boolium` (`aam`/`illai`), `edu`, `maradha`, `maari`, `pattiyal`, `kattamaippu`, `vaguppu`, `pothu`, `thani`, `uruvakku`, `suya`, `enil`, `allathu enil`, `illayanil`, `@(cond) varai ... sei ... @(cond) varai`, `poruthu`, `nilai`, `matravai`, `vagai`, `thiruppu`, `veliyil`.
- **Modular Compiler Architecture:** `lexer`, `ast`, `parser`, `semantics`, `codegen`, `diagnostics`, and `driver` (`iyalc`).
- **Optimization:** LLVM `PassBuilder` pipelines (`-O0` through `-O3`) + Iyal-specific `IyalEmptySeiEliminationPass`.
- **Outputs:** Native executables, object files (`-c`), and LLVM IR (`--emit-llvm`).
- **C/C++ FFI & Standard Library:** `veliyil "C"` interop and `std/io.iyal`, `std/sorgal.iyal`, `std/pattiyal.iyal`.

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
