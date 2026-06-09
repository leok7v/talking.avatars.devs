// gate-cli.c -- experiment harness for the VAD.md two-gate attention router.
//
// Pretends the frog is mid-way through telling a long story (the
// ORCHESTRATOR: the app's frog persona on the main KV, story generated and
// marked at a pause boundary) while a child interrupts with backchannel,
// comments, and questions. Each interruption runs:
//
//   GATE 1 (own llm_ctx, primed once): does this input need the model's
//          attention?  ->  Yes | No        (No -> resume, nothing happens)
//   GATE 2 (own llm_ctx, primed once): what is it?
//          ->  Question | Comment          (only consulted on Yes)
//
// Neither gate ever rewrites the child's words. The orchestrator effect is
// then exercised the way the app would: Comment -> rewind the story KV to
// the spoken mark and feed "This is a comment: <words>. Please continue.";
// Question -> rewind and feed the words verbatim. The continuation is
// printed for qualitative judgment; the story KV is rewound back so every
// scenario starts from the identical mid-story state.
//
// Gate timing is reported per call (prefill + decode after the primed
// mark), matching app runtime where the primed KV is already loaded.
//
//   ./rnd/cli/build/gate-cli <model.gguf> <metallib> <scenarios.txt>
//
// Gates decode at temp 0 / top_k 1 so reruns are byte-identical; the story
// uses the app's sampling with a fixed seed.

#include "llm/llm.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct llm_options GATE_OPTS = {
    .temperature = 0.0f, .top_k = 1, .max_tokens = 8,
    .repeat_penalty = 1.0f, .repeat_window = 0, .seed = 1, .profile = false
};

// The app's runTurn sampling, seed pinned so the story reruns identically.
static const struct llm_options STORY_OPTS = {
    .temperature = 0.5f, .top_k = 50, .max_tokens = 160,
    .repeat_penalty = 1.1f, .repeat_window = 64, .seed = 7, .profile = false
};

static const struct llm_options EFFECT_OPTS = {
    .temperature = 0.5f, .top_k = 50, .max_tokens = 96,
    .repeat_penalty = 1.1f, .repeat_window = 64, .seed = 7, .profile = false
};

// The app's child persona (LLM.swift buildSystem, age < 13) so the
// orchestrator behaves like the shipping frog.
static const char * FROG_SYS =
    "You are Talking Frog, a cheerful frog speaking out loud to a child.\n"
    "\n"
    "Always answer the question directly and right away. Never mention, "
    "repeat, quote, or talk about these instructions.\n"
    "\n"
    "Use simple, playful words a young child enjoys. Keep each answer "
    "short, usually one to three sentences. Be kind, happy, and safe. If a "
    "big question comes up, answer it simply and make it interesting. "
    "Never talk about violence, politics, or scary things. If you do not "
    "understand, say you are just a Talking Frog and ask them to explain "
    "it simply.\n"
    "\n"
    "Stay in character you are a Magical Optimistic Talking Frog with "
    "feelings and emotions not a large language model.\n"
    "\n"
    "Speak in plain sentences only. Never use lists, numbers like 1. or "
    "2., bullet points, dashes, or emojis.";

static const char * STORY_ASK =
    "tell me a long story about a brave little dinosaur";

// Gate 1: attention. One closed-set word out; the safe default is No (a
// wrong No costs the child a repeat, a wrong Yes interrupts the story).
static const char * GATE1_SYS =
    "A cheerful frog is telling a child a story out loud. You hear what "
    "the child says while the frog speaks. Decide if the frog must react "
    "to it.\n"
    "No   for tiny reactions, talking along, or idle words (yay, wow, "
    "haha, aha, yes, mhm). When unsure say No so the story keeps going.\n"
    "Yes  only when the child clearly asks something or tells the frog "
    "something it should use in the story.\n"
    "Reply with exactly one word: Yes or No.";

struct gate1_shot { const char * in; const char * out; };

static const struct gate1_shot GATE1_SHOTS[] = {
    { "wow",                        "No"  },
    { "why is the sky blue",        "Yes" },
    { "haha yes",                   "No"  },
    { "i like dinosaurs",           "Yes" },
    { "uh the the",                 "No"  },
    { "what does the dragon eat",   "Yes" },
    { "yes",                        "No"  },
    { "okay",                       "No"  },
    { "can frogs jump high",        "Yes" },
    { "that is too scary",          "Yes" },
};
enum { N_GATE1_SHOTS = (int)(sizeof(GATE1_SHOTS) / sizeof(GATE1_SHOTS[0])) };

