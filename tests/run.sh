#!/bin/bash
# Checks core/ on a Mac: that it returns what is in tests/golden, and the tests
# in test_core.c. The results are in build/mac/tests.
set -euo pipefail
cd "$(dirname "$0")/.."

JOBS=$(sysctl -n hw.ncpu)
CFLAGS="-std=c11 -O2 -g -ffp-contract=off"
# The compilers run in the folder for their .o files.
ROOT=../../..
EXR=$ROOT/third_party/tinyexr

mkdir -p build/mac/exr

# The address sanitizer of older Xcode versions hangs on newer macOS, even in an
# empty program. Guard Malloc sees less, but works.
SANITIZE="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
EXR_SANITIZE=-fsanitize=address
GUARD=
echo "int main(void) { return 0; }" >build/mac/empty.c
clang $EXR_SANITIZE -o build/mac/empty build/mac/empty.c
if ! { perl -e 'alarm 5; exec @ARGV' build/mac/empty; } 2>/dev/null; then
    echo "The address sanitizer doesn't work here."
    [ -z "${GITHUB_ACTIONS:-}" ] || exit 1
    echo "Using Guard Malloc instead."
    SANITIZE="-fsanitize=undefined -fno-sanitize-recover=undefined"
    EXR_SANITIZE=
    GUARD="env MALLOC_STRICT_SIZE=1"
    GUARD="$GUARD DYLD_INSERT_LIBRARIES=/usr/lib/libgmalloc.dylib"
fi

# Third-party code is only built once. Delete the build folder to redo it. It
# has the address sanitizer too, to see errors on damaged files.
EXRFLAGS="$CFLAGS $EXR_SANITIZE -w -DEXR_USE_THREADS -I$EXR/include
    -I$EXR/src -I$EXR/deps/math -I$EXR/deps/zstd"
if [ "$(cat build/mac/exr.flags 2>/dev/null)" != "$EXRFLAGS" ]; then
    echo "Building tinyexr..."
    (
        cd build/mac/exr
        ls $EXR/src/*.c $EXR/deps/zstd/tinyexr_zstd.c |
            xargs -P "$JOBS" -n 4 clang $EXRFLAGS -c
        rm -f ../exr.a
        ar -rcs ../exr.a ./*.o
    )
    echo "$EXRFLAGS" >build/mac/exr.flags
fi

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
for name in core histogram; do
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

echo "Testing damaged files..."
DAMAGED=$(cd tests/samples && ls exr_* hdr_* tga_*)
# One process for each sample. Whether it passed is in its last line.
echo "$DAMAGED" | xargs -P "$JOBS" -I{} sh -c "$GUARD \
    build/mac/tests/test_core tests/samples {} \
    >build/mac/tests/damaged_{}.txt || true" 2>&1 | grep -v ^GuardMalloc || true
for name in $DAMAGED; do
    log=build/mac/tests/damaged_$name.txt
    if [ "$(tail -n 1 "$log")" != passed ]; then
        echo "Damaged versions of $name failed, $log ends with:"
        tail -n 1 "$log"
        exit 1
    fi
    echo "$name: $(grep -c : "$log") passed"
done
