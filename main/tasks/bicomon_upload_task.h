#ifndef BICOMON_UPLOAD_TASK_H
#define BICOMON_UPLOAD_TASK_H

#include "cJSON.h"
#include "bicomon_shares.h"

cJSON *bicomon_share_to_json(const BicomonShare *share);

// Upload state for the web UI, never contains the keys themselves
cJSON *bicomon_status_to_json(void);

void bicomon_upload_task(void *pvParameters);

#endif /* BICOMON_UPLOAD_TASK_H */
