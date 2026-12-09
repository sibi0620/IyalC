# Iyal C/C++ FFI & Calling Convention

Iyal compiles directly to native object code through LLVM and shares C's memory layout and platform ABI (System V AMD64 on Linux/macOS, Microsoft x64 on Windows). You can call C/system APIs with zero marshalling glue, bind C functions under idiomatic camelCase names, or export Iyal code as C-callable libraries.

---

## 1. Importing C Functions: Three Ways

### A. Single `veliyil` Declaration

Use `veliyil` ("outside / external") for one-off C symbols. `"C"` is optional and defaults to the platform C ABI:

```iyal
veliyil "C" seyal puts(s : *ezhuthu) : en32;
veliyil "C" seyal printf(fmt : *ezhuthu, ...) : en32;   // Variadic
```

### B. Grouped `veliyil "C" { ... }` Block

Group multiple C runtime declarations without repeating `veliyil "C"` on every line:

```iyal
veliyil "C" {
    malloc(bytes : u_alavu) : *ezhuthu;
    free(ptr : *ezhuthu) : inmai;
    strLen = strlen(s : *ezhuthu) : u_alavu;   // Alias C `strlen` -> Iyal `strLen`
    absVal = abs(x : en32) : en32;             // Alias C `abs` -> Iyal `absVal`
}
```

### C. Dedicated FFI Modules (`veliyil thoguppu <name>;`)

Put external C declarations in a normal `.iyal` file starting with `veliyil thoguppu <name>;` — no `veliyil` prefix is needed on individual declarations inside the module. You can also bind any C symbol to a custom Iyal identifier with `desiredName = [seyal] cSymbol(...)`:

`my_libc.iyal`:
```iyal
veliyil thoguppu my_libc;

// Plain C declarations
malloc(bytes : u_alavu) : *ezhuthu;
free(ptr : *ezhuthu) : inmai;

// Re-aliased declarations (`seyal` keyword is optional)
cStrLen = strlen(s : *ezhuthu) : u_alavu;
cAbs = seyal abs(x : en32) : en32;
```

Then import it cleanly from any `.iyal` file using standard `serku`:

```iyal
serku my_libc { cStrLen, cAbs, malloc, free };
serku CB aaga my_libc { cAbs };

seyal thodakkam() : en64 {
    edu buf : *ezhuthu = malloc(16);
    free(buf);
    edu n := cStrLen(c_sorgal!("Vanakkam")) aaga en64;
    edu a := cAbs(-15 aaga en32) aaga en64;
    edu b := CB.cAbs(-5 aaga en32) aaga en64;
    thiruppu n + a + b; // 28
}
```

The standard library ships [`std/ffi.iyal`](../std/ffi.iyal) (`veliyil thoguppu ffi;`) with all POSIX/Win32 runtime, file, threading, timing, and socket primitives, which can be imported directly via `serku ffi { ... };`.

---

## 2. Type Marshalling & `sorgal` Conversion

Because Iyal's modern `sorgal` is a 16-byte length-tracked fat slice (`{ ptr : *ezhuthu, alavu : u_alavu }`) while C APIs expect `const char*` (`*ezhuthu`), use `c_sorgal!` and `sorgal!` at FFI boundaries:

| Iyal Type | C / C++ Equivalent | LLVM IR Type | Notes |
|---|---|---|---|
| `en64` | `int64_t` | `i64` | Signed 64-bit integer |
| `en8`, `en16`, `en32` | `int8_t`, `int16_t`, `int32_t` | `i8`, `i16`, `i32` | Exact-width signed integers |
| `u_en64` | `uint64_t` | `i64` | Unsigned 64-bit integer |
| `u_en8`, `u_en16`, `u_en32` | `uint8_t`, `uint16_t`, `uint32_t` | `i8`, `i16`, `i32` | Exact-width unsigned integers |
| `alavu` | `intptr_t` / `ptrdiff_t` | `i64` (64-bit) | Signed pointer-sized int |
| `u_alavu` | `size_t` / `uintptr_t` | `i64` (64-bit) | Unsigned pointer-sized int |
| `thasam64` | `double` | `double` | 64-bit IEEE-754 float |
| `thasam32` | `float` | `float` | 32-bit IEEE-754 float |
| `ezhuthu` | `char` / `int8_t` | `i8` | 8-bit character / byte |
| `boolium` | `bool` / `uint8_t` | `i1` | Extended to byte at C ABI calls |
| `*T` | `T*` | `ptr` | Opaque pointer (`verumai` = `NULL`) |
| `sorgal` | `struct { const char* ptr; size_t len; }` | `%iyal.sorgal` | Fat slice passed by value; convert with `c_sorgal!(s)` |
| `*ezhuthu` | `const char*` / `char*` | `ptr` | C-string pointer; wrap into Iyal with `sorgal!(p)` |
| `inmai` | `void` | `void` | Unit / void return |

