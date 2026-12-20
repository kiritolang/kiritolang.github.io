" Vim syntax file for the Kirito language.
" Install:  copy to  ~/.vim/syntax/kirito.vim  and add to your vimrc:
"             autocmd BufRead,BufNewFile *.ki set filetype=kirito
"           (Neovim: ~/.config/nvim/syntax/kirito.vim)

if exists("b:current_syntax")
  finish
endif

syn keyword kiritoKeyword var Function InlineFunction class if elif else while for in break continue return
syn keyword kiritoKeyword try catch finally throw with as pass todo assert discard switch case default
syn keyword kiritoOperator and or not
syn keyword kiritoConstant True False None
syn keyword kiritoSelf self arglist argmain
syn keyword kiritoType Integer Float String Bytes Bool List Set Dict StopIteration
syn keyword kiritoBuiltin abs all any bin bitand bitnot bitor bitxor chr divmod enumerate filter
syn keyword kiritoBuiltin format fromhex hasattr hex id import inspect isinstance iter len map max min oct
syn keyword kiritoBuiltin ord pow range reversed round shl shr slice sorted sum type zip

" A standard-library module used as one (io.print); the same word elsewhere is an ordinary name.
syn match   kiritoModule "\<\%(arg\|base64\|bisect\|collections\|complex\|copy\|crypto\|csv\|dump\|enum\|functools\|gzip\|hash\|heapq\|int\|io\|itertools\|json\|math\|matrix\|net\|parallel\|path\|random\|regex\|semver\|serialize\|statistics\|string\|sys\|tabular\|tee\|tensor\|textwrap\|time\|xml\|zlib\)\>\ze\."

syn match   kiritoComment "#.*$" contains=@Spell

" Numbers: decimal, hex/octal/binary (case-insensitive prefix), float (with decimal point OR a
" bare exponent — 1e10 / 2e-3 are valid), scientific.
syn match   kiritoNumber  "\<0[xX]\x\+\>"
syn match   kiritoNumber  "\<0[oO]\o\+\>"
syn match   kiritoNumber  "\<0[bB][01]\+\>"
syn match   kiritoNumber  "\<\d\+\.\d\+\([eE][-+]\?\d\+\)\?\>"
syn match   kiritoNumber  "\<\d\+[eE][-+]\?\d\+\>"
syn match   kiritoNumber  "\<\d\+\>"

" Special (dunder) methods.
syn match   kiritoSpecial "\<_\(init\|str\|add\|sub\|mul\|div\|floordiv\|mod\|pow\|eq\|ne\|lt\|le\|gt\|ge\|neg\|not\|bool\|call\|getitem\|setitem\|len\|contains\|iter\|next\|enter\|exit\|hash\|super\|getstate\|setstate\)_\>"

" Strings: single- or double-quoted, each triplable for multiline, with r (raw) and f (f-string)
" prefixes in either order and case. When two regions start at the same place Vim takes the one defined
" LAST, so the triple-quoted forms follow the single-line ones.
syn region  kiritoString  start=+"+ skip=+\\.+ end=+"+ oneline contains=kiritoEscape
syn region  kiritoString  start=+'+ skip=+\\.+ end=+'+ oneline contains=kiritoEscape
syn region  kiritoString  start=+\<[rR]"+ skip=+\\.+ end=+"+ oneline
syn region  kiritoString  start=+\<[rR]'+ skip=+\\.+ end=+'+ oneline
syn region  kiritoFString start=+\c\<\%(rf\|fr\|f\)"+ skip=+\\.+ end=+"+ oneline contains=kiritoEscape,kiritoBrace,kiritoInterp
syn region  kiritoFString start=+\c\<\%(rf\|fr\|f\)'+ skip=+\\.+ end=+'+ oneline contains=kiritoEscape,kiritoBrace,kiritoInterp
syn region  kiritoString  start=+"""+ skip=+\\.+ end=+"""+ contains=kiritoEscape
syn region  kiritoString  start=+'''+ skip=+\\.+ end=+'''+ contains=kiritoEscape
syn region  kiritoString  start=+\<[rR]"""+ skip=+\\.+ end=+"""+
syn region  kiritoString  start=+\<[rR]'''+ skip=+\\.+ end=+'''+
syn region  kiritoFString start=+\c\<\%(rf\|fr\|f\)"""+ skip=+\\.+ end=+"""+ contains=kiritoEscape,kiritoBrace,kiritoInterp
syn region  kiritoFString start=+\c\<\%(rf\|fr\|f\)'''+ skip=+\\.+ end=+'''+ contains=kiritoEscape,kiritoBrace,kiritoInterp

syn match   kiritoEscape  contained "\\\(x\x\{2}\|[nrt0\\\"']\)"
syn region  kiritoInterp  contained matchgroup=kiritoDelim start=+{+ end=+}+ contains=kiritoNumber,kiritoKeyword,kiritoOperator,kiritoConstant,kiritoSelf,kiritoType,kiritoBuiltin,kiritoModule,kiritoString
syn match   kiritoBrace   contained "{{\|}}"

hi def link kiritoKeyword  Statement
hi def link kiritoOperator Operator
hi def link kiritoConstant Constant
hi def link kiritoSelf     Identifier
hi def link kiritoModule   Include
hi def link kiritoType     Type
hi def link kiritoBuiltin  Function
hi def link kiritoComment  Comment
hi def link kiritoNumber   Number
hi def link kiritoString   String
hi def link kiritoFString  String
hi def link kiritoBrace    SpecialChar
hi def link kiritoEscape   SpecialChar
hi def link kiritoSpecial  Identifier
hi def link kiritoDelim    Delimiter

let b:current_syntax = "kirito"
