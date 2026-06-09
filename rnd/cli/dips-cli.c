// dips-cli.c -- VAD.md Feature 1 scanner experiment: synthesize a few
// sentences with the real TTS and print the low-energy dips an in-app
// scanner would use as natural pause boundaries (chunked playback).
//
// Standalone build (not part of build.sh; links the TTS, not the LLM):
//
//   clang -O2 -std=gnu17 -fno-strict-aliasing -DACCELERATE_NEW_LAPACK=1 \
//     -Iinclude -Itts/include -Igguf \
//     rnd/cli/dips-cli.c tts/src/tts.c tts/src/kittens.c \
//     tts/src/phonemizer.c gguf/gguf_reader.c src/trace/trace.c \
//     -framework Accelerate -o rnd/cli/build/dips-cli
//
//   ./rnd/cli/build/dips-cli      (run from the repo root; uses Resources/)

#include "tts/tts.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { WIN = 480 };          // 20 ms windows at 24 kHz
enum { MIN_DIP_MS = 50 };    // shorter dips are intra-word, not pauses

// Mean |x| per window; a dip is a run below a quarter of the sentence's
// own mean level (relative threshold so quiet voices still segment).
static void scan(const char * label, const float * pcm, uint64_t n) {
    uint64_t nw = n / WIN;
    float * w = (float *)malloc(nw * sizeof(float));
    double total = 0;
    for (uint64_t i = 0; i < nw; i++) {
        double s = 0;
        for (int j = 0; j < WIN; j++) { s += fabsf(pcm[i * WIN + j]); }
        w[i] = (float)(s / WIN);
        total += w[i];
    }
    float mean = (nw > 0) ? (float)(total / (double)nw) : 0;
    float th = mean * 0.25f;
    printf("\n'%s'\n  %.2fs, mean=%.4f, threshold=%.4f\n",
           label, (double)n / 24000.0, mean, th);
    uint64_t start = 0;
    int dips = 0;
    int in_dip = 0;
    for (uint64_t i = 0; i <= nw; i++) {
        int low = (i < nw) && (w[i] < th);
        if (low && !in_dip) {
            in_dip = 1;
            start = i;
        } else if (!low && in_dip) {
            in_dip = 0;
            double ms = (double)(i - start) * WIN * 1000.0 / 24000.0;
            if (ms >= MIN_DIP_MS) {
                dips++;
                printf("  dip %5.2fs .. %5.2fs  (%4.0f ms)\n",
                       (double)(start * WIN) / 24000.0,
                       (double)(i * WIN) / 24000.0, ms);
            }
        }
    }
    printf("  %d usable dips\n", dips);
    free(w);
}

static const char * SENTENCES[] = {
    "Once upon a time, a brave little dinosaur lived in a green valley.",
    "He loved to stomp and play with his friends by the river, and "
    "every morning he sang a happy song.",
    "What does a hungry dragon eat for breakfast?",
};
enum { N_SENT = (int)(sizeof(SENTENCES) / sizeof(SENTENCES[0])) };

int main(void) {
    int rc = 1;
    struct tts * t = tts_create("Resources/kittens.gguf",
                                "Resources/voices.safetensors",
                                "Resources/en_rules",
                                "Resources/en_list");
    if (t != NULL) {
        for (int i = 0; i < N_SENT; i++) {
            uint64_t n = 0;
            float * pcm = tts_speak(t, SENTENCES[i], "Kiki", 1.0f, &n);
            if (pcm != NULL) {
                scan(SENTENCES[i], pcm, n);
                tts_free(pcm);
            }
        }
        tts_destroy(t);
        rc = 0;
    } else {
        fprintf(stderr, "dips-cli: tts_create failed (run from repo root)\n");
    }
    return rc;
}
