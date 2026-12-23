# Shared by all scripts for the Mac. To be sourced by bash in the root of the
# repository, with "set -euo pipefail".

JOBS=$(sysctl -n hw.ncpu)
CFLAGS="-std=c11 -O2 -g -ffp-contract=off -arch arm64 -mmacosx-version-min=14.0"

SANITIZE=
EXR_SANITIZE=
GUARD=
mkdir -p build/mac

# Only for tests. Sets SANITIZE for compiling, EXR_SANITIZE for tinyexr, and
# GUARD, which goes before the command that is tested.
find_sanitizer()
{
    SANITIZE="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
    EXR_SANITIZE=-fsanitize=address
    # The address sanitizer of older Xcode versions hangs on newer macOS, even
    # in an empty program. Guard Malloc sees less, but works.
    echo "int main(void) { return 0; }" >build/mac/empty.c
    clang $EXR_SANITIZE -o build/mac/empty build/mac/empty.c
    if ! { perl -e 'alarm 5; exec @ARGV' build/mac/empty; } 2>/dev/null; then
        echo "The address sanitizer doesn't work here."
        [ -z "${GITHUB_ACTIONS:-}" ] || exit 1
        echo "Using Guard Malloc instead."
        SANITIZE="-fsanitize=undefined -fno-sanitize-recover=undefined"
        EXR_SANITIZE=
        GUARD="env DYLD_INSERT_LIBRARIES=/usr/lib/libgmalloc.dylib"
    fi
}

# build_exr DIR [FLAGS]
# Creates DIR/exr.a. Third-party code is only built once for the same flags.
# Delete the build folder to redo it. DIR is relative and has no spaces.
build_exr()
{
    local dir=$1 root flags
    shift
    # clang runs in the folder for its .o files.
    root=$(echo "$dir/exr" | sed 's|[^/][^/]*|..|g')
    local exr=$root/third_party/tinyexr
    flags="$CFLAGS $* -w -DEXR_USE_THREADS -I$exr/include -I$exr/src
        -I$exr/deps/math -I$exr/deps/zstd"
    if [ "$(cat "$dir/exr.flags" 2>/dev/null)" != "$flags" ]; then
        echo "Building tinyexr..."
        rm -f "$dir/exr.flags"
        mkdir -p "$dir/exr"
        (
            cd "$dir/exr"
            ls $exr/src/*.c $exr/deps/zstd/tinyexr_zstd.c |
                xargs -P "$JOBS" -n 4 clang $flags -c
            rm -f ../exr.a
            ar -rcs ../exr.a ./*.o
        )
        echo "$flags" >"$dir/exr.flags"
    fi
}
