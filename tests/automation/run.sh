#!/usr/bin/env bash
# Automation checks: replays are deterministic and input scripts drive the samples.
# Needs a Linux verification build (./build -verification) and a GPU; runs headless, so nothing shows.
#
#   tests/automation/run.sh            exit status = failed checks
#   EK_LANES=2 tests/automation/run.sh "all lanes" is 2 lanes (default: all of the machine's)
set -uo pipefail
cd "$(dirname "$0")/../.."
OUT=${OUT:-out/linux-verification}
ALL=${EK_LANES:-}
TMP=$(mktemp -d)
trap '[[ ${EK_KEEP_TMP:-} ]] || rm -rf "$TMP"' EXIT
failed=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failed=$((failed + 1)); fi; }

# 05: the same script gives the same pixels, on one lane, on 3 and on the default count
# (draw order is the program's, whichever lane recorded a draw).
i=0
for lanes in 1 3 "$ALL"; do
  i=$((i + 1))
  sed "s#SHOT#$TMP/shot$i.png#" tests/automation/05_shapes.ekin > "$TMP/05_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/05_$i.ekin" "$OUT/05_shapes" > "$TMP/05_$i.log" 2>&1
done
check "05 replay exits 0 after its last frame" "grep -q 'replay finished after frame 119' $TMP/05_1.log"
check "05 screenshots written" "[[ -s $TMP/shot1.png && -s $TMP/shot2.png && -s $TMP/shot3.png ]]"
check "05 replays on 1, 3 and all lanes, same pixels" "cmp -s $TMP/shot1.png $TMP/shot2.png && cmp -s $TMP/shot1.png $TMP/shot3.png"

# 08: sprites sorted by depth, a camera, a render target, a letterboxed canvas: the same on any lane count.
i=0
for lanes in 1 4 "$ALL"; do
  i=$((i + 1))
  sed -e "s#SHOT1#$TMP/s08a_$i.png#" -e "s#SHOT2#$TMP/s08b_$i.png#" tests/automation/08_sprites.ekin > "$TMP/08_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/08_$i.ekin" "$OUT/08_sprites" > "$TMP/08_$i.log" 2>&1
done
check "08 replay runs clean" "grep -q 'replay finished after frame 149' $TMP/08_1.log && ! grep -qiE 'error|validation' $TMP/08_1.log"
check "08 replays on 1, 4 and all lanes, same pixels" "[[ -s $TMP/s08a_1.png && -s $TMP/s08b_1.png ]] && cmp -s $TMP/s08a_1.png $TMP/s08a_2.png && cmp -s $TMP/s08a_1.png $TMP/s08a_3.png && cmp -s $TMP/s08b_1.png $TMP/s08b_2.png && cmp -s $TMP/s08b_1.png $TMP/s08b_3.png"
check "08 the camera moved and fit scaling letterboxed" "! cmp -s $TMP/s08a_1.png $TMP/s08b_1.png"

# 08 again with bindless textures off (EK_BINDLESS=0: 8 texture slots a batch, as on WebGPU): the same pixels.
sed -e "s#SHOT1#$TMP/s08a_slots.png#" -e "s#SHOT2#$TMP/s08b_slots.png#" tests/automation/08_sprites.ekin > "$TMP/08_slots.ekin"
EK_BINDLESS=0 EK_LANES=$ALL EK_HEADLESS=1 EK_REPLAY="$TMP/08_slots.ekin" "$OUT/08_sprites" > "$TMP/08_slots.log" 2>&1
check "08 bindless textures and 8 slots, same pixels" "[[ -s $TMP/s08a_slots.png ]] && cmp -s $TMP/s08a_1.png $TMP/s08a_slots.png && cmp -s $TMP/s08b_1.png $TMP/s08b_slots.png"

# 10: text (shaping, layout, the glyph atlas rasterized by whichever lane met a glyph first): the same on any lane count.
i=0
for lanes in 1 4 "$ALL"; do
  i=$((i + 1))
  sed -e "s#SHOT1#$TMP/s10_$i.png#" -e "s#SHOT2#$TMP/s10z_$i.png#" tests/automation/10_text.ekin > "$TMP/10_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/10_$i.ekin" "$OUT/10_text" > "$TMP/10_$i.log" 2>&1
