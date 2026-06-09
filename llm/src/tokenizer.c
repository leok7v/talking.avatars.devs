// Byte-level BPE tokenizer (GPT-2 / Qwen3 style).

#ifndef TOKENIZER_C
#define TOKENIZER_C

// ============================================================================
// llm_config + llm_tokens — engine-wide types that originate here because
// tokenizer_load is their first consumer (config) / producer (tokens).
// ============================================================================

struct llm_config {
    int32_t vocab_size;
    int32_t bos_id;
    int32_t eos_id;
};

define_array(int32_t, llm_tokens);

// ============================================================================
// s2i — (data, length, int32) adapter over struct map, so BPE lookups don't
// have to build a struct chars for every probe.
// ============================================================================

static inline void s2i_init_if_needed(struct map * m) {
    if (m->key_size == 0) {
        map_init(m, MAP_KEY_CHARS,
                 sizeof(struct chars), sizeof(int32_t), NULL);
    }
}

static inline void s2i_put(struct map * m,
                           const char * k, size_t kn, int32_t v) {
    s2i_init_if_needed(m);
    struct chars key = { .data = (char *)k, .count = kn, .capacity = 0 };
    map_put(m, &key, &v);
}

static inline int32_t s2i_get(const struct map * m,
                              const char * k, size_t kn, int32_t miss) {
    int32_t r = miss;
    struct chars key = { .data = (char *)k, .count = kn, .capacity = 0 };
    int32_t * vp = (int32_t *)map_get((struct map *)m, &key);
    if (vp != NULL) { r = *vp; }
    return r;
}

static inline void s2i_free(struct map * m) {
    map_free(m);
}

// ============================================================================
// Tokenizer
// ============================================================================
//
// Byte-level BPE has a quirk: UTF-8 input bytes are first mapped through a
// fixed 256-entry "bytes-to-unicode" table so that whitespace + control
// bytes become printable unicode glyphs. Vocab + merges live in this
// remapped space. Encode: bytes → remapped chars → per-byte initial tokens
// → greedy merge by lowest rank. Decode: id → vocab string → reverse byte
// map → raw UTF-8.

// Matched at the head of the input before BPE: without this, markers like
// <|im_start|> get split into 6 byte-level pieces and the model sees
// garbled chat framing.
struct tokenizer_special {
    const char * str;
    int32_t      len;
    int32_t      id;
};

#define TOK_MAX_SPECIALS 16

// Vocab encoder family. BitNet/Falcon-E + Qwen 3.5 GGUFs carry
// tokenizer.ggml.model = "gpt2" — byte-level BPE with a merges table.
// Gemma 3 GGUFs carry "llama" — SentencePiece unigram with per-token
// scores and byte-fallback (<0xXX>) tokens.
enum tok_model_kind {
    TOK_BPE_GPT2   = 0,   // existing byte-level BPE path (default)
    TOK_SP_UNIGRAM = 1,   // SentencePiece Unigram (Kudo 2018) + byte fallback
};

// SentencePiece word-boundary marker (U+2581). Encoded as 3 bytes
// {0xE2,0x96,0x81} in UTF-8; substituted for ASCII spaces during SP
// encode and reversed back on decode.
#define TOK_SP_SPACE_B0 0xE2u
#define TOK_SP_SPACE_B1 0x96u
#define TOK_SP_SPACE_B2 0x81u

struct tokenizer {
    enum tok_model_kind      kind;
    int32_t                  vocab_size;
    struct chars *           vocab_strs;        // [vocab_size]
    struct map               vocab_to_id;       // chars → int32 token id
    struct map               merge_rank;        // BPE only: "tokA tokB" → rank
    float *                  vocab_scores;      // SP only: per-token log-prob
    uint8_t *                vocab_type;        // SP only: llama_token_type
    int32_t                  byte_token_id[256];// SP only: <0xXX> → token id (-1 missing)
    int32_t                  bos_id;
    int32_t                  eos_id;
    int32_t                  unk_id;            // SP only; -1 if unset
    int32_t                  byte_to_uni[256];  // BPE: codepoint per raw byte
    int32_t                  uni_to_byte[1024]; // BPE: sparse reverse; cp mod 1024
    int32_t                  n_specials;
    struct tokenizer_special specials[TOK_MAX_SPECIALS];
};

