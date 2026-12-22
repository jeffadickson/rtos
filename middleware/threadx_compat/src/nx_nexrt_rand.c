/**
 * @file nx_nexrt_rand.c
 * @brief Zero-heap xorshift32 PRNG backing NX_RAND/NX_SRAND and NX_CRYPTO_RAND without libc rand().
 */
#include <stdint.h>

static uint32_t g_nx_rng_state = 0x6D2B79F5u;

void nx_nexrt_srand(unsigned int seed) {
    g_nx_rng_state = (seed != 0u) ? (uint32_t)seed : 0x6D2B79F5u;
}

unsigned int nx_nexrt_rand(void) {
    uint32_t x = g_nx_rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_nx_rng_state = x;
    return (unsigned int)(x & 0x7FFFFFFFu);
}
