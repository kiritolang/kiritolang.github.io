// deflate::inflateImpl called directly on a view into the middle of a buffer: `consumed` counts from the view's
// start and nothing before the offset is read (under asan, the view never outlives its string). C++ because
// inflateImpl is internal; the zlib/gzip modules are zlib_round_trips_ratios_and_corrupt_streams.ki.
#include <string>
#include <string_view>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

int main() {
    {
        // Drive inflateImpl directly on a mid-buffer view: [junk prefix][deflate body]. `consumed` must
        // be relative to the view's start, and the decode must not read before the offset.
        std::string input("payload-\x00\x01\x02-tail", 16);  // embedded NUL/control bytes, explicit length
        std::string body = deflate::compress(input);
        std::string buf = "PREFIX!!" + body;                 // body starts at offset 8
        std::size_t consumed = 0;
        std::string out = deflate::inflateImpl(std::string_view(buf).substr(8), deflate::kMaxInflateOut, &consumed);
        CHECK(out == input);
        CHECK(consumed == body.size());
    }

    return RUN_TESTS();
}
