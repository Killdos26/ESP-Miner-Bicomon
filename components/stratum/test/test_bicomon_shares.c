#include "unity.h"
#include "utils.h"
#include "../../../main/tasks/bicomon_shares.c"

static BicomonShare share;

static void reset(void)
{
    jobs_total = 0;
    shares_total = 0;
    login_share_set = false;
}

TEST_CASE("bicomon shares keep verifiable headers of high difficulty results", "[stratum][bicomon]")
{
    // Genesis block
    bm_job job = { .version = 1, .ntime = 1231006505, .target = 0x1d00ffff };
    uint8_t merkle_root[32];
    hex2bin("3ba3edfd7a7b12b27ac72c3e67768f617fc81bc3888a51323a9fb8aa4b1e5e4a", merkle_root, 32);
    reverse_32bit_words(merkle_root, job.merkle_root);

    reset();
    bicomon_shares_add(&job, 2083236893, 1, BICOMON_MIN_DIFFICULTY - 1);
    TEST_ASSERT_EQUAL(0, bicomon_shares_total());
    TEST_ASSERT_FALSE(bicomon_shares_get(0, &share));

    bicomon_shares_add(&job, 2083236893, 1, BICOMON_MIN_DIFFICULTY);
    TEST_ASSERT_EQUAL(1, bicomon_shares_total());
    TEST_ASSERT_TRUE(bicomon_shares_get(0, &share));
    TEST_ASSERT_FALSE(bicomon_shares_get(1, &share));
    TEST_ASSERT_EQUAL(0, share.proof.coinbase_len);

    uint8_t hash[32], expected[32];
    double_sha256_bin(share.header, sizeof(share.header), hash);
    hex2bin("6fe28c0ab6f1b372c1a6a246ae63f74f931e8365e15a089c68d6190000000000", expected, 32);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, hash, 32);
}

TEST_CASE("bicomon shares drop the oldest when full", "[stratum][bicomon]")
{
    bm_job job = { 0 };

    reset();
    for (int i = 0; i < BICOMON_MAX_SHARES + 3; i++) {
        bicomon_shares_add(&job, i, 0, BICOMON_MIN_DIFFICULTY + i);
    }
    TEST_ASSERT_EQUAL(BICOMON_MAX_SHARES + 3, bicomon_shares_total());
    TEST_ASSERT_FALSE(bicomon_shares_get(2, &share));
    TEST_ASSERT_TRUE(bicomon_shares_get(3, &share));
    TEST_ASSERT_TRUE(share.difficulty == BICOMON_MIN_DIFFICULTY + 3);
    TEST_ASSERT_TRUE(bicomon_shares_get(BICOMON_MAX_SHARES + 2, &share));
    TEST_ASSERT_TRUE(share.difficulty == BICOMON_MIN_DIFFICULTY + BICOMON_MAX_SHARES + 2);
    TEST_ASSERT_FALSE(bicomon_shares_get(BICOMON_MAX_SHARES + 3, &share));
}

TEST_CASE("bicomon shares prove the coinbase of the job they were found on", "[stratum][bicomon]")
{
    uint8_t branches[2][32];
    memset(branches[0], 0x11, 32);
    memset(branches[1], 0x22, 32);
    mining_notify notification = {
        .coinbase_1 = "0100000001aabb", .coinbase_2 = "ccddeeff00", .merkle_branches = (uint8_t *)branches, .n_merkle_branches = 2,
    };
    mining_notify newer = notification;
    newer.coinbase_1 = "0100000001aabc";

    reset();
    bicomon_job_add_v1(&notification, "e9695791", 4);
    bicomon_job_add_v1(&newer, "e9695791", 4);

    uint8_t hash[32];
    calculate_coinbase_tx_hash(notification.coinbase_1, notification.coinbase_2, "e9695791", "99999999", hash);
    calculate_merkle_root_hash(hash, (const uint8_t (*)[32])branches, 2, hash);
    bm_job job = { .extranonce2 = "99999999" };
    reverse_32bit_words(hash, job.merkle_root);

    bicomon_shares_add(&job, 0, 0, BICOMON_MIN_DIFFICULTY);
    TEST_ASSERT_TRUE(bicomon_shares_get(0, &share));

    uint8_t expected[20];
    hex2bin("0100000001aabbe969579199999999ccddeeff00", expected, sizeof(expected));
    TEST_ASSERT_EQUAL(sizeof(expected), share.proof.coinbase_len);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(expected, share.proof.coinbase, sizeof(expected));
    TEST_ASSERT_EQUAL(2, share.proof.merkle_count);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(branches, share.proof.merkle, sizeof(branches));

    // A share from a job that is not kept anymore has no proof
    job.extranonce2 = "88888888";
    bicomon_shares_add(&job, 0, 0, BICOMON_MIN_DIFFICULTY);
    TEST_ASSERT_TRUE(bicomon_shares_get(1, &share));
    TEST_ASSERT_EQUAL(0, share.proof.coinbase_len);
}

TEST_CASE("bicomon shares keep the latest provable result for the login", "[stratum][bicomon]")
{
    uint8_t branch[1][32];
    memset(branch[0], 0x33, 32);
    mining_notify notification = {
        .coinbase_1 = "0100000001aabb", .coinbase_2 = "ccddeeff00", .merkle_branches = (uint8_t *)branch, .n_merkle_branches = 1,
    };
    uint8_t hash[32];
    calculate_coinbase_tx_hash(notification.coinbase_1, notification.coinbase_2, "e9695791", "99999999", hash);
    calculate_merkle_root_hash(hash, (const uint8_t (*)[32])branch, 1, hash);
    bm_job job = { .extranonce2 = "99999999" };
    reverse_32bit_words(hash, job.merkle_root);

    reset();
    bicomon_job_add_v1(&notification, "e9695791", 4);
    bicomon_shares_add(&job, 1, 0, BICOMON_LOGIN_DIFFICULTY - 1);
    TEST_ASSERT_FALSE(bicomon_login_share_get(&share));

    bicomon_shares_add(&job, 2, 0, BICOMON_LOGIN_DIFFICULTY);
    TEST_ASSERT_TRUE(bicomon_login_share_get(&share));
    TEST_ASSERT_EQUAL(2, share.header[76]);
    TEST_ASSERT_EQUAL(20, share.proof.coinbase_len);
    TEST_ASSERT_EQUAL(0, bicomon_shares_total());

    // A card share is kept in both places
    bicomon_shares_add(&job, 3, 0, BICOMON_MIN_DIFFICULTY);
    TEST_ASSERT_TRUE(bicomon_login_share_get(&share));
    TEST_ASSERT_EQUAL(3, share.header[76]);
    TEST_ASSERT_EQUAL(1, bicomon_shares_total());

    login_share_time -= pdMS_TO_TICKS(BICOMON_LOGIN_MAX_AGE_S * 1000);
    TEST_ASSERT_FALSE(bicomon_login_share_get(&share));

    // Without a proof the server can not tell the address
    job.extranonce2 = "88888888";
    bicomon_shares_add(&job, 4, 0, BICOMON_LOGIN_DIFFICULTY);
    TEST_ASSERT_FALSE(bicomon_login_share_get(&share));
}
