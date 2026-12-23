#include "core/trust/pe_marker.hpp"

#include "core/build_watermark.generated.hpp"

#pragma section(".forma", read)
extern "C" __declspec(allocate(".forma")) const char kFormaSectionMarker[] =
    "FORMA|brand=" FORMA_BRAND_ID_STR "|build=" FORMA_BUILD_ID_STR "|commit=" FORMA_COMMIT_STR
    "|src=" FORMA_SOURCE_HASH_STR;

namespace PeMarker
{
void Touch()
{
    volatile char sink = kFormaSectionMarker[0];
    (void)sink;
}

const char* MarkerData()
{
    return kFormaSectionMarker;
}
} // namespace PeMarker
