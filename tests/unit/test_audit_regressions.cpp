// The one audit regression that only C++ can reach: net::decodeBody must check the gzip CRC-32 and the zlib
// Adler-32 trailer. It calls net::decodeBody, gzipfmt::compress and deflate::zlibCompress directly; a program reaches
// decodeBody only through a real HTTP response's Content-Encoding. The rest of this file's original content is
// tests/scripts/unit_audit_regressions.ki and nested_blocks_parse_depth_guard.ki.
// Run under -fsanitize=address,undefined to confirm the UB is gone.
#include <string>

#include "../check.hpp"
#include "kirito.hpp"

using namespace kirito;


int main() {
    // === net HTTP content-decoding must VALIDATE the integrity trailer (audit v1.18.0). A response
    // body whose DEFLATE payload is intact but whose gzip CRC-32 / zlib Adler-32 trailer no longer
    // matches must be REJECTED -- exactly as gzip.decompress / zlib.decompress reject it. Over plain
    // HTTP this app-layer checksum is the only integrity guard, and net previously used a private,
    // weaker decoder (net::gunzip) that dropped the check, silently accepting corrupt data (SSOT).
    // Corrupting only the trailer guarantees the body still inflates, so this pins CRC/Adler checking
    // specifically, not merely a malformed-stream rejection. ------------------------------------------
    {
        const std::string orig = "role=user;balance=100;role=user;balance=100;";
        std::string gz = gzipfmt::compress(orig);
        CHECK(net::decodeBody(gz, "gzip") == orig);                 // a valid gzip body decodes
        std::string badgz = gz; badgz[gz.size() - 6] = static_cast<char>(badgz[gz.size() - 6] ^ 0x01);
        bool gzThrew = false;
        try { (void)net::decodeBody(badgz, "gzip"); } catch (const std::exception&) { gzThrew = true; }
        CHECK(gzThrew);                                             // corrupt CRC-32 -> rejected, not silent

        std::string zl = deflate::zlibCompress(orig);
        CHECK(net::decodeBody(zl, "deflate") == orig);             // a valid zlib-wrapped body decodes
        std::string badzl = zl; badzl[zl.size() - 2] = static_cast<char>(badzl[zl.size() - 2] ^ 0x01);
        bool zlThrew = false;
        try { (void)net::decodeBody(badzl, "deflate"); } catch (const std::exception&) { zlThrew = true; }
        CHECK(zlThrew);                                             // corrupt Adler-32 -> rejected, not silent
    }

    return RUN_TESTS();
}
