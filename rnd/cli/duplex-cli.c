// duplex-cli.c -- prove a second KV context shares the loaded weights and
// leaves the main conversation's KV untouched. One llm_create (one weight
// upload), then a small analysis context via llm_ctx_*. The check: run an
// analysis turn BETWEEN two main turns; main turn 2 must still see turn 1
// (delta-sized prefill, coherent answer), proving the analysis context did
// not clobber the main KV.
//
//   ./rnd/cli/build/duplex-cli <model.gguf> <metallib>

#include "llm/llm.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct llm_options MAIN_OPTS = {
    .temperature = 0.0f, .top_k = 1, .max_tokens = 40,
    .repeat_penalty = 1.1f, .repeat_window = 64, .seed = 1, .profile = false
};
static const struct llm_options CTX_OPTS = {
    .temperature = 0.0f, .top_k = 1, .max_tokens = 8,
    .repeat_penalty = 1.0f, .repeat_window = 0, .seed = 1, .profile = false
};

static int on_print(void * ud, const char * text, size_t len) {
    (void)ud;
    fwrite(text, 1, len, stdout);
    fflush(stdout);
    return 0;
}

static void main_feed(struct llm * l, const char * s, bool bos) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, s, bos, &ids, &n);
    llm_feed(l, ids, n);
    free(ids);
}

static void main_turn(struct llm * l, const char * delta,
                      struct llm_metrics * m) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, delta, false, &ids, &n);
    llm_generate_continue(l, ids, n, &MAIN_OPTS, on_print, NULL, m);
    free(ids);
}

static void ctx_feed(struct llm * l, struct llm_ctx * c,
                     const char * s, bool bos) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, s, bos, &ids, &n);
    llm_ctx_feed(l, c, ids, n);
    free(ids);
}

static void ctx_turn(struct llm * l, struct llm_ctx * c, const char * delta,
                     struct llm_metrics * m) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, delta, false, &ids, &n);
    llm_ctx_generate(l, c, ids, n, &CTX_OPTS, on_print, NULL, m);
    free(ids);
}

int main(int argc, char ** argv) {
    int rc = 2;
    if (argc >= 3) {
        struct llm * l = llm_create(argv[1], LLM_BACKEND_AUTO, argv[2]);
        if (l != NULL) {
            struct llm_metrics m = {0};
            // Main conversation.
            main_feed(l,
                "<|im_start|>system\nYou are a concise assistant.<|im_end|>\n",
                true);
            printf("MAIN T1: Name one planet.\nBOT: ");
            main_turn(l, "<|im_start|>user\nName one planet.<|im_end|>\n"
                         "<|im_start|>assistant\n", &m);
            uint32_t main_after_t1 = llm_position(l);
            printf("\n[main pos=%u]\n", main_after_t1);

            // A small analysis context on the SAME weights.
            struct llm_ctx * a = llm_ctx_create(l, 256);
            ctx_feed(l,
                a, "<|im_start|>system\nReply with one word, YES or NO: is "
                "the input a question?<|im_end|>\n", true);
            uint32_t ctx_mark = llm_ctx_position(a);
            llm_ctx_rewind(a, ctx_mark);
            printf("ANALYSIS: why is the sky blue -> ");
            ctx_turn(l, a, "<|im_start|>user\nwhy is the sky blue<|im_end|>\n"
                           "<|im_start|>assistant\n", &m);
            printf("\n[ctx pos=%u, main pos=%u (unchanged=%s)]\n",
                   llm_ctx_position(a), llm_position(l),
                   llm_position(l) == main_after_t1 ? "yes" : "NO");

            // Main turn 2 -- must still remember turn 1.
            printf("MAIN T2: Name another.\nBOT: ");
            main_turn(l, "<|im_end|>\n<|im_start|>user\nName another "
                         "planet.<|im_end|>\n<|im_start|>assistant\n", &m);
            printf("\n[main pos=%u prefill=%zu  <-- want ~delta, KV intact]\n",
                   llm_position(l), m.prefill_tokens);

            llm_ctx_destroy(l, a);
            llm_destroy(l);
            rc = 0;
        } else {
            fprintf(stderr, "duplex-cli: llm_create failed\n");
            rc = 1;
        }
    } else {
        fprintf(stderr, "usage: %s <model.gguf> <metallib>\n", argv[0]);
    }
    return rc;
}
