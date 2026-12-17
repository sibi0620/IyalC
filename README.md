<p align="center">
  <img src="assets/iyal.svg" alt="Iyal Logo" width="128" />
</p>

# IyalC — The Iyal Programming Language Compiler (v0.18.0)

Iyal (**இயல்**) is a statically typed, compiled systems and application language with a **Tanglish** (Tamil-transliterated + English) vocabulary, built in C++17 and targeting **LLVM 17+** (`llvm::IRBuilder` + ORC JIT).

```iyal
serku attavanai { Attavanai, hashEn, eqEn };

seyal thodakkam() : en64 {
    edu scores := Attavanai<en64, en64>(8, hashEn, eqEn);
    scores.podu(42, 100);

    edu lang := "Iyal";
    achiduVari($"Vanakkam {lang}!");
    achiduVari("score=%", scores.edukkavum(42, 0));
    thiruppu 0;
}
```

---

## Key Capabilities

- **Modern Print & String Formatting:** Zero-import `achidu`, `achiduVari`, and heap-allocating `format!` with Jai-style `%` placeholders and `$"..."` / `$"""..."""` interpolation, plus multiline `"""..."""` and raw `r"..."`/`r"""..."""` strings, numeric `_` separators & type suffixes (`u64`, `i32`, `f32`, `en8`, `u_alavu`), and array repeat literals (`[0u8; 32]`).
- **Expression-Oriented Control Flow & Pattern Matching:** Value-returning `{ ... }`, `enil`, and `poruthu` blocks (`nilai Pat => expr`), pattern-binding `@(edu Pat := expr) enil`/`varai`, `edu Pat := expr illayanil { ... }` (`let-else`), deep tuple/struct/`_` destructuring, `@label:` labeled loops (`niruthu @lbl;` / `thodaru @lbl;`), RAII `azhi()` destructors, and both `mudivil` (`defer`) & `mudivil?` (`errdefer`).
- **Systems & Memory Control:** Exact-width signed/unsigned primitives (`en8..64`, `u_en8..64`, `alavu`, `u_alavu`), `thasam32`/`thasam64`, pointers, bounds-checked `[T]` slices, `@packed`, `@align(N)`, `@naked`, `@target(...)`, `@target_arch(...)`, `asm!`/`asm_intel!`/`asm_global!`, `syscall!`, `type_name!`/`field_count!`, atomics, and hardware SIMD (`v4f32`, `v4f64`, `v4i32`, `simd_dot4!`, `simd_hadd!`).
- **Ergonomic Types & Generics:** Generic type aliases (`vagai Alias<T> = Target<T>;`), `kattamaippu` structs (with default field values) + `virivu` extensions + operator overloading (`__add`, `__sub`, `__mul`, `__div`, `__eq`, `__ne`), `vaguppu` OOP with `pothu`/`thani`, `oppu` interfaces & dynamic trait vtables, first-class tuples `(A, B)` with `_` wildcard destructuring, indexed/tuple `ovvondraga` loops (over slices, `sorgal`, ranges, classes, and `virivu` structs), `|>` pipelines, `=>` short functions, type-inferred arrow lambdas `(x, y) => ...`, generic classes & tagged unions (`Thervu<T>`, `Mudivu<T, E>`), `?` propagation, `??` coalescing, `poruthu` pattern guards, and `maradha seyal` compile-time execution.
- **First-Class C/C++ Interop (`veliyil`):** Declare external C functions via `veliyil "C" seyal`, grouped `veliyil "C" { ... }` blocks, or FFI modules (`veliyil thoguppu <name>;`) with `desiredName = cFunc(...)` aliasing; generate `.iyal` bindings & C shims from C headers with `iyalc bindgen`; export static/shared libraries with `--emit-header`.
- **Full Developer Toolchain:** `iyalc` driver (`init`, `build`, `run`, `test`, `check`, `clean`, `fmt`, `bindgen`, `--c`, `--icon`, `--run` ORC JIT, `--repl`, `--incremental`, `--cache`, `--sanitize`, `-g`, `-O0..-O3`, `--target`, `--freestanding`), `iyal-fmt`, `iyal-lsp`, and [VS Code / Zed / Vim / Neovim plugins](editors/).
- **26-File Standard Library (`std/`):** Pure-Iyal camelCase modules across `io`, `sorgal`, `ninaivu`, `pattiyal`, `adukku`, `attavanai`, `kootam`, `ringbuf`, `mudivu`, `nool`, `atomics`, `neram`, `json`, `kanitham`, `path`, `fs`, `http`, `packet`, `cli`, `os`, `syscalls`, `reactor`, `net`, `kuriyeedu`, `log`, and [`ffi.iyal`](std/ffi.iyal).

---

## Quick Build & Test (Linux, macOS, Windows MSVC/MinGW)

```bash
cmake -B build -G Ninja -DIYAL_ENABLE_LLVM=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
cmake --install build --prefix ./dist
```

---

## CLI Quick Usage

```bash
# Compile natively & run, or execute directly via JIT / REPL
./build/iyalc examples/01_core_language_tour.iyal -O2 -o tour
./build/iyalc --run examples/02_types_oop_and_ergonomics.iyal
./build/iyalc --repl

# Project workflow (iyal.toml)
./build/iyalc init myapp
cd myapp
iyalc run
iyalc test
iyalc build

# Formatting
iyal-fmt -w src/
```

---

## Documentation

Start at the **[Documentation Index](docs/README.md)** or jump directly to a guide:

- **[Getting Started & Toolchain Guide](docs/GETTING_STARTED.md)** — installation, `iyalc` flags, `iyal.toml`, `sothanai` tests, `iyal-fmt`, `iyal-lsp`, and editor setup
- **[Language Specification & EBNF](docs/LANGUAGE_SPEC.md)** — syntax, keywords, type system, print/interpolation, generics, traits, SIMD, comptime, intrinsics, and `asm!`
- **[Standard Library Reference](docs/STDLIB_REFERENCE.md)** — full API manual for all modules in `std/`
- **[C/C++ FFI & Calling Convention](docs/FFI_CALLING_CONVENTION.md)** — `veliyil`, `veliyil thoguppu` FFI modules, aliasing, `c_sorgal!`/`sorgal!`, callbacks, and `--lib`/`--shared`/`--emit-header`