done
check "10 replay runs clean" "grep -q 'replay finished after frame 41' $TMP/10_1.log && ! grep -qiE 'error|validation' $TMP/10_1.log"
check "10 replays on 1, 4 and all lanes, same pixels" "[[ -s $TMP/s10_1.png ]] && cmp -s $TMP/s10_1.png $TMP/s10_2.png && cmp -s $TMP/s10_1.png $TMP/s10_3.png"
check "10 the zoom page, same pixels on any lane count" "[[ -s $TMP/s10z_1.png ]] && cmp -s $TMP/s10z_1.png $TMP/s10z_2.png && cmp -s $TMP/s10z_1.png $TMP/s10z_3.png && ! cmp -s $TMP/s10_1.png $TMP/s10z_1.png"

# 05: record a replay, then replay the recording: same pixels again.
sed "s#SHOT#$TMP/shot3.png#" tests/automation/05_shapes.ekin > "$TMP/05_3.ekin"
EK_LANES=1 EK_HEADLESS=1 EK_REPLAY="$TMP/05_3.ekin" EK_RECORD="$TMP/rec.ekin" "$OUT/05_shapes" > /dev/null 2>&1
EK_LANES=1 EK_HEADLESS=1 EK_REPLAY="$TMP/rec.ekin" EK_SCREENSHOT="60:$TMP/shot4.png" "$OUT/05_shapes" > /dev/null 2>&1
check "05 recording of a replay replays the same" "cmp -s $TMP/shot3.png $TMP/shot4.png"

# 07: game time, the fixed step and the engine's generator repeat in a replay (draws on lane 0 only, so any lane count).
for i in 1 2; do
  sed "s#SHOT#$TMP/t07_$i.png#" tests/automation/07_timing.ekin > "$TMP/07_$i.ekin"
  EK_HEADLESS=1 EK_REPLAY="$TMP/07_$i.ekin" "$OUT/07_timing" > /dev/null 2>&1
done
check "07 two replays, same pixels (time, fixed step, random)" "[[ -s $TMP/t07_1.png ]] && cmp -s $TMP/t07_1.png $TMP/t07_2.png"
sed "s#SHOT#$TMP/t07_3.png#" tests/automation/07_timing.ekin > "$TMP/07_3.ekin"
EK_SEED=5 EK_HEADLESS=1 EK_REPLAY="$TMP/07_3.ekin" "$OUT/07_timing" > /dev/null 2>&1
check "07 another EK_SEED, other sparks" "! cmp -s $TMP/t07_1.png $TMP/t07_3.png"

# 03: a script types; the log shows what the snapshot made of it.
EK_HEADLESS=1 EK_REPLAY=tests/automation/03_keyboard.ekin "$OUT/03_keyboard" > "$TMP/03.log" 2>&1
status=$?
check "03 Shift+Esc in the script quits (status 0)" "[[ $status == 0 ]] && ! grep -q 'replay finished' $TMP/03.log"
check "03 text (from text lines; keys type nothing)" "grep -q \"text 'é' U+00E9\" $TMP/03.log && [[ \$(grep -c \"text '\" $TMP/03.log) == 1 ]]"
check "03 three taps in one frame" "grep -q 'D pressed 3 times within one frame' $TMP/03.log"
check "03 Caps Lock reaches the mods" "grep -q 'down E caps' $TMP/03.log"

# 06: a scripted pad: labels for its kind. (Releasing held buttons on disconnect: ek_tests.)
EK_HEADLESS=1 EK_REPLAY=tests/automation/06_gamepad.ekin "$OUT/06_gamepad" > "$TMP/06.log" 2>&1
check "06 scripted pad connects and presses" "grep -q 'slot 2: Cross down (SOUTH)' $TMP/06.log && grep -q 'slot 2: R1 down' $TMP/06.log"
check "06 scripted disconnect" "grep -q 'slot 2: disconnected' $TMP/06.log"

# 06: a virtual Xbox pad through uinput (evdev, hotplug, rumble); skipped without /dev/uinput access.
if [[ -w /dev/uinput && -x out/tools/padsim ]]; then
  EK_HEADLESS=1 EK_QUIT_AFTER=10000000 "$OUT/06_gamepad" > "$TMP/06u.log" 2>&1 &
  game=$!
  # Start the pad once the game runs (GPU start-up takes seconds in dev builds).
  for _ in $(seq 1 200); do grep -q 'connect a pad' "$TMP/06u.log" && break; sleep 0.1; done
  out/tools/padsim wait 1500 press a burst x 3 wait 800 > "$TMP/padsim.log" 2>&1
  sleep 1
  kill "$game" 2>/dev/null
  wait "$game" 2>/dev/null
  check "evdev pad hotplugs in and out" "grep -q 'padsim Xbox 360 Controller connected (XBOX)' $TMP/06u.log && grep -q 'padsim Xbox 360 Controller disconnected' $TMP/06u.log"
  check "evdev: A is SOUTH, X is WEST (xpad's swap)" "grep -q 'A down (SOUTH)' $TMP/06u.log && [[ \$(grep -c 'X down (WEST)' $TMP/06u.log) == 3 ]]"
  check "evdev rumble reaches the pad and stops" "grep -q 'rumble play strong 39321' $TMP/padsim.log && grep -q 'rumble stop' $TMP/padsim.log"
