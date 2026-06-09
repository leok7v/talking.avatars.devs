// intent-cli.c -- experiment harness for the user-talk intent router.
//
// Primes a fixed analysis prompt + few-shot once (the "second context" the
// app would run on a separate KV), marks it, then for each scenario in a
// file rewinds to the mark, feeds STATE + INPUT, decodes the router reply,
// extracts the chosen ACTION and scores it against the expected one. Runs a
// tagged two-line format or one-line JSON, selected on the command line, so
// we can measure which a small model emits more reliably.
//
//   ./rnd/cli/build/intent-cli <model.gguf> <metallib> <scenarios.txt> [tagged|json]
//
// Deterministic decode (temp 0, top_k 1) so a rerun is byte-identical.

#include "llm/llm.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

enum { FMT_TAGGED = 0, FMT_JSON = 1 };

static const struct llm_options OPTS = {
    .temperature = 0.0f, .top_k = 1, .max_tokens = 48,
    .repeat_penalty = 1.0f, .repeat_window = 0, .seed = 1, .profile = false
};

// The action vocabulary the router may choose from. Order is irrelevant;
// the set is what extract_action matches against.
static const char * ACTIONS[] = {
    "buffer", "ignore", "pause", "resume", "answer", "steer", "stop"
};
enum { N_ACTIONS = (int)(sizeof(ACTIONS) / sizeof(ACTIONS[0])) };

// Shared instruction body; the format tail is appended per mode so the
// few-shot answers and the asked-for shape always agree. Narrowed to the
// Tier-2 job: stop/pause/resume are hard-coded phrases and incomplete
// buffering is a heuristic, both handled before the model runs, so the
// model only ever decides answer | ignore | stop and defaults to ignore.
static const char * SYS_BODY =
    "You route a child's speech while a cheerful frog tells stories and "
    "answers questions out loud. You only see speech that is already a "
    "complete thought and is not a plain stop or keep-going command (those "
    "are handled before you). Given the STATE (idle or speaking) and the "
    "child's words (INPUT), choose ONE ACTION and a cleaned TEXT.\n"
    "\n"
    "ACTIONS:\n"
    "answer  the child asked something, gave feedback, or wants the story "
    "to change. Put what they want answered or changed in TEXT.\n"
    "ignore  a tiny reaction (yay, cool, haha, um) or anything you are "
    "unsure about. When in doubt choose ignore so the frog keeps going.\n"
    "stop    the child clearly wants to end.\n"
    "\n"
    "Apply spoken corrections (no, scratch that, i mean) so TEXT holds only "
    "what the child finally meant. TEXT is empty for ignore and stop.";

static const char * TAIL_TAGGED =
    " Reply with exactly two lines and nothing else:\n"
    "ACTION: <action>\n"
    "TEXT: <cleaned words or empty>";

static const char * TAIL_JSON =
    " Reply with one line of JSON and nothing else:\n"
    "{\"action\": \"<action>\", \"text\": \"<cleaned words or empty>\"}";

struct shot {
    const char * state;
    const char * in;
    const char * action;
    const char * text;
};

// Few-shot teaches the format and one example per action. Kept distinct
// from intent-scenarios.txt so the file tests generalization, not recall.
static const struct shot SHOTS[] = {
    { "speaking", "yay",                                 "ignore", ""                 },
    { "speaking", "how do birds fly",                    "answer", "how do birds fly" },
    { "speaking", "make it scarier",                     "answer", "make it scarier"  },
    { "idle",     "tell me about cats no scratch that dogs", "answer", "tell me about dogs" },
    { "speaking", "uh the the",                          "ignore", ""                 },
    { "idle",     "i am all done",                       "stop",   ""                 },
};
enum { N_SHOTS = (int)(sizeof(SHOTS) / sizeof(SHOTS[0])) };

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

static void feed(struct llm * l, const char * text, bool bos) {
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, text, bos, &ids, &n);
    llm_feed(l, ids, n);
    free(ids);
}

// Render one shot's assistant reply in the requested format.
static void render_reply(int mode, const char * action, const char * text,
                         char * out, size_t cap) {
    if (mode == FMT_JSON) {
        snprintf(out, cap, "{\"action\": \"%s\", \"text\": \"%s\"}",
                 action, text);
    } else {
        snprintf(out, cap, "ACTION: %s\nTEXT: %s", action, text);
    }
}

// Lay down system + few-shot as closed ChatML turns; return the KV mark
// every scenario rewinds back to.
static uint32_t build_prime(struct llm * l, int mode) {
    char sys[2048];
    const char * tail = (mode == FMT_JSON) ? TAIL_JSON : TAIL_TAGGED;
    snprintf(sys, sizeof sys, "<|im_start|>system\n%s%s<|im_end|>\n",
             SYS_BODY, tail);
    feed(l, sys, true);
    for (int i = 0; i < N_SHOTS; i++) {
        char turn[1024];
        char reply[512];
        snprintf(turn, sizeof turn,
                 "<|im_start|>user\nSTATE: %s\nINPUT: %s<|im_end|>\n"
                 "<|im_start|>assistant\n",
                 SHOTS[i].state, SHOTS[i].in);
        feed(l, turn, false);
        render_reply(mode, SHOTS[i].action, SHOTS[i].text, reply, sizeof reply);
        char closed[640];
        snprintf(closed, sizeof closed, "%s<|im_end|>\n", reply);
        feed(l, closed, false);
    }
    return llm_position(l);
}

// Case-insensitive substring search.
static const char * find_ci(const char * hay, const char * needle) {
    const char * hit = NULL;
    size_t nlen = strlen(needle);
    const char * p = hay;
    while (hit == NULL && *p != '\0') {
        if (strncasecmp(p, needle, nlen) == 0) { hit = p; }
        else { p++; }
    }
    return hit;
}

