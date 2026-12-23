#!/bin/bash
# Checks the Mac app without a window: that the values of images are those in
# tests/golden and expected.txt, that the file information is the one in
# tests/golden and info.txt, and the tests in the .m and .c files here.
# The results are in build/mac/app-tests.
set -euo pipefail
cd "$(dirname "$0")/../.."

. mac/tools.sh
find_sanitizer
build_exr build/mac $EXR_SANITIZE

OUT=build/mac/app-tests
rm -rf $OUT
mkdir -p $OUT/files

# Outside of build/, because the folders have names and permissions that other
# tools can stumble over.
TEMP=$(mktemp -d)
# The tests can still be running if something else failed.
trap 'wait; chmod -R u+rwx "$TEMP"; rm -rf "$TEMP"' EXIT
mkdir "$TEMP/loader" "$TEMP/thread" "$TEMP/info"

# Runs test_loader with the thread sanitizer, which needs a build of its own.
test_threads()
{
    local dir=build/mac/thread flags=-fsanitize=thread
    local try="clang $flags -o $dir/empty build/mac/empty.c &&
        perl -e 'alarm 5; exec @ARGV' $dir/empty"
    mkdir -p $dir
    # It also crashes with older Xcode versions on newer macOS. The command
    # line tools can be newer than Xcode.
    if ! sh -c "$try" 2>/dev/null; then
        export DEVELOPER_DIR=/Library/Developer/CommandLineTools
        if ! sh -c "$try" 2>/dev/null; then
            echo "The thread sanitizer doesn't work here."
            [ -z "${GITHUB_ACTIONS:-}" ]
            return
        fi
    fi
    build_exr $dir $flags
    clang -fobjc-arc $CFLAGS $flags -Icore -Imac/src -Ithird_party \
        -Ithird_party/tinyexr/include -o $dir/test_loader core/*.c \
        mac/src/tiff_info.c \
        mac/src/{playlist,loader,image_load,decode_imageio}.m \
        mac/src/histogram_run.m \
        mac/tests/test_loader.m $dir/exr.a -framework Foundation \
        -framework CoreGraphics -framework ImageIO -lz
    $dir/test_loader mac/tests/samples "$TEMP/thread"
}
test_threads >$OUT/thread.txt 2>&1 &
THREAD=$!

cd $OUT
# The compilers run in the folder for their .o files.
ROOT=../../..
WARN="-Wall -Wextra"
INCLUDE="-I$ROOT/core -I$ROOT/mac/src -I$ROOT/tests -I$ROOT/third_party
    -I$ROOT/third_party/tinyexr/include"
ls $ROOT/core/*.c $ROOT/mac/src/*.c $ROOT/mac/tests/*.c $ROOT/tests/dump.c |
    xargs -P "$JOBS" -n 1 clang $CFLAGS $SANITIZE $WARN $INCLUDE -c
ls $ROOT/mac/src/*.m $ROOT/mac/tests/*.m |
    xargs -P "$JOBS" -n 1 clang -fobjc-arc $CFLAGS $SANITIZE $WARN $INCLUDE -c
# load_mac.m has its own versions of these.
clang $CFLAGS $SANITIZE $WARN $INCLUDE -Dtest_load=core_test_load \
    -Dtest_histogram=core_test_histogram -Dtest_info=core_test_info \
    -c $ROOT/tests/load_core.c
SHARED="load_mac.o load_core.o"
for source in $ROOT/core/*.c $ROOT/mac/src/*.[cm]; do
    name=${source##*/}
    # The tests have a main() of their own, and cursor.m needs the window
    # system, which they don't link.
    [ "$name" != main.m ] && [ "$name" != cursor.m ] || continue
    SHARED="$SHARED ${name%.*}.o"
done
for name in dump test_info test_load test_loader test_render test_tiff; do
    clang $CFLAGS $SANITIZE -o $name $name.o $SHARED ../exr.a \
        -framework Foundation -framework CoreGraphics -framework ImageIO \
        -framework Metal -framework CoreText -lz
done
cd $ROOT

