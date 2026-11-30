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
steps() { tail -1 "$TMP/log" | grep -oE '[0-9]+ of [0-9]+ steps' || tail -1 "$TMP/log"; }
run() { ./build "$@" > "$TMP/log" 2>&1; }

# --- a plain C project: only the builder and sp.h ---
mkdir -p "$TMP/plain dir/ek/vendors" # the space is on purpose
cp -r plain/. "$TMP/plain dir/"
cp -r "$REPO/ek/builder" "$TMP/plain dir/ek/"
cp -r "$REPO/ek/vendors/sp" "$TMP/plain dir/ek/vendors/"
cd "$TMP/plain dir"
check "bootstraps with no flags" "clang build.c -o build"
run; check "builds everything" "[[ \$(steps) == '7 of 7 steps' && -x out/linux/hello ]]"
run; check "then has nothing to do" "[[ \$(steps) == '0 of 7 steps' ]]"
touch src/*; run; check "touched files change nothing" "[[ \$(steps) == '0 of 7 steps' ]]"
check "run passes arguments and the exit code" '[[ "$(./build run hello a -b | tail -1)" == "hello v1 a -b" ]] && ! ./build run hello 1 2 3 > /dev/null'
check "-- gives the program every argument" '[[ "$(./build run hello -- -v | tail -1)" == "hello v1 -v" ]]'
check "run works from another folder" '(cd src && [[ "$(../build run hello | tail -1)" == "hello v1" ]])'
echo '#define VERSION "2"' > src/version.in
run; check "a generated header rebuilds what includes it" "[[ \$(steps) == '3 of 7 steps' ]] && ./out/linux/hello | grep -q v2"
echo '// more' >> src/greet.h
run; check "a header rebuilds what includes it" "grep -q obj/greet/src_greet.c.o $TMP/log && grep -q obj/hello/src_main.c.o $TMP/log"
echo '#define VERSION "3"' > src/version.in
run; printf '#error no\n' >> src/check.c
run; code=$?; check "a compile error fails the build and is shown" "[[ $code != 0 ]] && grep -q 'error: no' $TMP/log"
run; check "and is tried again" "grep -q 'error: no' $TMP/log"
sed -i '$ d' src/check.c
run; check "and then works" "[[ -x out/linux/check ]] && ! grep -q FAILED $TMP/log"
check "test runs the tests" './build test | grep -q "check: passed"'
echo 'junk' > out/linux/hello
run -v; check "an output something else changed is made again" "grep -q 'something else changed the output' $TMP/log && ./out/linux/hello | grep -q v3"
rm out/linux/hello
run; check "a missing output too" "[[ -x out/linux/hello ]]"
run -loud hello; check "a flag of the project's own" "./out/linux/hello | grep -q '!'"
./build say one two > "$TMP/log" 2>&1; check "a command of the project's own" "[[ $? == 7 ]] && grep -q 'said two' $TMP/log"
run -nope; code=$?; check "an unknown option is refused" "[[ $code == 2 ]] && grep -q 'not an option' $TMP/log"
run nope; check "an unknown name too" "grep -q 'nothing here is called that' $TMP/log"
run -fast; check "modes have their own folders" "[[ -x out/linux-fast/hello && -x out/linux/hello ]]"
sed -i 's/return 7/return 9/' build.c
./build say > "$TMP/log" 2>&1; check "rebuilds itself when build.c changes" "[[ $? == 9 ]] && grep -q 'rebuilding build' $TMP/log"
echo '// more' >> ek/builder/ek_build_util.c
./build say > "$TMP/log" 2>&1; check "and when the builder does" "grep -q 'rebuilding build' $TMP/log"
cp build.c ok.c; echo '#error broken' >> build.c
run; check "a broken build.c says so" "grep -q 'nothing was built' $TMP/log"
cp ok.c build.c; run; check "and recovers" "grep -q steps $TMP/log"
# Interrupted: a step that had started runs again, though its inputs are what they were.
echo '// slow' >> src/greet.c; printf 'X out/linux/obj/greet/src_greet.c.o\n' >> out/linux/build.txt
sed -i '$ d' src/greet.c
run -v; check "an interrupted step runs again" "grep -q \"didn't finish\" $TMP/log"
run clean; check "clean removes the build" "[[ ! -e out/linux && -e out/linux-fast ]]"
run clean all; check "clean all removes them all" "[[ ! -e out/linux-fast ]]"

# --- a game with its own build.c, linking the engine (fast: -O0) ---
mkdir "$TMP/game"; cp -r "$REPO/tests/builder/game/." "$TMP/game/"; ln -s "$REPO/ek" "$TMP/game/ek"
cd "$TMP/game"
check "a game's build bootstraps" "clang build.c -o build"
EK_HEADLESS=1 EK_LANES=2 EK_QUIT_AFTER=5 ./build run -fast > "$TMP/log" 2>&1
check "run needs no name with one game, and it reads its data" "[[ $? == 0 ]] && grep -q 'read 5 bytes' $TMP/log"
run -fast; check "nothing left to do" "[[ \$(steps) =~ ^0\ of ]]"
run -fast -web; check "builds for the web" "[[ -s out/web-fast/mygame.wasm && -s out/web-fast/mygame-st.wasm && \$(cat out/web-fast/samples.txt) == mygame ]]"
if [[ -d /usr/include/wine/windows ]]; then
  run -fast -windows; check "builds for Windows" "[[ -s out/windows-fast/mygame.exe ]]"
fi

if (( failed )); then echo "$failed checks failed"; else echo "all builder checks passed"; fi
exit $failed
