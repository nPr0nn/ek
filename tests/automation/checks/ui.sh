# Sourced by ../run.sh: vector shapes and the UI.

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
other16=""
for shot in menu dropdown color nav drop docked floated table; do cmp -s "$TMP/s16_1_$shot.png" "$TMP/s16_2_$shot.png" || other16+=" $shot"; done
check "16 ui on 1 and all lanes, same pixels (every step${other16:+; not in$other16})" "[[ ! '$other16' ]]"
sed "s#SHOT#$TMP/s16_slots#" tests/automation/16_ui.ekin > "$TMP/16_slots.ekin"
rm -rf "$TMP/saves16"
EK_BINDLESS=0 EK_SAVE_DIR="$TMP/saves16" EK_LANES=$ALL EK_HEADLESS=1 EK_REPLAY="$TMP/16_slots.ekin" "$OUT/16_ui" > "$TMP/16_slots.log" 2>&1
same16=1
for shot in menu dropdown color nav drop docked floated table; do cmp -s "$TMP/s16_1_$shot.png" "$TMP/s16_slots_$shot.png" || same16=0; done
check "16 ui with bindless textures and with 8 slots, same pixels (blurs, every step)" "[[ $same16 == 1 ]]"
check "16 each step changes the picture" "! cmp -s $TMP/s16_1_menu.png $TMP/s16_1_dropdown.png && ! cmp -s $TMP/s16_1_drop.png $TMP/s16_1_docked.png && ! cmp -s $TMP/s16_1_docked.png $TMP/s16_1_floated.png && ! cmp -s $TMP/s16_1_floated.png $TMP/s16_1_table.png"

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
