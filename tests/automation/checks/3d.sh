# Sourced by ../run.sh: 3D, splats and game shaders.

# 18: 3D: meshes from every lane (an ek_lane_assist spiral), sorted and instanced, shadows, MSAA: the same
# pixels on any lane count, and each step (orbit, pick, shadows off, fly, 10k cubes sorted wide) changes them.
i=0
for lanes in 1 4 "$ALL"; do
  i=$((i + 1))
  sed "s#SHOT#$TMP/s18_$i#" tests/automation/18_3d.ekin > "$TMP/18_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/18_$i.ekin" "$OUT/18_3d" > "$TMP/18_$i.log" 2>&1
done
check "18 3d runs clean" "grep -q 'replay finished after frame 77' $TMP/18_1.log && ! grep -qiE 'error|validation' $TMP/18_1.log"
same18=1
for shot in a b c d e f; do
  [[ -s "$TMP/s18_1_$shot.png" ]] && cmp -s "$TMP/s18_1_$shot.png" "$TMP/s18_2_$shot.png" && cmp -s "$TMP/s18_1_$shot.png" "$TMP/s18_3_$shot.png" || same18=0
done
check "18 3d on 1, 4 and all lanes, same pixels (every step)" "[[ $same18 == 1 ]]"
check "18 each step changes the picture" "! cmp -s $TMP/s18_1_a.png $TMP/s18_1_b.png && ! cmp -s $TMP/s18_1_b.png $TMP/s18_1_c.png && ! cmp -s $TMP/s18_1_c.png $TMP/s18_1_d.png && ! cmp -s $TMP/s18_1_d.png $TMP/s18_1_e.png && ! cmp -s $TMP/s18_1_e.png $TMP/s18_1_f.png"

# 18 again with bindless off (8 slots, as on WebGPU), plus 16 materials (key 8) and 96 lights (key 9): same pixels.
sed "s#SHOT#$TMP/s18_slots#" tests/automation/18_3d.ekin > "$TMP/18_slots.ekin"
EK_BINDLESS=0 EK_LANES=$ALL EK_HEADLESS=1 EK_REPLAY="$TMP/18_slots.ekin" "$OUT/18_3d" > "$TMP/18_slots.log" 2>&1
same18_slots=1
for shot in a b c d e f; do cmp -s "$TMP/s18_1_$shot.png" "$TMP/s18_slots_$shot.png" || same18_slots=0; done
check "18 3d bindless and 8 slots, same pixels (every step)" "[[ $same18_slots == 1 ]] && ! grep -qiE 'error|validation|sanitizer' $TMP/18_slots.log"
for mode in bindless slots; do
  bval=$([[ $mode == bindless ]] && echo 1 || echo 0)
  printf '%s\n' '0 resize 1280 720' '0 scale 1' '0 key H' '5 key 8' "10 screenshot \"$TMP/s18_${mode}_mats.png\"" '12 key 9' '13 key 9' '14 key 9' "18 screenshot \"$TMP/s18_${mode}_lights.png\"" '20 quit' > "$TMP/18_ext_${mode}.ekin"
  EK_BINDLESS=$bval EK_LANES=$ALL EK_HEADLESS=1 EK_REPLAY="$TMP/18_ext_${mode}.ekin" "$OUT/18_3d" > "$TMP/18_ext_${mode}.log" 2>&1
done
check "18 3d 16 materials and 96 lights, bindless and 8 slots, same pixels" "[[ -s $TMP/s18_bindless_lights.png ]] && ! grep -qiE 'error|validation|sanitizer' $TMP/18_ext_bindless.log && ! grep -qiE 'error|validation|sanitizer' $TMP/18_ext_slots.log && cmp -s $TMP/s18_bindless_mats.png $TMP/s18_slots_mats.png && cmp -s $TMP/s18_bindless_lights.png $TMP/s18_slots_lights.png && ! cmp -s $TMP/s18_bindless_mats.png $TMP/s18_bindless_lights.png"

# 18: ambient occlusion (key O), at full size and at 0.75, and the scene's depth read by the sample's own 2D shader
# (key V): bindless on one lane and 8 slots on all, the same pixels; each changes the picture.
lanes18=(1 "$ALL"); bindless18=(1 0)
for i in 1 2; do
  sed "s#SHOT#$TMP/s18_ao$i#" tests/automation/18_3d_occlusion.ekin > "$TMP/18_ao$i.ekin"
  EK_BINDLESS=${bindless18[i-1]} EK_LANES=${lanes18[i-1]} EK_HEADLESS=1 EK_REPLAY="$TMP/18_ao$i.ekin" "$OUT/18_3d" > "$TMP/18_ao$i.log" 2>&1
done
check "18 occlusion and scene depth run clean" "grep -q 'replay finished after frame 119' $TMP/18_ao1.log && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/18_ao1.log $TMP/18_ao2.log"
same18_ao=1
for shot in off on scale scan noscan; do [[ -s "$TMP/s18_ao1_$shot.png" ]] && cmp -s "$TMP/s18_ao1_$shot.png" "$TMP/s18_ao2_$shot.png" || same18_ao=0; done
check "18 occlusion and scene depth, bindless and 8 slots, same pixels (every step)" "[[ $same18_ao == 1 ]]"
check "18 occlusion and the depth shader change the picture (paused: nothing else moves)" "! cmp -s $TMP/s18_ao1_off.png $TMP/s18_ao1_on.png && ! cmp -s $TMP/s18_ao1_noscan.png $TMP/s18_ao1_scan.png"

