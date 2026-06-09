#!/bin/sh
# Build the standalone rnd harnesses over llm/include/llm.h. Mirrors the app
# target's TUs/flags. Outputs into rnd/cli/build: bitnet-cli, frog-eval, and
# default.metallib.
#
#   ./rnd/cli/build.sh
#   ./rnd/cli/build/frog-eval <model.gguf> ./rnd/cli/build/default.metallib questions.txt

set -e
cd "$(dirname "$0")/../.."        # repo root
OUT=rnd/cli/build
mkdir -p "$OUT"

INC="-Iinclude -Illm/include -Illm/src -Igguf -Ivendor -Ivendor/metal-cpp"
DEF="-DLLM_NO_TESTS=1 -DACCELERATE_NEW_LAPACK=1"
CFLAGS="-O2 -fno-strict-aliasing -std=gnu17 $INC $DEF"
CXXFLAGS="-O2 -fno-strict-aliasing -std=gnu++20 $INC $DEF"

# Engine TUs shared by both harnesses (the rest are #include'd into these).
ENGINE="llm/src/llm.c \
        llm/src/backend_metal.c \
        llm/src/backend_simd.c \
        llm/src/simd/dispatch_i2s.c \
        llm/src/simd/kernels_scalar.c \
        src/core/core.c \
        src/trace/trace.c"

OBJ=""
for f in $ENGINE; do
    o="$OUT/$(echo "$f" | tr '/' '_').o"
    echo "cc  $f"
    xcrun clang $CFLAGS -c "$f" -o "$o"
    OBJ="$OBJ $o"
done

echo "cxx vendor/mtl.cc"
xcrun clang++ $CXXFLAGS -c vendor/mtl.cc -o "$OUT/mtl.o"
OBJ="$OBJ $OUT/mtl.o"

for main in bitnet-cli frog-eval intent-cli story-cli duplex-cli gate-cli; do
    echo "cc  rnd/cli/$main.c"
    xcrun clang $CFLAGS -c "rnd/cli/$main.c" -o "$OUT/$main.o"
    echo "link $main"
    xcrun clang++ -O2 $OBJ "$OUT/$main.o" -o "$OUT/$main" \
        -framework Metal -framework Foundation -framework QuartzCore -framework Accelerate
done

echo "metal default.metallib"
xcrun -sdk macosx metal   -O2 -c llm/src/bn.metal -o "$OUT/bn.air"
xcrun -sdk macosx metallib "$OUT/bn.air" -o "$OUT/default.metallib"

echo "OK -> $OUT/{bitnet-cli,frog-eval}  (metallib: $OUT/default.metallib)"
