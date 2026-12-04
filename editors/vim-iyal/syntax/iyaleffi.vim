" Vim / Neovim syntax file for Iyal External FFI (.iyaleffi)
if exists("b:current_syntax")
  finish
endif

" Comments & Strings
syn match   iyaleffiComment   "//.*$" contains=@Spell
syn region  iyaleffiComment   start="/\*" end="\*/" contains=@Spell
syn match   iyaleffiEscape    display contained "\\."
syn region  iyaleffiString    start=+"+ skip=+\\\\\|\\"+ end=+"+ contains=iyaleffiEscape

" Attributes, Modifiers & Keywords
syn match   iyaleffiAttr      "@\(packed\|inline\|noinline\|export_c\|align\)\>"
syn keyword iyaleffiModifier  pothu thani
syn keyword iyaleffiDecl      seyal
syn keyword iyaleffiExtern    veliyil

" Types (signed, unsigned u_*, floats, vectors, pointers)
syn keyword iyaleffiType      en en8 en16 en32 en64 u_en u_en8 u_en16 u_en32 u_en64 thasam thasam32 thasam64 ezhuthu sorgal alavu u_alavu boolium inmai v4f32 v4f64 v4i32

" Desired Iyal alias (`desiredName = cFunction(...)`) & direct C symbols
syn match   iyaleffiAlias     "\<[a-zA-Z_][a-zA-Z0-9_]*\>\ze\s*="
syn match   iyaleffiCFunc     "\<[a-zA-Z_][a-zA-Z0-9_]*\>\ze\s*("
syn match   iyaleffiParam     "\<[a-zA-Z_][a-zA-Z0-9_]*\>\ze\s*:"
syn match   iyaleffiOperator  "\(\.\.\.\|[=:*;,()]\)"

hi def link iyaleffiComment   Comment
hi def link iyaleffiEscape    SpecialChar
hi def link iyaleffiString    String
hi def link iyaleffiAttr      Special
hi def link iyaleffiModifier  StorageClass
hi def link iyaleffiDecl      Keyword
hi def link iyaleffiExtern    Include
hi def link iyaleffiType      Type
hi def link iyaleffiAlias     Function
hi def link iyaleffiCFunc     Include
hi def link iyaleffiParam     Identifier
hi def link iyaleffiOperator  Operator

let b:current_syntax = "iyaleffi"
