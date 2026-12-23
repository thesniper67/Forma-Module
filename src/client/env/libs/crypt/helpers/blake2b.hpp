#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace blake2b_impl
{
inline uint64_t rotr64(uint64_t x, int n)
{
    return (x >> n) | (x << (64 - n));
}

static const uint64_t IV[8] = {
    0x6a09e667f3bcc908ULL, 0xbb67ae8584caa73bULL, 0x3c6ef372fe94f82bULL, 0xa54ff53a5f1d36f1ULL,
    0x510e527fade682d1ULL, 0x9b05688c2b3e6c1fULL, 0x1f83d9abfb41bd6bULL, 0x5be0cd19137e2179ULL,
};

static const uint8_t SIGMA[12][16] = {
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
    {11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4}, {7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8},
    {9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13}, {2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9},
    {12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11}, {13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10},
    {6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5}, {10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0},
    {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15}, {14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3},
};

inline uint64_t load64(const uint8_t* p)
{
    return static_cast<uint64_t>(p[0]) | (static_cast<uint64_t>(p[1]) << 8) | (static_cast<uint64_t>(p[2]) << 16) |
           (static_cast<uint64_t>(p[3]) << 24) | (static_cast<uint64_t>(p[4]) << 32) |
           (static_cast<uint64_t>(p[5]) << 40) | (static_cast<uint64_t>(p[6]) << 48) |
           (static_cast<uint64_t>(p[7]) << 56);
}

inline void store64(uint8_t* p, uint64_t v)
{
    for (int i = 0; i < 8; ++i)
        p[i] = static_cast<uint8_t>(v >> (i * 8));
}

inline void G(uint64_t v[16], int a, int b, int c, int d, uint64_t x, uint64_t y)
{
    v[a] = v[a] + v[b] + x;
    v[d] = rotr64(v[d] ^ v[a], 32);
    v[c] = v[c] + v[d];
    v[b] = rotr64(v[b] ^ v[c], 24);
    v[a] = v[a] + v[b] + y;
    v[d] = rotr64(v[d] ^ v[a], 16);
    v[c] = v[c] + v[d];
    v[b] = rotr64(v[b] ^ v[c], 63);
}

class blake2b
{
  public:
    void init(size_t outlen = 64, const uint8_t* key = nullptr, size_t keylen = 0)
    {
        for (int i = 0; i < 8; ++i)
            h_[i] = IV[i];
        h_[0] ^= 0x01010000ULL ^ (static_cast<uint64_t>(keylen) << 8) ^ static_cast<uint64_t>(outlen);
        t_[0] = 0;
        t_[1] = 0;
        buflen_ = 0;
        outlen_ = outlen;
        if (key && keylen > 0)
        {
            std::memset(buf_, 0, sizeof(buf_));
            std::memcpy(buf_, key, keylen);
            buflen_ = 128;
        }
    }

    void increment(size_t inc)
    {
        t_[0] += static_cast<uint64_t>(inc);
        if (t_[0] < static_cast<uint64_t>(inc))
            ++t_[1];
    }

    void compress(const uint8_t block[128], bool last)
    {
        uint64_t m[16];
        for (int i = 0; i < 16; ++i)
            m[i] = load64(block + i * 8);

        uint64_t v[16];
        for (int i = 0; i < 8; ++i)
        {
            v[i] = h_[i];
            v[i + 8] = IV[i];
        }
        v[12] ^= t_[0];
        v[13] ^= t_[1];
        if (last)
            v[14] = ~v[14];

        for (int r = 0; r < 12; ++r)
        {
            const uint8_t* s = SIGMA[r];
            G(v, 0, 4, 8, 12, m[s[0]], m[s[1]]);
            G(v, 1, 5, 9, 13, m[s[2]], m[s[3]]);
            G(v, 2, 6, 10, 14, m[s[4]], m[s[5]]);
            G(v, 3, 7, 11, 15, m[s[6]], m[s[7]]);
            G(v, 0, 5, 10, 15, m[s[8]], m[s[9]]);
            G(v, 1, 6, 11, 12, m[s[10]], m[s[11]]);
            G(v, 2, 7, 8, 13, m[s[12]], m[s[13]]);
            G(v, 3, 4, 9, 14, m[s[14]], m[s[15]]);
        }

        for (int i = 0; i < 8; ++i)
            h_[i] ^= v[i] ^ v[i + 8];
    }

    void update(const uint8_t* in, size_t inlen)
    {
        if (inlen == 0)
            return;
        const size_t fill = 128 - buflen_;
        if (inlen > fill)
        {
            if (fill > 0)
                std::memcpy(buf_ + buflen_, in, fill);
            increment(128);
            compress(buf_, false);
            in += fill;
            inlen -= fill;
            buflen_ = 0;
            while (inlen > 128)
            {
                increment(128);
                compress(in, false);
                in += 128;
                inlen -= 128;
            }
        }
        std::memcpy(buf_ + buflen_, in, inlen);
        buflen_ += inlen;
    }

    void final(uint8_t out[64])
    {
        increment(buflen_);
        std::memset(buf_ + buflen_, 0, 128 - buflen_);
        compress(buf_, true);
        for (int i = 0; i < 8; ++i)
            store64(out + i * 8, h_[i]);
    }

  private:
    uint64_t h_[8]{};
    uint64_t t_[2]{};
    uint8_t buf_[128]{};
    size_t buflen_ = 0;
    size_t outlen_ = 64;
};

inline void hash(const uint8_t* data, size_t len, uint8_t out[64], const uint8_t* key = nullptr, size_t keylen = 0)
{
    blake2b state;
    state.init(64, key, keylen);
    state.update(data, len);
    state.final(out);
}
} // namespace blake2b_impl
