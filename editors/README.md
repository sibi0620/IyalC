# Iyal Editor Support & Colorschemes (`.iyal`)

## VS Code / OpenVSX (`editors/vscode-iyal`)
1. Copy `editors/vscode-iyal` into your extensions folder:
   - **Windows (VS Code):** `%USERPROFILE%\.vscode\extensions\iyal-language`
   - **Windows (Antigravity):** `%USERPROFILE%\.antigravity\extensions\iyal-language`
   - **macOS/Linux:** `~/.vscode/extensions/iyal-language`
2. Restart the editor and select **Preferences: Color Theme → Iyal Dark**. All `.iyal` files (programs, `thoguppu` modules, and `veliyil thoguppu` FFI modules) are highlighted automatically.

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
