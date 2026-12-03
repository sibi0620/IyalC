# Iyal Programming Language Specification (v0.8)

Iyal (**இயல்** — "nature / chapter / treatise") is a statically typed, compiled systems and application language with a **Tanglish** (Tamil-transliterated + English) vocabulary, compiled to native executables via **LLVM IR** (`llvm::IRBuilder`, targeting LLVM 17+).

---

## 1. Lexical Structure & Tokens

### 1.1 Comments
- Single-line comments: `// ...` until newline.
- Multi-line block comments: `/* ... */` (non-nesting).

### 1.2 Identifiers
`IDENT := [a-zA-Z_][a-zA-Z0-9_]*` (excluding keywords).

### 1.3 Literals
- **Integer literals (`en` / `u_en`):** `[0-9]+` (decimal), `0x[0-9a-fA-F]+` (hex), `0b[01]+` (binary).
- **Floating-point literals (`thasam`):** `[0-9]+\.[0-9]+([eE][+-]?[0-9]+)?`.
- **Character literals (`ezhuthu`):** `'c'` with standard escapes (`\n`, `\t`, `\r`, `\\`, `\'`, `\0`).
- **String literals (`sorgal`):** `"..."` with standard escapes (`\n`, `\t`, `\r`, `\\`, `\"`, `\0`).
- **Boolean literals (`boolium`):** `aam` (`true`), `illai` (`false`).

### 1.4 Keywords

#### Exact Required Mappings
| Concept | Iyal Keyword | Notes |
|---|---|---|
| `fn` | `seyal` | Function declaration |
| `main` | `thodakkam` | Program entry point (`seyal thodakkam() : en`) |
| `int` | `en` | Signed 64-bit integer (`i64`) |
| `uint` | `u_en` | Unsigned 64-bit integer (`u64`) |
| `float` | `thasam` | 64-bit IEEE-754 float (`double`) |
| `char` | `ezhuthu` | 8-bit character (`i8`) |
| `string` | `sorgal` | Null-terminated UTF-8 string pointer (`i8*` / `ptr`) |
| `size` | `alavu` | Signed pointer-sized integer (`isize`) |
| `usize` | `u_alavu` | Unsigned pointer-sized integer (`usize`) |
| `bool` | `boolium` | 1-bit boolean (`i1`) |
| `true` | `aam` | Boolean true |
| `false` | `illai` | Boolean false |
| `let` | `edu` | Variable binding (immutable by default) |
| `const` | `maradha` | Compile-time / immutable constant |
| `mut` | `maari` | Mutability modifier (`edu maari x := 1;`) |
| `enum` | `pattiyal` | Enumeration type |
| `struct` | `kattamaippu` | Product / record type |
| `loop` | `sutri` | Unconditional loop |
| `for` | `ovvoru` | Counter / C-style loop |
| `foreach` | `ovvondraga` | Collection iteration loop |
| `while` | `varai` | Conditional while loop |
| `continue` | `thodaru` | Skip to next loop iteration |
| `break` | `niruthu` | Exit innermost loop |
| `match` | `poruthu` | Pattern / value switch |
| `case` | `nilai` | Match arm |
| `default` | `matravai` | Default match arm |
| `class` | `vaguppu` | Object-oriented class |
| `public` | `pothu` | Public access modifier |
| `private` | `thani` | Private access modifier |
| `constructor` | `uruvakku` | Class constructor |
| `this` | `suya` | Current object pointer inside class methods |
| `if` | `enil` | Conditional branch |
| `else if` | `allathu enil` | Chained conditional branch |
| `else` | `illayanil` | Fallback branch |
| `do` | `sei` | Required post-loop block for `varai` |
| `type` | `vagai` | Type declaration prefix (`vagai Name kattamaippu`) |

