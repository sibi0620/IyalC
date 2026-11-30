# Iyal Editor Support & Colorschemes

## VS Code (`editors/vscode-iyal`)
1. Copy `editors/vscode-iyal` into your VS Code extensions folder:
   - **Windows:** `%USERPROFILE%\.vscode\extensions\iyal-language`
   - **macOS/Linux:** `~/.vscode/extensions/iyal-language`
2. Restart VS Code and select **Preferences: Color Theme → Iyal Dark**.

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
