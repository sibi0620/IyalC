# Iyal C/C++ FFI & Calling Convention

## 1. Declaration Syntax
External C/C++ functions are declared using `veliyil`:

```iyal
veliyil "C" seyal printf(fmt : sorgal, ...) : en;
veliyil "C" seyal puts(s : sorgal) : en;
veliyil "C" seyal malloc(bytes : u_alavu) : *ezhuthu;
veliyil "C" seyal free(ptr : *ezhuthu) : inmai;
```

The ABI string `"C"` is optional and defaults to `"C"` (the platform C calling convention: System V AMD64 on Linux/macOS, Win64 x64 on Windows).

## 2. Type Marshalling Table

| Iyal Type | C / C++ Equivalent | LLVM IR Type | Notes |
|---|---|---|---|
| `en` | `int64_t` | `i64` | Signed 64-bit integer |
| `u_en` | `uint64_t` | `i64` | Unsigned 64-bit integer |
| `alavu` | `intptr_t` / `ptrdiff_t` | `i64` | Signed pointer-sized int |
| `u_alavu` | `size_t` | `i64` | Unsigned pointer-sized int |
| `thasam` | `double` | `double` | 64-bit IEEE-754 float |
| `ezhuthu` | `char` / `int8_t` | `i8` | 8-bit character |
| `sorgal` | `const char*` | `ptr` | Null-terminated UTF-8 string |
| `boolium` | `bool` | `i1` | Zero-extended to `i8` at ABI boundary |
| `*T` | `T*` | `ptr` | Opaque pointer |
| `inmai` | `void` | `void` | Unit / void return |

## 3. Calling Convention, Callbacks & Linking
- **Free functions & `veliyil "C"`:** Unmangled C linkage (`ExternalLinkage`).
- **Entry point:** `seyal thodakkam() : en` is emitted as `@__iyal_thodakkam` with a generated C ABI `@main() -> i32` wrapper.
- **OOP methods (`vaguppu`):** Lowered to `ClassName__method(suya : *ClassName, ...)` using C struct layout (`%ClassName = type { ... }`), making it straightforward to pass Iyal struct/class pointers across C FFI boundaries.
- **Variadic C functions:** Supported via `...` in `veliyil` parameter lists (e.g. `printf`).
- **C Callbacks (`seyal(...)` parameters on `veliyil`):** Function parameters in `veliyil "C"` declarations lower to raw C function pointers (`ptr`). Passing a named Iyal `seyal` function or captureless inline lambda passes the native C-ABI entry point directly (compatible with `qsort`, SDL/Raylib callbacks, etc.).
- **Linking external libraries:** Pass `-l<lib>` / `-L<dir>` (and optional `--target <triple>`) on the `iyalc` CLI or set `libs = [...]`, `lib_dirs = [...]`, and `target = "..."` in `iyal.toml`.
