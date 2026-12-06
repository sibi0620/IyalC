# Zed Extension for Iyal (`.iyal`)

Official Zed editor support (`v0.13.0`) for the **Iyal (இயல்)** programming language:
- Tree-sitter grammar & queries (`highlights.scm`, `outline.scm`, `folds.scm`, `indents.scm`, `brackets.scm`, `textobjects.scm`)
- `iyal-lsp` Language Server integration
- Built-in **Iyal Dark** theme (`themes/iyal-dark.json`)
- Iyal code snippets (`snippets/iyal.json`) & Zed task runners (`languages/iyal/tasks.json`)

## Installing Locally in Zed

1. Ensure `iyal-lsp` is on your `PATH` (or configure `lsp.iyal-lsp.binary.path` in Zed `settings.json`).
2. Either:
   - Run **Zed: Install Dev Extension** from the Command Palette and choose `editors/zed-iyal`, or
   - Copy the compiled extension (`extension.toml`, `extension.wasm`, `grammars/iyal.wasm`, `languages/`, `themes/`, `snippets/`) into Zed's extensions directory (`%LOCALAPPDATA%\Zed\extensions\installed\iyal` on Windows, `~/.local/share/zed/extensions/installed/iyal` on Linux, `~/Library/Application Support/Zed/extensions/installed/iyal` on macOS).
3. Select **Theme Selector: Iyal Dark** if you want the matching Iyal Dark color scheme.
