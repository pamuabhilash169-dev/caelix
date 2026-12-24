" Vim syntax file for Caelix (.clx).
" Install: copy syntax/caelix.vim to ~/.vim/syntax/ and ftdetect/caelix.vim to ~/.vim/ftdetect/
if exists("b:current_syntax") | finish | endif

syn keyword caelixKeyword if elif else while for in repeat times forever pass skip stop function give class extends try catch finally use and or not
syn keyword caelixCommand display ask
syn match   caelixCast "\<ask\s*(\zs\(int\|float\|bool\|str\)\ze)"
syn match   caelixStrOp "\<\(uppercase\|lowercase\|capitalize\|shred\|reverse\|length\|ridiculous\)\ze\.[\"'{a-z]"
syn match   caelixSep "\<sep\>\ze\s*="
syn keyword caelixBuiltin length type number string add remove keys has read fail exit quit is_a
syn keyword caelixLiteral true false null self super
syn match   caelixNumber "\<\d\+\(\.\d\+\)\?\([eE][+-]\?\d\+\)\?\>"
syn match   caelixClass "\<[A-Z][A-Za-z0-9_]*\>"
syn match   caelixFunc  "\<[A-Za-z_][A-Za-z0-9_]*\ze\s*("
syn match   caelixEscape "\\." contained
syn match   caelixEscape "/n/" contained
syn match   caelixInterp "{[A-Za-z_][A-Za-z0-9_.' +*/%\[\]()-]*}" contained
syn region  caelixString start=+"+ skip=+\\\\\|\\"+ end=+"+ oneline contains=caelixEscape,caelixInterp
syn region  caelixString start=+'+ skip=+\\\\\|\\'+ end=+'+ oneline contains=caelixEscape,caelixInterp
syn match   caelixComment "//.*$"
syn region  caelixComment start="/\*" end="\*/"

hi def link caelixKeyword Keyword
hi def link caelixCommand Statement
hi def link caelixBuiltin Function
hi def link caelixCast    Type
hi def link caelixStrOp   Function
hi def link caelixSep     Keyword
hi def link caelixLiteral Constant
hi def link caelixNumber  Number
hi def link caelixClass   Type
hi def link caelixFunc    Function
hi def link caelixString  String
hi def link caelixEscape  SpecialChar
hi def link caelixInterp  Special
hi def link caelixComment Comment

setlocal commentstring=//\ %s
let b:current_syntax = "caelix"