#### Open Mappings (Chosen & Documented)
| Concept | Iyal Keyword | Tamil Origin & Rationale |
|---|---|---|
| `return` | `thiruppu` | *Thiruppu* ("turn back / return") — clear action verb for returning a value from `seyal`. |
| `void` | `inmai` | *Inmai* ("non-existence / void") — explicit unit/void return type when a function returns no value. |
| `extern` | `veliyil` | *Veliyil* ("outside / external") — declares C/C++ FFI symbols defined outside Iyal. |
| `in` | `ul` | *Ul* ("inside") — used in `ovvondraga x ul items { ... }`. |
| `as` | `aaga` | *Aaga* ("as / become") — explicit type cast expression `expr aaga TargetType`. |
| `null` | `verumai` | *Verumai* ("emptiness") — null pointer literal for FFI/pointers. |
| `import` | `ser` | *Ser* ("join / include") — module/header inclusion (`ser "std/io.iyal";`). |
| `defer` | `mudivil` | *Mudivil* ("at the end") — LIFO scope/return cleanup (`mudivil free(p);`). |
| `sizeof` | `alavu_of` | Compile-time byte size of a type (`alavu_of(en32)` → `u_alavu`). |
| `interface` | `oppu` | *Oppu* ("contract/trait") — behavioral interface used as generic bounds or dynamic trait objects (`{ ptr data, ptr vtable }`). |
| `destructor` | `azhi` | *Azhi* ("destroy") — RAII scope destructor on `vaguppu` classes. |
| `test` | `sothanai` | *Sothanai* ("test") — built-in unit test block (`sothanai "name" { urudhi!(cond); }`) executed via `iyalc test` / `--test`. |

---

## 2. Syntactic Conventions & Design Choices

1. **Type Annotations (`:`):** `edu x : en = 10;` and parameters `(a : en, b : thasam) : en`.
2. **Assignment (`=`) vs. Inferred Declaration (`:=`):**
   - `edu y := 2.0;` infers `y` as `thasam`.
   - `edu maari x : en = 32;` declares mutable `x` with explicit type `en`.
   - `x = 64;` reassigns mutable variable `x`.
   - **Rationale:** Separating `:=` (infer type) from `=` (assign/init with explicit type) prevents accidental shadowing and makes type inference visually explicit.
3. **Condition Markers (`@(cond)` and `^(cond)`):**
   - `@(cond)` introduces a primary condition (for `enil` and `varai`).
   - `^(cond)` is an alternate condition marker, idiomatic for `allathu enil` (`^(cond) allathu enil { ... }`).
   - Both `@(...)` and `^(...)` are accepted interchangeably in condition positions (`enil`, `allathu enil`, `varai`) so the parser is uniform while preserving the exact target syntax.
4. **Loops (`varai` and `sei ... varai`):**
   - **While loop:** `@(cond) varai { proc }` — evaluates `cond` before each iteration and executes `{ proc }` while `cond` is `aam`.
   - **Do-while loop:** `sei { proc } @(cond) varai` — executes `{ proc }` at least once, then evaluates `cond` and repeats while `cond` is `aam`.
   - Inside either loop, `niruthu` (`break`) exits immediately and `thodaru` (`continue`) jumps to the condition check.
5. **Imports (`seku`, `$lib`, `ithai ... aga serku`):**
   - Import aliases (`ithai alias aga serku`) must be non-reserved identifiers; reserved keywords cannot be used as module aliases.
5. **Type Declarations (`vagai`):**
   - `vagai Name kattamaippu { field : Type; ... }` (struct)
   - `vagai Name pattiyal { Variant1, Variant2, ... }` (enum)
   - `vagai Name vaguppu { pothu: ... thani: ... }` (class)
   - `vagai Alias = Type;` (type alias)
   - **Rationale:** Prefixing all user-defined types with `vagai` makes top-level and local type declarations uniform and LL(2)-parseable.

---

## 3. Formal Grammar (EBNF)

