# Iyal Editor Support & Colorschemes (`.iyal`)

## VS Code / OpenVSX (`editors/vscode-iyal`)
1. Copy `editors/vscode-iyal` into your extensions folder:
   - **Windows (VS Code):** `%USERPROFILE%\.vscode\extensions\iyal-language`
   - **Windows (Antigravity):** `%USERPROFILE%\.antigravity\extensions\iyal-language`
   - **macOS/Linux:** `~/.vscode/extensions/iyal-language`
2. Restart the editor and select **Preferences: Color Theme → Iyal Dark**. All `.iyal` files (programs, `thoguppu` modules, and `veliyil thoguppu` FFI modules) are highlighted automatically.

## Zed (`editors/zed-iyal`)
Install locally via **Zed: Install Dev Extension** (selecting `editors/zed-iyal`) or copy the built extension into your Zed extensions folder:
- **Windows:** `%LOCALAPPDATA%\Zed\extensions\installed\iyal`
- **Linux:** `~/.local/share/zed/extensions/installed/iyal`
- **macOS:** `~/Library/Application Support/Zed/extensions/installed/iyal`

Features Tree-sitter highlighting/outline/folding/indents, `iyal-lsp` integration, snippets, task runners, and the **Iyal Dark** theme.

## Vim (`editors/vim-iyal`)
Add to `~/.vimrc`:
```vim
set rtp+=C:/Users/Tamilselvan/Compilers/IyalC/editors/vim-iyal
syntax on
colorscheme iyal
```

## Neovim (`editors/vim-iyal`)
Add to `init.lua` (or via `lazy.nvim` `{ dir = ".../editors/vim-iyal" }`):
```lua
vim.opt.rtp:append("C:/Users/Tamilselvan/Compilers/IyalC/editors/vim-iyal")
vim.cmd("colorscheme iyal-nvim")
```
