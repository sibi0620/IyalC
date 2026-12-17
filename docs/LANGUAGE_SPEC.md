# Iyal Programming Language Specification (v0.17.0)

Iyal (**இயல்** — *"nature / chapter / treatise"*) is a statically typed, compiled systems and application language with a **Tanglish** (Tamil-transliterated + English) vocabulary, targeting **LLVM 17+** native machine code and ORC JIT.

---

## 1. Lexical Structure & Tokens

### 1.1 Comments
- Single-line comments: `// ...` until newline.
- Multi-line block comments: `/* ... */` (non-nesting).

### 1.2 Identifiers & Naming Convention
`IDENT := [a-zA-Z_][a-zA-Z0-9_]*` (excluding keywords).  
The Iyal standard library uses **camelCase** for functions and methods (e.g., `achiduVari`, `sorgalTrim`, `alavuKandu`), **PascalCase** for types (`Pattiyal`, `Attavanai`, `ValaiThodarbu`), and **UPPER_SNAKE_CASE** for constants (`KANITHAM_PI`, `REACTOR_READ`).

### 1.3 Literals
- **Integer literals (`en64` / `u_en64` / sized integers):** `[0-9]+` (decimal), `0x[0-9a-fA-F]+` (hex), `0b[01]+` (binary).
- **Floating-point literals (`thasam64` / `thasam32`):** `[0-9]+\.[0-9]+([eE][+-]?[0-9]+)?`.
- **Character literals (`ezhuthu`):** `'c'` with escapes `\n`, `\t`, `\r`, `\\`, `\'`, `\0`.
- **String literals (`sorgal`):** `"..."` (raw UTF-8 string with escapes `\n`, `\t`, `\r`, `\\`, `\"`, `\0`) and `$"..."` (interpolated UTF-8 string supporting `{expr}` and `\{`/`\}`).
- **Boolean literals (`boolium`):** `aam` (`true`), `illai` (`false`).
- **Null pointer (`*T`):** `verumai`.

### 1.4 Complete Keyword Reference

#### Core Tanglish Keywords
| Concept | Keyword | Meaning / Usage |
|---|---|---|
| `fn` | `seyal` | Function or method declaration |
| `main` | `thodakkam` | Entry point: `seyal thodakkam() : en64` or `(args : [sorgal]) : en64` |
| `let` | `edu` | Immutable local binding (`edu x := 10;`) |
| `mut` | `maari` | Mutability modifier (`edu maari x := 10;`) |
| `const` | `maradha` | Compile-time constant & compile-time function (`maradha seyal`) |
| `return` | `thiruppu` | Return from function (`thiruppu val;`) |
| `if` | `enil` | Conditional branch (`@(cond) enil { ... }`) |
| `else if` | `allathu enil` | Chained conditional branch (`@(cond) allathu enil { ... }`) |
| `else` | `illayanil` | Fallback branch |
| `while` | `varai` | While loop (`@(cond) varai { ... }`) or `sei ... @(cond) varai` |
| `do` | `sei` | Do-while body (`sei { ... } @(cond) varai`) |
| `for` | `ovvoru` | C-style for loop (`ovvoru (edu maari i := 0; i < n; i += 1)`) |
| `foreach` | `ovvondraga` | Iteration loop (`ovvondraga x ul items { ... }`) |
| `in` | `ul` | Collection separator in `ovvondraga` |
| `break` | `niruthu` | Exit innermost loop |
| `continue` | `thodaru` | Advance to next loop iteration |
| `match` | `poruthu` | Pattern / value match with optional `@(guard)` |
| `case` | `nilai` | Match arm |
| `default` | `matravai` | Catch-all match arm |
| `type` | `vagai` | Type definition prefix (`vagai Name kattamaippu / pattiyal / vaguppu / oppu`) |
| `struct` | `kattamaippu` | Product / record type |
| `enum` | `pattiyal` | Enumeration or tagged union type |
| `class` | `vaguppu` | Class with `pothu`/`thani`, `uruvakku`, `azhi()` |
| `extension` | `virivu` | Extension method / operator block for an existing struct or class |
| `interface` | `oppu` | Behavioral trait / interface (generic bounds & dynamic vtables) |
| `public` | `pothu` | Public class visibility section |
| `private` | `thani` | Private class visibility section |
| `constructor` | `uruvakku` | Class constructor |
| `destructor` | `azhi` | RAII class destructor invoked automatically on scope exit |
| `this` | `suya` | Pointer to current instance (`*Self`) inside methods/constructors |
| `as` | `aaga` | Explicit type cast (`expr aaga TargetType`) |
| `sizeof` | `alavu_of` | Compile-time byte size (`alavu_of(T)` -> `u_alavu`) |
| `defer` | `mudivil` | LIFO scope-exit statement (`mudivil close(fd);`) |
| `extern` | `veliyil` | External C/ABI declaration (`veliyil "C" seyal ...`, `{ ... }`, or `veliyil thoguppu <name>;`) |
| `module` | `thoguppu` | Module header at top of `.iyal` module (`thoguppu <name>;` or `veliyil thoguppu <name>;`) |
| `test` | `sothanai` | Built-in unit test block (`sothanai "desc" { urudhi!(...); }`) |

