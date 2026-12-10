#!/bin/sh
# runs the viewport on the sweep cases and prints the far-field linear radiance beside Cycles' (needs the sw_*.exr renders)
R="$1"
for c in "A 0 1000" "B 1.56 500" "C 0.5 2000" "D 1.56 1500" "E 1 3000"; do set -- $c
  ./build/volume_match.exe build/vm.rgba bbi=$2 temp=$3 exposure=-5 >/dev/null
  printf "case %s bbi=%s T=%s: " $1 $2 $3
  python tools/volume_profile.py "$R/sw_$1_1.exr" 32 | sed -n '14p'
done
