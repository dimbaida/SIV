#!/bin/bash
# Checks the Mac app without a window: that the values of images are those in
# tests/golden and expected.txt, and the tests in test_load.m and test_render.m.
# The results are in build/mac/app-tests.
set -euo pipefail
cd "$(dirname "$0")/../.."

. mac/tools.sh
find_sanitizer
build_exr build/mac $EXR_SANITIZE

OUT=build/mac/app-tests
rm -rf $OUT
mkdir -p $OUT/files
cd $OUT
# The compilers run in the folder for their .o files.
ROOT=../../..
WARN="-Wall -Wextra"
INCLUDE="-I$ROOT/core -I$ROOT/mac/src -I$ROOT/tests -I$ROOT/third_party
    -I$ROOT/third_party/tinyexr/include"
ls $ROOT/core/*.c $ROOT/tests/dump.c |
    xargs -P "$JOBS" -n 1 clang $CFLAGS $SANITIZE $WARN $INCLUDE -c
ls $ROOT/mac/src/*.m $ROOT/mac/tests/*.m |
    xargs -P "$JOBS" -n 1 clang -fobjc-arc $CFLAGS $SANITIZE $WARN $INCLUDE -c
# load_mac.m has the test_load() for this.
clang $CFLAGS $SANITIZE $WARN $INCLUDE -Dtest_load=core_test_load -c \
    $ROOT/tests/load_core.c
SHARED="load_mac.o load_core.o"
for source in $ROOT/core/*.c $ROOT/mac/src/*.m; do
    name=${source##*/}
    SHARED="$SHARED ${name%.*}.o"
done
for name in dump test_load test_render; do
    clang $CFLAGS $SANITIZE -o $name $name.o $SHARED ../exr.a \
        -framework Foundation -framework CoreGraphics -framework ImageIO \
        -framework Metal -framework CoreText
done
cd $ROOT

# At the same time as the rest, because it mostly waits for the GPU.
MTL_DEBUG_LAYER=1 $GUARD $OUT/test_render mac/src/shader.metal \
    >$OUT/render.txt 2>&1 &
RENDER=$!

# compare NAME EXPECTED images|histogram FILE...
compare()
{
    local name=$1 expected=$2 mode=$3
    shift 3
    $OUT/dump "$mode" "$@" >$OUT/"$name".txt || {
        echo "dump $mode failed, $OUT/$name.txt ends at the file before."
        exit 1
    }
    diff $OUT/"$name".txt "$expected" || {
        echo "$OUT/$name.txt is not the same as $expected."
        exit 1
    }
}

SAMPLES=mac/tests/samples
compare wic tests/golden/wic.txt images tests/samples/wic_*
compare wic_histogram tests/golden/wic_histogram.txt histogram \
    tests/samples/wic_*
# How these are converted or decoded can differ, so test_load checks them.
compare images mac/tests/expected.txt images \
    $(ls $SAMPLES/* | grep -v -e /cmyk -e /lab -e /flat)
echo "All results are the same as in tests/golden and expected.txt."

echo "Testing loading..."
$GUARD $OUT/test_load $SAMPLES tests/samples $OUT/files 2>&1 |
    { grep -v ^GuardMalloc || true; }

echo "Testing files that are cut off..."
NAMES=$(ls $SAMPLES)
# One process for each sample. Whether it passed is in its last line.
echo "$NAMES" | xargs -P "$JOBS" -I{} sh -c "$GUARD $OUT/test_load $SAMPLES {} \
    >$OUT/cut_{}.txt || true" 2>&1 | grep -v ^GuardMalloc || true
for name in $NAMES; do
    log=$OUT/cut_$name.txt
    if [ "$(tail -n 1 "$log")" != passed ]; then
        echo "$name failed when cut off, $log ends with:"
        tail -n 1 "$log"
        exit 1
    fi
    echo "$name: $(grep -c : "$log") passed"
done

echo "Testing drawing..."
wait $RENDER || {
    cat $OUT/render.txt
    exit 1
}
tail -n 1 $OUT/render.txt