// GPT-2 bytes_to_unicode, built once into a static 256-entry table.
//   33..126, 161..172, 174..255 pass through directly.
//   0..32, 127..160, 173 map to codepoints 256, 257, ..., in order.
static int32_t bytes_to_unicode_cp(int32_t b) {
    static int32_t table[256];
    static int     built = 0;
    if (!built) {
        int32_t counter = 0;
        for (int32_t i = 0; i < 256; i++) {
            int32_t is_printable = (i >= 33  && i <= 126)
                                || (i >= 161 && i <= 172)
                                || (i >= 174 && i <= 255);
            if (is_printable) {
                table[i] = i;
            } else {
                table[i] = 256 + counter;
                counter++;
            }
        }
        built = 1;
    }
    return table[b & 0xFF];
}

// Encode codepoint cp as UTF-8 into out (up to 4 bytes); returns byte count.
static int32_t utf8_encode_cp(int32_t cp, char * out) {
    int32_t n = 0;
    if (cp < 0x80) {
        out[0] = (char)cp;
        n = 1;
    } else if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        n = 2;
    } else if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        n = 3;
    } else {
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6)  & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        n = 4;
    }
    return n;
}

static int32_t utf8_decode_one(const char * s, size_t n, int32_t * out_cp) {
    int32_t consumed = 0;
    if (n > 0) {
        unsigned char c0 = (unsigned char)s[0];
        if (c0 < 0x80) {
            *out_cp = c0;
            consumed = 1;
        } else if ((c0 & 0xE0) == 0xC0 && n >= 2) {
            *out_cp = ((c0 & 0x1F) << 6) | ((unsigned char)s[1] & 0x3F);
            consumed = 2;
        } else if ((c0 & 0xF0) == 0xE0 && n >= 3) {
            *out_cp = ((c0 & 0x0F) << 12)
                    | (((unsigned char)s[1] & 0x3F) << 6)
                    | ((unsigned char)s[2] & 0x3F);
            consumed = 3;
        } else if ((c0 & 0xF8) == 0xF0 && n >= 4) {
            *out_cp = ((c0 & 0x07) << 18)
                    | (((unsigned char)s[1] & 0x3F) << 12)
                    | (((unsigned char)s[2] & 0x3F) << 6)
                    | ((unsigned char)s[3] & 0x3F);
            consumed = 4;
        } else {
            *out_cp = 0xFFFD;
            consumed = 1;
        }
    }
    return consumed;
}

static void tokenizer_build_byte_maps(struct tokenizer * t) {
    for (int32_t i = 0; i < 1024; i++) { t->uni_to_byte[i] = -1; }
    for (int32_t b = 0; b < 256; b++) {
        int32_t cp = bytes_to_unicode_cp(b);
        t->byte_to_uni[b] = cp;
        if (cp >= 0 && cp < 1024) { t->uni_to_byte[cp] = b; }
    }
}

// Resolve tokenizer.ggml.model to an enum. Default to BPE_GPT2 when the
// key is missing so legacy Falcon-E GGUFs (which omit it) keep working.
static enum tok_model_kind tokenizer_detect_kind(const struct gguf * g) {
    enum tok_model_kind r = TOK_BPE_GPT2;
    const struct gguf_kv * kv = gguf_find_kv(g, "tokenizer.ggml.model");
    if (kv && kv->v.type == GGUF_VT_STR) {
        // String value: first 8 bytes are the u64 length, then n raw bytes.
        size_t   c = 0;
        uint64_t n = gr_u64(kv->v.raw, &c);
        const char * s = (const char *)(kv->v.raw + c);
        if (n == 5 && memcmp(s, "llama", 5) == 0) r = TOK_SP_UNIGRAM;
        // "gpt2" and anything else map to BPE.
    }
    return r;
}

