" Iyal Dark colorscheme for Vim & Neovim
set background=dark
hi clear
if exists("syntax_on")
  syntax reset
endif
let g:colors_name = "iyal"

hi Normal        guifg=#E2E8F0 guibg=#12151C ctermfg=254 ctermbg=233
hi LineNr        guifg=#4B5563 guibg=#12151C ctermfg=240 ctermbg=233
hi CursorLine    guibg=#1A1F2B ctermbg=234 cterm=NONE
hi CursorLineNr  guifg=#F59E0B gui=bold ctermfg=214 cterm=bold
hi Visual        guibg=#26334D ctermbg=237
hi Search        guifg=#12151C guibg=#F59E0B ctermfg=233 ctermbg=214

hi Comment       guifg=#64748B gui=italic ctermfg=244 cterm=italic
hi String        guifg=#A3E635 ctermfg=149
hi Character     guifg=#A3E635 ctermfg=149
hi SpecialChar   guifg=#FBBF24 ctermfg=220
hi Number        guifg=#FBBF24 ctermfg=220
hi Float         guifg=#FBBF24 ctermfg=220
hi Boolean       guifg=#FBBF24 gui=bold ctermfg=220 cterm=bold

hi Conditional   guifg=#F472B6 gui=bold ctermfg=211 cterm=bold
hi Keyword       guifg=#C084FC ctermfg=177
hi Include       guifg=#38BDF8 gui=bold ctermfg=75 cterm=bold
hi StorageClass  guifg=#C084FC ctermfg=177
hi Type          guifg=#2DD4BF ctermfg=43
hi Function      guifg=#60A5FA ctermfg=75
hi Special       guifg=#F59E0B gui=bold ctermfg=214 cterm=bold
hi Operator      guifg=#94A3B8 ctermfg=246
hi Identifier    guifg=#E2E8F0 ctermfg=254
hi Delimiter     guifg=#94A3B8 ctermfg=246
