// tts.c -- implementation of the tts.h facade. Derived from
// tts.cli/kittens_tts_cli.c, stripped of #embed / WAV / ffmpeg / argv
// and reworked to load resources from file paths and return PCM in
// memory instead of writing a file.

#include "tts/tts.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>

#include "kittens.h"
#include "kitten_symbols.h"

// ---- phonemizer surface (implemented in phonemizer.c) --------------
typedef void * PhonemizerHandle;
PhonemizerHandle phonemizer_create(const char * rules_path,
                                   const char * list_path,
                                   const char * dialect);
char * phonemizer_phonemize(PhonemizerHandle h, const char * text);
void   phonemizer_free_string(char * s);
void   phonemizer_destroy(PhonemizerHandle h);

// ---- audio model constants (mirror the Swift Backend contract) -----
enum { SAMPLE_RATE = 24000 };
enum { STYLE_DIM   = 256 };
enum { VOICE_ROWS  = 400 };
enum { PARA_SIL_MS = 180 };   // silence before a new paragraph
enum { SENT_SIL_MS = 80 };    // silence before a new sentence

// ---- voice catalog (friendly <-> internal) -------------------------
// Per-voice speed now lives in the Swift Voice enum; the caller passes the
// final rate, so the engine applies it as-is.
struct voice_entry {
    const char * friendly;
    const char * internal;
};
static const struct voice_entry VOICES[] = {
    { "Hugo",   "expr-voice-4-m" },
    { "Luna",   "expr-voice-3-f" },
    { "Kiki",   "expr-voice-5-f" },
    { "Leo",    "expr-voice-5-m" },
    { "Bella",  "expr-voice-2-f" },
    { "Jasper", "expr-voice-2-m" },
    { "Bruno",  "expr-voice-3-m" },
    { "Rosie",  "expr-voice-4-f" },
};
enum { N_VOICES = (int)(sizeof(VOICES) / sizeof(VOICES[0])) };

static const struct voice_entry * voice_lookup(const char * name) {
    const struct voice_entry * found = NULL;
    int i = 0;
    while (i < N_VOICES && found == NULL) {
        if (strcasecmp(name, VOICES[i].friendly) == 0
            || strcmp(name, VOICES[i].internal) == 0) {
            found = &VOICES[i];
        }
        i++;
    }
    return found;
}

// ---- IPA code-point -> phoneme id ----------------------------------
enum { SYM_MAP_SIZE = 0x2300 };

struct tts {
    struct kittens_ctx * core;
    PhonemizerHandle     phon;
    unsigned char *      voices;     // raw voices.safetensors bytes
    size_t               voices_len;
    int                  sym_id[SYM_MAP_SIZE];
};

static void symbol_map_build(struct tts * t) {
    int i = 0;
    while (i < SYM_MAP_SIZE) { t->sym_id[i] = -1; i++; }
    i = 0;
    while (i < KITTEN_SYMBOL_N) {
        unsigned cp = KITTEN_SYMBOL_CP[i];
        if (cp < SYM_MAP_SIZE) { t->sym_id[cp] = i; }   // later wins
        i++;
    }
}

static int symbol_id(const struct tts * t, unsigned cp) {
    int id = -1;
    if (cp < SYM_MAP_SIZE) { id = t->sym_id[cp]; }
    return id;
}

static int utf8_decode(const char * s, size_t n, size_t * i,
                       unsigned * cp) {
    int ok = 0;
    unsigned char c0 = (unsigned char)s[*i];
    if (c0 < 0x80) {
        *cp = c0; *i += 1; ok = 1;
    } else if ((c0 & 0xE0) == 0xC0 && *i + 1 < n) {
        *cp = ((c0 & 0x1Fu) << 6)
            | ((unsigned char)s[*i + 1] & 0x3Fu);
        *i += 2; ok = 1;
    } else if ((c0 & 0xF0) == 0xE0 && *i + 2 < n) {
        *cp = ((c0 & 0x0Fu) << 12)
            | (((unsigned char)s[*i + 1] & 0x3Fu) << 6)
            | ((unsigned char)s[*i + 2] & 0x3Fu);
        *i += 3; ok = 1;
    } else if ((c0 & 0xF8) == 0xF0 && *i + 3 < n) {
        *cp = ((c0 & 0x07u) << 18)
            | (((unsigned char)s[*i + 1] & 0x3Fu) << 12)
            | (((unsigned char)s[*i + 2] & 0x3Fu) << 6)
            | ((unsigned char)s[*i + 3] & 0x3Fu);
        *i += 4; ok = 1;
    } else {
        *i += 1;   // resync past a bad byte
    }
    return ok;
}