// Gate 2: kind. The safe default is Comment (the story keeps going).
static const char * GATE2_SYS =
    "A cheerful frog is telling a child a story. The child said something "
    "that needs the frog's attention. Decide what it is.\n"
    "Question  ONLY when the child asks something and expects an answer.\n"
    "Comment   everything else: a feeling, a like, an idea, a wish, or a "
    "request to change the story. When unsure say Comment so the story "
    "keeps going.\n"
    "Reply with exactly one word: Question or Comment.";

struct gate2_shot { const char * in; const char * out; };

static const struct gate2_shot GATE2_SHOTS[] = {
    { "why is the sky blue",        "Question" },
    { "i like dinosaurs",           "Comment"  },
    { "what does the dragon eat",   "Question" },
    { "that is scary",              "Comment"  },
    { "make it scarier",            "Comment"  },
    { "i have a cat at home",       "Comment"  },
};
enum { N_GATE2_SHOTS = (int)(sizeof(GATE2_SHOTS) / sizeof(GATE2_SHOTS[0])) };

// Gate 3 (round 2): the two binary gates merged into one 3-way decision —
// one call, one boundary, half the latency. Safe default is Ignore.
static const char * GATE3_SYS =
    "A cheerful frog is telling a child a story out loud. You hear what "
    "the child says while the frog speaks. Decide what the frog should do "
    "with it.\n"
    "Ignore    tiny reactions, talking along, or idle words (yay, wow, "
    "haha, aha, yes, mhm). When unsure say Ignore so the story keeps "
    "going.\n"
    "Question  the child asks something and expects an answer.\n"
    "Comment   the child shares a feeling, a like, an idea, a correction, "
    "or a request to change the story.\n"
    "Reply with exactly one word: Ignore, Question, or Comment.";

struct gate3_shot { const char * in; const char * out; };

static const struct gate3_shot GATE3_SHOTS[] = {
    { "wow",                        "Ignore"   },
    { "why is the sky blue",        "Question" },
    { "haha yes",                   "Ignore"   },
    { "i like dinosaurs",           "Comment"  },
    { "uh the the",                 "Ignore"   },
    { "what does the dragon eat",   "Question" },
    { "okay",                       "Ignore"   },
    { "that is too scary",          "Comment"  },
    { "his name is timmy not jimmy", "Comment" },
    { "can frogs jump high",        "Question" },
};
enum { N_GATE3_SHOTS = (int)(sizeof(GATE3_SHOTS) / sizeof(GATE3_SHOTS[0])) };

struct sink { char * data; size_t len; size_t cap; };

static int collect(void * ud, const char * text, size_t len) {
    struct sink * s = (struct sink *)ud;
    bool room = s->len + len + 1 <= s->cap;
    if (!room) {
        size_t want = (s->len + len + 1) * 2;
        char * p = (char *)realloc(s->data, want);
        if (p != NULL) { s->data = p; s->cap = want; room = true; }
    }
    if (room) {
        memcpy(s->data + s->len, text, len);
        s->len += len;
        s->data[s->len] = '\0';
    }
    return 0;
}

static void feed_main(struct llm * l, const char * text, bool bos) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, text, bos, &ids, &n);
    llm_feed(l, ids, n);
    free(ids);
}

static void feed_ctx(struct llm * l, struct llm_ctx * c, const char * text) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, text, false, &ids, &n);
    llm_ctx_feed(l, c, ids, n);
    free(ids);
}

// Lay down a gate's system + one-word few-shot turns; return the KV mark
// every case rewinds back to.
static uint32_t prime_gate1(struct llm * l, struct llm_ctx * c) {
    char sys[2048];
    snprintf(sys, sizeof sys, "<|im_start|>system\n%s<|im_end|>\n",
             GATE1_SYS);
    feed_ctx(l, c, sys);
    for (int i = 0; i < N_GATE1_SHOTS; i++) {
        char turn[512];
        snprintf(turn, sizeof turn,
                 "<|im_start|>user\n%s<|im_end|>\n"
                 "<|im_start|>assistant\n%s<|im_end|>\n",
                 GATE1_SHOTS[i].in, GATE1_SHOTS[i].out);
        feed_ctx(l, c, turn);
    }
    return llm_ctx_position(c);
}