### `c_sorgal!` and `sorgal!`

- `c_sorgal!(s : sorgal) -> *ezhuthu`: Extracts the underlying pointer (null-terminated for string literals and stdlib heap strings).
- `sorgal!(cstr : *ezhuthu) -> sorgal`: Measures a null-terminated C string via `strlen` semantics and returns a fat `sorgal { ptr, alavu }`. Null-checks should be done before wrapping if a C call can return `verumai`.

---

## 3. Calling Convention, Struct Layout & C Callbacks

- **Free functions & `veliyil`:** Free `seyal` declarations use unmangled external C linkage. Note that `seyal thodakkam()` is emitted as `@__iyal_thodakkam` and wrapped by a generated C entry point `@main(argc, argv) -> i32`.
- **Structs (`kattamaippu`):** Lowered in field declaration order using standard C alignment. Use `@packed` for byte-packed wire/hardware structs or `@align(N)` (power-of-two) for cache-line or SIMD alignment.
- **OOP methods (`vaguppu`):** Fields follow C struct layout (`%ClassName`); methods lower to free C-ABI functions named `ClassName__method(suya : *ClassName, ...)`.
- **Zero-overhead C callbacks:** Passing a named `seyal` or captureless lambda (`(a, b) => ...`) to a `veliyil` parameter typed `seyal(...) : Ret` passes the native C-ABI function pointer directly — compatible with `qsort`, `signal`, GLFW/SDL/Raylib callbacks, and C event loops:

```iyal
veliyil "C" seyal qsort(base : *ezhuthu, n : u_alavu, sz : u_alavu,
                        cmp : seyal(*ezhuthu, *ezhuthu) : en32) : inmai;

seyal cmpEn(pa : *ezhuthu, pb : *ezhuthu) : en32 {
    edu a := *(pa aaga *en64);
    edu b := *(pb aaga *en64);
    @(a < b) enil { thiruppu -1 aaga en32; }
    @(a > b) enil { thiruppu 1 aaga en32; }
    thiruppu 0 aaga en32;
}
```

---

## 4. Exporting Libraries & Linking

### Building a Static or Shared Library + C Header

Compile an Iyal module as a C-linkable library and emit its matching `.h` header automatically:

```bash
# Static archive + C header
iyalc math_lib.iyal --lib --emit-header math_lib.h -o libmath_lib.a

# Shared library (.so on Linux, .dylib on macOS, .dll on Windows)
iyalc math_lib.iyal --shared --emit-header math_lib.h -o math_lib.so
```

### Linking External C Libraries

On the CLI:

```bash
iyalc app.iyal -L./third_party/lib -lraylib -lm -o app
```

Or permanently in `iyal.toml`:

```toml
[link]
libs = ["raylib", "m"]
lib_dirs = ["./third_party/lib"]
```

Cross-compile object files or binaries for another architecture/OS:

```bash
iyalc app.iyal -c --target x86_64-linux-gnu -o app_linux.o
```

---

## 5. Automated C Header Bindgen (`iyalc bindgen`)

Generate a ready-to-import `veliyil thoguppu` `.iyal` FFI module (structs, typedefs, `#define`/enum constants, and `extern` functions) directly from a C header via Clang:

```bash
# Generate sqlite3.iyal from sqlite3.h (with optional camelCase aliases)
iyalc bindgen third_party/sqlite3.h -I third_party --lib sqlite3 --camel -o sqlite3.iyal

# Header-only C library (e.g. stb_image.h): emit both bindings and a C wrapper shim
iyalc bindgen stb_image.h --impl STB_IMAGE_IMPLEMENTATION --emit-shim stb_shim.c -o stb_image.iyal
iyalc app.iyal --c stb_shim.c -I . -o app
```

Common `bindgen` flags: `-o <file.iyal>`, `-I <dir>`, `-D <macro[=val]>`, `--impl <MACRO>`, `--emit-shim <file.c>`, `--lib <name>`, `--target <triple>`, `--all` (transitive headers), and `--camel`. You can also list `include_dirs` and `c_sources` under `[link]` in `iyal.toml`.