#### Import & Module Keywords
- `thoguppu <name>;` — Marks a `.iyal` file as an importable library module (`thodakkam` is forbidden).
- `veliyil thoguppu <name>;` — Marks a `.iyal` file as an FFI module (bare external C declarations without repeating `veliyil`).
- `serku module;` — Import all public symbols from a `.iyal` module.
- `serku module { sym1, alias aaga sym2 };` — Selective / renamed import (`alias` binds to `sym2`).
- `serku Alias aaga module;` / `serku Alias aaga module { ... };` — Namespaced module import (`Alias.sym`).
- `serku "path/to/file.iyal";` — Direct file path import.

#### Primitive & SIMD Type Keywords
| Iyal Type | Meaning | LLVM IR Type |
|---|---|---|
| `en64` | 64-bit signed integer | `i64` |
| `en32`, `en16`, `en8` | 32/16/8-bit signed integers | `i32`, `i16`, `i8` |
| `u_en64` | 64-bit unsigned integer | `i64` |
| `u_en32`, `u_en16`, `u_en8` | 32/16/8-bit unsigned integers | `i32`, `i16`, `i8` |
| `alavu` | Pointer-sized signed integer | `i64` (64-bit targets) |
| `u_alavu` | Pointer-sized unsigned integer (`size_t`) | `i64` (64-bit targets) |
| `thasam64` | 64-bit IEEE-754 float | `double` |
| `thasam32` | 32-bit IEEE-754 float | `float` |
| `ezhuthu` | 8-bit character / byte | `i8` |
| `sorgal` | Fat UTF-8 string `{ ptr, alavu : u_alavu }` | `%iyal.sorgal` |
| `boolium` | 1-bit boolean (`aam` / `illai`) | `i1` |
| `inmai` | Void / unit | `void` |
| `v4f32`, `v4f64`, `v4i32` | 4-lane hardware SIMD vectors | `<4 x float>`, `<4 x double>`, `<4 x i32>` |

---

## 2. Bindings, Mutability & Scoping

- **Immutable binding:** `edu x := 42;` or `edu x : en64 = 42;` (cannot be reassigned).
- **Mutable binding:** `edu maari x := 0;` or `edu maari x : en64 = 0;` (reassigned via `=`, `+=`, `-=`, `*=`, `/=`, `%=`).
- **Compile-time constant:** `maradha BUF_SZ : en64 = 256;` — folded at compile time and usable in `[T; BUF_SZ]`.
- **Struct destructuring:**
  - `edu { x, y } := point;` binds immutable `x` and `y`.
  - `edu { maari x: dx, y: dy } := point;` renames fields into mutable locals `dx`, `dy`.
- **Unused warnings:** Locals prefixed with `_` (e.g., `_unused`) silence unused-variable warnings.

---

## 3. Operators & Precedence

