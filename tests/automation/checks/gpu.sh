# Sourced by ../run.sh: compute: fluids and radiance cascades. Alone on the GPU: their pixels and times move when it is loaded.

# 33: fluids on compute shaders: the grid's dam break and the pour tool, then the particles (SPH, bins from the GPU
# sort) with density, arrows and the cells. The simulation is all GPU and has no atomics: the same pixels on 1 and
# all lanes; each step changes them.
lanes33=(1 "$ALL")
for i in 1 2; do
  sed "s#SHOT#$TMP/s33_$i#" tests/automation/33_fluids.ekin > "$TMP/33_$i.ekin"
  EK_LANES=${lanes33[i-1]} EK_HEADLESS=1 EK_REPLAY="$TMP/33_$i.ekin" "$OUT/33_fluids" > "$TMP/33_$i.log" 2>&1
done
check "33 fluids runs clean" "grep -q 'replay finished after frame 543' $TMP/33_1.log && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/33_1.log $TMP/33_2.log"
same33=1
for shot in a b c d e f g h i j k l; do [[ -s "$TMP/s33_1_$shot.png" ]] && cmp -s "$TMP/s33_1_$shot.png" "$TMP/s33_2_$shot.png" || same33=0; done
check "33 on 1 and all lanes: same pixels (every step, every scene)" "[[ $same33 == 1 ]]"
changes33=1
prev33=""
for shot in a b c d e f g h i j k l; do
  [[ -n "$prev33" ]] && cmp -s "$TMP/s33_1_$prev33.png" "$TMP/s33_1_$shot.png" && changes33=0
  prev33=$shot
done
check "33 each step changes the picture" "[[ $changes33 == 1 ]]"
# The solvers under settings that used to blow them up (samples/33_fluids/check.c; --check alone runs all 37, minutes):
# volume kept, no energy from nowhere, nothing through the rock. Three at a time.
stable33=("30 fps 1 substep 800" "omega 1.95" "bodies, 2 substeps" "grid push, 1" "sph dam, 1024" "sph build")
for i in "${!stable33[@]}"; do
  EK_LANES=2 EK_HEADLESS=1 "$OUT/33_fluids" --check --only "${stable33[i]}" > "$TMP/33_stable_$i.log" 2>&1 &
  (( i % 3 == 2 )) && wait
done
wait
for i in "${!stable33[@]}"; do
  check "33 stable: ${stable33[i]}" "grep -q 'check: done' $TMP/33_stable_$i.log && ! grep -qiE 'error|validation|sanitizer' $TMP/33_stable_$i.log"
done

# 34: radiance cascades: a lamp dragged, a wall drawn, a cascade level's light, the bilinear fix off, coarser probes, the
# other solver, then every scene. The cascades run on the GPU; the caustics are traced on the lanes in 16 fixed chunks: the same
# pixels on 1 and all lanes; each step changes them.
lanes34=(1 "$ALL")
for i in 1 2; do
  sed "s#SHOT#$TMP/s34_$i#" tests/automation/34_radiance_cascades.ekin > "$TMP/34_$i.ekin"
  EK_LANES=${lanes34[i-1]} EK_HEADLESS=1 EK_REPLAY="$TMP/34_$i.ekin" "$OUT/34_radiance_cascades" > "$TMP/34_$i.log" 2>&1
done
check "34 radiance cascades runs clean" "grep -q 'replay finished after frame 430' $TMP/34_1.log && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/34_1.log $TMP/34_2.log"
same34=1
for shot in a b c d e f n g h i j k l m o p q r s; do [[ -s "$TMP/s34_1_$shot.png" ]] && cmp -s "$TMP/s34_1_$shot.png" "$TMP/s34_2_$shot.png" || same34=0; done
check "34 on 1 and all lanes: same pixels (every step, every scene)" "[[ $same34 == 1 ]]"
changes34=1
prev34=""
for shot in a b c d e f n g h i j k l m o p q r s; do
  [[ -n "$prev34" ]] && cmp -s "$TMP/s34_1_$prev34.png" "$TMP/s34_1_$shot.png" && changes34=0
  prev34=$shot
done
check "34 each step changes the picture" "[[ $changes34 == 1 ]]"
# Its light against rays traced on the CPU, and a furnace (everything glowing alike has to read alike).
EK_LANES=$ALL EK_HEADLESS=1 "$OUT/34_radiance_cascades" --check --2px > "$TMP/34_check.log" 2>&1
check "34 both solvers' light is right" "grep -q 'check: done' $TMP/34_check.log && ! grep -qiE 'error\\]|validation|sanitizer' $TMP/34_check.log"
