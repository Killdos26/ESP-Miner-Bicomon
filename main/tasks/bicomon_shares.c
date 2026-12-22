#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "bicomon_shares.h"

EXT_RAM_BSS_ATTR static BicomonShare shares[BICOMON_MAX_SHARES];
static size_t total;
static portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;

void bicomon_shares_add(const asic_job_t *job, uint32_t nonce, uint32_t version, double difficulty)
{
    if (!(difficulty >= BICOMON_MIN_DIFFICULTY)) return;

    BicomonShare share = { .difficulty = difficulty };
    asic_job_header(job, nonce, version, share.header);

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