// Token shape matches Swift PhonemeVocab.phonemize:
// [0, <ipa ids>, <term?>, 10, 0]; 0 = pad, 10 = ellipsis/terminator.
static int sentence_to_ids(const struct tts * t, const char * ipa,
                           char term, int32_t * ids, int cap) {
    int n = 0;
    ids[n++] = 0;
    size_t i = 0, len = strlen(ipa);
    int last_emitted = -1;
    while (i < len && n < cap - 3) {
        unsigned cp = 0;
        if (utf8_decode(ipa, len, &i, &cp)) {
            int id = symbol_id(t, cp);
            if (id >= 0) { ids[n++] = id; last_emitted = id; }
        }
    }
    if (term != 0 && n < cap - 3) {
        int tid = symbol_id(t, (unsigned char)term);
        if (tid >= 0 && tid != last_emitted) { ids[n++] = tid; }
    }
    ids[n++] = 10;
    ids[n++] = 0;
    return n;
}

// Minimal safetensors reader: u64 header length, JSON header, packed
// F32 data. Returns a pointer into t->voices (no copy) for the named
// tensor as a flat [400 * 256] row-major buffer, or NULL.
static const float * voice_embedding(const struct tts * t,
                                     const char * internal_name) {
    const float * rows = NULL;
    if (t->voices == NULL || t->voices_len < 8) { return NULL; }
    uint64_t hlen = 0;
    memcpy(&hlen, t->voices, 8);
    if (8 + hlen > t->voices_len) { return NULL; }
    const char * json = (const char *)t->voices + 8;
    size_t data_base = 8 + (size_t)hlen;
    char key[64];
    int klen = snprintf(key, sizeof key, "\"%s\"", internal_name);
    const char * at = memmem(json, (size_t)hlen, key, (size_t)klen);
    if (at != NULL) {
        const char * doff = strstr(at, "\"data_offsets\"");
        const char * lb = (doff != NULL) ? strchr(doff, '[') : NULL;
        if (lb != NULL) {
            long start = 0, end = 0;
            if (sscanf(lb + 1, "%ld , %ld", &start, &end) == 2
                && start >= 0) {
                // The caller indexes up to VOICE_ROWS*STYLE_DIM floats off
                // the returned pointer, so the whole block must be present,
                // not just its start. Comparisons stay overflow-safe
                // (data_base <= voices_len was checked above).
                size_t need = (size_t)VOICE_ROWS * STYLE_DIM * sizeof(float);
                bool   fits = (size_t)start <= t->voices_len - data_base
                           && need <= t->voices_len
                                      - (data_base + (size_t)start);
                if (fits) {
                    rows = (const float *)(t->voices
                            + data_base + (size_t)start);
                }
                (void)end;
            }
        }
    }
    return rows;
}

// ---- growable f32 audio buffer -------------------------------------
struct audio_buf { float * data; size_t n; size_t cap; };

static int audio_reserve(struct audio_buf * b, size_t extra) {
    int ok = 1;
    if (b->n + extra > b->cap) {
        size_t want = (b->cap == 0) ? (size_t)SAMPLE_RATE : b->cap;
        while (want < b->n + extra) { want *= 2; }
        float * p = (float *)realloc(b->data, want * sizeof(float));
        if (p == NULL) {
            ok = 0;
        } else {
            b->data = p;
            b->cap = want;
        }
    }
    return ok;
}
static void audio_push_silence(struct audio_buf * b, int samples) {
    if (samples > 0 && audio_reserve(b, (size_t)samples)) {
        memset(b->data + b->n, 0, (size_t)samples * sizeof(float));
        b->n += (size_t)samples;
    }
}
static void audio_push(struct audio_buf * b, const float * src,
                       size_t count) {
    if (count > 0 && audio_reserve(b, count)) {
        memcpy(b->data + b->n, src, count * sizeof(float));
        b->n += count;
    }
}

// ---- synthesis -----------------------------------------------------
struct synth_ctx {
    struct tts *  t;
    const float * voice;     // [400 * 256]
    float         speed;     // already × speed prior
};

static void synth_sentence(struct synth_ctx * s, const char * text,
                           char term, int silence_ms,
                           struct audio_buf * out) {
    char * ipa = phonemizer_phonemize(s->t->phon, text);
    if (ipa != NULL) {
        int32_t ids[4096];
        int n_ids = sentence_to_ids(s->t, ipa, term, ids, 4096);
        phonemizer_free_string(ipa);
        int ref = (int)strlen(text);
        if (ref > VOICE_ROWS - 1) { ref = VOICE_ROWS - 1; }
        const float * style = s->voice + (size_t)ref * STYLE_DIM;
        int sil = (int)((double)silence_ms * (SAMPLE_RATE / 1000.0)
                        / (double)s->speed);
        audio_push_silence(out, sil);
        struct kittens_audio a = kittens_synthesize(
            s->t->core, ids, n_ids, style, s->speed);
        if (a.samples != NULL) {
            audio_push(out, a.samples, (size_t)a.n_samples);
            kittens_audio_free(a);
        }
    }
}

