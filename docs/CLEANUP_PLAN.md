# Iyal Language & Compiler Cleanup Plan

Edit the checkboxes and notes below to choose which duplicate/unwanted features to deprecate, unify, or keep.

---

## Phase 1 — Low-Risk Removals & Cleanup

### 1. Unify Import Syntax around `seku`
- [1] **Canonical form:** `serku module;`, `serku module { sym,  alias aaga sym };`, `serku "path.iyal";`, and `serku Alias aaga module { ... } `
- [1] Deprecate & remove legacy `ser "path.iyal";` (`TokenKind::KW_SER`)
- [1] Deprecate & remove `$lib` prefix (`ImportDecl::isDollarLib` — `ModuleLoader` already resolves `std/` via `seku lib`) — *2 hits (`tests/`: 1, `examples/`: 1)*
- [1] Deprecate & remove duplicate keyword `aga` (`TokenKind::KW_AGA` -> use `aaga`) — *21 hits (`src/`: 4, `tests/`: 8, `examples/`: 3, `docs/`: 5, `editors/`: 1)*
- [1] Deprecate & remove duplicate keyword `seku` (`TokenKind::KW_SERKU` -> use `serku`) — *21 hits (`src/`: 4, `tests/`: 8, `examples/`: 3, `docs/`: 5, `editors/`: 1)*
- [1] Standardize optional vs required `;` on `serku` declarations

**Notes / Modifications:**
> 

---

### 2. Remove Legacy `std/` Wrappers & Dead Definitions
- [1] **[`std/pattiyal.iyal`](../std/pattiyal.iyal):** Remove legacy `EnPattiyal` in favor of `Pattiyal<en>` — *5 hits (`std/`: 1, `examples/`: 2, `docs/`: 2)*
- [1] **[`std/sorgal.iyal`](../std/sorgal.iyal):** Deprecate/remove `sorgalAlavu` (`s.alavu`), `sorgalSer` (`a + b`), and `sorgalSamam` (`a == b`) — *87 hits (`std/`: 19, `tests/`: 57, `examples/`: 8, `docs/`: 3)*
- [1] **[`std/io.iyal`](../std/io.iyal):** Remove shadowed pure-Iyal `achidu` and `achiduVari` functions (already intercepted by `SemanticAnalyzer::checkBuiltinPrintCall`), and decide whether to keep or retire redundant typed helpers (`achiduEn`, `achiduUen`, `achiduThasam`, `achiduBool`)
- [1] **[`std/kanitham.iyal`](../std/kanitham.iyal):** Decide on 1-line bit-intrinsic wrappers (`bitCount`, `bitClz`, `bitCtz`, `bswap32`, `bswap64`) vs calling `bit_ctpop!`, `bit_clz!`, `bit_ctz!`, `bit_bswap32!`, `bit_bswap64!` directly
- [1] **[`std/ninaivu.iyal`](../std/ninaivu.iyal):** Review `BytesView` vs built-in `[ezhuthu]` slices / `sorgal` — *27 hits (`std/`: 12, `tests/`: 10, `examples/`: 3, `docs/`: 2)*

**Notes / Modifications:**
> 

---

### 3. Clean Up Dead / Half-Wired Compiler Surface
- [1] **`ExternDecl.abi` (`veliyil "..."`):** Validate ABI string in `SemanticAnalyzer` / `CodeGen::declareExtern` (emit error on unsupported ABIs instead of silently emitting default C linkage)
- [1] **`veliyil` alias syntax:** Keep only prefix alias (`desiredName = [seyal] cSym(...) [: ret];`) and remove postfix alias (`desiredName(...) [: ret] = cSym;`) in `Parser::parseExternSignature`
- [ ] **Loop keyword `sutri` (`TokenKind::KW_SUTRI`):** Remove in favor of `@(aam) varai { ... }` — *3 hits (`src/`: 1, `docs/`: 2)*
- [ ] **Loop keyword `sei` (`TokenKind::KW_SEI`, `sei { ... } @(cond) varai`):** Keep or remove — *9 hits (`src/`: 2, `tests/`: 4, `examples/`: 1, `docs/`: 2)*
- [1] **`MIRBuilder` (`src/semantics/MIR.hpp`, `src/semantics/MIRBuilder.cpp`):** Either replace with a lightweight missing-return check in `SemanticAnalyzer` (since `CodeGen` compiles from AST and ignores MIR) or connect MIR to optimization/lowering passes **This one choose which is better for compiler replace or connect**

**Notes / Modifications:**
> 

---

## Phase 2 — Medium-Impact Language Normalization

### 4. Single Condition Prefix: `@(...)` Only
- [1] Keep `@(cond)` for `enil`, `allathu enil`, `varai`, and `poruthu` match guards
- [1] Deprecate & remove `^(cond)` (`TokenKind::CARET` in `Parser::parseCondMarker` — eliminates conflict with bitwise XOR `^`)
- [1] Migrate existing `^(...)` uses — *34 hits (`src/`: 2, `std/`: 21, `tests/`: 4, `examples/`: 2, `docs/`: 4, `editors/`: 1)*

**Notes / Modifications:**
> 

---

### 5. Fix String Interpolation: `$"..."` Only vs `"..."`
Currently both `"..."` and `$"..."` interpolate `{expr}` identically in `Lexer::lexString`, forcing literal `{` inside regular `"..."` strings to be escaped (`\{`).
- [1] **Option A (Recommended):** Interpolate `{expr}` **only** inside `$"..."` and make plain `"..."` raw/uninterpolated (only standard escapes `\n`, `\t`, `\\`, `\"`, `\0`)
- [ ] **Option B:** Keep universal `{expr}` interpolation in `"..."` and remove the redundant `$"..."` prefix from `Lexer::nextToken`
- [1] Update affected strings in `std/`, `tests/`, `examples/`, `docs/`, and `editors/` grammar

**Notes / Modifications:**
> 

---

### 6. Consolidate Primitive `TypeKind` Aliases
- [1] remove `en` (`i64`), `u_en` (`i64`), `thasam` (`f64`)
- [ ] Collapse or remove `en64` (15 hits), `u_en64` (32 hits), and `thasam64` (16 hits) — map to `TypeKind::EN`, `TypeKind::UEN`, `TypeKind::THASAM` in the parser (or deprecate keywords) so `SemanticAnalyzer::isAssignable` no longer needs special-case equivalence rules

**Notes / Modifications:**
> 

---

### 7. Object Model Clarification (`kattamaippu` + `virivu` vs `vaguppu`)
- [1] Keep both as-is (`kattamaippu` = POD record + optional `virivu` extensions; `vaguppu` = full class with visibility/ctors/RAII `azhi`)
- [ ] OR restrict `kattamaippu` / `virivu` rules cleanly in `docs/LANGUAGE_SPEC.md`

**Notes / Modifications:**
> 

---

## Rollout Order
1. **Step A — Warnings:** Emit `warn(...)` in `Parser` / `SemanticAnalyzer` for approved deprecations.
2. **Step B — Codebase Migration:** Update `std/`, `tests/`, `examples/`, `docs/`, and `editors/`.
3. **Step C — Verification:** Build and pass all 17 CTest suites on Windows (`build`) and Arch Linux (WSL).
4. **Step D — Hard Removal:** Remove deprecated tokens, parser branches, and `std/` legacy definitions, then re-verify all tests.
