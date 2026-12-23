#include "core/embed/embedded_scripts.hpp"

#include "core/embed/lua_blobs.generated.hpp"
#include "core/trust/build_identity.hpp"

#include <array>
#include <mutex>

namespace
{
constexpr uint32_t kBlobCount = static_cast<uint32_t>(sizeof(FormaLuaBlobs::Blobs) / sizeof(FormaLuaBlobs::Blobs[0]));
static_assert(kBlobCount == static_cast<uint32_t>(EmbeddedScripts::Id::Count) - 1,
              "embedded script enum and generated blob table diverged");

uint64_t BaseSeed()
{
    uint64_t state = 0xCBF29CE484222325ULL;
    for (uint32_t part : FormaWatermark::Parts)
    {
        state ^= static_cast<uint64_t>(part);
        state *= 0x100000001B3ULL;
    }
    return state;
}

uint64_t BlobSeed(uint64_t base, uint32_t index, uint32_t size)
{
    uint64_t state = base;
    state ^= static_cast<uint64_t>(index) * 0x9E3779B97F4A7C15ULL;
    state ^= (static_cast<uint64_t>(size) + 0x517CC1B727220A95ULL) & 0xFFFFFFFFFFFFFFFFULL;
    state ^= state >> 30;
    state *= 0xBF58476D1CE4E5B9ULL;
    state ^= state >> 27;
    state *= 0x94D049BB133111EBULL;
    state ^= state >> 31;
    return state ? state : 0x9E3779B97F4A7C15ULL;
}

std::string DecodeBlob(uint32_t index)
{
    const FormaLuaBlobs::Blob& blob = FormaLuaBlobs::Blobs[index];
    uint64_t state = BlobSeed(BaseSeed(), index, blob.size);
    std::string out(blob.size, '\0');
    for (uint32_t i = 0; i < blob.size; ++i)
    {
        state ^= state >> 12;
        state ^= state << 25;
        state ^= state >> 27;
        const uint64_t mixed = state * 0x2545F4914F6CDD1DULL;
        const unsigned char key = static_cast<unsigned char>(mixed >> 56);
        out[i] = static_cast<char>(blob.data[i] ^ key);
    }
    return out;
}
} // namespace

namespace EmbeddedScripts
{
const std::string& Get(Id id)
{
    static const std::string empty;
    const uint32_t raw = static_cast<uint32_t>(id);
    if (raw == 0 || raw > kBlobCount)
        return empty;
    if (!BuildIdentity::IsIntact() || FormaWatermark::BrandId[0] == '\0')
        return empty;

    static std::array<std::string, kBlobCount> cache;
    static std::array<std::once_flag, kBlobCount> initFlags;
    const uint32_t index = raw - 1;
    std::call_once(initFlags[index], [index]() { cache[index] = DecodeBlob(index); });
    return cache[index];
}
} // namespace EmbeddedScripts