else
  echo "skip evdev pad checks (no write access to /dev/uinput, or out/tools/padsim not built)"
fi

# 12: saves in a fresh directory, written, listed and deleted by a script; the next launch reads them back.
rm -rf "$TMP/saves"
EK_SAVE_DIR="$TMP/saves" EK_HEADLESS=1 EK_REPLAY=tests/automation/12_files.ekin "$OUT/12_files" > "$TMP/12_1.log" 2>&1
check "12 notes written, the oldest deleted" "[[ \$(ls $TMP/saves | tr '\n' ' ') == 'note-1001 note-1002 progress ' ]]"
check "12 no temporaries left" "[[ -z \$(ls -A $TMP/saves | grep '^\\.') ]]"
EK_SAVE_DIR="$TMP/saves" EK_HEADLESS=1 EK_QUIT_AFTER=5 "$OUT/12_files" > "$TMP/12_2.log" 2>&1
check "12 the next launch reads the progress back" "grep -q 'launch 2, 2 clicks so far' $TMP/12_2.log"

# 13: audio mixed offline from a script: the same WAV on every run and lane count, sound where the script plays it.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  EK_LANES=$lanes EK_HEADLESS=1 EK_AUDIO_DUMP="$TMP/a13_$i.wav" EK_REPLAY=tests/automation/13_audio.ekin "$OUT/13_audio" > "$TMP/13_$i.log" 2>&1
done
check "13 audio dump written" "grep -q 'dump .*: 349600 frames, ok' $TMP/13_1.log && ! grep -qiE 'error|sanitizer' $TMP/13_1.log"
check "13 audio dumps on 1 and all lanes, same samples" "[[ -s $TMP/a13_1.wav ]] && cmp -s $TMP/a13_1.wav $TMP/a13_2.wav"
check "13 silence before the first key, sound after, silence while paused" "python3 -I tests/automation/wav_levels.py $TMP/a13_1.wav 0.0:0.1:silent 0.15:1.1:loud 3.15:3.35:silent 4.7:5.8:loud"

# 14: vector shapes, the same pixels on 1 and all lanes; zoom and antialiasing change them.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  sed "s#SHOT#$TMP/s14_$i#" tests/automation/14_shapes.ekin > "$TMP/14_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/14_$i.ekin" "$OUT/14_shapes" > "$TMP/14_$i.log" 2>&1
done
check "14 shapes run clean" "[[ -s $TMP/s14_1_x.png ]] && ! grep -qiE 'error|validation|sanitizer' $TMP/14_1.log"
check "14 shapes on 1 and all lanes, same pixels" "cmp -s $TMP/s14_1_a.png $TMP/s14_2_a.png && cmp -s $TMP/s14_1_z.png $TMP/s14_2_z.png && cmp -s $TMP/s14_1_x.png $TMP/s14_2_x.png"
check "14 zoom and antialiasing change the picture" "! cmp -s $TMP/s14_1_a.png $TMP/s14_1_z.png && ! cmp -s $TMP/s14_1_z.png $TMP/s14_1_x.png"

# 15: paths, SVG and colour emoji, the same pixels on 1 and all lanes; zoom and antialiasing change them.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  sed "s#SHOT#$TMP/s15_$i#" tests/automation/15_vector.ekin > "$TMP/15_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/15_$i.ekin" "$OUT/15_vector" > "$TMP/15_$i.log" 2>&1
done
check "15 vector runs clean, its SVGs and emoji font load" "[[ -s $TMP/s15_1_x.png ]] && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/15_1.log"
check "15 vector on 1 and all lanes, same pixels" "cmp -s $TMP/s15_1_a.png $TMP/s15_2_a.png && cmp -s $TMP/s15_1_z.png $TMP/s15_2_z.png && cmp -s $TMP/s15_1_x.png $TMP/s15_2_x.png"
check "15 zoom and antialiasing change the picture" "! cmp -s $TMP/s15_1_a.png $TMP/s15_1_z.png && ! cmp -s $TMP/s15_1_z.png $TMP/s15_1_x.png"

