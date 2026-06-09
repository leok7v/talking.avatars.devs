// Minimal bitnet.c-derived types so the borrowed i2s_*.c kernels compile
// verbatim against our build. Only the fields the i2s kernels actually
// read are kept; rows/cols/scale/data on BnQWeight is the full surface.
//
// We don't try to merge with our own llm.c types — the cost of a one-time
// ctx fill per dispatch is < 1 us total per forward pass, and keeping
// these types verbatim lets us cherry-pick upstream bitnet.c kernel
// updates without an adapter pass.

#ifndef BN_QUANT_TYPES_H
#define BN_QUANT_TYPES_H

#include <stdint.h>

// GGUF tensor type enum value for I2_S (1.58-bit ternary). Matches
// bitnet.c's BN_GGUF_TENSOR_I2_S and our llm.c BN_GGML_I2_S.
#ifndef BN_GGUF_TENSOR_I2_S
#define BN_GGUF_TENSOR_I2_S 36
#endif

typedef struct {
    int       type;       // GGUF type tag (BN_GGUF_TENSOR_I2_S)
    int       rows;       // M (output dim)
    int       cols;       // K (input dim)
    float     scale;      // per-tensor scale (bitnet stores one float)
    const void * data;    // packed weights; cast to const uint8_t * inside kernels
} BnQWeight;

// SDOT path context (NEON+dotprod, AVX2) — pre-quantized int8 activations
typedef struct {
    float *           out;
    const BnQWeight * W;
    const int8_t *    x_q;
    float             combined_scale;   // = W->scale * x_activation_scale
} BnI2SCtx;

// fp32 path context (NEON without dotprod, scalar) — raw float activations
typedef struct {
    float *           out;
    const BnQWeight * W;
    const float *     x;
} BnI2SFloatCtx;

#endif // BN_QUANT_TYPES_H
