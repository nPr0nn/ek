#!/usr/bin/env bash
# Checks of the builder (ek/builder), on copies of two small projects: a plain
# C one without the engine, and a game with its own build.c.
#
#   tests/builder/run.sh            exit status = failed checks
set -uo pipefail
cd "$(dirname "$0")"
REPO=$(cd ../.. && pwd)
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
failed=0
check() { if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; failed=$((failed + 1)); fi; }
steps() { grep -oE '[0-9]+ of [0-9]+ steps' "$TMP/log" | tail -1; }
run() { ./build "$@" > "$TMP/log" 2>&1; }

# --- a plain C project: only the builder and sp.h ---
mkdir -p "$TMP/plain dir/ek/_vendors" # the space is on purpose
cp -r plain/. "$TMP/plain dir/"
cp -r "$REPO/ek/builder" "$TMP/plain dir/ek/"
cp -r "$REPO/ek/_vendors/sp" "$TMP/plain dir/ek/_vendors/"
cd "$TMP/plain dir"
check "bootstraps with no flags" "clang build.c -o build"
run; check "builds everything" "[[ \$(steps) == '7 of 7 steps' && -x out/linux/hello ]]"
run; check "then has nothing to do" "[[ \$(steps) == '0 of 7 steps' ]]"
touch src/*; run; check "touched files change nothing" "[[ \$(steps) == '0 of 7 steps' ]]"
check "run passes arguments and the exit code" '[[ "$(./build run hello a -b 2>/dev/null | tail -1)" == "hello v1 a -b" ]] && ! ./build run hello 1 2 3 > /dev/null 2>&1'
check "-- gives the program every argument" '[[ "$(./build run hello -- -v 2>/dev/null | tail -1)" == "hello v1 -v" ]]'
check "run works from another folder" '(cd src && [[ "$(../build run hello 2>/dev/null | tail -1)" == "hello v1" ]])'
echo '#define VERSION "2"' > src/version.in
run; check "a generated header rebuilds what includes it" "[[ \$(steps) == '3 of 7 steps' ]] && ./out/linux/hello | grep -q v2"
echo '// more' >> src/greet.h
run; check "a header rebuilds what includes it" "grep -q 'compile src/greet.c' $TMP/log && grep -q 'compile src/main.c' $TMP/log"
echo '#define VERSION "3"' > src/version.in
run; printf '#error no\n' >> src/check.c
run; code=$?; check "a compile error fails the build and is shown" "[[ $code != 0 ]] && grep -q 'error: no' $TMP/log"
run; check "and is tried again" "grep -q 'error: no' $TMP/log"
sed -i '$ d' src/check.c
run; check "and then works" "[[ -x out/linux/check ]] && ! grep -q error: $TMP/log"
check "test runs the tests" './build test 2>&1 | grep -q "check passed"'
echo 'junk' > out/linux/hello
run -v; check "an output something else changed is made again" "grep -q 'something else changed the output' $TMP/log && ./out/linux/hello | grep -q v3"
rm out/linux/hello
run; check "a missing output too" "[[ -x out/linux/hello ]]"
run -loud hello; check "a flag of the project's own" "./out/linux/hello | grep -q '!'"
./build say one two > "$TMP/log" 2>&1; check "a command of the project's own" "[[ $? == 7 ]] && grep -q 'said two' $TMP/log"
run clean -verification; run -release verified x; code=$?; check "a command runs again in the mode it needs" "[[ $code == 5 && -x out/linux-verification/hello && -s out/linux-verification/gen/version.h ]]"
run -nope; code=$?; check "an unknown option is refused" "[[ $code == 2 ]] && grep -q 'no option called -nope' $TMP/log"
run nope; check "an unknown name too" "grep -q 'no command or program called nope' $TMP/log"
run -relaese; check "and the right one suggested" "grep -q 'did you mean -release?' $TMP/log"
run run helo; check "for a program's name too" "grep -q 'did you mean hello?' $TMP/log"
run rnu hello; check "and a command's" "grep -q 'did you mean run?' $TMP/log"
run run; check "run without a name runs the only program" "grep -q 'Running hello' $TMP/log"
run test hello; check "test says what isn't one" "grep -q \"hello isn't a test\" $TMP/log"
run clean -tsan; check "clean with nothing to clean says so" "grep -q 'Already clean' $TMP/log"
run -web hello; code=$?; check "a program that has no web build says so" "[[ $code == 1 ]] && grep -q 'this machine only' $TMP/log"
run run hello; check "run says how the program went" "grep -q 'Running hello' $TMP/log && grep -q 'hello finished' $TMP/log"
run run hello 1 2 3; check "and when it didn't go well" "grep -q 'hello ended with exit code' $TMP/log"
run help; check "help lists the project's own commands and options" "grep -q 'says what it is given' $TMP/log && grep -q -- '-loud' $TMP/log"
run list; check "list lists" "grep -q hello $TMP/log"
PATH=/nowhere "$PWD/build" hello > "$TMP/log" 2>&1; check "no clang: says so" "grep -q 'needs clang' $TMP/log"
for args in "" hello "run hello" test list help clean "clean all" nope -nope "run nope" "-j"; do
  run $args; check "./build $args says something" "[[ -s $TMP/log ]]"
done
run
run -verification; check "modes have their own folders" "[[ -x out/linux-verification/hello && -x out/linux/hello ]]"
sed -i 's/return 7/return 9/' build.c
./build say > "$TMP/log" 2>&1; check "rebuilds itself when build.c changes" "[[ $? == 9 ]] && grep -q 'Rebuilding build' $TMP/log"
echo '// more' >> ek/builder/ek_build_util.c
./build say > "$TMP/log" 2>&1; check "and when the builder does" "grep -q 'Rebuilding build' $TMP/log"
cp build.c ok.c; echo '#error broken' >> build.c
run; check "a broken build.c says so" "grep -q 'so nothing was built' $TMP/log"
cp ok.c build.c; run; check "and recovers" "grep -q steps $TMP/log"
# Interrupted: a step that had started runs again, though its inputs are what they were.
echo '// slow' >> src/greet.c; printf 'X out/linux/obj/greet/src_greet.c.o\n' >> out/linux/build.txt
sed -i '$ d' src/greet.c
run -v; check "an interrupted step runs again" "grep -q \"didn't finish\" $TMP/log"
run clean; check "clean removes the build" "[[ ! -e out/linux && -e out/linux-verification ]]"
if command -v gcc > /dev/null; then
  run -cc gcc; check "builds with -cc gcc" "[[ \$(steps) == '7 of 7 steps' ]] && ./out/linux/hello | grep -q v3"
  run -cc gcc; check "and is up to date with -cc gcc" "[[ \$(steps) == '0 of 7 steps' ]]"
fi
run clean all; check "clean all removes them all" "[[ ! -e out/linux-verification && ! -e out/linux ]]"

# --- a game with its own build.c, linking the engine ---
mkdir "$TMP/game"; cp -r "$REPO/tests/builder/game/." "$TMP/game/"; ln -s "$REPO/ek" "$TMP/game/ek"
cd "$TMP/game"
check "a game's build bootstraps" "clang build.c -o build"
EK_HEADLESS=1 EK_LANES=2 EK_QUIT_AFTER=5 ./build run > "$TMP/log" 2>&1
check "run needs no name with one game, and it reads its data" "[[ $? == 0 ]] && grep -q 'read 5 bytes' $TMP/log"
check "cooks the game's glTF assets into its data" "[[ -s out/linux/data/mygame/triangle.ekmodel && -x out/tools/ek_cook ]]"
run; check "nothing left to do" "[[ \$(steps) =~ ^0\ of ]]"
run -web; check "builds for the web" "[[ -s out/web/mygame.wasm && -s out/web/mygame-st.wasm && \$(cat out/web/samples.txt) == mygame ]]"
cp "$REPO/samples/02_triangle/triangle.bento" game/
run; check "a .bento shader compiles with ek_shaderc" "[[ -x out/tools/ek_shaderc ]] && od -A n -t x4 -N 4 out/linux/data/triangle.spv | grep -q 50534b45"
run -web; check "and to WGSL for the web" "[[ \$? == 0 ]] && grep -q '@vertex' out/web/data/triangle.wgsl"
cp "$REPO/samples/02_triangle/triangle.slang" game/
run; check "a shader in both languages is Bento's" "od -A n -t x4 -N 4 out/linux/data/triangle.spv | grep -q 50534b45"
if [[ -x $REPO/tools/bin/slangc || ${SLANGC:-} ]] || command -v slangc >/dev/null 2>&1; then
  run -slang; check "and Slang's with -slang" "[[ \$? == 0 ]] && od -A n -t x4 -N 4 out/linux/data/triangle.spv | grep -q 07230203"
else
  echo "skip Slang's with -slang (no slangc)"
fi
SLANGC=/nowhere/slangc run; check "a build with no Slang to compile needs no slangc" "[[ \$? == 0 ]]"
SLANGC=/nowhere/slangc run -slang; check "one with Slang says slangc is missing" "[[ \$? != 0 ]] && grep -q 'needs /nowhere/slangc' $TMP/log"
rm game/triangle.bento game/triangle.slang
cp "$REPO/tests/builder/data/tint.bento" game/
run; check "a .bento that says Ek.Bindless builds both variants" "[[ -s out/linux/data/tint.spv && -s out/linux/data/tint_bindless.spv ]] && ! cmp -s out/linux/data/tint.spv out/linux/data/tint_bindless.spv"
run -web; check "and the web only the bound one, as WGSL" "[[ -s out/web/data/tint.wgsl && ! -e out/web/data/tint_bindless.wgsl ]]"
rm game/tint.bento
if command -v gcc > /dev/null; then
  run -cc gcc -web; check "refuses -cc gcc for web" "[[ \$? != 0 ]] && grep -q 'need clang' $TMP/log"
  EK_HEADLESS=1 EK_LANES=2 EK_QUIT_AFTER=5 ./build run -cc gcc > "$TMP/log" 2>&1
  check "a game builds and runs with -cc gcc" "[[ \$? == 0 ]] && grep -q 'read 5 bytes' $TMP/log"
fi
if [[ -d /usr/include/wine/windows || -d /usr/include/wine/wine/windows ]]; then
  run -windows; check "builds for Windows" "[[ -s out/windows/mygame.exe ]]"
  if command -v llvm-readobj > /dev/null; then
    llvm-readobj --coff-resources --file-headers out/windows/mygame.exe > "$TMP/res" 2>&1
    check "the game's Windows options: icon, version, GUI program" "grep -q 'Type: ICON' $TMP/res && grep -q 'Type: GROUP_ICON' $TMP/res && grep -q 'IMAGE_SUBSYSTEM_WINDOWS_GUI' $TMP/res && strings -el out/windows/mygame.exe | grep -q 'My Game' && strings -el out/windows/mygame.exe | grep -q '1.2.3'"
    run -windows -arm64; check "builds for Windows on ARM" "llvm-readobj --file-headers out/windows-arm64/mygame.exe | grep -q 'ARM64'"
    run run -windows -arm64; check "and says it can't run here" "grep -q \"this machine can't run it\" $TMP/log"
  fi
fi

if (( failed )); then echo "$failed checks failed"; else echo "all builder checks passed"; fi
exit $failed
