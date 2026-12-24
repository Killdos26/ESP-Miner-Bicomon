#ifndef BICOMON_SHARES_H
#define BICOMON_SHARES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "mining.h"
#include "stratum_api.h"

#define BICOMON_MIN_DIFFICULTY 1000000.0
#define BICOMON_LOGIN_DIFFICULTY 100000.0
#define BICOMON_LOGIN_MAX_AGE_S 3600
#define BICOMON_MAX_SHARES 64
#define BICOMON_MAX_COINBASE 2048
#define BICOMON_MAX_MERKLE 16

// Coinbase transaction without witness data and the merkle branch up to the header's merkle root
typedef struct {
    uint16_t coinbase_len; // 0 when the share has no proof
    uint8_t merkle_count;
    uint8_t coinbase[BICOMON_MAX_COINBASE];
    uint8_t merkle[BICOMON_MAX_MERKLE][32];
} BicomonProof;

typedef struct {
    uint8_t header[80];
    double difficulty;
    BicomonProof proof;
} BicomonShare;

// Remember the coinbase and merkle branch of a job, so shares found on it can prove which address they pay
void bicomon_job_add(const uint8_t *prefix, size_t prefix_len, const uint8_t *extranonce_1, size_t extranonce_1_len,
                     size_t extranonce_2_len, const uint8_t *suffix, size_t suffix_len,
                     const uint8_t merkle[][32], size_t merkle_count);

void bicomon_job_add_v1(const mining_notify *notification, const char *extranonce_1, size_t extranonce_2_len);

void bicomon_shares_add(const bm_job *job, uint32_t nonce, uint32_t version, double difficulty);

// Number of shares since boot, only the last BICOMON_MAX_SHARES are kept
uint32_t bicomon_shares_total(void);

// Shares are numbered from 0 since boot, returns false when the share is not kept anymore or does not exist yet
bool bicomon_shares_get(uint32_t number, BicomonShare *out);

// Latest result of difficulty BICOMON_LOGIN_DIFFICULTY or more, returns false when there was none within the last hour
bool bicomon_login_share_get(BicomonShare *out);

#endif /* BICOMON_SHARES_H */
