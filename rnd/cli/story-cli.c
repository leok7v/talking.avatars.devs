// story-cli.c -- model the interrupt -> answer -> resume choreography on the
// SINGLE main context (no second model). A story turn is aborted mid-stream
// (as a barge-in would), a question is answered, then the story is resumed
// with a hidden "continue" nudge. Two variants:
//   A (keep_qa=1): the Q&A stays in the KV; resume nudge follows it.
//   B (keep_qa=0): rewind the Q&A out first, so the story KV is pristine.
// Prints each phase plus KV positions / prefill so we can confirm the
// continuation is coherent and prefill stays delta-sized, not history-sized.
//
//   ./rnd/cli/build/story-cli <model.gguf> <metallib>

#include "llm/llm.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Mirror of App/LLM.swift system prompt (kid-safe storyteller).
static const char * SYSTEM =
    "You are Talking Frog, a cheerful frog speaking out loud to a young "
    "child. Always answer directly. Keep replies short, a few sentences, "
    "in simple words. Never use lists or emojis.";

static const char * STORY_USER =
    "Tell me a short story about a frog and an engineer.";
static const char * QUESTION =
    "why do frogs jump so high";
// The story turn samples (temp 0.6) like the app; the answer is greedy for
// a stable factual reply; resume samples and is length-bounded so a small
// model does not loop forever.
static const struct llm_options OPTS_STORY = {
    .temperature = 0.6f, .top_k = 40, .max_tokens = 220,
    .repeat_penalty = 1.15f, .repeat_window = 128, .seed = 7, .profile = false
};
static const struct llm_options OPTS_ANSWER = {
    .temperature = 0.0f, .top_k = 1, .max_tokens = 120,
    .repeat_penalty = 1.1f, .repeat_window = 64, .seed = 1, .profile = false
};
static const struct llm_options OPTS_RESUME = {
    .temperature = 0.6f, .top_k = 40, .max_tokens = 110,
    .repeat_penalty = 1.2f, .repeat_window = 160, .seed = 13, .profile = false
};

// Abort the decode after `limit` pieces (simulating a barge-in part-way
// through), capturing what was spoken so the resume can be anchored on it.
struct abort_ctx { int seen; int limit; char said[2048]; size_t len; };

static int on_abort(void * ud, const char * text, size_t len) {
    struct abort_ctx * a = (struct abort_ctx *)ud;
    fwrite(text, 1, len, stdout);
    fflush(stdout);
    if (a->len + len < sizeof a->said) {
        memcpy(a->said + a->len, text, len);
        a->len += len;
        a->said[a->len] = '\0';
    }
    a->seen++;
    return a->seen >= a->limit ? 1 : 0;
}

// Last ~200 chars of what was spoken, for anchoring the resume nudge.
static const char * tail_of(const char * s) {
    size_t n = strlen(s);
    return (n > 200) ? s + (n - 200) : s;
}

static int on_print(void * ud, const char * text, size_t len) {
    (void)ud;
    fwrite(text, 1, len, stdout);
    fflush(stdout);
    return 0;
}

static void feed(struct llm * l, const char * text, bool bos) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, text, bos, &ids, &n);
    llm_feed(l, ids, n);
    free(ids);
}

// Run one open->assistant turn. `lead_close` supplies the "<|im_end|>\n"
// that closes the previous still-open assistant turn (empty for the first
// turn after a freshly-fed/closed system prompt).
static void turn(struct llm * l, const char * lead_close, const char * user,
                 const struct llm_options * opts,
                 llm_on_token cb, void * ud, struct llm_metrics * m) {
    char delta[2048];
    snprintf(delta, sizeof delta,
             "%s<|im_start|>user\n%s<|im_end|>\n<|im_start|>assistant\n",
             lead_close, user);
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, delta, false, &ids, &n);
    llm_generate_continue(l, ids, n, opts, cb, ud, m);
    free(ids);
}

static void run_variant(struct llm * l, uint32_t sys_mark, bool keep_qa) {
    struct llm_metrics m = {0};
    llm_rewind(l, sys_mark);
    printf("\n========== VARIANT %s ==========\n", keep_qa ? "A (keep Q&A)" : "B (drop Q&A)");
    printf("--- STORY (interrupted) ---\n");
    struct abort_ctx ab = { .seen = 0, .limit = 45, .len = 0 };
    ab.said[0] = '\0';
    turn(l, "", STORY_USER, &OPTS_STORY, on_abort, &ab, &m);
    uint32_t after_story = llm_position(l);
    printf("\n[story aborted: pos=%u prefill=%zu]\n", after_story, m.prefill_tokens);

    printf("--- QUESTION: %s\n--- ANSWER ---\n", QUESTION);
    turn(l, "<|im_end|>\n", QUESTION, &OPTS_ANSWER, on_print, NULL, &m);
    uint32_t after_qa = llm_position(l);
    printf("\n[answer done: pos=%u prefill=%zu]\n", after_qa, m.prefill_tokens);

    if (!keep_qa) {
        llm_rewind(l, after_story);
        printf("[rewound Q&A out: pos=%u]\n", llm_position(l));
    }
    // Anchor the resume on the actual spoken tail; "from where you stopped"
    // alone means nothing to a small model.
    char nudge[512];
    snprintf(nudge, sizeof nudge,
             "You were telling a story and were interrupted. The last words "
             "you said were: \"%s\". Continue the SAME story from there in two "
             "or three more sentences and bring it to a happy ending. Do not "
             "start over.", tail_of(ab.said));
    printf("--- RESUME (hidden nudge, tail-anchored) ---\n");
    turn(l, "<|im_end|>\n", nudge, &OPTS_RESUME, on_print, NULL, &m);
    printf("\n[resume done: pos=%u prefill=%zu  <-- want ~delta]\n",
           llm_position(l), m.prefill_tokens);
}

int main(int argc, char ** argv) {
    int rc = 2;
    if (argc >= 3) {
        struct llm * l = llm_create(argv[1], LLM_BACKEND_AUTO, argv[2]);
        if (l != NULL) {
            char sys[1024];
            snprintf(sys, sizeof sys,
                     "<|im_start|>system\n%s<|im_end|>\n", SYSTEM);
            feed(l, sys, true);
            uint32_t sys_mark = llm_position(l);
            printf("=== sysMark=%u ===\n", sys_mark);
            run_variant(l, sys_mark, true);
            run_variant(l, sys_mark, false);
            llm_destroy(l);
            rc = 0;
        } else {
            fprintf(stderr, "story-cli: llm_create failed\n");
            rc = 1;
        }
    } else {
        fprintf(stderr, "usage: %s <model.gguf> <metallib>\n", argv[0]);
    }
    return rc;
}
