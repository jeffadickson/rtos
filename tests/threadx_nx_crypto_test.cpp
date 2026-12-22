/** @file
 * @brief Host verification of vendored Eclipse ThreadX NetX Crypto (standalone, zero-heap).
 *
 * Checks NIST FIPS 180-4 SHA-256("abc"), RFC 4231 HMAC-SHA256 Test Case 1,
 * and AES-256-GCM authenticated encryption + tag tamper rejection.
 */
#include "rtos_nx_crypto.hpp"
#include <cassert>
#include <cstring>

int main() {
    // 1. SHA-256("abc") NIST vector
    const uint8_t abc[] = {'a', 'b', 'c'};
    const uint8_t expect_sha[32] = {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde, 0x5d, 0xae, 0x22, 0x23,
        0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c, 0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad
    };
    uint8_t digest[32]{};
    assert(rtos::crypto::sha256(abc, sizeof(abc), digest));
    assert(std::memcmp(digest, expect_sha, 32) == 0);

    // 2. HMAC-SHA256 RFC 4231 Test Case 1
    uint8_t key20[20];
    std::memset(key20, 0x0b, sizeof(key20));
    const char* msg = "Hi There";
    const uint8_t expect_hmac[32] = {
        0xb0, 0x34, 0x4c, 0x61, 0xd8, 0xdb, 0x38, 0x53, 0x5c, 0xa8, 0xaf, 0xce, 0xaf, 0x0b, 0xf1, 0x2b,
        0x88, 0x1d, 0xc2, 0x00, 0xc9, 0x83, 0x3d, 0xa7, 0x26, 0xe9, 0x37, 0x6c, 0x2e, 0x32, 0xcf, 0xf7
    };
    uint8_t mac[32]{};
    assert(rtos::crypto::hmac_sha256(key20, sizeof(key20), reinterpret_cast<const uint8_t*>(msg), 8u, mac));
    assert(std::memcmp(mac, expect_hmac, 32) == 0);

    // 3. AES-256-GCM round-trip + tamper rejection
    uint8_t key32[32]{}, iv12[12]{}, tag[16]{};
    for (int i = 0; i < 32; ++i) key32[i] = static_cast<uint8_t>(i);
    for (int i = 0; i < 12; ++i) iv12[i] = static_cast<uint8_t>(0xA0 + i);
    const uint8_t aad[] = {'N', 'e', 'x', 'R', 'T'};
    const uint8_t plain[] = "Zero-heap ThreadX AES-256-GCM verification payload!";
    uint8_t cipher[sizeof(plain)]{};
    uint8_t recovered[sizeof(plain)]{};

    assert(rtos::crypto::aes256_gcm_encrypt(key32, iv12, aad, sizeof(aad), plain, cipher, sizeof(plain), tag));
    assert(std::memcmp(plain, cipher, sizeof(plain)) != 0);
    assert(rtos::crypto::aes256_gcm_decrypt(key32, iv12, aad, sizeof(aad), cipher, recovered, sizeof(plain), tag));
    assert(std::memcmp(plain, recovered, sizeof(plain)) == 0);

    // Tampered tag must fail authentication.
    tag[0] ^= 0x01u;
    assert(!rtos::crypto::aes256_gcm_decrypt(key32, iv12, aad, sizeof(aad), cipher, recovered, sizeof(plain), tag));
    return 0;
}