static int32_t tokenizer_load(struct tokenizer * t, const struct gguf * g,
                              const struct llm_config * cfg) {
    memset(t, 0, sizeof(*t));
    t->vocab_size = cfg->vocab_size;
    t->bos_id     = cfg->bos_id;
    t->eos_id     = cfg->eos_id;
    t->unk_id     = -1;
    for (int32_t i = 0; i < 256; i++) t->byte_token_id[i] = -1;
    t->kind = tokenizer_detect_kind(g);
    tokenizer_build_byte_maps(t);
    const struct gguf_kv * tk = gguf_find_kv(g, "tokenizer.ggml.tokens");
    int tokens_ok = (tk != NULL
                  && tk->v.type     == GGUF_VT_ARRAY
                  && tk->v.arr_type == GGUF_VT_STR);
    if (!tokens_ok) {
        trace(error, "missing tokenizer.ggml.tokens (str array)\n");
    } else {
        // Clamp the loop to t->vocab_size; a GGUF whose tokens KV is
        // larger than the configured vocab would otherwise write past
        // vocab_strs[] (B2.3 in CODE-REVIEW.md).
        uint64_t arr_n   = tk->v.arr_n;
        uint64_t bounded = (arr_n > (uint64_t)t->vocab_size)
                         ? (uint64_t)t->vocab_size : arr_n;
        if (arr_n != bounded) {
            trace(error, "vocab array (%llu) > configured vocab_size (%d); "
                  "truncating\n", (unsigned long long)arr_n, t->vocab_size);
        }
        t->vocab_strs = (struct chars *)core_oom(
            calloc((size_t)t->vocab_size, sizeof(struct chars)));
        size_t c = 0;
        for (uint64_t i = 0; i < bounded; i++) {
            uint64_t n = gr_u64(tk->v.arr_data, &c);
            chars_put(&t->vocab_strs[i],
                      (const char *)(tk->v.arr_data + c), n);
            c += n;
            s2i_put(&t->vocab_to_id,
                    t->vocab_strs[i].data, t->vocab_strs[i].count,
                    (int32_t)i);
        }
        if (t->kind == TOK_BPE_GPT2) {
            const struct gguf_kv * mg = gguf_find_kv(g, "tokenizer.ggml.merges");
            if (mg && mg->v.type == GGUF_VT_ARRAY
                   && mg->v.arr_type == GGUF_VT_STR) {
                size_t cc = 0;
                for (uint64_t i = 0; i < mg->v.arr_n; i++) {
                    uint64_t n = gr_u64(mg->v.arr_data, &cc);
                    const char * s = (const char *)(mg->v.arr_data + cc);
                    s2i_put(&t->merge_rank, s, n, (int32_t)i);
                    cc += n;
                }
            } else {
                trace(error, "warning: no tokenizer.ggml.merges — BPE falls back to"
                      " byte-token-only encoding\n");
            }
        } else { // TOK_SP_UNIGRAM
            // Load per-token scores (higher = more likely; the Viterbi
            // encoder maximizes the sum).
            const struct gguf_kv * sc = gguf_find_kv(g, "tokenizer.ggml.scores");
            if (sc && sc->v.type == GGUF_VT_ARRAY
                   && sc->v.arr_type == GGUF_VT_F32) {
                t->vocab_scores = (float *)core_oom(malloc(sizeof(float) * t->vocab_size));
                uint64_t sn = sc->v.arr_n;
                if (sn > (uint64_t)t->vocab_size) sn = (uint64_t)t->vocab_size;
                for (uint64_t i = 0; i < sn; i++) {
                    size_t off = (size_t)i * sizeof(float);
                    memcpy(&t->vocab_scores[i], sc->v.arr_data + off, sizeof(float));
                }
                for (uint64_t i = sn; i < (uint64_t)t->vocab_size; i++) {
                    t->vocab_scores[i] = -1e30f;
                }
            } else {
                trace(error, "SP tokenizer: missing tokenizer.ggml.scores");
            }
            const struct gguf_kv * tt = gguf_find_kv(g, "tokenizer.ggml.token_type");
            if (tt && tt->v.type == GGUF_VT_ARRAY
                   && (tt->v.arr_type == GGUF_VT_I32
                    || tt->v.arr_type == GGUF_VT_U32)) {
                t->vocab_type = (uint8_t *)core_oom(malloc((size_t)t->vocab_size));
                uint64_t tn = tt->v.arr_n;
                if (tn > (uint64_t)t->vocab_size) tn = (uint64_t)t->vocab_size;
                for (uint64_t i = 0; i < tn; i++) {
                    uint32_t v = 0;
                    memcpy(&v, tt->v.arr_data + i * sizeof(uint32_t), sizeof(uint32_t));
                    t->vocab_type[i] = (uint8_t)v;
                }
                for (uint64_t i = tn; i < (uint64_t)t->vocab_size; i++) {
                    t->vocab_type[i] = 0;
                }
            }
            // unknown id (for unmappable bytes when there's no <0xXX> entry).
            const struct gguf_kv * uk = gguf_find_kv(g, "tokenizer.ggml.unknown_token_id");
            if (uk && uk->v.type == GGUF_VT_U32) {
                size_t cc = 0;
                t->unk_id = (int32_t)gr_u32(uk->v.raw, &cc);
            }
            // Build the byte-fallback lookup: vocab strings of the form
            // "<0xXX>" (six bytes, hex digits uppercase) map to byte X.
            char probe[8];
            for (int b = 0; b < 256; b++) {
                snprintf(probe, sizeof probe, "<0x%02X>", b);
                t->byte_token_id[b] = s2i_get(&t->vocab_to_id, probe, 6, -1);
            }
        }
        // Specials per kind. Listed longest-first so the encoder's greedy
        // match picks the longest applicable token at each position.
        static const char * const KNOWN_BPE[] = {
            "<|endoftext|>",
            "<|im_start|>",
            "<|im_end|>",
            NULL,
        };
        static const char * const KNOWN_SP[] = {
            "<start_of_turn>",
            "<end_of_turn>",
            "<bos>",
            "<eos>",
            "<pad>",
            NULL,
        };
        const char * const * known = (t->kind == TOK_SP_UNIGRAM)
                                   ? KNOWN_SP : KNOWN_BPE;
        t->n_specials = 0;
        for (int32_t i = 0; known[i] != NULL; i++) {
            int32_t slen = (int32_t)strlen(known[i]);
            int32_t id   = s2i_get(&t->vocab_to_id, known[i], slen, -1);
            if (id >= 0 && t->n_specials < TOK_MAX_SPECIALS) {
                t->specials[t->n_specials].str = known[i];
                t->specials[t->n_specials].len = slen;
                t->specials[t->n_specials].id  = id;
                t->n_specials++;
            }
        }
    }
    return tokens_ok ? 0 : -1;
}