# 16: the UI as a tool, driven by scripted mouse and keys (menus, a dropdown, the colour picker, keyboard
# navigation, docking a window, floating a tab); the same pixels on 1 and all lanes; each step changes the picture.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  sed "s#SHOT#$TMP/s16_$i#" tests/automation/16_ui.ekin > "$TMP/16_$i.ekin"
  rm -rf "$TMP/saves16" # it keeps its windows' arrangement between runs: each run starts from none
  EK_SAVE_DIR="$TMP/saves16" EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/16_$i.ekin" "$OUT/16_ui" > "$TMP/16_$i.log" 2>&1
done
check "16 ui runs clean" "[[ -s $TMP/s16_1_floated.png ]] && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/16_1.log"
same16=1
for shot in menu dropdown color nav drop docked floated table; do cmp -s "$TMP/s16_1_$shot.png" "$TMP/s16_2_$shot.png" || same16=0; done
check "16 ui on 1 and all lanes, same pixels (every step)" "[[ $same16 == 1 ]]"
sed "s#SHOT#$TMP/s16_slots#" tests/automation/16_ui.ekin > "$TMP/16_slots.ekin"
rm -rf "$TMP/saves16"
EK_BINDLESS=0 EK_SAVE_DIR="$TMP/saves16" EK_LANES=$ALL EK_HEADLESS=1 EK_REPLAY="$TMP/16_slots.ekin" "$OUT/16_ui" > "$TMP/16_slots.log" 2>&1
same16=1
for shot in menu dropdown color nav drop docked floated table; do cmp -s "$TMP/s16_1_$shot.png" "$TMP/s16_slots_$shot.png" || same16=0; done
check "16 ui with bindless textures and with 8 slots, same pixels (blurs, every step)" "[[ $same16 == 1 ]]"
check "16 each step changes the picture" "! cmp -s $TMP/s16_1_menu.png $TMP/s16_1_dropdown.png && ! cmp -s $TMP/s16_1_drop.png $TMP/s16_1_docked.png && ! cmp -s $TMP/s16_1_docked.png $TMP/s16_1_floated.png && ! cmp -s $TMP/s16_1_floated.png $TMP/s16_1_table.png"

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

# 17: the same UI as a game menu with its own skin, driven by a gamepad only (focus moves skipping a disabled
# button, south presses, the shoulders switch tabs, the d-pad moves a slider, east goes back).
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  sed "s#SHOT#$TMP/s17_$i#" tests/automation/17_game_ui.ekin > "$TMP/17_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/17_$i.ekin" "$OUT/17_game_ui" > "$TMP/17_$i.log" 2>&1
done
check "17 game ui runs clean" "[[ -s $TMP/s17_1_closed.png ]] && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/17_1.log"
same17=1
for shot in main down settings audio slider credits keyboard typed closed; do cmp -s "$TMP/s17_1_$shot.png" "$TMP/s17_2_$shot.png" || same17=0; done
check "17 game ui on 1 and all lanes, same pixels (every step)" "[[ $same17 == 1 ]]"
check "17 each pad step changes the picture" "! cmp -s $TMP/s17_1_main.png $TMP/s17_1_down.png && ! cmp -s $TMP/s17_1_settings.png $TMP/s17_1_audio.png && ! cmp -s $TMP/s17_1_audio.png $TMP/s17_1_slider.png && ! cmp -s $TMP/s17_1_keyboard.png $TMP/s17_1_typed.png && ! cmp -s $TMP/s17_1_typed.png $TMP/s17_1_closed.png"

# 21: the UI for apps: a chart's tooltip, a segmented range, the command palette filtering and
# choosing, a calendar day, toasts that leave on game time, the light theme, a modal with typed text.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  sed "s#SHOT#$TMP/s21_$i#" tests/automation/21_ui_apps.ekin > "$TMP/21_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/21_$i.ekin" "$OUT/21_ui_apps" > "$TMP/21_$i.log" 2>&1
done
check "21 ui apps runs clean" "[[ -s $TMP/s21_1_h.png ]] && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/21_1.log"
same21=1
for shot in a b c d e f g h; do cmp -s "$TMP/s21_1_$shot.png" "$TMP/s21_2_$shot.png" || same21=0; done
check "21 ui apps on 1 and all lanes, same pixels (every step)" "[[ $same21 == 1 ]]"
check "21 each step changes the picture" "! cmp -s $TMP/s21_1_a.png $TMP/s21_1_b.png && ! cmp -s $TMP/s21_1_b.png $TMP/s21_1_c.png && ! cmp -s $TMP/s21_1_c.png $TMP/s21_1_d.png && ! cmp -s $TMP/s21_1_d.png $TMP/s21_1_e.png && ! cmp -s $TMP/s21_1_e.png $TMP/s21_1_f.png && ! cmp -s $TMP/s21_1_f.png $TMP/s21_1_g.png && ! cmp -s $TMP/s21_1_g.png $TMP/s21_1_h.png"

