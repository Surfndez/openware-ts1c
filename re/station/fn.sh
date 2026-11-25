#!/bin/sh
D=re/station/out/decomp.c
for a in "$@"; do
  awk -v A="x$a" 'BEGIN{p=0} /^\/\/ ===== /{p=(("x" $3)==A)} p' $D
done