static void tokenizer_free(struct tokenizer * t) {
    if (t->vocab_strs) {
        for (int32_t i = 0; i < t->vocab_size; i++) {
            chars_free(&t->vocab_strs[i]);
        }
        free(t->vocab_strs);
    }
    s2i_free(&t->vocab_to_id);
    s2i_free(&t->merge_rank);
    free(t->vocab_scores);
    free(t->vocab_type);
}

// Match the first registered special token at the head of `text`. Returns
// the special's index (>=0) and writes its byte length to *sp_len, or -1
// if none matches at position 0. `text` is a non-owning view.
static int32_t tokenizer_match_special(const struct tokenizer * t,
                                       const struct chars * text,
                                       int32_t * sp_len) {
    int32_t hit = -1;
    for (int32_t i = 0; i < t->n_specials && hit < 0; i++) {
        size_t slen = (size_t)t->specials[i].len;
        if (slen <= text->count &&
            memcmp(text->data, t->specials[i].str, slen) == 0) {
            *sp_len = (int32_t)slen;
            hit     = i;
        }
    }
    return hit;
}

// SentencePiece encoder, bigram-merge algorithm (matches the SPM path in
// ggml-org/llama.cpp src/llama-vocab.cpp::llm_tokenizer_spm_session). NOT
// classical Kudo Viterbi: the GGUF's `tokenizer.ggml.scores` field stores
// values that drive a max-priority merge order rather than per-piece
// log-probabilities to sum. Empirically on Gemma 3 the score for "er" is
// -3, "us" is -111, "user" is -1870 — a Viterbi DP that maximises the
// sum of scores picks "er"+"us" (sum -114) over "user" (-1870), but
// llama.cpp emits "user" as a single token by merging via priority queue.
//
// Algorithm:
//   1. ASCII spaces -> U+2581 (▁) in a contiguous byte buffer (no leading ▁
//      prepended; the per-arch chat formatter handles where spaces belong).
//   2. Split into per-UTF-8-char symbols arranged as a doubly-linked list.
//   3. Seed a max-heap (priority queue) keyed on vocab score with every
//      adjacent-pair bigram whose concatenated text is a known vocab token
//      and whose token type isn't CONTROL/UNUSED/BYTE (those are reached
//      only via byte-fallback during resegmentation).
//   4. Pop the highest-score bigram, validate both endpoints are still
//      alive AND their combined length matches what the bigram was pushed
//      with (catches the case where one side was already merged with a
//      different neighbour). Merge by absorbing the right symbol into the
//      left and re-link the chain. Push at most two new bigrams: (prev,
//      merged) and (merged, next).
//   5. Resegment: walk the surviving chain. For each symbol look up its
//      text in the vocab; if found emit the id, otherwise byte-fallback
//      each constituent raw byte through '<0xXX>' tokens (this path only
//      fires for initial single-char symbols whose UTF-8 char isn't in
//      the vocab; every MERGED symbol is by construction a vocab match
//      because that's the gate for pushing it onto the heap).
#define TOK_TYPE_CONTROL 3
#define TOK_TYPE_UNUSED  5
#define TOK_TYPE_BYTE    6

