// Public surface of the BitNet inference engine.
// Implementation lives in llm.c (with utils.c / gguf.c / tokenizer.c /
// sampler.c included into the same TU). Compute backend (Metal / SIMD) is
// chosen per-llm at llm_create time; see enum llm_backend below.

#ifndef LLM_H
#define LLM_H

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct llm;

enum llm_backend {
    LLM_BACKEND_AUTO  = 0,   // metal on macOS arm64; simd elsewhere. Env
                             // BN_BACKEND=metal|simd overrides if set.
    LLM_BACKEND_METAL = 1,
    LLM_BACKEND_SIMD  = 2,
};

struct llm_options {
    float    temperature;
    int32_t  top_k;
    int32_t  max_tokens;
    float    repeat_penalty;
    int32_t  repeat_window;
    uint64_t seed;
    bool     profile;  // enable GPU timestamp sampling (Metal only; no-op on SIMD)
};

struct llm_metrics {
    size_t prefill_tokens;
    double prefill_seconds;
    size_t decode_tokens;
    double decode_seconds;
};

// Streamed-piece callback. Return non-zero to abort the decode loop.
typedef int (*llm_on_token)(void * userdata, const char * text, size_t len);

// Factory + destructor. llm_create returns NULL on failure (open / mmap /
// pipeline / weight upload error — see stderr trace at warn/error level).
// `metallib_path` is honoured by Metal backend only; pass NULL for SIMD.
struct llm * llm_create(const char * model_path,
                        enum llm_backend backend,
                        const char * metallib_path);
void         llm_destroy(struct llm * l);

// Tokenize UTF-8 text; caller owns *out_ids and must free() it.
void     llm_tokenize(struct llm * l, const char * text, bool add_bos,
                      uint32_t ** out_ids, size_t * out_n);

// Decode one token id; caller owns *out and must free() it (NULL if id
// resolves to an empty piece).
void     llm_detokenize_one(struct llm * l, uint32_t id,
                            char ** out, size_t * out_len);

int32_t  llm_bos_id(const struct llm * l);
int32_t  llm_eos_id(const struct llm * l);
uint32_t llm_vocab_size(const struct llm * l);
const char * llm_backend_name(const struct llm * l);   // "metal" / "simd"

// Model family discriminant. Stable values exposed for UI / chat-template
// dispatch from non-C callers (e.g. Chat.swift picks the prompt builder
// off this). Keep numbering in sync with src/llm.c::enum bn_arch.
enum llm_arch {
    LLM_ARCH_BITNET = 0,   // Falcon-E (ChatML <|im_start|>...<|im_end|>)
    LLM_ARCH_GEMMA3 = 1,   // Gemma 3 (<start_of_turn>...<end_of_turn>)
    LLM_ARCH_QWEN3  = 2,   // Qwen 3 (ChatML)
};
enum llm_arch llm_arch(const struct llm * l);

// Run one generation pass. Resets the KV and prefills `prompt_ids` from scratch
// (stateless). Returns the count of decode tokens emitted.
size_t   llm_generate(struct llm * l,
                      const uint32_t * prompt_ids, size_t n_prompt,
                      const struct llm_options * opts,
                      llm_on_token on_token, void * userdata,
                      struct llm_metrics * metrics);

// --- stateful context (mark / rewind / continue / save) --------------------
// The conversation lives in the KV across turns; feed only the new tokens.

// Append `prompt_ids` at the CURRENT KV position (no reset) and decode. Same
// args as llm_generate; prefill cost is O(new tokens), not O(history).
size_t   llm_generate_continue(struct llm * l,
                               const uint32_t * prompt_ids, size_t n_prompt,
                               const struct llm_options * opts,
                               llm_on_token on_token, void * userdata,
                               struct llm_metrics * metrics);

// Current KV length in tokens (0 = empty). The checkpoint "mark".
uint32_t llm_position(const struct llm * l);

// Max context length (tokens) the KV was allocated for (the BN_KV_MAX_POS cap).
uint32_t llm_context_max(const struct llm * l);

// Discard KV beyond `pos` (cheap; no copy). The checkpoint "rewind" — use it
// to roll back a barge-in or reset to a saved system-prompt mark.
void     llm_rewind(struct llm * l, uint32_t pos);

// Prefill-only append (no decode) — lay down a system prompt to mark/save.
// Returns 0 on success.
int      llm_feed(struct llm * l, const uint32_t * ids, size_t n);

// Save / load the KV snapshot. `tag` (e.g. the system-prompt text) is stored in
// the blob; load() returns non-zero unless BOTH the model fingerprint and the
// tag match `expect_tag` — so a changed prompt regenerates. Pass NULL to skip.
int      llm_state_save(const struct llm * l, const char * path, const char * tag);
int      llm_state_load(struct llm * l, const char * path, const char * expect_tag);

// --- shared-weights extra contexts -----------------------------------------
// A second (third, ...) KV cache over the SAME loaded model, for a concurrent
// analysis context that must not disturb the main conversation's KV. Weights
// and pipelines are shared; only the KV is per-context, so a small max_tokens
// context is cheap (no second model load). Compute serializes on the one
// backend, so the caller must not run two contexts concurrently.
struct llm_ctx;
struct llm_ctx * llm_ctx_create(struct llm * l, uint32_t max_tokens);
void             llm_ctx_destroy(struct llm * l, struct llm_ctx * c);

// KV length / rewind for an extra context (mirrors llm_position / llm_rewind).
uint32_t llm_ctx_position(const struct llm_ctx * c);
void     llm_ctx_rewind(struct llm_ctx * c, uint32_t pos);

// Prefill-only append (lay down a primed prompt to mark) on an extra context.
int      llm_ctx_feed(struct llm * l, struct llm_ctx * c,
                      const uint32_t * ids, size_t n);

// Append + decode on an extra context (stateful continue; no reset). Tokenize
// and detokenize stay on the shared model API (llm_tokenize / *_detokenize).
size_t   llm_ctx_generate(struct llm * l, struct llm_ctx * c,
                          const uint32_t * ids, size_t n,
                          const struct llm_options * opts,
                          llm_on_token on_token, void * userdata,
                          struct llm_metrics * metrics);

// Save / load an extra context's KV snapshot (same blob + tag/fingerprint
// gating as llm_state_save/load, but on a context). Lets a primed analysis
// context be cached to disk and reloaded instead of re-prefilled each launch.
int      llm_ctx_state_save(struct llm * l, struct llm_ctx * c,
                            const char * path, const char * tag);
int      llm_ctx_state_load(struct llm * l, struct llm_ctx * c,
                            const char * path, const char * expect_tag);

#ifdef __cplusplus
}
#endif
#endif // LLM_H
