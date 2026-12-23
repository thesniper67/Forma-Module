#pragma once

// Compile-time XOR string obfuscation.
// XORSTR("hello") returns a const char* decrypted at runtime for the full-expression lifetime.

#include <cstddef>
#include <cstdint>

namespace xorstr_detail
{
template <size_t N, uint64_t Key> struct encrypted_string
{
    mutable char data[N];
    mutable bool decrypted = false;

    consteval encrypted_string(const char (&str)[N]) : data{}, decrypted(false)
    {
        for (size_t i = 0; i < N; ++i)
            data[i] = str[i] ^ static_cast<char>((Key >> ((i % 8) * 8)) & 0xFF);
    }

    const char* decrypt() const
    {
        if (!decrypted)
        {
            for (size_t i = 0; i < N; ++i)
                data[i] ^= static_cast<char>((Key >> ((i % 8) * 8)) & 0xFF);
            decrypted = true;
        }
        return data;
    }
};

constexpr uint64_t make_key(uint64_t seed)
{
    uint64_t x = seed ^ 0x9E3779B97F4A7C15ull;
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    return x ? x : 0x5A5A5A5A5A5A5A5Aull;
}
} // namespace xorstr_detail

#define XORSTR(str)                                                                                                    \
    (xorstr_detail::encrypted_string<sizeof(str), xorstr_detail::make_key(__COUNTER__ + (__LINE__ << 16))>(str)        \
         .decrypt())

#define XORSTR_STATIC(str)                                                                                             \
    (                                                                                                                  \
        []() -> const char*                                                                                            \
        {                                                                                                              \
            static xorstr_detail::encrypted_string<sizeof(str),                                                        \
                                                   xorstr_detail::make_key(__COUNTER__ + (__LINE__ << 16))>            \
                enc(str);                                                                                              \
            static const char* const cached = enc.decrypt();                                                           \
            return cached;                                                                                             \
        }())