struct sp_symbol {
    int32_t  prev;   // -1 if first
    int32_t  next;   // -1 if last
    uint32_t off;    // byte offset into the mod[] buffer
    uint32_t n;      // length in bytes (0 sentinel = merged away / dead)
};

struct sp_bigram {
    int32_t  left;
    int32_t  right;
    uint32_t size;   // expected total bytes after merge — used to detect
                     // stale entries whose endpoints have since changed
    float    score;
};

// Binary max-heap helpers operating on a flat array of sp_bigram.
static void sp_heap_push(struct sp_bigram * heap, size_t * n,
                         struct sp_bigram b) {
    size_t i = (*n)++;
    heap[i] = b;
    while (i > 0) {
        size_t p = (i - 1) / 2;
        if (heap[p].score >= heap[i].score) break;
        struct sp_bigram tmp = heap[p]; heap[p] = heap[i]; heap[i] = tmp;
        i = p;
    }
}

static struct sp_bigram sp_heap_pop(struct sp_bigram * heap, size_t * n) {
    struct sp_bigram top = heap[0];
    heap[0] = heap[--(*n)];
    size_t i = 0;
    for (;;) {
        size_t l = 2 * i + 1;
        size_t r = 2 * i + 2;
        size_t m = i;
        if (l < *n && heap[l].score > heap[m].score) m = l;
        if (r < *n && heap[r].score > heap[m].score) m = r;
        if (m == i) break;
        struct sp_bigram tmp = heap[m]; heap[m] = heap[i]; heap[i] = tmp;
        i = m;
    }
    return top;
}

static void sp_try_add_bigram(const struct tokenizer * t,
                              const uint8_t * mod,
                              const struct sp_symbol * syms,
                              int32_t left, int32_t right,
                              struct sp_bigram * heap, size_t * heap_n) {
    if (left < 0 || right < 0) return;
    const struct sp_symbol * L = &syms[left];
    const struct sp_symbol * R = &syms[right];
    if (L->n == 0 || R->n == 0) return;
    uint32_t total = L->n + R->n;
    int32_t id = s2i_get(&t->vocab_to_id,
                         (const char *)(mod + L->off), total, -1);
    if (id < 0) return;
    uint8_t ttype = t->vocab_type ? t->vocab_type[id] : 0u;
    if (ttype == TOK_TYPE_CONTROL
     || ttype == TOK_TYPE_UNUSED
     || ttype == TOK_TYPE_BYTE) return;
    struct sp_bigram b;
    b.left  = left;
    b.right = right;
    b.size  = total;
    b.score = t->vocab_scores[id];
    sp_heap_push(heap, heap_n, b);
}