From lowest to highest precedence:
1. Assignment: `=`, `+=`, `-=`, `*=`, `/=`, `%=`
2. Pipeline: `|>` (`x |> f |> g(y)` lowers to `g(f(x), y)`)
3. Ternary & Coalescing: `cond ? a : b`, `optOrPtr ?? fallback`
4. Logical OR / AND: `||`, `&&`
5. Bitwise OR / XOR / AND: `|`, `^`, `&`
6. Equality & Relational: `==`, `!=`, `<`, `<=`, `>`, `>=`
7. Shifts: `<<`, `>>`
8. Additive & Multiplicative: `+`, `-`, `*`, `/`, `%` (supports pointer arithmetic `ptr + int`, `ptr - int`, and `ptr - ptr -> alavu`)
9. Cast: `expr aaga Type`
10. Unary: `!`, `-`, `~`, `&` (address-of), `*` (dereference)
11. Postfix: `call(...)`, `obj.member`, `tup.0`, `arr[idx]`, `s[a..b]`, `expr?` (error/option propagation)

### Operator Overloading

Inside `vaguppu` or `virivu` blocks, structs/classes can overload binary operators using:
- `__add` (`+`), `__sub` (`-`), `__mul` (`*`), `__div` (`/`), `__mod` (`%`), `__eq` (`==`), `__ne` (`!=`), `__lt` (`<`), `__le` (`<=`), `__gt` (`>`), `__ge` (`>=`), `__get` (`obj[i]`), `__set` (`obj[i] = v`), unary `__neg` (`-x`), and unary `__not` (`!x`). Also automatically powers compound assignments (`+=`, `-=`, `*=`, `/=`, `%=`) and SIMD vector unary/compound ops.
- `sorgal == sorgal` and `sorgal != sorgal` perform full byte-content comparison (safe on slices and heap strings).

---

## 4. Print System & String Interpolation

`achidu` and `achiduVari` are zero-import compiler builtins supporting **Jai-style positional `%` formatting**, **plain argument printing**, and **`$"..."` expression interpolation**:

```iyal
seyal thodakkam() : en64 {
    edu name := "Iyal";
    edu ver : en64 = 8;
    edu pt := Point { x: 3, y: 4 };
    edu vec := v4i32!(1, 2, 3, 4);

    achiduVari("name: %, ver: %, 100%% ready", name, ver); // positional %; %% escapes %
    achiduVari($"name: {name}, next: {ver + 1}");          // $"..." inline expressions
    achiduVari("pt=%, vec=%", pt, vec);                    // formats structs & SIMD vectors!
    achiduVari(42);                                        // standalone non-string values
    achiduVari();                                          // blank newline
    achidu("inline ");
    thiruppu 0;
}
```

Compile-time checks validate that the number of unescaped `%` placeholders matches the trailing arguments and that format templates are string literals.

If `serku io { achiduVari };` or `serku IO aaga io { achiduVari };` is imported, `IO.achiduVari(...)` also resolves to the rich builtin formatter.

---

## 5. Control Flow & Pattern Matching

### Conditionals
Conditional expressions are enclosed in `@(...)`:

```iyal
@(x == 0) enil {
    achiduVari("zero");
} @(x > 0) allathu enil {
    achiduVari("positive");
} illayanil {
    achiduVari("negative");
}
```

### Loops
```iyal
// While
@(i < 10) varai { i += 1; }

// Do-while
sei { step(); } @(running) varai

// C-style for
ovvoru (edu maari i : en64 = 0; i < 10; i += 1) {
    @(i == 5) enil { niruthu; }
    @(i % 2 == 0) enil { thodaru; }
}

// Range, slice, sorgal, or collection foreach (0..n exclusive, 0..=n inclusive)
ovvondraga i ul 0..10 { achidu("% ", i); }
ovvondraga j ul 0..=5 { achidu("% ", j); }
ovvondraga (idx, item) ul mySlice { ... }     // Indexed loop (0-based idx + item)
ovvondraga (_, item) ul mySlice { ... }       // Wildcard '_' discards unused bindings
ovvondraga (k, v) ul myPairs { ... }          // Tuple-destructured loop
ovvondraga item ul myCollection { ... }       // Any vaguppu/kattamaippu with alavuKandu() & edukkavum(idx)

// Unconditional infinite loop
@(aam) varai { @(done) enil { niruthu; } }
```

