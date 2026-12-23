#!/bin/bash
# Builds siv.app in the root of the repository. Needs the Xcode command line
# tools.
set -euo pipefail
cd "$(dirname "$0")/.."

# So that a failed build doesn't leave an old one.
rm -rf siv.app

. mac/tools.sh
DIR=build/mac/app
APP=$DIR/siv.app
rm -rf $DIR/obj $APP
mkdir -p $DIR/obj $APP/Contents/MacOS $APP/Contents/Resources
# Debug information would contain the path of this folder.
build_exr $DIR -g0

(
    cd $DIR/obj
    # The compilers run in the folder for their .o files.
    ROOT=../../../..
    FLAGS="$CFLAGS -g0 -Wall -Wextra -I$ROOT/core -I$ROOT/mac/src
        -I$ROOT/third_party -I$ROOT/third_party/tinyexr/include"
    ls $ROOT/core/*.c $ROOT/mac/src/*.c |
        xargs -P "$JOBS" -n 1 clang $FLAGS -c
    ls $ROOT/mac/src/*.m | xargs -P "$JOBS" -n 1 clang -fobjc-arc $FLAGS -c
)
clang $CFLAGS -Wl,-dead_strip -o $APP/Contents/MacOS/siv $DIR/obj/*.o \
    $DIR/exr.a -framework Cocoa -framework CoreText -framework ImageIO \
    -framework Metal -framework QuartzCore -lz

# Without extended attributes, because they can't be signed.
cp -X mac/Info.plist $APP/Contents/
cp -X mac/siv.icns mac/src/shader.metal $APP/Contents/Resources/
# Both have to come with the app. zstd is a part of tinyexr.
cp -X third_party/tinyexr/LICENSE "$APP/Contents/Resources/tinyexr LICENSE.txt"
cp -X third_party/tinyexr/deps/zstd/LICENSE \
    "$APP/Contents/Resources/zstd LICENSE.txt"
codesign -f -s - $APP
mv $APP siv.app
echo "Built siv.app"
