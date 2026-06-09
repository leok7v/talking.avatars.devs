// tts-speed.c -- probe how the TTS speed knob changes output duration.
// CPU only (no metallib). Prints, per speed, the sample count and seconds
// for one fixed sentence so you can read off the words-per-minute.
//
// Build (from repo root):
//   F="-O2 -std=gnu17 -Itts/include -Igguf -Iinclude -DLLM_NO_TESTS=1 -DACCELERATE_NEW_LAPACK=1"
//   for f in tts/src/tts.c tts/src/kittens.c tts/src/phonemizer.c \
//            src/core/core.c src/trace/trace.c rnd/cli/tts-speed.c; do
//     xcrun clang $F -c "$f" -o "rnd/cli/build/$(basename $f).o"; done
//   xcrun clang -O2 rnd/cli/build/*.c.o -o rnd/cli/build/tts-speed \
//            -framework Accelerate
// Run:
//   rnd/cli/build/tts-speed Resources/kittens.gguf \
//     Resources/voices.safetensors Resources/en_rules Resources/en_list Kiki
#include "tts/tts.h"
#include <stdio.h>
#include <stdint.h>

int main(int argc, char ** argv) {
    int rc = 2;
    if (argc >= 5) {
        const char * voice = (argc > 5) ? argv[5] : "Kiki";
        tts_t * t = tts_create(argv[1], argv[2], argv[3], argv[4]);
        if (t == NULL) {
            fprintf(stderr, "tts_create failed\n");
            rc = 1;
        } else {
            const char * text =
                "Once upon a time, deep within a magical forest of glowing "
                "moss, a small green frog called out to a passing engineer.";
            float speeds[] = { 0.5f, 0.7f, 0.8f, 1.0f, 1.2f, 1.5f };
            int n = (int)(sizeof(speeds) / sizeof(speeds[0]));
            for (int i = 0; i < n; i++) {
                uint64_t samples = 0;
                float * pcm = tts_speak(t, text, voice, speeds[i], &samples);
                printf("voice=%s speed=%.2f -> %llu samples  %.3f s\n",
                       voice, (double)speeds[i],
                       (unsigned long long)samples, (double)samples / 24000.0);
                tts_free(pcm);
            }
            tts_destroy(t);
            rc = 0;
        }
    } else {
        fprintf(stderr, "usage: %s gguf voices rules list [voice]\n", argv[0]);
    }
    return rc;
}