```ebnf
Program        := { TopLevelDecl } ;

TopLevelDecl   := FuncDecl
                | ExternDecl
                | TypeDecl
                | ConstDecl
                | ImportDecl ;

ImportDecl     := "ser" STRING_LIT ";"
                | [ "seku" ] [ "$" ] IDENT [ "{" IDENT { "," IDENT } "}" ]
                  [ "ithai" IDENT ( "aga" | "aaga" ) ( "serku" | "seku" ) ] [ ";" ] ;

ExternDecl     := "veliyil" [ STRING_LIT ] "seyal" IDENT "(" [ ParamList ] ")" [ ":" Type ] ";" ;

FuncDecl       := "seyal" ( IDENT | "thodakkam" ) "(" [ ParamList ] ")" [ ":" Type ] Block ;
ParamList      := Param { "," Param } ;
Param          := IDENT ":" Type ;

TypeDecl       := "vagai" IDENT ( StructBody | EnumBody | ClassBody | "=" Type ";" ) ;
StructBody     := "kattamaippu" "{" { FieldDecl } "}" ;
FieldDecl      := IDENT ":" Type ";" ;
EnumBody       := "pattiyal" "{" [ IDENT { "," IDENT } [ "," ] ] "}" ;
ClassBody      := "vaguppu" "{" { AccessSection } "}" ;
AccessSection  := ( "pothu" | "thani" ) ":" { ClassMember } ;
ClassMember    := FieldDecl | ConstructorDecl | FuncDecl ;
ConstructorDecl:= "uruvakku" "(" [ ParamList ] ")" Block ;

Type           := PrimitiveType | ArrayType | PointerType | IDENT ;
PrimitiveType  := "en" | "en8" | "en16" | "en32" | "en64"
                | "u_en" | "u_en8" | "u_en16" | "u_en32" | "u_en64"
                | "thasam" | "thasam32" | "thasam64"
                | "ezhuthu" | "sorgal"
                | "alavu" | "u_alavu" | "boolium" | "inmai" ;
ArrayType      := "[" Type ";" INT_LIT "]" ;
PointerType    := "*" Type ;

Block          := "{" { Stmt } "}" ;

Stmt           := VarDecl
                | ConstDecl
                | TypeDecl
                | IfStmt
                | WhileStmt
                | DoWhileStmt
                | LoopStmt
                | ForStmt
                | ForeachStmt
                | MatchStmt
                | ReturnStmt
                | BreakStmt
                | ContinueStmt
                | AssignOrExprStmt ;

VarDecl        := "edu" [ "maari" ] IDENT ( ":" Type "=" Expr | ":=" Expr ) ";" ;
ConstDecl      := "maradha" IDENT ( ":" Type "=" Expr | ":=" Expr ) ";" ;

CondMarker     := ( "@" | "^" ) "(" Expr ")" ;

IfStmt         := CondMarker "enil" Block
                  { CondMarker "allathu" "enil" Block }
                  [ "illayanil" Block ] ;

WhileStmt      := CondMarker "varai" Block ;
DoWhileStmt    := "sei" Block CondMarker "varai" ;

LoopStmt       := "sutri" Block ;
ForStmt        := "ovvoru" "(" [ VarDecl | AssignExpr ";" ] [ Expr ] ";" [ AssignExpr ] ")" Block ;
ForeachStmt    := "ovvondraga" IDENT "ul" Expr Block ;

MatchStmt      := "poruthu" Expr "{" { "nilai" Expr Block } [ "matravai" Block ] "}" ;

ReturnStmt     := "thiruppu" [ Expr ] ";" ;
BreakStmt      := "niruthu" ";" ;
ContinueStmt   := "thodaru" ";" ;

AssignOrExprStmt := Expr [ "=" Expr ] ";" ;

Expr           := TernaryExpr ;
TernaryExpr    := CastExpr [ "?" Expr ":" TernaryExpr ] ;
CastExpr       := LogicalOr { "aaga" Type } ;
LogicalOr      := LogicalAnd { "||" LogicalAnd } ;
LogicalAnd     := Equality { "&&" Equality } ;
Equality       := Relational { ( "==" | "!=" ) Relational } ;
Relational     := Additive { ( "<" | "<=" | ">" | ">=" ) Additive } ;
Additive       := Multiplicative { ( "+" | "-" ) Multiplicative } ;
Multiplicative := Unary { ( "*" | "/" | "%" ) Unary } ;
Unary          := ( "!" | "-" | "&" | "*" ) Unary | Postfix ;
Postfix        := Primary { CallSuffix | MemberSuffix | IndexSuffix } ;
CallSuffix     := "(" [ ArgList ] ")" ;
MemberSuffix   := "." IDENT ;
IndexSuffix    := "[" Expr "]" ;
ArgList        := Expr { "," Expr } ;

Primary        := INT_LIT | FLOAT_LIT | CHAR_LIT | STRING_LIT
                | "aam" | "illai" | "verumai" | "suya"
                | IDENT
                | StructLit
                | "(" Expr ")" ;
StructLit      := IDENT "{" [ FieldInit { "," FieldInit } [ "," ] ] "}" ;
FieldInit      := IDENT ":" Expr ;
```

