# Iyal C/C++ FFI & Calling Convention

## 1. Declaration Syntax
External C/C++ functions are declared using `veliyil`:

```iyal
veliyil "C" seyal printf(fmt : sorgal, ...) : en;
veliyil "C" seyal puts(s : sorgal) : en;
veliyil "C" seyal malloc(bytes : ualavu) : *ezhuthu;
veliyil "C" seyal free(ptr : *ezhuthu) : onrumillai;
```

The ABI string `"C"` is optional and defaults to `"C"` (the platform C calling convention: System V AMD64 on Linux/macOS, Win64 x64 on Windows).

## 2. Type Marshalling Table

| Iyal Type | C / C++ Equivalent | LLVM IR Type | Notes |
|---|---|---|---|
| `en` | `int64_t` | `i64` | Signed 64-bit integer |
| `uen` | `uint64_t` | `i64` | Unsigned 64-bit integer |
| `alavu` | `intptr_t` / `ptrdiff_t` | `i64` | Signed pointer-sized int |
| `ualavu` | `size_t` | `i64` | Unsigned pointer-sized int |
| `thasam` | `double` | `double` | 64-bit IEEE-754 float |
| `ezhuthu` | `char` / `int8_t` | `i8` | 8-bit character |
| `sorgal` | `const char*` | `ptr` | Null-terminated UTF-8 string |
| `boolium` | `bool` | `i1` | Zero-extended to `i8` at ABI boundary |
| `*T` | `T*` | `ptr` | Opaque pointer |
| `onrumillai` | `void` | `void` | Unit / void return |

## 3. Calling Convention & Name Mangling
- **Free functions & `veliyil "C"`:** Unmangled C linkage (`ExternalLinkage`).
- **Entry point:** `seyal thodakkam() : en` is emitted as `@__iyal_thodakkam` with a generated C ABI `@main() -> i32` wrapper.
- **OOP methods (`vaguppu`):** Lowered to `ClassName__method(suya : *ClassName, ...)` using C struct layout (`%ClassName = type { ... }`), making it straightforward to pass Iyal struct/class pointers across C FFI boundaries.
- **Variadic C functions:** Supported via `...` in `veliyil` parameter lists (e.g. `printf`).
