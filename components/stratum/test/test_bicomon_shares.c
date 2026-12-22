#include "unity.h"
#include "utils.h"
#include "../../../main/tasks/bicomon_shares.c"

TEST_CASE("bicomon shares keep verifiable headers of high difficulty results", "[stratum][bicomon]")
{
    // Genesis block
    bm_job job = { .version = 1, .ntime = 1231006505, .target = 0x1d00ffff };
    uint8_t merkle_root[32];
    hex2bin("3ba3edfd7a7b12b27ac72c3e67768f617fc81bc3888a51323a9fb8aa4b1e5e4a", merkle_root, 32);
    reverse_32bit_words(merkle_root, job.merkle_root);
    BicomonShare share;

    total = 0;
    bicomon_shares_add(&job, 2083236893, 1, BICOMON_MIN_DIFFICULTY - 1);
    TEST_ASSERT_FALSE(bicomon_shares_get(0, &share));

    bicomon_shares_add(&job, 2083236893, 1, BICOMON_MIN_DIFFICULTY);
    TEST_ASSERT_TRUE(bicomon_shares_get(0, &share));
    TEST_ASSERT_FALSE(bicomon_shares_get(1, &share));

    uint8_t hash[32], expected[32];
    double_sha256_bin(share.header, sizeof(share.header), hash);
    hex2bin("6fe28c0ab6f1b372c1a6a246ae63f74f931e8365e15a089c68d6190000000000", expected, 32);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, hash, 32);
}

TEST_CASE("bicomon shares drop the oldest when full", "[stratum][bicomon]")
{
    bm_job job = { 0 };
    BicomonShare share;

    total = 0;
    for (int i = 0; i < BICOMON_MAX_SHARES + 3; i++) {
        bicomon_shares_add(&job, i, 0, BICOMON_MIN_DIFFICULTY + i);
    }
    TEST_ASSERT_TRUE(bicomon_shares_get(0, &share));
    TEST_ASSERT_TRUE(share.difficulty == BICOMON_MIN_DIFFICULTY + BICOMON_MAX_SHARES + 2);
    TEST_ASSERT_TRUE(bicomon_shares_get(BICOMON_MAX_SHARES - 1, &share));
    TEST_ASSERT_TRUE(share.difficulty == BICOMON_MIN_DIFFICULTY + 3);
    TEST_ASSERT_FALSE(bicomon_shares_get(BICOMON_MAX_SHARES, &share));
}
