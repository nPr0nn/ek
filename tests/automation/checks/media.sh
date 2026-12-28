# Sourced by ../run.sh: motion, video, math, the image editor.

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