static void tokenizer_encode_sp(const struct tokenizer * t,
                                const char * text, size_t tlen,
                                struct llm_tokens * out) {
    // Step 1: space → ▁ pre-pass.
    size_t mod_cap = tlen * 3 + 8;
    uint8_t * mod = (uint8_t *)core_oom(malloc(mod_cap));
    size_t modlen = 0;
    for (size_t i = 0; i < tlen; i++) {
        uint8_t b = (uint8_t)text[i];
        if (b == 0x20) {
            mod[modlen++] = TOK_SP_SPACE_B0;
            mod[modlen++] = TOK_SP_SPACE_B1;
            mod[modlen++] = TOK_SP_SPACE_B2;
        } else {
            mod[modlen++] = b;
        }
    }
    if (modlen == 0) { free(mod); return; }

    // Step 2: split into per-UTF-8-char symbols.
    struct sp_symbol * syms = (struct sp_symbol *)core_oom(
        calloc(modlen, sizeof(struct sp_symbol)));
    int32_t n_syms = 0;
    {
        uint32_t off = 0;
        while (off < modlen) {
            uint8_t b0 = mod[off];
            uint32_t n = 1;
            if ((b0 & 0x80) == 0x00) {
                n = 1;
            } else if ((b0 & 0xE0) == 0xC0) {
                n = 2;
            } else if ((b0 & 0xF0) == 0xE0) {
                n = 3;
            } else if ((b0 & 0xF8) == 0xF0) {
                n = 4;
            }
            if (off + n > modlen) n = (uint32_t)modlen - off;
            syms[n_syms].prev = n_syms - 1;
            syms[n_syms].off  = off;
            syms[n_syms].n    = n;
            off += n;
            syms[n_syms].next = (off < modlen) ? n_syms + 1 : -1;
            n_syms++;
        }
    }

    // Step 3: priority queue. Cap upper bound: every merge pushes at
    // most 2 new bigrams; total merges <= n_syms - 1; initial seed pushes
    // n_syms - 1. Worst case ~3 * n_syms. A 4x cap is safe with a
    // realloc-on-overflow guard just in case.
    size_t heap_cap = (size_t)n_syms * 4u + 16u;
    struct sp_bigram * heap = (struct sp_bigram *)core_oom(
        malloc(sizeof(struct sp_bigram) * heap_cap));
    size_t heap_n = 0;

    // Seed with every adjacent pair.
    for (int32_t i = 0; i + 1 < n_syms; i++) {
        if (heap_n + 1 >= heap_cap) {
            heap_cap *= 2;
            heap = (struct sp_bigram *)core_oom(realloc(heap,
                sizeof(struct sp_bigram) * heap_cap));
        }
        sp_try_add_bigram(t, mod, syms, i, i + 1, heap, &heap_n);
    }

    // Step 4: pop / merge loop.
    while (heap_n > 0) {
        if (heap_n + 2 >= heap_cap) {
            heap_cap *= 2;
            heap = (struct sp_bigram *)core_oom(realloc(heap,
                sizeof(struct sp_bigram) * heap_cap));
        }
        struct sp_bigram b = sp_heap_pop(heap, &heap_n);
        struct sp_symbol * L = &syms[b.left];
        struct sp_symbol * R = &syms[b.right];
        if (L->n == 0 || R->n == 0 || L->n + R->n != b.size) continue;
        L->n   += R->n;
        R->n    = 0;
        L->next = R->next;
        if (R->next >= 0) syms[R->next].prev = b.left;
        sp_try_add_bigram(t, mod, syms, L->prev, b.left,    heap, &heap_n);
        sp_try_add_bigram(t, mod, syms, b.left,  L->next,   heap, &heap_n);
    }

    // Step 5: emit.
    for (int32_t i = 0; i != -1; i = syms[i].next) {
        const struct sp_symbol * S = &syms[i];
        int32_t id = s2i_get(&t->vocab_to_id,
                             (const char *)(mod + S->off), S->n, -1);
        if (id >= 0) {
            llm_tokens_put(out, id);
        } else {
            for (uint32_t j = 0; j < S->n; j++) {
                int32_t bid = t->byte_token_id[mod[S->off + j]];
                if (bid >= 0) {
                    llm_tokens_put(out, bid);
                } else if (t->unk_id >= 0) {
                    llm_tokens_put(out, t->unk_id);
                }
            }
        }
    }

    free(heap);
    free(syms);
    free(mod);
}