# 21: copy in one field and paste in another (Ctrl+C, Ctrl+V through the window system's clipboard). The
# pasted text once came from memory the frame had already freed: the sanitizers stop such a run.
printf '%s\n' '0 resize 1440 900' '0 scale 1' '2 click left 110 190' '10 click left 420 349' '12 key_down LEFT_CTRL' \
  '13 key A' '15 key C' '16 key_up LEFT_CTRL' '20 click left 420 426' '22 key_down LEFT_CTRL' '23 key A' '25 key V' \
  '26 key_up LEFT_CTRL' "40 screenshot \"$TMP/s21_paste.png\"" '41 quit' > "$TMP/21_paste.ekin"
EK_HEADLESS=1 EK_REPLAY="$TMP/21_paste.ekin" "$OUT/21_ui_apps" > "$TMP/21_paste.log" 2>&1
check "21 copy and paste between fields runs clean" "[[ -s $TMP/s21_paste.png ]] && ! grep -qiE 'error|sanitizer' $TMP/21_paste.log"

# 22: motion: Write, shape and text morphs, staggered steps, the easing gallery, all from one
# timeline on game time; then pause and back to the start.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  sed "s#SHOT#$TMP/s22_$i#" tests/automation/22_motion.ekin > "$TMP/22_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/22_$i.ekin" "$OUT/22_motion" > "$TMP/22_$i.log" 2>&1
done
check "22 motion runs clean" "[[ -s $TMP/s22_1_g.png ]] && ! grep -qiE 'error|validation|sanitizer|warn' $TMP/22_1.log"
same22=1
for shot in a b c d e f g; do cmp -s "$TMP/s22_1_$shot.png" "$TMP/s22_2_$shot.png" || same22=0; done
check "22 motion on 1 and all lanes, same pixels (every moment)" "[[ $same22 == 1 ]]"
check "22 each moment differs" "! cmp -s $TMP/s22_1_a.png $TMP/s22_1_b.png && ! cmp -s $TMP/s22_1_c.png $TMP/s22_1_d.png && ! cmp -s $TMP/s22_1_e.png $TMP/s22_1_f.png && ! cmp -s $TMP/s22_1_f.png $TMP/s22_1_g.png"

# Video capture (offline replay): deterministic .mp4 (H.264 + AAC-LC), .mov (H.264 + PCM) and .y4m on 1 vs all lanes.
printf '%s\n' '0 resize 320 180' '0 scale 1' '0 dt 0.033333335' '10 quit' > "$TMP/cap_short.ekin"
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  EK_LANES=$lanes EK_HEADLESS=1 EK_CAPTURE="$TMP/cap_$i.mp4" EK_REPLAY="$TMP/cap_short.ekin" "$OUT/22_motion" > "$TMP/cap_mp4_$i.log" 2>&1
done
check "video capture (.mp4 H.264+AAC) runs clean" "[[ -s $TMP/cap_1.mp4 ]] && ! grep -qiE 'error|validation|sanitizer' $TMP/cap_mp4_1.log"
check "video capture (.mp4) on 1 and all lanes, same bytes" "cmp -s $TMP/cap_1.mp4 $TMP/cap_2.mp4"
EK_HEADLESS=1 EK_CAPTURE="$TMP/cap.mov" EK_CAPTURE_SIZE=320x180 EK_REPLAY=tests/automation/13_audio.ekin "$OUT/13_audio" > "$TMP/cap_mov.log" 2>&1
check "video capture (.mov H.264+PCM with audio) runs clean" "[[ -s $TMP/cap.mov ]] && ! grep -qiE 'error|validation|sanitizer' $TMP/cap_mov.log"
EK_HEADLESS=1 EK_CAPTURE="$TMP/cap.y4m" EK_REPLAY="$TMP/cap_short.ekin" "$OUT/22_motion" > "$TMP/cap_y4m.log" 2>&1
check "video capture (.y4m raw) runs clean" "[[ -s $TMP/cap.y4m ]] && head -c 9 $TMP/cap.y4m | grep -q 'YUV4MPEG2'"
if command -v ffmpeg >/dev/null 2>&1; then
  check "video capture (.mp4) decodes cleanly with ffmpeg" "ffmpeg -v error -i $TMP/cap_1.mp4 -f null -"
  check "video capture (.mov) decodes cleanly with ffmpeg" "ffmpeg -v error -i $TMP/cap.mov -f null -"