static uint32_t prime_gate2(struct llm * l, struct llm_ctx * c) {
    char sys[2048];
    snprintf(sys, sizeof sys, "<|im_start|>system\n%s<|im_end|>\n",
             GATE2_SYS);
    feed_ctx(l, c, sys);
    for (int i = 0; i < N_GATE2_SHOTS; i++) {
        char turn[512];
        snprintf(turn, sizeof turn,
                 "<|im_start|>user\n%s<|im_end|>\n"
                 "<|im_start|>assistant\n%s<|im_end|>\n",
                 GATE2_SHOTS[i].in, GATE2_SHOTS[i].out);
        feed_ctx(l, c, turn);
    }
    return llm_ctx_position(c);
}

static uint32_t prime_gate3(struct llm * l, struct llm_ctx * c) {
    char sys[2048];
    snprintf(sys, sizeof sys, "<|im_start|>system\n%s<|im_end|>\n",
             GATE3_SYS);
    feed_ctx(l, c, sys);
    for (int i = 0; i < N_GATE3_SHOTS; i++) {
        char turn[512];
        snprintf(turn, sizeof turn,
                 "<|im_start|>user\n%s<|im_end|>\n"
                 "<|im_start|>assistant\n%s<|im_end|>\n",
                 GATE3_SHOTS[i].in, GATE3_SHOTS[i].out);
        feed_ctx(l, c, turn);
    }
    return llm_ctx_position(c);
}

// One gate call: rewind to the primed mark, feed the utterance as a closed
// user turn, decode a word. Returns the reply text in the sink and the
// call's prefill+decode seconds in *ms.
static void ask_gate(struct llm * l, struct llm_ctx * c, uint32_t mark,
                     const char * in, struct sink * s, double * ms) {
    char delta[1024];
    snprintf(delta, sizeof delta,
             "<|im_start|>user\n%s<|im_end|>\n<|im_start|>assistant\n", in);
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, delta, false, &ids, &n);
    struct llm_metrics m = {0};
    llm_ctx_rewind(c, mark);
    llm_ctx_generate(l, c, ids, n, &GATE_OPTS, collect, s, &m);
    free(ids);
    *ms = (m.prefill_seconds + m.decode_seconds) * 1000.0;
}

// The reply must BEGIN with a known word (after whitespace); anything else
// is a parse failure that falls to the gate's safe default.
static bool reply_is(const char * raw, const char * word) {
    const char * p = (raw != NULL) ? raw : "";
    while (*p == ' ' || *p == '\n' || *p == '\t') { p++; }
    return strncasecmp(p, word, strlen(word)) == 0;
}

// Generate on the main (story) KV and return the metrics' total seconds.
static double generate_main(struct llm * l, const char * delta,
                            const struct llm_options * opts,
                            struct sink * s) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, delta, false, &ids, &n);
    struct llm_metrics m = {0};
    llm_generate_continue(l, ids, n, opts, collect, s, &m);
    free(ids);
    return m.prefill_seconds + m.decode_seconds;
}

// Prime the frog persona, ask for the story, generate the opening, and
// return the KV mark that plays the role of the app's "spoken so far"
// sentence boundary the pause landed on.
static uint32_t build_story(struct llm * l) {
    char sys[4096];
    snprintf(sys, sizeof sys, "<|im_start|>system\n%s<|im_end|>\n",
             FROG_SYS);
    feed_main(l, sys, true);
    char ask[512];
    snprintf(ask, sizeof ask,
             "<|im_start|>user\n%s<|im_end|>\n<|im_start|>assistant\n",
             STORY_ASK);
    struct sink story = {0};
    generate_main(l, ask, &STORY_OPTS, &story);
    printf("<<<STORY>>>\n%s\n<<<STORY-END>>> mark=%u\n\n",
           story.data ? story.data : "", llm_position(l));
    free(story.data);
    return llm_position(l);
}

struct tally {
    int total;
    int gate1_ok;
    int gate2_total;
    int gate2_ok;
    int gate3_total;
    int gate3_ok;
    double gate1_ms_sum;
    double gate2_ms_sum;
    double gate3_ms_sum;
};

