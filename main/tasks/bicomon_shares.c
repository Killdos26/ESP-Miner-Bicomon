#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "bicomon_shares.h"
#include "utils.h"

#define MAX_JOBS 8

typedef struct {
    size_t extranonce_2_offset;
    size_t extranonce_2_len;
    BicomonProof proof;
} BicomonJob;

EXT_RAM_BSS_ATTR static BicomonJob jobs[MAX_JOBS];
static uint32_t jobs_total;
static pthread_mutex_t jobs_lock = PTHREAD_MUTEX_INITIALIZER;

EXT_RAM_BSS_ATTR static BicomonShare shares[BICOMON_MAX_SHARES];
static uint32_t shares_total;
EXT_RAM_BSS_ATTR static BicomonShare login_share;
static bool login_share_set;
static TickType_t login_share_time;
static pthread_mutex_t shares_lock = PTHREAD_MUTEX_INITIALIZER;

void bicomon_job_add(const uint8_t *prefix, size_t prefix_len, const uint8_t *extranonce_1, size_t extranonce_1_len,
                     size_t extranonce_2_len, const uint8_t *suffix, size_t suffix_len,
                     const uint8_t merkle[][32], size_t merkle_count)
{
    size_t coinbase_len = prefix_len + extranonce_1_len + extranonce_2_len + suffix_len;
    if (coinbase_len > BICOMON_MAX_COINBASE || merkle_count > BICOMON_MAX_MERKLE) return;

    pthread_mutex_lock(&jobs_lock);
    BicomonJob *job = &jobs[jobs_total++ % MAX_JOBS];
    job->extranonce_2_offset = prefix_len + extranonce_1_len;
    job->extranonce_2_len = extranonce_2_len;
    job->proof.coinbase_len = coinbase_len;
    job->proof.merkle_count = merkle_count;
    memcpy(job->proof.coinbase, prefix, prefix_len);
    memcpy(job->proof.coinbase + prefix_len, extranonce_1, extranonce_1_len);
    memcpy(job->proof.coinbase + coinbase_len - suffix_len, suffix, suffix_len);
    memcpy(job->proof.merkle, merkle, merkle_count * 32);
    pthread_mutex_unlock(&jobs_lock);
}

void bicomon_job_add_v1(const mining_notify *notification, const char *extranonce_1, size_t extranonce_2_len)
{
    size_t prefix_len = strlen(notification->coinbase_1) / 2;
    size_t extranonce_1_len = strlen(extranonce_1) / 2;
    size_t suffix_len = strlen(notification->coinbase_2) / 2;
    size_t len = prefix_len + extranonce_1_len + suffix_len;
    if (len > BICOMON_MAX_COINBASE) return;

    uint8_t *buf = malloc(len);
    if (buf == NULL) return;

    hex2bin(notification->coinbase_1, buf, prefix_len);
    hex2bin(extranonce_1, buf + prefix_len, extranonce_1_len);
    hex2bin(notification->coinbase_2, buf + prefix_len + extranonce_1_len, suffix_len);

    bicomon_job_add(buf, prefix_len, buf + prefix_len, extranonce_1_len, extranonce_2_len,
                    buf + prefix_len + extranonce_1_len, suffix_len,
                    (const uint8_t (*)[32])notification->merkle_branches, notification->n_merkle_branches);
    free(buf);
}

static void find_proof(const uint8_t merkle_root[32], const char *extranonce_2, BicomonProof *out)
{
    out->coinbase_len = 0;
    out->merkle_count = 0;
    if (extranonce_2 == NULL) return;

    pthread_mutex_lock(&jobs_lock);
    for (size_t i = 0; i < jobs_total && i < MAX_JOBS; i++) {
        BicomonJob *job = &jobs[(jobs_total - 1 - i) % MAX_JOBS];
        if (strlen(extranonce_2) != job->extranonce_2_len * 2) continue;

        uint8_t hash[32];
        hex2bin(extranonce_2, job->proof.coinbase + job->extranonce_2_offset, job->extranonce_2_len);
        double_sha256_bin(job->proof.coinbase, job->proof.coinbase_len, hash);
        calculate_merkle_root_hash(hash, (const uint8_t (*)[32])job->proof.merkle, job->proof.merkle_count, hash);
        if (memcmp(hash, merkle_root, 32) == 0) {
            *out = job->proof;
            break;
        }
    }
    pthread_mutex_unlock(&jobs_lock);
}

void bicomon_shares_add(const bm_job *job, uint32_t nonce, uint32_t version, double difficulty)
{
    if (!(difficulty >= BICOMON_LOGIN_DIFFICULTY)) return;

    uint8_t merkle_root[32];
    reverse_32bit_words(job->merkle_root, merkle_root);

    pthread_mutex_lock(&shares_lock);
    BicomonShare *share = &login_share;
    memcpy(share->header, &version, 4);
    reverse_32bit_words(job->prev_block_hash, share->header + 4);
    memcpy(share->header + 36, merkle_root, 32);
    memcpy(share->header + 68, &job->ntime, 4);
    memcpy(share->header + 72, &job->target, 4);
    memcpy(share->header + 76, &nonce, 4);
    share->difficulty = difficulty;
    find_proof(merkle_root, job->extranonce2, &share->proof);
    login_share_set = share->proof.coinbase_len > 0;
    login_share_time = xTaskGetTickCount();
    if (difficulty >= BICOMON_MIN_DIFFICULTY) {
        shares[shares_total++ % BICOMON_MAX_SHARES] = *share;
    }
    pthread_mutex_unlock(&shares_lock);
}

uint32_t bicomon_shares_total(void)
{
    pthread_mutex_lock(&shares_lock);
    uint32_t total = shares_total;
    pthread_mutex_unlock(&shares_lock);

    return total;
}

bool bicomon_shares_get(uint32_t number, BicomonShare *out)
{
    pthread_mutex_lock(&shares_lock);
    bool found = number < shares_total && shares_total - number <= BICOMON_MAX_SHARES;
    if (found) {
        *out = shares[number % BICOMON_MAX_SHARES];
    }
    pthread_mutex_unlock(&shares_lock);

    return found;
}

bool bicomon_login_share_get(BicomonShare *out)
{
    pthread_mutex_lock(&shares_lock);
    bool found = login_share_set && xTaskGetTickCount() - login_share_time < pdMS_TO_TICKS(BICOMON_LOGIN_MAX_AGE_S * 1000);
    if (found) {
        *out = login_share;
    }
    pthread_mutex_unlock(&shares_lock);

    return found;
}