---

## 4. Type System & Scoping Rules

### 4.1 Primitive Types & LLVM Mapping
| Iyal Type | Size / Signedness | LLVM IR Type |
|---|---|---|
| `en`, `en64` | 64-bit signed | `i64` |
| `en8`, `en16`, `en32` | 8/16/32-bit signed | `i8`, `i16`, `i32` |
| `u_en`, `u_en64` | 64-bit unsigned | `i64` |
| `u_en8`, `u_en16`, `u_en32` | 8/16/32-bit unsigned | `i8`, `i16`, `i32` |
| `alavu` | target pointer-sized signed | `i64` (on 64-bit) |
| `u_alavu` | target pointer-sized unsigned | `i64` (on 64-bit) |
| `thasam`, `thasam64` | 64-bit IEEE-754 float | `double` |
| `thasam32` | 32-bit IEEE-754 float | `float` |
| `ezhuthu` | 8-bit char | `i8` |
| `sorgal` | Modern length-tracked string (`s.alavu`) | `%iyal.sorgal = type { ptr, i64 }` |
| `boolium` | 1-bit boolean | `i1` |
| `inmai` | unit / void | `void` |

### 4.2 Composite & OOP Types
- **Structs (`kattamaippu`):** Nominal record types lowered to `llvm::StructType`. Fields are laid out in declaration order.
- **Enums (`pattiyal`):** Nominal integer-backed enumerations (`i64`), with variants assigned `0, 1, 2, ...`. Accessed as `EnumName.Variant` or `Variant` inside `poruthu`.
- **Classes (`vaguppu`):** Nominal types lowered to `llvm::StructType` (data fields) + mangled free functions `ClassName__method(suya : *ClassName, ...)`. Access control (`pothu` / `thani`) is enforced during semantic analysis.
- **Arrays (`[T; N]`):** Fixed-size stack arrays lowered to `llvm::ArrayType`.
- **Pointers (`*T`):** Opaque pointers (`ptr` in LLVM 17+) with tracked pointee type `T` in the Iyal type checker.

### 4.3 Mutability & Constness
- `maradha` (`const`): Immutable binding; cannot be reassigned and must be initialized at declaration.
- `edu x := ...`: Immutable `let` binding; cannot be reassigned after initialization.
- `edu maari x := ...`: Mutable binding; may be reassigned via `=`, and its fields may be mutated.

### 4.4 Scoping Rules
- **Lexical block scoping:** Every `{ ... }` introduces a new scope nested inside its enclosing scope.
- **Shadowing:** Inner scopes may shadow outer `edu`/`maradha` bindings; redeclaring the same name in the *same* scope is a semantic error.
- **Top-level visibility:** Top-level `seyal`, `veliyil seyal`, `vagai`, and `maradha` declarations are visible across the entire translation unit (order-independent for functions and types).
- **Class scope:** Inside `vaguppu` methods and `uruvakku` constructors, `suya` is implicitly bound to `*ClassName` (mutable inside non-const methods and constructors), and `thani` members are accessible only within the same class.