### Pattern Matching (`poruthu`) with Guards

`poruthu` matches integers, characters, `sorgal` strings, enums, and generic tagged unions (`Thervu<T>`, `Mudivu<T, E>`) with optional `@(guard)` conditions. Variant arms support explicit types, untyped generic prefixes (`Mudivu.Ok`), unqualified shorthand (`Ok(val)`, `Illai`, `Red`), comma-separated multi-patterns (`nilai 1, 2, 3`), and ranges (`nilai 200..=299`):

```iyal
poruthu res {
    nilai Ok(val) @(val > 100)     { achiduVari("large: %", val); }
    nilai Mudivu.Ok(val)           { achiduVari("ok: %", val); }
    nilai Err(code)                { achiduVari("err: %", code); }
}
```

Unexhaustive matches over plain `pattiyal` enums emit a compiler warning (`echarikkai`).

---

## 6. Functions, Closures, Generics, OOP & Traits

### Functions, Short Functions (`=>`), Default Args & Named Arguments
```iyal
seyal sq(x : en64) : en64 => x * x;   // Expression-bodied short function
seyal connect(host : sorgal, port : u_en16 = 80, tls : boolium = illai) : boolium { ... }

edu ok := connect("example.com", tls: aam);
edu res := 5 |> sq;                  // Pipeline operator: sq(5) -> 25
```

### Tuples `(A, B, ...)`
First-class fixed-size heterogeneous product types with `.0`, `.1`, ... indexing and positional destructuring:

```iyal
seyal swap<A, B>(p : (A, B)) : (B, A) => (p.1, p.0);

edu pair : (en32, sorgal) = (7, "Iyal");
edu (num, maari label) := pair;      // Positional destructuring with optional `maari`
label = "IyalC";
edu first := pair.0;
```

### Lambdas / Closures & Type Inference
- Anonymous closures support explicit `seyal(a : en64, b : en64) : en64 => a + b` or concise arrow syntax (`x => x * 2`, `(a, b) => a + b`) with bidirectional parameter/return type inference from call arguments, typed `edu` bindings, struct fields, assignments, and `thiruppu` statements.
- Captureless lambdas decay directly to C-ABI function pointers for `veliyil "C"` callbacks.

### Structs (`kattamaippu`) & Default Field Values
Fields in `kattamaippu` may specify optional default expressions (`port : en64 = 8080;`) used automatically when omitted in struct literals (`Config {}`).

### Classes (`vaguppu`), RAII Destructors (`azhi`) & Extensions (`virivu`)

```iyal
@align(16)
vagai Buffer vaguppu {
    thani:
        ptr : *ezhuthu;
        cap : u_alavu;
    pothu:
        uruvakku(bytes : u_alavu) {
            suya.cap = bytes;
            suya.ptr = malloc(bytes);
        }
        azhi() {
            @(suya.ptr != verumai) enil {
                free(suya.ptr);
                suya.ptr = verumai;
            }
        }
}

// Add methods or operator overloads anywhere with `virivu`
virivu Buffer {
    seyal sizeBytes() : u_alavu { thiruppu suya.cap; }
}
```

When a `vaguppu` with `azhi()` goes out of scope (or hits early `thiruppu`), the compiler runs `azhi()` in reverse declaration order (unless ownership is returned via `thiruppu localObj;`, in which case move elision skips destroying the returned value).

### Interfaces (`oppu`) & Dynamic Trait Objects
```iyal
vagai Writer oppu {
    seyal write(s : sorgal) : en64;
}

seyal writeAll(w : Writer, msg : sorgal) : en64 {   // Dynamic { data_ptr, vtable_ptr }
    thiruppu w.write(msg);
}

seyal writeGeneric<T : Writer>(w : *T, msg : sorgal) : en64 {   // Monomorphized static dispatch
    thiruppu w.write(msg);
}
```

