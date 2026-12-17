<p align="center">
  <img src="images/icon.png" alt="Iyal Logo" width="112" />
</p>

# Iyal Language Support & Theme

Official Visual Studio Code extension for the **Iyal (இயல்)** programming language (`v0.18.0`).

## Features

- **Syntax Highlighting** for `.iyal` source, `thoguppu` module, and `veliyil thoguppu` C-FFI files (keywords, types, SIMD vectors `v4f32`/`v4f64`/`v4i32`, `$"..."` interpolation, `@(...)` condition markers, attributes `@packed`/`@align`/`@inline`, `veliyil "C"` & `desiredName = cFunc` aliasing).
- **Module & FFI Explorer Badges:** Automatically badges `thoguppu` modules (`M`, green) and `veliyil thoguppu` C-FFI modules (`FF`, blue) in the VS Code File Explorer and Editor Tabs.
- **Language Server & Formatter:** Diagnostics, hover types/docs, dot-field & `serku` import autocomplete, signature help, outline symbols, workspace symbols, cross-module go-to-definition, find references, rename, inlay hints, quick-fix code actions, document formatting (`iyal-lsp` / `iyal-fmt`).
- **Iyal Dark** color theme tuned for Tanglish keywords, macros (`urudhi!`, `c_sorgal!`, `sorgal!`, `simd_*!`), and FFI declarations.
- **Code Snippets** for `seyal`, `thodakkam`, `vaguppu`, `kattamaippu`, `pattiyal`, `oppu`, `virivu`, `poruthu`, `ovvondraga`, and `sothanai`.
- **Modern Features (`v0.18.0`):** `"""..."""` multiline & `r"..."` raw strings, numeric `_` separators & type suffixes, pattern-binding `@(edu Pat := expr) enil`/`varai`, `edu Pat := expr illayanil { ... }`, value-returning `enil`/`poruthu`/blocks, `@label:` loops, `mudivil?` errdefer, `type_name!`/`field_count!`/`format!`, and generic type aliases.
- **Toolchain Configuration:** Settings for `iyal.compiler.path` (`iyalc`), `iyal.fmt.path` (`iyal-fmt`), and `iyal.lsp.path` (`iyal-lsp`).

## Install from VSIX

```bash
code --install-extension iyal-language-0.18.0.vsix
```