# 31: pixel-art splats: a model as surface discs sorted back to front (compute on the GPU, or across lanes with
# EK_SPLAT_SORT=cpu) under a game's own 2D shader (ek_shader_load, EK_SHADER). The same pixels on 1 and all lanes,
# with 8 texture slots, and with the lanes' sort; each step changes them; the GPU's sort checks itself against ours.
lanes31=(1 "$ALL" "$ALL" "$ALL"); bindless31=(1 1 0 1); sort31=(gpu gpu gpu cpu)
for i in 1 2 3 4; do
  sed "s#SHOT#$TMP/s31_$i#" tests/automation/31_pixel_splats.ekin > "$TMP/31_$i.ekin"
  EK_SPLAT_SORT=${sort31[i-1]} EK_BINDLESS=${bindless31[i-1]} EK_LANES=${lanes31[i-1]} EK_HEADLESS=1 \
    EK_REPLAY="$TMP/31_$i.ekin" "$OUT/31_pixel_splats" > "$TMP/31_$i.log" 2>&1
done
check "31 pixel splats runs clean (shader loaded, splats made)" "grep -q 'replay finished after frame 45' $TMP/31_1.log && grep -q 'splats from' $TMP/31_1.log && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/31_1.log $TMP/31_2.log $TMP/31_3.log $TMP/31_4.log"
same31=1
for shot in a b c d e; do
  for j in 2 3 4; do [[ -s "$TMP/s31_1_$shot.png" ]] && cmp -s "$TMP/s31_1_$shot.png" "$TMP/s31_${j}_$shot.png" || same31=0; done
done
check "31 on 1 and all lanes, 8 slots, and sorted on lanes: same pixels (every step)" "[[ $same31 == 1 ]]"
check "31 each step changes the picture" "! cmp -s $TMP/s31_1_a.png $TMP/s31_1_b.png && ! cmp -s $TMP/s31_1_b.png $TMP/s31_1_c.png && ! cmp -s $TMP/s31_1_c.png $TMP/s31_1_d.png && ! cmp -s $TMP/s31_1_d.png $TMP/s31_1_e.png"
EK_SPLAT_CHECK=1 EK_LANES=2 EK_HEADLESS=1 EK_QUIT_AFTER=5 "$OUT/31_pixel_splats" > "$TMP/31_check.log" 2>&1
check "31 the GPU's bitonic sort gives our sort's order" "grep -q \"splat sort check: the GPU's order is the CPU's\" $TMP/31_check.log"

# 32: fields of grass: a game's own 3D programs (blades made from their index, the ground from a game buffer)
# lit by the scene (shadows, sky light, fog). The same pixels on 1 and all lanes and with 8 texture slots; each
# step (the tour moving, the fly camera, a look round) changes them.
lanes32=(1 "$ALL" "$ALL"); bindless32=(1 1 0)
for i in 1 2 3; do
  sed "s#SHOT#$TMP/s32_$i#" tests/automation/32_grass.ekin > "$TMP/32_$i.ekin"
  EK_BINDLESS=${bindless32[i-1]} EK_LANES=${lanes32[i-1]} EK_HEADLESS=1 EK_REPLAY="$TMP/32_$i.ekin" "$OUT/32_grass" > "$TMP/32_$i.log" 2>&1
done
check "32 grass runs clean" "grep -q 'replay finished after frame 81' $TMP/32_1.log && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/32_1.log $TMP/32_2.log $TMP/32_3.log"
same32=1
for shot in a b c d; do
  for j in 2 3; do [[ -s "$TMP/s32_1_$shot.png" ]] && cmp -s "$TMP/s32_1_$shot.png" "$TMP/s32_${j}_$shot.png" || same32=0; done
done
check "32 on 1 and all lanes, and with 8 slots: same pixels (every step)" "[[ $same32 == 1 ]]"
check "32 each step changes the picture" "! cmp -s $TMP/s32_1_a.png $TMP/s32_1_b.png && ! cmp -s $TMP/s32_1_b.png $TMP/s32_1_c.png && ! cmp -s $TMP/s32_1_c.png $TMP/s32_1_d.png"

# 28: a cooked glTF model with every map, lit by the sun and a sky: the same pixels on 1 and all lanes; turning it
# and toggling shadows and the sky change the picture.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  sed "s#SHOT#$TMP/s28_$i#" tests/automation/28_model.ekin > "$TMP/28_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/28_$i.ekin" "$OUT/28_model" > "$TMP/28_$i.log" 2>&1
done
check "28 model loads and runs clean" "[[ -s $TMP/s28_1_b.png ]] && ! grep -qiE 'error|validation|sanitizer|warn|load' $TMP/28_1.log"
check "28 model on 1 and all lanes, same pixels" "cmp -s $TMP/s28_1_a.png $TMP/s28_2_a.png && cmp -s $TMP/s28_1_b.png $TMP/s28_2_b.png"
check "28 a drag, the shadows and the sky change the picture" "! cmp -s $TMP/s28_1_a.png $TMP/s28_1_b.png"
sed "s#SHOT#$TMP/s28_slots#" tests/automation/28_model.ekin > "$TMP/28_slots.ekin"
EK_BINDLESS=0 EK_LANES=$ALL EK_HEADLESS=1 EK_REPLAY="$TMP/28_slots.ekin" "$OUT/28_model" > "$TMP/28_slots.log" 2>&1
check "28 model bindless and 8 slots, same pixels" "[[ -s $TMP/s28_slots_b.png ]] && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/28_slots.log && cmp -s $TMP/s28_1_a.png $TMP/s28_slots_a.png && cmp -s $TMP/s28_1_b.png $TMP/s28_slots_b.png"
