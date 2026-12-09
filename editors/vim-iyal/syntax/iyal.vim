" Vim / Neovim syntax file for Iyal (.iyal)
if exists("b:current_syntax")
  finish
endif

" Comments
syn match   iyalComment "//.*$" contains=@Spell
syn region  iyalComment start="/\*" end="\*/" contains=@Spell

" Strings & Characters (`$"..."` interpolated and `"..."` raw)
syn match   iyalEscape  display contained "\\."
syn region  iyalInterp  contained matchgroup=iyalInterpDelim start="{" end="}" contains=TOP
syn region  iyalInterpString start=+\$"+ skip=+\\\\\|\\"+ end=+"+ contains=iyalEscape,iyalInterp
syn region  iyalString  start=+"+ skip=+\\\\\|\\"+ end=+"+ contains=iyalEscape
syn region  iyalChar    start=+'+ skip=+\\\\\|\\'+ end=+'+ contains=iyalEscape

" Numbers
syn match   iyalNumber  "\<\d\+\>"
syn match   iyalNumber  "\<0[xX][0-9a-fA-F]\+\>"
syn match   iyalNumber  "\<0[bB][01]\+\>"
syn match   iyalFloat   "\<\d\+\.\d\+\([eE][+-]\?\d\+\)\?\>"

" Keywords
syn keyword iyalControl     enil allathu illayanil varai sei ovvoru ovvondraga ul thodaru niruthu poruthu nilai matravai thiruppu mudivil
syn keyword iyalDecl        seyal edu maradha maari vagai pattiyal kattamaippu vaguppu oppu virivu uruvakku azhi sothanai
syn keyword iyalImport      thoguppu serku aaga veliyil alavu_of
syn keyword iyalModifier    pothu thani
syn keyword iyalThis        suya
syn keyword iyalMain        thodakkam
syn keyword iyalBool        aam illai verumai
syn keyword iyalBuiltin     achidu achiduVari

" Types
syn keyword iyalType        en8 en16 en32 en64 u_en8 u_en16 u_en32 u_en64 thasam32 thasam64 ezhuthu sorgal alavu u_alavu boolium inmai v4f32 v4f64 v4i32

" Special Iyal Markers, Attributes & Namespaces
syn match   iyalAttribute   "@\(packed\|inline\|noinline\|export_c\|naked\|align\)\>"
syn match   iyalCondMarker  "@\ze("
syn match   iyalMacro       "\<\(urudhi\|sorgal\|c_sorgal\|bit_ctpop\|bit_clz\|bit_ctz\|bit_bswap32\|bit_bswap64\|atomic_load\|atomic_store\|atomic_add\|atomic_cas\|volatile_load\|volatile_store\|memory_fence\|cpu_pause\|ptr_add\|ptr_diff\|target_os\|target_arch\|syscall\|v4f32\|v4f64\|v4i32\|simd_dot4\|simd_hadd\|asm\|asm_intel\|asm_global\|asm_global_intel\)!"
syn match   iyalFunction    "\<[a-zA-Z_][a-zA-Z0-9_]*\>\ze\s*("
syn match   iyalOperator    "\(:=\|=>\||>\|??\|+=\|-=\|\*=\|/=\|%=\|==\|!=\|<=\|>=\|<<\|>>\|&&\|||\|[+\-*/%=!<>&|^~?]\)"

hi def link iyalComment     Comment
hi def link iyalEscape      SpecialChar
hi def link iyalInterpString String
hi def link iyalString      String
hi def link iyalChar        Character
hi def link iyalNumber      Number
hi def link iyalFloat       Float
hi def link iyalControl     Conditional
hi def link iyalDecl        Keyword
hi def link iyalImport      Include
hi def link iyalModifier    StorageClass
hi def link iyalThis        Special
hi def link iyalMain        Function
hi def link iyalBool        Boolean
hi def link iyalBuiltin     Include
hi def link iyalAttribute   Special
hi def link iyalMacro       Include
hi def link iyalInterpDelim SpecialChar
hi def link iyalType        Type
hi def link iyalCondMarker  Special
hi def link iyalFunction    Function
hi def link iyalOperator    Operator

let b:current_syntax = "iyal"