fi

# 23: live capture sample runs clean headless (and captures cleanly via EK_CAPTURE).
EK_HEADLESS=1 EK_QUIT_AFTER=15 EK_CAPTURE="$TMP/s23.mp4" "$OUT/23_live_capture" > "$TMP/23.log" 2>&1
check "23 live capture sample runs clean" "[[ -s $TMP/s23.mp4 ]] && ! grep -qiE 'error|validation|sanitizer' $TMP/23.log"

# 24: video playback (pl_mpeg MPEG-1 + MP2): deterministic pixels across 1 and all lanes, advances over time.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  printf '%s\n' '0 resize 800 450' '0 scale 1' '0 dt 0.033333335' "5 screenshot \"$TMP/s24_${i}_a.png\"" "45 screenshot \"$TMP/s24_${i}_b.png\"" '46 quit' > "$TMP/24_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/24_$i.ekin" "$OUT/24_video" > "$TMP/24_$i.log" 2>&1
done
check "24 video playback runs clean" "[[ -s $TMP/s24_1_b.png ]] && ! grep -qiE 'error|validation|sanitizer' $TMP/24_1.log"
check "24 video playback on 1 and all lanes, same pixels" "cmp -s $TMP/s24_1_a.png $TMP/s24_2_a.png && cmp -s $TMP/s24_1_b.png $TMP/s24_2_b.png"
check "24 video playback advances frames" "! cmp -s $TMP/s24_1_a.png $TMP/s24_1_b.png"

# 25: math typesetting (Latin Modern Math through the MATH table, TeX's layout), formula morphs, shape <-> text <->
# formula morphs, a 3D mesh morph, the LaTeX studio.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  sed "s#SHOT#$TMP/s25_$i#" tests/automation/25_latex.ekin > "$TMP/25_$i.ekin"
  EK_LANES=$lanes EK_HEADLESS=1 EK_REPLAY="$TMP/25_$i.ekin" "$OUT/25_latex" > "$TMP/25_$i.log" 2>&1
done
check "25 math runs clean" "[[ -s $TMP/s25_1_f.png ]] && ! grep -qiE 'error|validation|sanitizer|warn|fatal' $TMP/25_1.log"
same25=1
for shot in a b c d e f; do cmp -s "$TMP/s25_1_$shot.png" "$TMP/s25_2_$shot.png" || same25=0; done
check "25 math on 1 and all lanes, same pixels (every step)" "[[ $same25 == 1 ]]"
check "25 each step changes the picture" "! cmp -s $TMP/s25_1_a.png $TMP/s25_1_b.png && ! cmp -s $TMP/s25_1_c.png $TMP/s25_1_d.png && ! cmp -s $TMP/s25_1_e.png $TMP/s25_1_f.png"

# 26: the DSP kit. The synthesizer, its effects and the sequencer mix to the same samples on 1 and all lanes; a flood
# of voices gives way to each other and not to the synthesizer; a take is saved as MP3.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  sed "s#SHOT#$TMP/s26_$i#" tests/automation/26_synth.ekin > "$TMP/26_$i.ekin"
  EK_LANES=$lanes EK_SAVE_DIR="$TMP/save26_$i" EK_HEADLESS=1 EK_AUDIO_DUMP="$TMP/a26_$i.wav" EK_REPLAY="$TMP/26_$i.ekin" "$OUT/26_synth" > "$TMP/26_$i.log" 2>&1
done
check "26 synth runs clean" "[[ -s $TMP/s26_1_b.png ]] && ! grep -qiE 'error|validation|sanitizer|fatal|warn. ui' $TMP/26_1.log"
check "26 synth on 1 and all lanes, same samples, pixels and MP3" "[[ -s $TMP/a26_1.wav && -s $TMP/save26_1/take.mp3 ]] && cmp -s $TMP/a26_1.wav $TMP/a26_2.wav && cmp -s $TMP/s26_1_a.png $TMP/s26_2_a.png && cmp -s $TMP/s26_1_b.png $TMP/s26_2_b.png && cmp -s $TMP/save26_1/take.mp3 $TMP/save26_2/take.mp3"
check "26 silence, a chord, the sequencer, silence" "python3 -I tests/automation/wav_levels.py $TMP/a26_1.wav 0.0:0.1:silent 0.75:1.1:loud 1.6:1.7:loud 7.0:7.3:silent"
check "26 the flood fills the voices and no more" "grep -q '255 of 300 voices started' $TMP/26_1.log"
check "26 the sequencer goes on after the flood (the synthesizer's voice was the first to give way)" "python3 -I tests/automation/wav_levels.py $TMP/a26_1.wav 3.4:4.0:sounding"