# At the same time as the rest, because it mostly waits for the GPU.
MTL_DEBUG_LAYER=1 $GUARD $OUT/test_render mac/src/shader.metal \
    >$OUT/render.txt 2>&1 &
RENDER=$!

$GUARD $OUT/test_loader mac/tests/samples "$TEMP/loader" \
    >$OUT/loader.txt 2>&1 &
LOADER=$!

# compare NAME EXPECTED images|histogram|info FILE...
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
# The same files as in tests/run.sh, but counted by the code of the app. They
# are too small for many threads, so test_loader also has a larger image.
compare histogram tests/golden/histogram.txt histogram \
    $(ls tests/samples/* | grep -v -e /wic_ -e /exr_yc)
# How these are converted or decoded can differ, so test_load checks them.
compare images mac/tests/expected.txt images \
    $(ls $SAMPLES/* | grep -v -e /cmyk -e /lab -e /flat)
compare core_info tests/golden/info.txt info \
    $(ls tests/samples/* tests/info/* | grep -i -e '\.exr$' -e '\.hdr$' \
        -e '\.tga$')
# Only the pixel format differs from Windows, and there is no density if the
# file has none. The samples from here are those that ImageIO describes in
# another way than the rest.
compare info mac/tests/info.txt info tests/samples/wic_* \
    $(ls tests/info/* | grep -v -e '\.exr$' -e '\.hdr$' -e '\.tga$') \
    $SAMPLES/{alpha.psd,clear_palette.png,cmyk.tif,extra_grayf32.tif} \
    $SAMPLES/{flat_rot6.jpg,gray1.png,lab.tif,palette_big.tif,rgb565.bmp} \
    $SAMPLES/{tag_twice,white0_alpha}.tif
echo "All results are the same as in tests/golden, expected.txt and info.txt."

echo "Testing damaged TIFF directories..."
# Unlike the libraries of macOS, this also works with unaligned addresses, see
# tests/run.sh.
${GUARD:+$GUARD MALLOC_STRICT_SIZE=1} $OUT/test_tiff $SAMPLES \
    tests/info 2>&1 |
    { grep -v ^GuardMalloc || true; }

echo "Testing loading..."
$GUARD $OUT/test_load $SAMPLES tests/samples $OUT/files 2>&1 |
    { grep -v ^GuardMalloc || true; }

# damaged LOG COMMAND NAME...
# Tests damaged versions of these samples. One process for each sample, which
# gets its name as the last argument. Whether it passed is in its last line.
damaged()
{
    local prefix=$1 command=$2 log name
    shift 2
    printf '%s\n' "$@" | xargs -P "$JOBS" -I{} sh -c "$GUARD $command {} \
        >$OUT/${prefix}_{}.txt || true" 2>&1 | grep -v ^GuardMalloc || true
    for name in "$@"; do
        log=$OUT/${prefix}_$name.txt
        if [ "$(tail -n 1 "$log")" != passed ]; then
            echo "Damaged versions of $name failed, $log ends with:"
            tail -n 1 "$log"
            exit 1
        fi
        echo "$name: $(grep -c : "$log") passed"
    done
}

echo "Testing files that are cut off..."
damaged cut "$OUT/test_load $SAMPLES" $(ls $SAMPLES)

echo "Testing the file information..."
$GUARD $OUT/test_info tests/info "$TEMP/info" 2>&1 |
    { grep -v ^GuardMalloc || true; }
echo "Testing the file information of damaged files..."
damaged info "$OUT/test_info tests/info '$TEMP/info'" $(ls tests/info)

echo "Testing the list, the loader and counting on several threads..."
wait $LOADER || {
    cat $OUT/loader.txt
    exit 1
}
tail -n 1 $OUT/loader.txt
wait $THREAD || {
    cat $OUT/thread.txt
    exit 1
}
echo "With the thread sanitizer: $(tail -n 1 $OUT/thread.txt)"

echo "Testing drawing..."
wait $RENDER || {
    cat $OUT/render.txt
    exit 1
}
tail -n 1 $OUT/render.txt
