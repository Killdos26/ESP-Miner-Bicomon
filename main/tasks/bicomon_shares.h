#ifndef BICOMON_SHARES_H
#define BICOMON_SHARES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "asic_job.h"

#define BICOMON_MIN_DIFFICULTY 1000000.0
#define BICOMON_MAX_SHARES 64

typedef struct {
    uint8_t header[80];
    double difficulty;
} BicomonShare;

void bicomon_shares_add(const asic_job_t *job, uint32_t nonce, uint32_t version, double difficulty);

// index 0 is the newest share, returns false past the last one
bool bicomon_shares_get(size_t index, BicomonShare *out);

#endif /* BICOMON_SHARES_H */
