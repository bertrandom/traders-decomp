#!/bin/sh
# fn.sh XXXXX : compact listing of lifted fn_XXXXX (labels + original instructions)
f=$(grep -l "^void fn_$1(CPU \*cpu)$" src/recomp/gen/*.c) || exit 1
awk -v n="fn_$1" '$0=="void " n "(CPU *cpu)"{p=1} p&&/^}/{exit} p' $f | grep -E "/\*|^L_" |
  sed 's/^ *//; s/^\(L_[^:]*\):;.*/\1:/; s/.*\/\* \(.*\) \*\/$/\1/' | grep -v "^near call\|^far call\|^push16" |
  tr '\n' ';' | sed "s/L_fn_$1_0*\([0-9A-F]*\):/\n\1: /g"; echo