// BPE-encode a slice of raw text (no special-token recognition). The text
// is split on spaces with the GPT-2 convention that a leading space
// belongs to the next word; each word is byte-level-remapped and
// greedy-BPE-merged. Token ids are appended to `out` (count is never
// reset, so callers can reuse).
static void tokenizer_encode_bpe(const struct tokenizer * t,
                                 const char * text, size_t tlen,
                                 struct llm_tokens * out) {
    size_t pos = 0;
    while (pos < tlen) {
        size_t word_start = pos;
        if (text[pos] == ' ') { pos++; }
        while (pos < tlen && text[pos] != ' ') { pos++; }
        size_t word_len = pos - word_start;
        // Initial token list: one entry per UTF-8 byte, each mapped
        // through bytes-to-unicode.
        struct chars * toks = (struct chars *)core_oom(
            calloc(word_len, sizeof(struct chars)));
        int32_t n_toks = 0;
        for (size_t i = 0; i < word_len; i++) {
            int32_t cp = t->byte_to_uni[(unsigned char)text[word_start + i]];
            char    buf[4];
            int32_t nb = utf8_encode_cp(cp, buf);
            chars_put(&toks[n_toks++], buf, nb);
        }
        // Greedy BPE merge: each pass finds the adjacent pair with the
        // lowest rank and merges it, until no more pairs are mergeable.
        int32_t changed = 1;
        while (changed && n_toks > 1) {
            changed = 0;
            int32_t best_idx  = -1;
            int32_t best_rank = INT32_MAX;
            for (int32_t i = 0; i + 1 < n_toks; i++) {
                struct chars pair = {0};
                chars_put(&pair, toks[i].data,    toks[i].count);
                chars_put(&pair, " ",             1);
                chars_put(&pair, toks[i+1].data,  toks[i+1].count);
                int32_t rank = s2i_get(&t->merge_rank,
                                       pair.data, pair.count, INT32_MAX);
                chars_free(&pair);
                if (rank < best_rank) {
                    best_rank = rank;
                    best_idx  = i;
                }
            }
            if (best_idx >= 0) {
                chars_put(&toks[best_idx],
                          toks[best_idx + 1].data, toks[best_idx + 1].count);
                chars_free(&toks[best_idx + 1]);
                for (int32_t j = best_idx + 1; j + 1 < n_toks; j++) {
                    toks[j] = toks[j + 1];
                }
                n_toks--;
                changed = 1;
            }
        }
        for (int32_t i = 0; i < n_toks; i++) {
            int32_t id = s2i_get(&t->vocab_to_id,
                                 toks[i].data, toks[i].count, -1);
            if (id < 0) {
                // Should never happen for byte-level BPE: every single
                // byte is a known token.
                trace(error, "unknown sub-token (len=%zu)\n", toks[i].count);
            } else {
                llm_tokens_put(out, id);
            }
        }
        for (int32_t i = 0; i < n_toks; i++) { chars_free(&toks[i]); }
        free(toks);
    }
}