# apps/recorder: the null input's silence recorded, selected, cropped, played and saved as WAV under a home of its own
# (Music/Recordings, made on the way); Ctrl+Q quits.
mkdir -p "$TMP/home_rec"
sed "s#SHOT#$TMP/srec#" tests/automation/recorder.ekin > "$TMP/rec.ekin"
HOME="$TMP/home_rec" XDG_CONFIG_HOME= EK_SAVE_DIR="$TMP/save_rec" EK_LANES=2 EK_FPS=60 EK_HEADLESS=1 EK_REPLAY="$TMP/rec.ekin" "$OUT/recorder" > "$TMP/rec.log" 2>&1
status=$?
rec_wav=$(ls "$TMP"/home_rec/Music/Recordings/recording-*.wav 2>/dev/null | head -1)
check "recorder runs clean and quits on Ctrl+Q" "[[ $status == 0 && -s $TMP/srec_saved.png ]] && ! grep -qiE 'error|validation|sanitizer|fatal' $TMP/rec.log"
check "recorder saves the crop as a mono 48 kHz WAV in Music/Recordings" "[[ -n '$rec_wav' ]] && python3 -I -c 'import wave,sys; w=wave.open(sys.argv[1]); sys.exit(not (w.getnchannels() == 1 and w.getframerate() == 48000 and 0 < w.getnframes() < 48000))' '$rec_wav'"

# 27: the image editor. The same pixels and the same files on 1 and all lanes (filters, resizes and blends split rows
# across lanes); filters and adjustments seen live, Esc putting the layer back; undo, redo and the history; the
# document made again from inside the frame (turn, crop, new, the example, drops: once a crash); every export written
# and readable; the window read back into a layer; the GIF written dropped back as layers.
for i in 1 2; do
  lanes=$([[ $i == 1 ]] && echo 1 || echo "$ALL")
  sed -e "s#SHOT#$TMP/s27_$i#" -e "s#SAVEDIR#$TMP/save27_$i#" tests/automation/27_image_editor.ekin > "$TMP/27_$i.ekin"
  EK_LANES=$lanes EK_SAVE_DIR="$TMP/save27_$i" EK_HEADLESS=1 EK_REPLAY="$TMP/27_$i.ekin" "$OUT/27_image_editor" > "$TMP/27_$i.log" 2>&1
done
shots27="f0 f1 preblur blur esc a b undone c opened turned cropped dropped diff d gif"
check "27 image editor runs clean" "[[ -s $TMP/s27_1_gif.png ]] && ! grep -qiE 'error|validation|sanitizer|fatal|warn' $TMP/27_1.log"
same27=1
for f in $shots27; do cmp -s "$TMP/s27_1_$f.png" "$TMP/s27_2_$f.png" || same27=0; done
for f in image.png layers.gif sheet.png; do [[ -s $TMP/save27_1/$f ]] && cmp -s "$TMP/save27_1/$f" "$TMP/save27_2/$f" || same27=0; done
check "27 image editor on 1 and all lanes, same pixels and files" "[[ $same27 == 1 ]]"
check "27 undo and redo, the history, and the capture change the picture" "! cmp -s $TMP/s27_1_c.png $TMP/s27_1_undone.png && ! cmp -s $TMP/s27_1_c.png $TMP/s27_1_opened.png && ! cmp -s $TMP/s27_1_c.png $TMP/s27_1_d.png && grep -q 'the window, 1400x860, as a layer' $TMP/27_1.log"
check "27 new documents: turned, cropped, a dropped PNG, the dropped GIF" "! cmp -s $TMP/s27_1_turned.png $TMP/s27_1_cropped.png && ! cmp -s $TMP/s27_1_cropped.png $TMP/s27_1_dropped.png && ! cmp -s $TMP/s27_1_d.png $TMP/s27_1_gif.png"
if command -v ffmpeg >/dev/null 2>&1; then
  canvas27() { ffmpeg -v error -i "$1" -vf crop=800:750:295:70 -f md5 - 2>/dev/null; }
  check "27 a filter shows as soon as it is picked, an adjustment too; Esc puts the layer back" "[[ \$(canvas27 $TMP/s27_1_f0.png) != \$(canvas27 $TMP/s27_1_f1.png) && \$(canvas27 $TMP/s27_1_preblur.png) == \$(canvas27 $TMP/s27_1_esc.png) && \$(canvas27 $TMP/s27_1_esc.png) != \$(canvas27 $TMP/s27_1_a.png) ]]"
  check "27 exports decode with ffmpeg" "ffmpeg -v error -i $TMP/save27_1/layers.gif -f null - && ffmpeg -v error -i $TMP/save27_1/sheet.png -f null -"
