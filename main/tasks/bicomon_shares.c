#include <string.h>
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "bicomon_shares.h"
#include "utils.h"

EXT_RAM_BSS_ATTR static BicomonShare shares[BICOMON_MAX_SHARES];
static size_t total;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

void bicomon_shares_add(const bm_job *job, uint32_t nonce, uint32_t version, double difficulty)
{
    if (!(difficulty >= BICOMON_MIN_DIFFICULTY)) return;

    BicomonShare share = { .difficulty = difficulty };
    memcpy(share.header, &version, 4);
    reverse_32bit_words(job->prev_block_hash, share.header + 4);
    reverse_32bit_words(job->merkle_root, share.header + 36);
    memcpy(share.header + 68, &job->ntime, 4);
    memcpy(share.header + 72, &job->target, 4);
    memcpy(share.header + 76, &nonce, 4);

    taskENTER_CRITICAL(&lock);
    shares[total % BICOMON_MAX_SHARES] = share;
    total++;
    taskEXIT_CRITICAL(&lock);
}

bool bicomon_shares_get(size_t index, BicomonShare *out)
{
    bool found = false;

    taskENTER_CRITICAL(&lock);
    if (index < total && index < BICOMON_MAX_SHARES) {
        *out = shares[(total - 1 - index) % BICOMON_MAX_SHARES];
        found = true;
    }
    taskEXIT_CRITICAL(&lock);

    return found;
}