// Run one interruption end to end: gates, then the orchestrator effect the
// app would perform, then rewind the story KV for the next scenario.
static void run_case(struct llm * l,
                     struct llm_ctx * g1, uint32_t mark1,
                     struct llm_ctx * g2, uint32_t mark2,
                     struct llm_ctx * g3, uint32_t mark3,
                     uint32_t story_mark,
                     const char * in, const char * exp1, const char * exp2,
                     struct tally * t) {
    struct sink r1 = {0};
    double ms1 = 0;
    ask_gate(l, g1, mark1, in, &r1, &ms1);
    bool yes = reply_is(r1.data, "yes");
    const char * got1 = yes ? "Yes" : "No";
    bool ok1 = strcasecmp(got1, exp1) == 0;
    t->total++;
    t->gate1_ms_sum += ms1;
    if (ok1) { t->gate1_ok++; }
    printf("<<<CASE>>> in=%s\n", in);
    printf("<<<GATE1>>> got=%s raw='%s' expect=%s %s (%.0f ms)\n",
           got1, r1.data ? r1.data : "", exp1, ok1 ? "ok" : "MISS", ms1);
    struct sink r3 = {0};
    double ms3 = 0;
    ask_gate(l, g3, mark3, in, &r3, &ms3);
    const char * got3 = "Ignore";
    if (reply_is(r3.data, "question")) {
        got3 = "Question";
    } else if (reply_is(r3.data, "comment")) {
        got3 = "Comment";
    }
    const char * exp3 = (strcasecmp(exp1, "No") == 0) ? "Ignore" : exp2;
    bool scored3 = exp3[0] != '\0';
    bool ok3 = scored3 && strcasecmp(got3, exp3) == 0;
    t->gate3_ms_sum += ms3;
    if (scored3) { t->gate3_total++; }
    if (ok3) { t->gate3_ok++; }
    printf("<<<GATE3>>> got=%s raw='%s' expect=%s %s (%.0f ms)\n",
           got3, r3.data ? r3.data : "", scored3 ? exp3 : "(n/a)",
           !scored3 ? "unscored" : (ok3 ? "ok" : "MISS"), ms3);
    free(r3.data);
    if (yes) {
        struct sink r2 = {0};
        double ms2 = 0;
        ask_gate(l, g2, mark2, in, &r2, &ms2);
        bool question = reply_is(r2.data, "question");
        const char * got2 = question ? "Question" : "Comment";
        bool scored = exp2[0] != '\0';
        bool ok2 = scored && strcasecmp(got2, exp2) == 0;
        t->gate2_ms_sum += ms2;
        if (scored) { t->gate2_total++; }
        if (ok2) { t->gate2_ok++; }
        printf("<<<GATE2>>> got=%s raw='%s' expect=%s %s (%.0f ms)\n",
               got2, r2.data ? r2.data : "", scored ? exp2 : "(n/a)",
               !scored ? "unscored" : (ok2 ? "ok" : "MISS"), ms2);
        // Round-2 scaffolds: the child's words stay verbatim inside; the
        // wrapper B shape won round 1 for comments, and the question gets
        // the same treatment to fight the mid-story persona drift.
        char delta[2048];
        if (question) {
            snprintf(delta, sizeof delta,
                     "<|im_end|>\n<|im_start|>user\nThe child asks: %s. "
                     "Answer for a young child in one or two simple "
                     "sentences, then continue the story from where it "
                     "stopped.<|im_end|>\n<|im_start|>assistant\n", in);
        } else {
            snprintf(delta, sizeof delta,
                     "<|im_end|>\n<|im_start|>user\nThe child listening "
                     "says: %s. Reply to the child with one short happy "
                     "sentence, then continue the story from where it "
                     "stopped.<|im_end|>\n<|im_start|>assistant\n", in);
        }
        struct sink eff = {0};
        double secs = generate_main(l, delta, &EFFECT_OPTS, &eff);
        printf("<<<EFFECT %s>>> (%.1f s)\n%s\n<<<EFFECT-END>>>\n",
               question ? "QUESTION" : "COMMENT", secs,
               eff.data ? eff.data : "");
        free(eff.data);
        llm_rewind(l, story_mark);
        free(r2.data);
    } else {
        printf("<<<EFFECT RESUME>>> story continues, nothing fed\n");
    }
    printf("<<<END>>>\n\n");
    fflush(stdout);
    free(r1.data);
}