fi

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

# Native Wayland, on a headless Weston when it is installed (nothing shows): the default on a Wayland session; the
# window opens and presents, a replay gives the headless run's pixels, a scaled output doubles the window's pixels
# from the first frame, and libdecor draws the title bar where it is installed (Weston has no xdg-decoration), else
# ours does. RenderDoc's layer hides VK_KHR_wayland_surface (X11 would be picked), so it is off for these runs.
if command -v weston >/dev/null 2>&1; then
  wl_run() { # wl_run WESTON_ARGS -- CMD...: CMD against a fresh headless Weston
    local args=() sock="ek-check-$$"
    while [[ $1 != -- ]]; do args+=("$1"); shift; done
    shift
    weston --backend=headless --renderer=gl --socket=$sock --width=1280 --height=800 --idle-time=0 "${args[@]}" \
      > "$TMP/weston.log" 2>&1 &
    local pid=$!
    for _ in $(seq 100); do grep -q "launching '.*weston-desktop-shell'" "$TMP/weston.log" && break; sleep 0.1; done
    sleep 0.3
    WAYLAND_DISPLAY=$sock VK_LOADER_LAYERS_DISABLE='*renderdoc*' "$@"
    local status=$?
    kill $pid 2>/dev/null
    wait $pid 2>/dev/null
    return $status
  }
  sed "s#SHOT#$TMP/wl05.png#" tests/automation/05_shapes.ekin > "$TMP/wl05.ekin"
  EK_LANES=1 EK_REPLAY="$TMP/wl05.ekin" wl_run -- "$OUT/05_shapes" > "$TMP/wl05.log" 2>&1
  check "wayland: 05 opens a native window on Weston (the default) and its replay ends clean" "grep -q 'window system: wayland' $TMP/wl05.log && grep -q 'replay finished after frame 119' $TMP/wl05.log && ! grep -qiE 'error|validation|sanitizer' $TMP/wl05.log"
  check "wayland: the replay's pixels are the headless run's" "[[ -s $TMP/wl05.png ]] && cmp -s $TMP/wl05.png $TMP/shot1.png"
  EK_LANES=2 EK_QUIT_AFTER=30 wl_run --scale=2 -- "$OUT/05_shapes" > "$TMP/wl05s.log" 2>&1
  check "wayland: an output at scale 2 makes the window 2560x1440 from its first frame" "[[ \$(grep -m1 'swapchain ' $TMP/wl05s.log) == *'swapchain 2560x1440'* ]] && ! grep -qiE 'error|sanitizer' $TMP/wl05s.log"
  if [[ -e /usr/lib/libdecor-0.so.0 || -e /usr/lib/x86_64-linux-gnu/libdecor-0.so.0 || -e /usr/lib64/libdecor-0.so.0 ]]; then
    check "wayland: libdecor draws the title bar where the compositor draws none" "grep -q 'title bar by libdecor' $TMP/wl05.log"
  fi
  EK_LIBDECOR=0 EK_LANES=2 EK_QUIT_AFTER=30 wl_run -- "$OUT/16_ui" > "$TMP/wl16.log" 2>&1
  check "wayland: without libdecor, our own title bar" "grep -q 'title bar by ek' $TMP/wl16.log && ! grep -qiE 'error|sanitizer' $TMP/wl16.log"
fi

# A broken script fails the run.
printf '0 key_down A\n5 jump\n' > "$TMP/bad.ekin"
EK_HEADLESS=1 EK_REPLAY="$TMP/bad.ekin" "$OUT/05_shapes" > "$TMP/bad.log" 2>&1
status=$?
check "a bad script exits 1 and names the line" "[[ $status == 1 ]] && grep -q 'line 2: unknown command' $TMP/bad.log"

[[ $failed == 0 ]] && echo "all automation checks passed"
exit "$failed"
