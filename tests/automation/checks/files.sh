# Sourced by ../run.sh: saves, reflection, pads, sound, networking, memory.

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

# 30: networking. One process hosts and joins itself; then two processes, the joiner reading the host's code from a
# file, send messages of every size and check their echoes.
EK_HEADLESS=1 EK_LANES=2 timeout 60 "$OUT/30_network" --self-test > "$TMP/30_self.log" 2>&1
check "30 hosts and joins itself: every message back whole, a wrong secret turned away" "grep -q 'self test passed' $TMP/30_self.log && ! grep -qiE 'error|sanitizer' $TMP/30_self.log"
EK_HEADLESS=1 EK_LANES=2 timeout 60 "$OUT/30_network" --host --code-out "$TMP/30.code" > "$TMP/30_host.log" 2>&1 &
host_pid=$!
for _ in $(seq 100); do [[ -s $TMP/30.code ]] && break; sleep 0.1; done
EK_HEADLESS=1 EK_LANES=2 timeout 60 "$OUT/30_network" --code-in "$TMP/30.code" --echo 300 > "$TMP/30_join.log" 2>&1
wait $host_pid
check "30 two processes: a joiner with the code, 300 messages echoed, the host sees it leave" "grep -q 'echo test passed: 300' $TMP/30_join.log && grep -q 'player 1 left; 300 messages' $TMP/30_host.log && ! grep -qiE 'error|sanitizer' $TMP/30_host.log $TMP/30_join.log"
# Another version of the program is told so; the next joiner is served.
EK_HEADLESS=1 EK_LANES=2 timeout 60 "$OUT/30_network" --host --code-out "$TMP/30_v.code" > "$TMP/30_v_host.log" 2>&1 &
host_pid=$!
for _ in $(seq 100); do [[ -s $TMP/30_v.code ]] && break; sleep 0.1; done
EK_HEADLESS=1 EK_LANES=2 timeout 20 "$OUT/30_network" --code-in "$TMP/30_v.code" --echo 5 --protocol 1 > "$TMP/30_v_other.log" 2>&1
EK_HEADLESS=1 EK_LANES=2 timeout 20 "$OUT/30_network" --code-in "$TMP/30_v.code" --echo 5 > "$TMP/30_v_join.log" 2>&1
wait $host_pid
check "30 a joiner that speaks another version is turned away and knows why" "grep -q 'the host runs another version' $TMP/30_v_other.log && grep -q 'turned away a joiner' $TMP/30_v_host.log && grep -q 'echo test passed: 5' $TMP/30_v_join.log && ! grep -qiE 'error|sanitizer' $TMP/30_v_host.log $TMP/30_v_other.log $TMP/30_v_join.log"
# Again with 16 connections (all a host has) that never say a word.
EK_HEADLESS=1 EK_LANES=2 timeout 60 "$OUT/30_network" --host --code-out "$TMP/30_s.code" > "$TMP/30_s_host.log" 2>&1 &
host_pid=$!
for _ in $(seq 100); do [[ -s $TMP/30_s.code ]] && break; sleep 0.1; done
python3 -I tests/automation/silent.py "$(grep -oE 'hosting at [0-9.:]+' "$TMP/30_s_host.log" | cut -d' ' -f3)" 16 > "$TMP/30_silent.log" 2>&1 &
silent_pid=$!
for _ in $(seq 50); do grep -q ready "$TMP/30_silent.log" && break; sleep 0.1; done
sleep 0.5
EK_HEADLESS=1 EK_LANES=2 timeout 20 "$OUT/30_network" --code-in "$TMP/30_s.code" --echo 50 > "$TMP/30_s_join.log" 2>&1
kill $silent_pid; wait $host_pid
check "30 silent connections in every slot: a joiner with the code still gets in" "grep -q ready $TMP/30_silent.log && grep -q 'echo test passed: 50' $TMP/30_s_join.log && ! grep -qiE 'error|sanitizer' $TMP/30_s_host.log $TMP/30_s_join.log"

# 36: the inspector's changes saved, undone, pasted back and loaded; the next launch has them; a damaged save changes nothing.
sed "s#SHOT#$TMP/s36#" tests/automation/36_reflect.ekin > "$TMP/36.ekin"
EK_SAVE_DIR="$TMP/saves36" EK_LANES=2 EK_HEADLESS=1 EK_REPLAY="$TMP/36.ekin" "$OUT/36_reflect" > "$TMP/36.log" 2>&1
check "36 a slider dragged in the inspector, saved, undone, pasted and loaded" "[[ \$(grep -oE '(saved|copied|undone|pasted|loaded): Front garden, [0-9]+ flowers, the first [0-9]+' $TMP/36.log | sed -E 's/:.*first//' | tr '\n' ' ') =~ ^saved\ ([0-9]+)\ copied\ ([0-9]+)\ undone\ 90\ pasted\ ([0-9]+)\ undone\ 90\ loaded\ ([0-9]+)\ \$ && \${BASH_REMATCH[1]} -gt 100 && \${BASH_REMATCH[1]} == \${BASH_REMATCH[3]} && \${BASH_REMATCH[1]} == \${BASH_REMATCH[4]} ]] && ! grep -qiE '\[error\]|sanitizer|runtime error' $TMP/36.log"
EK_SAVE_DIR="$TMP/saves36" EK_HEADLESS=1 EK_QUIT_AFTER=10 "$OUT/36_reflect" > "$TMP/36_2.log" 2>&1
check "36 the next launch has the garden, with the fifth flower" "grep -q 'loaded: Front garden, 5 flowers' $TMP/36_2.log"
printf 'x' | dd of="$TMP/saves36/garden" bs=1 seek=200 conv=notrunc 2>/dev/null
EK_SAVE_DIR="$TMP/saves36" EK_HEADLESS=1 EK_QUIT_AFTER=10 "$OUT/36_reflect" > "$TMP/36_3.log" 2>&1
check "36 a damaged save is refused and nothing is half read" "grep -q 'the save is damaged: Front garden, 4 flowers' $TMP/36_3.log && ! grep -qiE 'sanitizer|runtime error' $TMP/36_3.log"

# Textures freed while the frame being recorded uses them would lose the device.
EK_HEADLESS=1 EK_LANES=2 timeout 60 "$OUT/test_unload" > "$TMP/unload.log" 2>&1
check "1500 textures written, drawn and unloaded in one frame, three times" "[[ $(grep -c '1500 textures written' "$TMP/unload.log") == 3 ]] && ! grep -qiE '\[error\]|\[fatal\]|sanitizer' $TMP/unload.log"