### Generics & Tagged Unions
- Generic functions (`seyal id<T>(x : T) : T`), classes (`Pattiyal<T>`, `Attavanai<K, V>`), structs, and tagged unions (`Thervu<T> { Ulladhu(T), Illai }`, `Mudivu<T, E> { Ok(T), Err(E) }`) are monomorphized at compile time.
- Error/Option propagation (`?`): inside a function returning `Mudivu<T, E>` or `Thervu<T>`, `expr?` unwraps `Ok`/`Ulladhu` or returns `Err`/`Illai` immediately.
- Coalescing (`??`): `expr ?? defaultVal` works on `Mudivu`, `Thervu`, and nullable pointers (`*T`).

---

## 7. Systems Features: Comptime, Attributes, SIMD, Intrinsics & `asm!`

### Compile-Time Execution (`maradha seyal`)
Functions marked `maradha seyal` execute inside the compiler interpreter when called in constant contexts (such as `maradha` globals or fixed array lengths):

```iyal
maradha seyal ctFib(n : en64) : en64 {
    edu maari a : en64 = 0; edu maari b : en64 = 1; edu maari i : en64 = 0;
    @(i < n) varai { edu t := a + b; a = b; b = t; i += 1; }
    thiruppu a;
}

maradha N : en64 = ctFib(6); // 8, computed at compile time
edu buf : [en64; ctFib(5)] = [1, 2, 3, 4, 5];
```

### Attributes (`@...`)
- `@packed` on `kattamaippu` / `vaguppu` — removes struct padding.
- `@align(N)` on `kattamaippu` / `vaguppu` — enforces power-of-two byte alignment `N`.
- `@inline` / `@noinline` on `seyal` — attaches LLVM `AlwaysInline` / `NoInline` hints.
- `@export_c` on `seyal` — exports unmangled C ABI symbol.
- `@naked` on `seyal` — emits prologue/epilogue-free naked function for raw `asm!`/`asm_intel!` routines.
- `@target("os[,os...]")` & `@target_arch("arch[,arch...]")` on top-level declarations & imports — conditional compilation filtering (e.g. `@target("linux")`, `@target_arch("x86_64")`).

### Hardware SIMD Vectors (`v4f32`, `v4f64`, `v4i32`)
- Construct with splat or 4-lane initializer: `v4f32!(2.0)` or `v4f32!(1.0, 2.0, 3.0, 4.0)`.
- Component arithmetic: `+`, `-`, `*`, `/`.
- Lane access: `.x`, `.y`, `.z`, `.w` and indexing `vec[0]..vec[3]`.
- Macros: `simd_dot4!(a, b)` (dot product), `simd_hadd!(v)` (horizontal sum).

### Built-In Intrinsics & Inline Assembly
- **Strings:** `c_sorgal!(s)` -> `*ezhuthu`, `sorgal!(cptr)` -> `sorgal`.
- **Testing:** `urudhi!(cond)`.
- **Bit manipulation:** `bit_ctpop!(x)`, `bit_clz!(x)`, `bit_ctz!(x)`, `bit_bswap32!(x)`, `bit_bswap64!(x)`.
- **Hardware atomics:** `atomic_load!(ptr)`, `atomic_store!(ptr, val)`, `atomic_add!(ptr, delta)`, `atomic_cas!(ptr, expected, desired)`.
- **Low-level memory, pointer & target intrinsics:**
  - `volatile_load!(ptr)` -> `T`, `volatile_store!(ptr, val)` -> `inmai`
  - `memory_fence!()` (sequentially consistent fence), `cpu_pause!()` (`pause` on x86, `yield` on aarch64)
  - `ptr_add!(ptr, offset)` -> `*T`, `ptr_diff!(a, b)` -> `alavu`
  - `target_os!()` -> `sorgal` (`"linux"`, `"windows"`, `"macos"`, `"freebsd"`, ...), `target_arch!()` -> `sorgal` (`"x86_64"`, `"aarch64"`, ...)
