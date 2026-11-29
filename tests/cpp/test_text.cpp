#include <catch2/catch_test_macros.hpp>

#include "render2d/font.hpp"
#include "render2d/sprite_batch.hpp"

using namespace pvk;

TEST_CASE("UTF-8 decoding handles accents, emoji and broken input") {
    CHECK(decode_utf8("abc") == U"abc");
    CHECK(decode_utf8("\xC3\xA9t\xC3\xA9") == U"été");         // été
    CHECK(decode_utf8("\xC5\x93") == U"œ");                          // œ
    CHECK(decode_utf8("\xE2\x82\xAC") == U"€");                      // €
    CHECK(decode_utf8("\xF0\x9F\x98\x80") == U"\U0001F600");              // 😀
    CHECK(decode_utf8("a\xFFz") == U"a�z");                           // invalid lead byte
    CHECK(decode_utf8("a\xC3") == U"a�");                             // truncated at the end
    CHECK(decode_utf8("\xC3(") == U"�(");                             // bad continuation
}

TEST_CASE("sprite colours pack as RGBA8 with red in the low byte") {
    CHECK(pack_color(1, 0, 0, 1) == 0xFF0000FFu);
    CHECK(pack_color(0, 0, 1, 0.5f) == 0x80FF0000u);
    CHECK(pack_color(2, -1, 0, 1) == 0xFF0000FFu);  // clamped
    CHECK(sampler_shape(4, SpriteShape::Ring) == 0x204u);
}
