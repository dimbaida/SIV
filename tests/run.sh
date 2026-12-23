#!/bin/bash
# Checks core/ on a Mac: that it returns what is in tests/golden, and the tests
# in test_core.c. The results are in build/mac/tests.
set -euo pipefail
cd "$(dirname "$0")/.."

. mac/tools.sh
find_sanitizer
# Third-party code has the address sanitizer too, to see errors on damaged
# files.
build_exr build/mac $EXR_SANITIZE
# Also sees reading only a few bytes too far. Addresses are not aligned then,
# which crashes the libraries of macOS, but none of them are tested here.
GUARD=${GUARD:+$GUARD MALLOC_STRICT_SIZE=1}

# The compilers run in the folder for their .o files.
ROOT=../../..
EXR=$ROOT/third_party/tinyexr

rm -rf build/mac/tests
mkdir -p build/mac/tests
cd build/mac/tests
ls $ROOT/core/*.c $ROOT/tests/{dump,load_core,test_core}.c |
    xargs -P "$JOBS" -n 1 clang $CFLAGS $SANITIZE -Wall -Wextra -c \
        -I$ROOT/core -I$ROOT/third_party -I$EXR/include
CORE=$(ls $ROOT/core/*.c | sed 's|.*/\(.*\)\.c|\1.o|')
for name in dump test_core; do
    clang $CFLAGS $SANITIZE -o $name $name.o load_core.o $CORE ../exr.a
done
cd $ROOT

# wic_ files are only decoded on Windows. The conversion of exr_yc may round
# differently on each system, so only test_core checks that one.
SAMPLES=$(ls tests/samples/* | grep -v -e /wic_ -e /exr_yc)
build/mac/tests/dump images $SAMPLES >build/mac/tests/core.txt || {
    echo "dump images failed, core.txt ends at the file before."
    exit 1
}
build/mac/tests/dump histogram $SAMPLES >build/mac/tests/histogram.txt || {
    echo "dump histogram failed, histogram.txt ends at the file before."
    exit 1
}
# What the app reads itself. The other formats need its code for ImageIO.
INFO=$(ls tests/samples/* tests/info/* | grep -i -e '\.exr$' -e '\.hdr$' \
    -e '\.tga$')
build/mac/tests/dump info $INFO >build/mac/tests/info.txt || {
    echo "dump info failed, info.txt ends at the file before."
    exit 1
}
for name in core histogram info; do
    diff build/mac/tests/$name.txt tests/golden/$name.txt || {
        echo "build/mac/tests/$name.txt is not the same as" \
            "tests/golden/$name.txt."
        exit 1
    }
done
echo "All results are the same as in tests/golden."

echo "Testing core/..."
$GUARD build/mac/tests/test_core tests/samples 2>&1 |
    { grep -v ^GuardMalloc || true; }

# damaged LOG DIR [info]
# Tests damaged versions of the samples in DIR that are in $NAMES. One process
# for each sample. Whether it passed is in its last line.
damaged()
{
    local log name
    echo "$NAMES" | xargs -P "$JOBS" -I{} sh -c "$GUARD \
        build/mac/tests/test_core $2 {} ${3:-} \
        >build/mac/tests/$1_{}.txt || true" 2>&1 |
        grep -v ^GuardMalloc || true
    for name in $NAMES; do
        log=build/mac/tests/$1_$name.txt
        if [ "$(tail -n 1 "$log")" != passed ]; then
            echo "Damaged versions of $name failed, $log ends with:"
            tail -n 1 "$log"
            exit 1
        fi
        echo "$name: $(grep -c : "$log") passed"
    done
}

echo "Testing damaged files..."
NAMES=$(cd tests/samples && ls exr_* hdr_* tga_*)
damaged damaged tests/samples

echo "Testing the file information of damaged files..."
damaged info tests/samples info
NAMES=$(cd tests/info && ls)
damaged info tests/info info
