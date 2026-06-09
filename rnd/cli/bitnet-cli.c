// bitnet-cli.c -- standalone harness over the BitNet engine (bitnet/include/llm.h)
// for experiments outside the app. Right now it verifies the stateful KV API:
// feed a system prompt, mark it, run turns with llm_generate_continue (prefill
// should stay ~delta-sized, not whole-history), rewind, and save/reload state.
//
// Build with ./rnd/build.sh, then:
//   ./rnd/build/bitnet-cli <model.gguf> <default.metallib> ["turn1"] ["turn2"]

#include "llm/llm.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int on_piece(void * ud, const char * text, size_t len) {
    (void)ud;
    fwrite(text, 1, len, stdout);
    fflush(stdout);
    return 0;
}

static const struct llm_options OPTS = {
    .temperature = 0.0f, .top_k = 1, .max_tokens = 64,
    .repeat_penalty = 1.1f, .repeat_window = 64, .seed = 1, .profile = false
};

static void feed(struct llm * l, const char * text, bool bos) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, text, bos, &ids, &n);
    llm_feed(l, ids, n);
    free(ids);
}

static void turn(struct llm * l, const char * delta, struct llm_metrics * m) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, delta, false, &ids, &n);
    llm_generate_continue(l, ids, n, &OPTS, on_piece, NULL, m);
    free(ids);
}

int main(int argc, char ** argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <model.gguf> <metallib> [turn1] [turn2]\n", argv[0]);
        return 2;
    }
    const char * gguf = argv[1], * metallib = argv[2];
    const char * u1 = argc > 3 ? argv[3] : "Hi! Who are you?";
    const char * u2 = argc > 4 ? argv[4] : "What is two plus two?";
    char buf[2048];
    struct llm_metrics m = {0};

    struct llm * l = llm_create(gguf, LLM_BACKEND_AUTO, metallib);
    if (!l) { fprintf(stderr, "llm_create failed\n"); return 1; }

    // System prompt laid down once (BOS at the very start only).
    feed(l, "<|im_start|>system\nYou are a concise, friendly assistant.<|im_end|>\n", true);
    uint32_t sys_mark = llm_position(l);
    printf("\n=== sysMark=%u ===\n", sys_mark);

    // Turn 1 — continue from system.
    snprintf(buf, sizeof buf,
             "<|im_start|>user\n%s<|im_end|>\n<|im_start|>assistant\n", u1);
    printf("USER: %s\nBOT: ", u1);
    turn(l, buf, &m);
    printf("\n[turn1: pos=%u prefill=%zu]\n", llm_position(l), m.prefill_tokens);

    // Turn 2 — delta re-supplies the <|im_end|> the decode stopped before.
    // prefill MUST be ~the turn-2 delta, NOT the whole conversation.
    snprintf(buf, sizeof buf,
             "<|im_end|>\n<|im_start|>user\n%s<|im_end|>\n<|im_start|>assistant\n", u2);
    printf("USER: %s\nBOT: ", u2);
    turn(l, buf, &m);
    printf("\n[turn2: pos=%u prefill=%zu  <-- want ~delta, not history]\n",
           llm_position(l), m.prefill_tokens);

    // Rewind to the system mark (instant conversation reset).
    llm_rewind(l, sys_mark);
    printf("=== rewind to sysMark; pos=%u ===\n", llm_position(l));

    // Lay down a turn, save, reload in a fresh engine, continue.
    snprintf(buf, sizeof buf,
             "<|im_start|>user\n%s<|im_end|>\n<|im_start|>assistant\n", u1);
    turn(l, buf, &m);
    uint32_t saved = llm_position(l);
    int srv = llm_state_save(l, "/tmp/frog_kv.bin", "rnd-test");
    printf("\n[state_save rc=%d pos=%u]\n", srv, saved);
    llm_destroy(l);

    struct llm * l2 = llm_create(gguf, LLM_BACKEND_AUTO, metallib);
    if (!l2) { fprintf(stderr, "reload llm_create failed\n"); return 1; }
    int lrc = llm_state_load(l2, "/tmp/frog_kv.bin", "rnd-test");
    printf("[state_load rc=%d pos=%u (expect %u)]\n", lrc, llm_position(l2), saved);
    printf("BOT(after reload): ");
    turn(l2, "<|im_end|>\n<|im_start|>user\nGo on.<|im_end|>\n<|im_start|>assistant\n", &m);
    printf("\n[reload turn: pos=%u prefill=%zu]\n", llm_position(l2), m.prefill_tokens);
    llm_destroy(l2);
    return 0;
}