- **Syscall & inline / module assembly:**
  - `syscall!(nr [, arg0..arg5])` -> `en64` (direct kernel syscall on Linux `x86_64` / `aarch64`)
  - `asm!("nop")` or `asm!("template", "constraints" [, operands...])` -> `en64` (emits AT&T `llvm::InlineAsm`)
  - `asm_intel!("template" [, "constraints" [, operands...]])` -> `en64` (emits Intel-dialect `llvm::InlineAsm`)
  - `asm_global!("...")` / `asm_global_intel!("...")` at file or module scope (emits module-level assembly via LLVM `ModuleInlineAsm`).
- **Formatting & compile-time reflection (`v0.18.0`):**
  - `format!(fmt, args...)` -> heap-allocated `sorgal` with Jai-style `%` formatting
  - `type_name!(TypeOrExpr)` -> compile-time `sorgal` type name
  - `field_count!(TypeOrExpr)` -> compile-time `u_alavu` struct/class field count

### Modern Ergonomics & Control Flow (`v0.18.0`)
- **Literals:** Numeric `_` separators (`1_000_000`, `0xFF_00`), explicit numeric type suffixes (`42u8`, `100i32`, `3.5f32`, `7en16`, `9u_alavu`), array repeat literals (`[0u8; 32]`), multiline strings (`"""..."""`, `$"""..."""`), and raw strings (`r"..."`, `r"""..."""`).
- **Pattern Binding & Let-Else:** `@(edu Pat := expr) enil`, `@(edu Pat := expr) varai`, and `edu Pat := expr illayanil { ...; }` (refutable destructuring with diverging fallback).
- **Expression-Oriented Control Flow:** Blocks `{ ...; tail }`, `enil` chains, and `poruthu` (`nilai Pat => expr`) evaluate to values.
- **Deep Patterns & Generic Aliases:** Nested tuple `(a, b)`, struct `Point { x: 0, y }`, and wildcard `_` patterns in `poruthu` and `edu` bindings; generic type aliases `vagai Alias<T> = Target<T>;`.
- **Labeled Loops & Errdefer:** `@outer: ovvoru / ovvondraga / varai / sei` paired with `niruthu @outer;` / `thodaru @outer;`, plus `mudivil?` (`errdefer`) executing only on error returns (`Mudivu.Err` / `Thervu.Illai`) or `?` propagation.

---

## 8. Formal Grammar (EBNF Summary)

```ebnf
Program        := [ ModuleDecl ] { TopLevelDecl } ;
ModuleDecl     := [ "veliyil" [ STRING_LIT ] ] "thoguppu" IDENT ";" ;
TopLevelDecl   := { Attribute } ( FuncDecl | ExternDecl | TypeDecl | ExtensionDecl | ConstDecl | ImportDecl | TestDecl ) ;
Attribute      := "@" ( "packed" | "inline" | "noinline" | "export_c" | "naked"
                      | "align" "(" INT_LIT ")"
                      | "target" "(" STRING_LIT ")"
                      | "target_arch" "(" STRING_LIT ")" ) ;

ImportDecl     := "serku" [ IDENT "aaga" ] ( STRING_LIT | ModPath )
                  [ "{" ImportItem { "," ImportItem } "}" ] ";" ;
ImportItem     := IDENT [ "aaga" IDENT ] ;

ExternDecl     := "veliyil" [ STRING_LIT ] ( ExternSig | "{" { ExternAliasOrSig } "}" ) ;
ExternAliasOrSig := [ IDENT "=" ] [ "seyal" ] IDENT "(" [ ExternParams ] ")" [ ":" Type ] ";" ;

FuncDecl       := [ "maradha" ] "seyal" ( IDENT | "thodakkam" ) [ GenParams ] "(" [ ParamList ] ")" [ ":" Type ] ( Block | "=>" Expr ";" ) ;
ExtensionDecl  := "virivu" IDENT "{" { FuncDecl } "}" ;
TestDecl       := "sothanai" STRING_LIT Block ;

Type           := PrimitiveType | VectorType | TupleType | SliceType | ArrayType | PointerType | FuncType | NamedType ;
VectorType     := "v4f32" | "v4f64" | "v4i32" ;
TupleType      := "(" Type "," Type { "," Type } ")" ;
SliceType      := "[" Type "]" ;
ArrayType      := "[" Type ";" ConstExpr "]" ;
PointerType    := "*" Type ;
```