// Outer scan walks `text` for registered specials and emits their vocab
// id directly; spans between specials go through tokenizer_encode_bpe.
static void tokenizer_encode(const struct tokenizer * t,
                             const char * text,
                             struct llm_tokens * out) {
    size_t tlen = (text != NULL) ? strlen(text) : 0;
    size_t pos  = 0;
    while (pos < tlen) {
        size_t  sp_at  = tlen;
        int32_t sp_idx = -1;
        int32_t sp_len = 0;
        for (size_t i = pos; i < tlen && sp_idx < 0; i++) {
            int32_t mlen = 0;
            struct chars slice = { .data     = (char *)text + i,
                                   .count    = tlen - i,
                                   .capacity = 0 };
            int32_t hit = tokenizer_match_special(t, &slice, &mlen);
            if (hit >= 0) {
                sp_at  = i;
                sp_idx = hit;
                sp_len = mlen;
            }
        }
        if (sp_at > pos) {
            if (t->kind == TOK_SP_UNIGRAM) {
                tokenizer_encode_sp(t, text + pos, sp_at - pos, out);
            } else {
                tokenizer_encode_bpe(t, text + pos, sp_at - pos, out);
            }
        }
        if (sp_idx >= 0) {
            llm_tokens_put(out, t->specials[sp_idx].id);
            pos = sp_at + (size_t)sp_len;
        } else {
            pos = tlen;
        }
    }
}

// Parse the SentencePiece byte-fallback piece "<0xXX>" -> single byte.
// Returns 1 on hit (writes the byte to *out_byte), 0 otherwise.
static int tokenizer_sp_parse_byte_token(const char * s, size_t n,
                                         uint8_t * out_byte) {
    int ok = 0;
    if (n == 6 && s[0] == '<' && s[1] == '0' && s[2] == 'x' && s[5] == '>') {
        int hi = -1, lo = -1;
        char h = s[3], l = s[4];
        if (h >= '0' && h <= '9') {
            hi = h - '0';
        } else if (h >= 'A' && h <= 'F') {
            hi = 10 + (h - 'A');
        } else if (h >= 'a' && h <= 'f') {
            hi = 10 + (h - 'a');
        }
        if (l >= '0' && l <= '9') {
            lo = l - '0';
        } else if (l >= 'A' && l <= 'F') {
            lo = 10 + (l - 'A');
        } else if (l >= 'a' && l <= 'f') {
            lo = 10 + (l - 'a');
        }
        if (hi >= 0 && lo >= 0) {
            *out_byte = (uint8_t)((hi << 4) | lo);
            ok = 1;
        }
    }
    return ok;
}

// Decode: token id → raw UTF-8 bytes appended to `out`. Reverses whichever
// encoder produced the id (byte-level remap for BPE; ▁-to-space and
// <0xXX>-to-byte for SP Unigram).
static void tokenizer_decode_one(const struct tokenizer * t,
                                 int32_t id, struct chars * out) {
    if (id < 0 || id >= t->vocab_size) return;
    const struct chars * s = &t->vocab_strs[id];
    if (t->kind == TOK_SP_UNIGRAM) {
        // Byte-fallback piece first: pattern "<0xXX>" emits a single byte.
        uint8_t b;
        if (tokenizer_sp_parse_byte_token(s->data, s->count, &b)) {
            chars_put(out, (const char *)&b, 1);
            return;
        }
        // Otherwise: walk bytes, substituting U+2581 (▁) -> ASCII space.
        size_t pos = 0;
        while (pos < s->count) {
            if (pos + 3 <= s->count
             && (uint8_t)s->data[pos    ] == TOK_SP_SPACE_B0
             && (uint8_t)s->data[pos + 1] == TOK_SP_SPACE_B1
             && (uint8_t)s->data[pos + 2] == TOK_SP_SPACE_B2) {
                chars_put(out, " ", 1);
                pos += 3;
            } else {
                chars_put(out, s->data + pos, 1);
                pos += 1;
            }
        }
        return;
    }
    // BPE path: reverse the byte-level codepoint remap.
    size_t pos = 0;
    while (pos < s->count) {
        int32_t cp  = 0;
        int32_t adv = utf8_decode_one(s->data + pos,
                                      s->count - pos, &cp);
        if (adv == 0) { adv = 1; }
        if (cp >= 0 && cp < 1024 && t->uni_to_byte[cp] >= 0) {
            char b = (char)(unsigned char)t->uni_to_byte[cp];
            chars_put(out, &b, 1);
        } else {
            // Special token / non-byte: pass through as-is.
            chars_put(out, s->data + pos, adv);
        }
        pos += adv;
    }
}

#endif // TOKENIZER_C