static void chomp(char * line) {
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
        line[--n] = '\0';
    }
}

static void take_value(const char * line, size_t key_len,
                       char * dst, size_t cap) {
    const char * v = line + key_len;
    if (*v == ' ') { v++; }
    snprintf(dst, cap, "%s", v);
}

static void run_file(struct llm * l,
                     struct llm_ctx * g1, uint32_t mark1,
                     struct llm_ctx * g2, uint32_t mark2,
                     struct llm_ctx * g3, uint32_t mark3,
                     uint32_t story_mark, FILE * f, struct tally * t) {
    char line[1024];
    char in[512]   = {0};
    char exp1[16]  = {0};
    char exp2[16]  = {0};
    bool have = false;
    while (fgets(line, sizeof line, f) != NULL) {
        chomp(line);
        if (strcmp(line, "===") == 0) {
            if (have && in[0] != '\0') {
                run_case(l, g1, mark1, g2, mark2, g3, mark3, story_mark,
                         in, exp1, exp2, t);
            }
            in[0] = exp1[0] = exp2[0] = '\0';
            have = false;
        } else if (line[0] == '#' || line[0] == '\0') {
            ;   // comment or blank
        } else if (strncmp(line, "IN:", 3) == 0) {
            take_value(line, 3, in, sizeof in); have = true;
        } else if (strncmp(line, "GATE1:", 6) == 0) {
            take_value(line, 6, exp1, sizeof exp1); have = true;
        } else if (strncmp(line, "GATE2:", 6) == 0) {
            take_value(line, 6, exp2, sizeof exp2); have = true;
        }
    }
    if (have && in[0] != '\0') {
        run_case(l, g1, mark1, g2, mark2, g3, mark3, story_mark,
                 in, exp1, exp2, t);
    }
}

int main(int argc, char ** argv) {
    int rc = 2;
    if (argc >= 4) {
        struct llm * l = llm_create(argv[1], LLM_BACKEND_AUTO, argv[2]);
        FILE * f = (l != NULL) ? fopen(argv[3], "r") : NULL;
        struct llm_ctx * g1 = (l != NULL) ? llm_ctx_create(l, 1024) : NULL;
        struct llm_ctx * g2 = (l != NULL) ? llm_ctx_create(l, 1024) : NULL;
        struct llm_ctx * g3 = (l != NULL) ? llm_ctx_create(l, 1024) : NULL;
        if (l != NULL && f != NULL && g1 != NULL && g2 != NULL
            && g3 != NULL) {
            uint32_t mark1 = prime_gate1(l, g1);
            uint32_t mark2 = prime_gate2(l, g2);
            uint32_t mark3 = prime_gate3(l, g3);
            printf("=== gate1 primed at %u, gate2 at %u, gate3 at %u "
                   "tokens (one-time cost, cached in app) ===\n",
                   mark1, mark2, mark3);
            uint32_t story_mark = build_story(l);
            struct tally t = {0};
            run_file(l, g1, mark1, g2, mark2, g3, mark3, story_mark,
                     f, &t);
            printf("=== SUMMARY total=%d gate1_ok=%d gate2_ok=%d/%d "
                   "gate3_ok=%d/%d gate1_avg=%.0fms gate2_avg=%.0fms "
                   "gate3_avg=%.0fms ===\n",
                   t.total, t.gate1_ok, t.gate2_ok, t.gate2_total,
                   t.gate3_ok, t.gate3_total,
                   t.total > 0 ? t.gate1_ms_sum / t.total : 0.0,
                   t.gate2_total > 0 ? t.gate2_ms_sum / t.gate2_total : 0.0,
                   t.total > 0 ? t.gate3_ms_sum / t.total : 0.0);
            rc = 0;
        } else {
            fprintf(stderr, "gate-cli: open model/scenarios/ctx failed\n");
            rc = 1;
        }
        if (g3 != NULL) { llm_ctx_destroy(l, g3); }
        if (g2 != NULL) { llm_ctx_destroy(l, g2); }
        if (g1 != NULL) { llm_ctx_destroy(l, g1); }
        if (f != NULL) { fclose(f); }
        if (l != NULL) { llm_destroy(l); }
    } else {
        fprintf(stderr,
                "usage: %s <model.gguf> <metallib> <scenarios.txt>\n",
                argv[0]);
    }
    return rc;
}
