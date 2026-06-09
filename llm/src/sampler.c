// llama.cpp-shaped sampler chain:
//   repetition penalty -> temperature softmax (top-K)
//   -> top-P (nucleus) -> min-P -> roulette-wheel pick.
//
// Order matches im.ai/src/model/Sampler.swift (see that file's
// comment for the rationale). One subtle difference: im.ai
// normalizes the softmax over the FULL vocabulary before top-K;
// we normalize over the top-K survivors (the top-K covers ~99%
// of the probability mass for typical logits, so the top-P
// cutoff shifts by <1% in practice).
//
// Greedy fast path: temperature <= 0 returns argmax over the
// penalty-adjusted logits and skips the rest of the chain.

#ifndef SAMPLER_C
#define SAMPLER_C

struct tensor {
    float * data;
    int64_t shape[4];
    int32_t ndim;
};

static inline int64_t tensor_nelements(const struct tensor * t) {
    int64_t n = 1;
    for (int32_t i = 0; i < t->ndim; i++) { n *= t->shape[i]; }
    return n;
}

static inline int32_t sample_argmax(const struct tensor * t) {
    int64_t n    = tensor_nelements(t);
    int32_t best = 0;
    float   bv   = t->data[0];
    for (int64_t i = 1; i < n; i++) {
        if (t->data[i] > bv) { bv = t->data[i]; best = (int32_t)i; }
    }
    return best;
}

struct llm_sampler {
    float   temperature;
    int32_t top_k;
    float   top_p;
    float   min_p;
    float   repetition_penalty;
    int32_t repetition_window;
};

struct llm_sampler llm_sampler_defaults(void) {
    struct llm_sampler s;
    s.temperature        = 0.7f;
    s.top_k              = 40;
    s.top_p              = 0.9f;
    s.min_p              = 0.05f;
    s.repetition_penalty = 1.25f;
    s.repetition_window  = 64;
    return s;
}

// Scale any logit whose token id appears in `history[start..hist_n)` by
// /penalty when > 0 or *penalty when < 0. Standard llama.cpp convention.
static void apply_rep_penalty(struct tensor * logits,
                              const int32_t * history, int32_t hist_n,
                              float penalty, int32_t window) {
    if (penalty != 1.0f && hist_n != 0) {
        int32_t start = (window > 0 && window < hist_n) ? hist_n - window : 0;
        int64_t vlen  = tensor_nelements(logits);
        for (int32_t i = start; i < hist_n; i++) {
            int32_t t = history[i];
            if (t >= 0 && (int64_t)t < vlen) {
                float lv = logits->data[t];
                logits->data[t] = (lv > 0.0f) ? (lv / penalty) : (lv * penalty);
            }
        }
    }
}

// k is capped to LLM_SAMPLE_TOPK_MAX so the working set fits a stack buf.
#define LLM_SAMPLE_TOPK_MAX 256

static int32_t topk_collect(const struct tensor * logits, int32_t k,
                            int32_t * idx, float * val) {
    int64_t n = tensor_nelements(logits);
    if (k <= 0 || k > LLM_SAMPLE_TOPK_MAX) { k = LLM_SAMPLE_TOPK_MAX; }
    int32_t filled = 0;
    for (int64_t i = 0; i < n; i++) {
        float lv = logits->data[i];
        if (filled < k) {
            idx[filled] = (int32_t)i;
            val[filled] = lv;
            filled++;
        } else {
            int32_t worst = 0;
            for (int32_t j = 1; j < k; j++) {
                if (val[j] < val[worst]) { worst = j; }
            }
            if (lv > val[worst]) {
                idx[worst] = (int32_t)i;
                val[worst] = lv;
            }
        }
    }
    return filled;
}

static void topk_softmax(float * val, int32_t filled, float temperature) {
    assert(filled > 0); // topk_collect fills >=1 over a non-empty vocabulary
    float m = val[0];
    for (int32_t j = 1; j < filled; j++) {
        if (val[j] > m) { m = val[j]; }
    }
    float sum = 0.0f;
    for (int32_t j = 0; j < filled; j++) {
        val[j] = expf((val[j] - m) / temperature);
        sum   += val[j];
    }
    if (sum > 0.0f) {
        for (int32_t j = 0; j < filled; j++) { val[j] /= sum; }
    }
}

// Insertion sort: filled <= 256, cheaper than qsort overhead.
static void topk_sort_desc(int32_t * idx, float * val, int32_t filled) {
    for (int32_t i = 1; i < filled; i++) {
        float   v = val[i];
        int32_t k = idx[i];
        int32_t j = i - 1;
        while (j >= 0 && val[j] < v) {
            val[j + 1] = val[j];
            idx[j + 1] = idx[j];
            j--;
        }
        val[j + 1] = v;
        idx[j + 1] = k;
    }
}

static int32_t sample_with(struct tensor * logits,
                           const struct llm_sampler * sp,
                           struct rng * rng,
                           const int32_t * history, int32_t hist_n) {
    apply_rep_penalty(logits, history, hist_n,
                      sp->repetition_penalty, sp->repetition_window);
    int32_t result;
    if (sp->temperature <= 0.0f) {
        result = sample_argmax(logits);
    } else {
        int32_t idx[LLM_SAMPLE_TOPK_MAX];
        float   val[LLM_SAMPLE_TOPK_MAX];
        int32_t k = sp->top_k > 0 ? sp->top_k : LLM_SAMPLE_TOPK_MAX;
        if (k > LLM_SAMPLE_TOPK_MAX) { k = LLM_SAMPLE_TOPK_MAX; }
        int32_t filled = topk_collect(logits, k, idx, val);
        topk_softmax(val, filled, sp->temperature);
        topk_sort_desc(idx, val, filled);
        // top-p (nucleus): smallest prefix with cumulative prob >= top_p.
        int32_t cutoff = filled;
        if (sp->top_p > 0.0f && sp->top_p < 1.0f) {
            float acc = 0.0f;
            for (int32_t j = 0; j < filled; j++) {
                acc += val[j];
                if (acc >= sp->top_p) { cutoff = j + 1; j = filled; }
            }
        }
        // min-p: drop tokens whose probability < min_p * top_prob.
        if (sp->min_p > 0.0f) {
            float thresh = sp->min_p * val[0];
            int32_t j2 = 1;
            while (j2 < cutoff && val[j2] >= thresh) { j2++; }
            cutoff = j2;
        }
        float sum = 0.0f;
        for (int32_t j = 0; j < cutoff; j++) { sum += val[j]; }
        float u = rng_uniform(rng) * sum;
        float c = 0.0f;
        int32_t picked = 0;
        for (int32_t j = 0; j < cutoff; j++) {
            c += val[j];
            if (u <= c) { picked = j; j = cutoff; }
        }
        result = idx[picked];
    }
    return result;
}

#endif // SAMPLER_C
