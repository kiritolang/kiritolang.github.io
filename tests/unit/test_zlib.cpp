// The DEFLATE decoder's internal entry point deflate::inflateImpl, with what no program can choose: a view that
// starts in the middle of a buffer (the `consumed` it reports counts from the view's start, and nothing before the
// offset is read; under asan the view never outlives its string), and an output cap far below the 256 MiB the
// zlib/gzip modules use. C++ because inflateImpl and its cap are internal. The modules are
// zlib_round_trips_ratios_and_corrupt_streams.ki, inflate_corrupt_stream_messages.ki (every decoder error by its
// message) and deep_compress.ki (gzip round trips and its magic bytes).
#include <string>
#include <string_view>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;

namespace {

void aViewIntoTheMiddleOfABuffer() {
    // [junk prefix][deflate body]: `consumed` is relative to the view, and the decode reads nothing before it.
    const std::string input("payload-\x00\x01\x02-tail", 16);   // embedded NUL/control bytes, explicit length
    const std::string body = deflate::compress(input);
    const std::string buf = "PREFIX!!" + body + "TRAILER";        // body starts at offset 8, junk after it
    std::size_t consumed = 0;
    const std::string out = deflate::inflateImpl(std::string_view(buf).substr(8), deflate::kMaxInflateOut, &consumed);
    CHECK(out == input);
    CHECK(consumed == body.size());                              // stops at the stream's end, not the buffer's
}

// The output cap (kMaxInflateOut, 256 MiB, the zip-bomb guard). Kirito reaches it only by inflating past 256 MiB,
// about 0.8 GB of memory, so the same inflateImpl runs here with a small cap. Exactly the cap is accepted and one
// byte more throws, on both paths: Huffman blocks (checked before each token, so the end-of-block code is never
// reached past the cap) and stored blocks (checked before the copy).
void theOutputCapIsExact() {
    const auto capped = [](const std::string& in, std::size_t maxOut) -> std::string {
        std::size_t consumed = 0;
        try { return std::to_string(deflate::inflateImpl(in, maxOut, &consumed).size()); }
        catch (const deflate::DeflateError& e) { return e.what(); }
    };
    const std::string thousand(1000, 'a');
    const std::string squeezed = deflate::compress(thousand);   // back-references: a tiny stream for 1000 bytes
    CHECK(squeezed.size() < 100);
    CHECK(capped(squeezed, 1000) == "1000");
    CHECK(capped(squeezed, 1001) == "1000");
    CHECK(capped(squeezed, 999) == "decompressed data exceeds the size limit");
    CHECK(capped(squeezed, 0) == "decompressed data exceeds the size limit");
    const std::string stored("\x01\x05\x00\xfa\xff" "ABCDE", 10);   // one final stored block of 5 bytes
    CHECK(capped(stored, 5) == "5");
    CHECK(capped(stored, 4) == "decompressed data exceeds the size limit");
    // Two stored blocks of 5: the second starts past a cap of 9 and is refused before its copy.
    const std::string twoStored = std::string("\x00\x05\x00\xfa\xff" "ABCDE", 10) + stored;
    CHECK(capped(twoStored, 10) == "10");
    CHECK(capped(twoStored, 9) == "decompressed data exceeds the size limit");
    CHECK(capped(twoStored, 5) == "decompressed data exceeds the size limit");
    // An empty final stored block inflates to nothing under any cap, 0 included.
    CHECK(capped(std::string("\x01\x00\x00\xff\xff", 5), 0) == "0");
    // A corrupt stream under a cap still reports its own error, not the cap.
    CHECK(capped(std::string("\x03\x02", 2), 1000) == "distance too far back");
}

}  // namespace

int main() {
    aViewIntoTheMiddleOfABuffer();
    theOutputCapIsExact();
    return RUN_TESTS();
}
