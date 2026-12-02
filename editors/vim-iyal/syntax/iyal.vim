" Vim / Neovim syntax file for Iyal (.iyal)
if exists("b:current_syntax")
  finish
endif

" Comments
syn match   iyalComment "//.*$" contains=@Spell
syn region  iyalComment start="/\*" end="\*/" contains=@Spell

" Strings & Characters
syn match   iyalEscape  display contained "\\."
syn region  iyalString  start=+"+ skip=+\\\\\|\\"+ end=+"+ contains=iyalEscape
syn region  iyalChar    start=+'+ skip=+\\\\\|\\'+ end=+'+ contains=iyalEscape

" Numbers
syn match   iyalNumber  "\<\d\+\>"
syn match   iyalNumber  "\<0[xX][0-9a-fA-F]\+\>"
syn match   iyalNumber  "\<0[bB][01]\+\>"
syn match   iyalFloat   "\<\d\+\.\d\+\([eE][+-]\?\d\+\)\?\>"

" Keywords
syn keyword iyalControl     enil allathu illayanil varai sei sutri ovvoru ovvondraga ul thodaru niruthu poruthu nilai matravai thiruppu mudivil
syn keyword iyalDecl        seyal edu maradha maari vagai pattiyal kattamaippu vaguppu oppu uruvakku azhi sothanai
syn keyword iyalImport      ser seku serku ithai aga aaga veliyil alavu_of
syn keyword iyalModifier    pothu thani
syn keyword iyalThis        suya
syn keyword iyalMain        thodakkam
syn keyword iyalBool        aam illai verumai

" Types
syn keyword iyalType        en en8 en16 en32 en64 uen uen8 uen16 uen32 uen64 thasam thasam32 thasam64 ezhuthu sorgal alavu ualavu boolium inmai

" Special Iyal Markers & Namespaces
syn match   iyalCondMarker  "\(@\|\^\)\ze("
syn match   iyalDollarLib   "\$[a-zA-Z_][a-zA-Z0-9_]*"
syn match   iyalFunction    "\<[a-zA-Z_][a-zA-Z0-9_]*\>\ze\s*("
syn match   iyalOperator    "\(:=\|=>\|+=\|-=\|\*=\|/=\|%=\|==\|!=\|<=\|>=\|<<\|>>\|&&\|||\|[+\-*/%=!<>&|^~]\)"

hi def link iyalComment     Comment
hi def link iyalEscape      SpecialChar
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
hi def link iyalType        Type
hi def link iyalCondMarker  Special
hi def link iyalDollarLib   Include
hi def link iyalFunction    Function
hi def link iyalOperator    Operator

let b:current_syntax = "iyal"
