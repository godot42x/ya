#include "Core/Common/Sha256.h"

#include <gtest/gtest.h>

TEST(Sha256Test, KnownVectors)
{
    EXPECT_EQ(ya::sha256::digest(""), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    EXPECT_EQ(ya::sha256::digest("abc"), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(ya::sha256::digest("The quick brown fox jumps over the lazy dog"),
              "d7a8fbb307d7809469ca9abcb0082e4f8d5651e46d3cdb762d02d0bf37c9e592");
    EXPECT_TRUE(ya::sha256::isLowerHexDigest(ya::sha256::digest("abc")));
    EXPECT_FALSE(ya::sha256::isLowerHexDigest("ABC"));
}
