#include <doctest/doctest.h>

#include "ops/httpserver.hpp"

#include <cstdint>
#include <string>

using namespace mv;

namespace
{
std::uint64_t lengthField(std::string const& frame, int bytes, int offset)
{
    std::uint64_t value = 0;
    for (int i = 0; i < bytes; ++i)
    {
        value = (value << 8) | static_cast<unsigned char>(frame[static_cast<std::size_t>(offset + i)]);
    }
    return value;
}
} // namespace

TEST_CASE("websocketFrame: 7-bit, 16-bit and 64-bit lengths")
{
    // A text frame, final fragment, not masked.
    auto const small = websocketFrame(std::string(125, 'a'));
    CHECK(static_cast<unsigned char>(small[0]) == 0x81);
    CHECK(static_cast<unsigned char>(small[1]) == 125);
    CHECK(small.size() == 2 + 125);

    auto const medium = websocketFrame(std::string(65535, 'b'));
    CHECK(static_cast<unsigned char>(medium[1]) == 126);
    CHECK(lengthField(medium, 2, 2) == 65535);
    CHECK(medium.size() == 4 + 65535);

    // Before 1.4.7 a status above 64 KiB (many inputs and alarms) got a broken 16-bit length.
    auto const large = websocketFrame(std::string(70000, 'c'));
    CHECK(static_cast<unsigned char>(large[1]) == 127);
    CHECK(lengthField(large, 8, 2) == 70000);
    CHECK(large.size() == 10 + 70000);
    CHECK(large.substr(10, 3) == "ccc");
}