---

## 5. v0.7–v0.8 Extensions

### 5.1 Compile-Time Constant Folding & Fixed Arrays
- Integer expressions declared with `maradha` (`+`, `-`, `*`, `/`, `%`, bitwise ops, shifts) are folded at compile time and can size fixed stack arrays directly: `[en; BUF_SIZE]`.

### 5.2 Dynamic Trait Objects (`oppu`)
- An `oppu` interface value (`vagai Writer oppu { seyal write(s : sorgal) : en; }`) acts as both a static generic constraint `<T : Writer>` and a fat-pointer dynamic trait object `{ ptr data, ptr vtable }` supporting heterogeneous arrays `[Writer; N]` and runtime vtable dispatch.

### 5.3 Slices, Ranges, Ternary `if`, Generic Enums, Propagation (`?`), & String Interpolation
- **Ternary conditional (`cond ? thenExpr : elseExpr`):** Short-circuiting right-associative conditional expression (`boolium` condition, compatible branch types including `oppu` trait unification and compile-time `maradha` folding), disambiguated cleanly from postfix `?` propagation.
- `[T]` slices carry `.alavu` (length) and bounds checks; `a..b` / `a..=b` range expressions work in `ovvondraga i ul 0..n` loops.
- `Thervu<T>` (`Ulladhu`, `Illai`) and `Mudivu<T, E>` (`Sari`, `Thavaru`) support `?` early-return error propagation.
- Double-quoted strings support inline `{expr}` interpolation (`\"x = {x}\"`).

### 5.4 Built-In Unit Tests (`sothanai`) & `urudhi!`
- Top-level `sothanai "test description" { ... }` blocks are skipped in normal binary builds and discovered/executed by `iyalc test [file|dir]` or `iyalc <file> --test`.
- The built-in `urudhi!(cond)` macro checks boolean invariants inside tests and records failures with source location.

### 5.5 Static Diagnostics & Warnings
- Semantic analysis emits non-fatal warnings (`echarikkai`) in `iyalc` and `iyal-lsp` for non-exhaustive `poruthu` matches over `pattiyal` enums, unused local variables (silenced with `_name`), and unreachable statements after `thiruppu`/`niruthu`/`thodaru`.

### 5.6 Project Manifest (`iyal.toml`) & Tooling
- `iyalc init [name]`, `iyalc build`, `iyalc run`, `iyalc test`, `iyalc clean`, and `iyalc fmt` read `[package]` (`name`, `version`, `entry`, `opt`, `target`, `libs`, `lib_dirs`), `[link]` (`libs`, `lib_dirs`), and local `[dependencies]` (`dep = { path = "..." }`) from `iyal.toml`, plus `-l`, `-L`, and `--target <triple>` flags.
- `iyal-fmt [-w|--check] <file|dir>` formats `.iyal` code consistently, and `iyal-lsp` provides diagnostics/hover/definitions/completions.

### 5.7 Intrinsics & Standard Library Modules (`std/`)
- Built-in intrinsics: `bit_ctpop!`, `bit_clz!`, `bit_ctz!`, `bit_bswap32!`, `bit_bswap64!`, `atomic_load!`, `atomic_store!`, `atomic_add!`, `atomic_cas!`.
- Standard modules: `io`, `sorgal`, `ninaivu`, `pattiyal`, `adukku`, `attavanai`, `mudivu`, `nool`, `atomics`, `neram`, `json`, `kanitham` (`Vec2`/`Vec3`/`Vec4`/`Mat4`), `path`, `fs`, `http`, `packet`, `cli`, `os`, `syscalls` (`ninaivu_map`/`ninaivu_unmap`), and `net` (`ValaiThodarbu`/`UdpThodarbu`, DNS, non-blocking, `poll_read`).