// Pull the chosen action out of a router reply in either format. Anchors on
// the word "action", then returns the first known action word that follows.
// Empty string when none is found (a parse failure).
static void extract_action(const char * raw, char * out, size_t cap) {
    out[0] = '\0';
    const char * at = find_ci(raw, "action");
    const char * scan = (at != NULL) ? at + 6 : raw;
    int chosen = -1;
    size_t pos = 0, len = strlen(scan);
    while (chosen < 0 && pos < len) {
        int hit = -1;
        for (int a = 0; a < N_ACTIONS && hit < 0; a++) {
            size_t alen = strlen(ACTIONS[a]);
            if (strncasecmp(scan + pos, ACTIONS[a], alen) == 0) { hit = a; }
        }
        if (hit >= 0) { chosen = hit; }
        else { pos++; }
    }
    if (chosen >= 0) { snprintf(out, cap, "%s", ACTIONS[chosen]); }
}

struct tally { int total; int parse_ok; int action_ok; };

static void run_case(struct llm * l, uint32_t mark, int mode,
                     const char * state, const char * in,
                     const char * exp_action, const char * exp_text,
                     struct tally * t) {
    char delta[1024];
    snprintf(delta, sizeof delta,
             "<|im_start|>user\nSTATE: %s\nINPUT: %s<|im_end|>\n"
             "<|im_start|>assistant\n", state, in);
    uint32_t * ids = NULL; size_t n = 0;
    llm_tokenize(l, delta, false, &ids, &n);
    struct sink s = {0};
    struct llm_metrics m = {0};
    llm_rewind(l, mark);
    llm_generate_continue(l, ids, n, &OPTS, collect, &s, &m);
    free(ids);
    char got_action[32];
    extract_action(s.data ? s.data : "", got_action, sizeof got_action);
    bool parsed = got_action[0] != '\0';
    bool matched = parsed && strcmp(got_action, exp_action) == 0;
    t->total++;
    if (parsed)  { t->parse_ok++; }
    if (matched) { t->action_ok++; }
    printf("<<<CASE>>> state=%s | in=%s\n", state, in);
    printf("<<<EXPECT>>> action=%s | text=%s\n", exp_action, exp_text);
    printf("<<<GOT>>> %s\n", s.data ? s.data : "");
    printf("<<<VERDICT>>> action=%s parse=%s match=%s\n",
           parsed ? got_action : "(none)",
           parsed ? "ok" : "FAIL", matched ? "ok" : "MISS");
    printf("<<<END>>>\n");
    fflush(stdout);
    free(s.data);
}

static void chomp(char * line) {
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) {
        line[--n] = '\0';
    }
}

// Copy the value after a "KEY:" prefix into dst, trimming one leading space.
static void take_value(const char * line, size_t key_len,
                       char * dst, size_t cap) {
    const char * v = line + key_len;
    if (*v == ' ') { v++; }
    snprintf(dst, cap, "%s", v);
}

static int run_file(struct llm * l, uint32_t mark, int mode,
                    FILE * f, struct tally * t) {
    char line[1024];
    char state[64]   = {0};
    char in[512]     = {0};
    char action[32]  = {0};
    char text[512]   = {0};
    bool have = false;
    while (fgets(line, sizeof line, f) != NULL) {
        chomp(line);
        if (strcmp(line, "===") == 0) {
            if (have && in[0] != '\0') {
                run_case(l, mark, mode, state, in, action, text, t);
            }
            state[0] = in[0] = action[0] = text[0] = '\0';
            have = false;
        } else if (line[0] == '#' || line[0] == '\0') {
            ;   // comment or blank
        } else if (strncmp(line, "STATE:", 6) == 0) {
            take_value(line, 6, state, sizeof state); have = true;
        } else if (strncmp(line, "IN:", 3) == 0) {
            take_value(line, 3, in, sizeof in); have = true;
        } else if (strncmp(line, "ACTION:", 7) == 0) {
            take_value(line, 7, action, sizeof action); have = true;
        } else if (strncmp(line, "TEXT:", 5) == 0) {
            take_value(line, 5, text, sizeof text); have = true;
        }
    }
    if (have && in[0] != '\0') {
        run_case(l, mark, mode, state, in, action, text, t);
    }
    return 0;
}

int main(int argc, char ** argv) {
    int rc = 2;
    if (argc >= 4) {
        int mode = (argc > 4 && strcmp(argv[4], "json") == 0)
            ? FMT_JSON : FMT_TAGGED;
        struct llm * l = llm_create(argv[1], LLM_BACKEND_AUTO, argv[2]);
        FILE * f = l ? fopen(argv[3], "r") : NULL;
        if (l != NULL && f != NULL) {
            uint32_t mark = build_prime(l, mode);
            printf("=== format=%s primeMark=%u ===\n",
                   mode == FMT_JSON ? "json" : "tagged", mark);
            struct tally t = {0};
            run_file(l, mark, mode, f, &t);
            printf("=== SUMMARY format=%s total=%d parse_ok=%d action_ok=%d ===\n",
                   mode == FMT_JSON ? "json" : "tagged",
                   t.total, t.parse_ok, t.action_ok);
            rc = 0;
        } else {
            fprintf(stderr, "intent-cli: open model/scenarios failed\n");
            rc = 1;
        }
        if (f != NULL) { fclose(f); }
        if (l != NULL) { llm_destroy(l); }
    } else {
        fprintf(stderr,
                "usage: %s <model.gguf> <metallib> <scenarios.txt> [tagged|json]\n",
                argv[0]);
    }
    return rc;
}
