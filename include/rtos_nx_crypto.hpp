#pragma once
/**
 * @file rtos_nx_crypto.hpp
 * @brief Zero-heap C++20 wrappers over Eclipse ThreadX NetX Crypto (standalone mode).
 *
 * Exposes SHA-256, HMAC-SHA256, and AES-256-GCM authenticated encryption using
 * caller-supplied stack/static buffers only.
 */
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "nx_crypto.h"
#include "nx_crypto_sha2.h"
#include "nx_crypto_hmac_sha2.h"
#include "nx_crypto_aes.h"
#include "nx_crypto_gcm.h"

namespace rtos::crypto {

namespace detail {
inline UINT aes_encrypt_cb(VOID* ctx, UCHAR* in, UCHAR* out, UINT len) {
    return _nx_crypto_aes_encrypt(static_cast<NX_CRYPTO_AES*>(ctx), in, out, len);
}
} // namespace detail

/// Compute SHA-256 digest (32 bytes) with zero heap allocation.
inline bool sha256(const uint8_t* data, size_t len, uint8_t out[32]) {
    if ((!data && len > 0u) || !out) return false;
    NX_CRYPTO_SHA256 ctx{};
    if (_nx_crypto_sha256_initialize(&ctx, NX_CRYPTO_HASH_SHA256) != NX_CRYPTO_SUCCESS) return false;
    if (len > 0u && _nx_crypto_sha256_update(&ctx, const_cast<UCHAR*>(data), static_cast<UINT>(len)) != NX_CRYPTO_SUCCESS)
        return false;
    return _nx_crypto_sha256_digest_calculate(&ctx, out, NX_CRYPTO_HASH_SHA256) == NX_CRYPTO_SUCCESS;
}

/// Compute HMAC-SHA256 tag (32 bytes) with zero heap allocation.
inline bool hmac_sha256(const uint8_t* key, size_t key_len,
                        const uint8_t* msg, size_t msg_len,
                        uint8_t out[32]) {
    if ((!key && key_len > 0u) || (!msg && msg_len > 0u) || !out) return false;
    NX_CRYPTO_SHA256_HMAC ctx{};
    NX_CRYPTO_METHOD method{};
    method.nx_crypto_algorithm = NX_CRYPTO_AUTHENTICATION_HMAC_SHA2_256;
    method.nx_crypto_ICV_size_in_bits = 256u;
    VOID* handle = nullptr;
    const NX_CRYPTO_KEY_SIZE key_bits = static_cast<NX_CRYPTO_KEY_SIZE>(key_len * 8u);
    if (_nx_crypto_method_hmac_sha256_init(&method, const_cast<UCHAR*>(key), key_bits,
                                           &handle, &ctx, sizeof(ctx)) != NX_CRYPTO_SUCCESS) {
        return false;
    }
    const UINT st = _nx_crypto_method_hmac_sha256_operation(
        NX_CRYPTO_AUTHENTICATE, handle, &method,
        const_cast<UCHAR*>(key), key_bits,
        const_cast<UCHAR*>(msg), static_cast<ULONG>(msg_len),
        nullptr, out, 32u,
        &ctx, sizeof(ctx), nullptr, nullptr);
    (void)_nx_crypto_method_hmac_sha256_cleanup(&ctx);
    return st == NX_CRYPTO_SUCCESS;
}

/// AES-256-GCM authenticated encryption (12-byte IV, 16-byte tag), zero heap.
inline bool aes256_gcm_encrypt(const uint8_t key[32], const uint8_t iv[12],
                               const uint8_t* aad, size_t aad_len,
                               const uint8_t* plain, uint8_t* cipher, size_t len,
                               uint8_t tag[16]) {
    if (!key || !iv || !tag || ((!plain || !cipher) && len > 0u)) return false;
    NX_CRYPTO_AES aes{};
    if (_nx_crypto_aes_key_set(&aes, const_cast<UCHAR*>(key), NX_CRYPTO_AES_KEY_SIZE_256_BITS) != NX_CRYPTO_SUCCESS)
        return false;
    uint8_t iv_prefixed[13]{};
    iv_prefixed[0] = 12u;
    memcpy(iv_prefixed + 1, iv, 12u);
    auto& gcm = aes.nx_crypto_aes_mode_context.gcm;
    if (_nx_crypto_gcm_encrypt_init(&aes, &gcm, &detail::aes_encrypt_cb,
                                    const_cast<UCHAR*>(aad), static_cast<UINT>(aad_len),
                                    iv_prefixed, NX_CRYPTO_AES_BLOCK_SIZE) != NX_CRYPTO_SUCCESS) {
        return false;
    }
    if (len > 0u && _nx_crypto_gcm_encrypt_update(&aes, &gcm, &detail::aes_encrypt_cb,
                                                  const_cast<UCHAR*>(plain), cipher,
                                                  static_cast<UINT>(len),
                                                  NX_CRYPTO_AES_BLOCK_SIZE) != NX_CRYPTO_SUCCESS) {
        return false;
    }
    return _nx_crypto_gcm_encrypt_calculate(&aes, &gcm, &detail::aes_encrypt_cb,
                                            tag, 16u, NX_CRYPTO_AES_BLOCK_SIZE) == NX_CRYPTO_SUCCESS;
}

/// AES-256-GCM authenticated decryption; returns false if authentication tag fails.
inline bool aes256_gcm_decrypt(const uint8_t key[32], const uint8_t iv[12],
                               const uint8_t* aad, size_t aad_len,
                               const uint8_t* cipher, uint8_t* plain, size_t len,
                               const uint8_t tag[16]) {
    if (!key || !iv || !tag || ((!plain || !cipher) && len > 0u)) return false;
    NX_CRYPTO_AES aes{};
    if (_nx_crypto_aes_key_set(&aes, const_cast<UCHAR*>(key), NX_CRYPTO_AES_KEY_SIZE_256_BITS) != NX_CRYPTO_SUCCESS)
        return false;
    uint8_t iv_prefixed[13]{};
    iv_prefixed[0] = 12u;
    memcpy(iv_prefixed + 1, iv, 12u);
    auto& gcm = aes.nx_crypto_aes_mode_context.gcm;
    if (_nx_crypto_gcm_decrypt_init(&aes, &gcm, &detail::aes_encrypt_cb,
                                    const_cast<UCHAR*>(aad), static_cast<UINT>(aad_len),
                                    iv_prefixed, NX_CRYPTO_AES_BLOCK_SIZE) != NX_CRYPTO_SUCCESS) {
        return false;
    }
    if (len > 0u && _nx_crypto_gcm_decrypt_update(&aes, &gcm, &detail::aes_encrypt_cb,
                                                  const_cast<UCHAR*>(cipher), plain,
                                                  static_cast<UINT>(len),
                                                  NX_CRYPTO_AES_BLOCK_SIZE) != NX_CRYPTO_SUCCESS) {
        return false;
    }
    return _nx_crypto_gcm_decrypt_calculate(&aes, &gcm, &detail::aes_encrypt_cb,
                                            const_cast<UCHAR*>(tag), 16u,
                                            NX_CRYPTO_AES_BLOCK_SIZE) == NX_CRYPTO_SUCCESS;
}

} // namespace rtos::crypto