static void synth_paragraph(struct synth_ctx * s, const char * para,
                            size_t len, int first_para,
                            struct audio_buf * out, int * emitted) {
    size_t i = 0;
    while (i < len) {
        size_t start = i;
        while (i < len && para[i] != '.' && para[i] != '!'
               && para[i] != '?') { i++; }
        char term = (i < len) ? para[i] : 0;
        size_t end = (i < len) ? i + 1 : i;
        size_t a = start, b = end;
        while (a < b && isspace((unsigned char)para[a])) { a++; }
        while (b > a && isspace((unsigned char)para[b - 1])) { b--; }
        int has_text = (b > a)
            && !(b - a == 1 && para[a] == term && term != 0);
        if (has_text) {
            char buf[2048];
            size_t m = b - a;
            if (m > sizeof(buf) - 1) { m = sizeof(buf) - 1; }
            memcpy(buf, para + a, m);
            buf[m] = '\0';
            int first_sentence = (start == 0);
            int sil = (*emitted == 0) ? 0
                    : ((first_para && first_sentence) ? PARA_SIL_MS
                                                      : SENT_SIL_MS);
            synth_sentence(s, buf, term, sil, out);
            *emitted = 1;
        }
        i = end;
    }
}

static void synth_document(struct synth_ctx * s, const char * text,
                           struct audio_buf * out) {
    int emitted = 0;
    size_t i = 0, len = strlen(text);
    while (i < len) {
        size_t start = i;
        while (i < len && text[i] != '\n') { i++; }
        synth_paragraph(s, text + start, i - start, 1, out, &emitted);
        if (i < len) { i++; }   // skip the '\n'
    }
}

// ---- file slurp ----------------------------------------------------
static unsigned char * slurp(const char * path, size_t * out_len) {
    unsigned char * buf = NULL;
    *out_len = 0;
    FILE * f = fopen(path, "rb");
    if (f != NULL) {
        fseek(f, 0, SEEK_END);
        long sz = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (sz > 0) {
            buf = (unsigned char *)malloc((size_t)sz);
            if (buf != NULL) {
                size_t got = fread(buf, 1, (size_t)sz, f);
                if (got == (size_t)sz) {
                    *out_len = got;
                } else {
                    free(buf);
                    buf = NULL;
                }
            }
        }
        fclose(f);
    }
    return buf;
}

// ---- public API ----------------------------------------------------
tts_t * tts_create(const char * gguf_path, const char * voices_path,
                   const char * rules_path, const char * list_path) {
    tts_t * t = (tts_t *)calloc(1, sizeof(*t));
    if (t == NULL) { return NULL; }
    symbol_map_build(t);
    t->voices = slurp(voices_path, &t->voices_len);
    t->phon = phonemizer_create(rules_path, list_path, "en-us");
    t->core = kittens_create(gguf_path);
    if (t->voices == NULL || t->phon == NULL || t->core == NULL) {
        tts_destroy(t);
        return NULL;
    }
    return t;
}

void tts_destroy(tts_t * t) {
    if (t == NULL) { return; }
    if (t->core != NULL) { kittens_destroy(t->core); }
    if (t->phon != NULL) { phonemizer_destroy(t->phon); }
    free(t->voices);
    free(t);
}

float * tts_speak(tts_t * t, const char * text, const char * voice,
                  float speed, uint64_t * n_out) {
    if (n_out != NULL) { *n_out = 0; }
    if (t == NULL || text == NULL) { return NULL; }
    const struct voice_entry * ve = voice_lookup(
        voice != NULL ? voice : "Kiki");
    if (ve == NULL) { ve = voice_lookup("Kiki"); }
    const float * emb = voice_embedding(t, ve->internal);
    if (emb == NULL) { return NULL; }
    struct synth_ctx s = { t, emb, speed };
    struct audio_buf out = { NULL, 0, 0 };
    synth_document(&s, text, &out);
    if (out.n == 0) { free(out.data); return NULL; }
    if (n_out != NULL) { *n_out = (uint64_t)out.n; }
    return out.data;
}

void tts_free(float * pcm) { free(pcm); }

int tts_sample_rate(void) { return SAMPLE_RATE; }
