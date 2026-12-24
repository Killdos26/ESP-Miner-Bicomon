#ifndef BICOMON_UPLOAD_TASK_H
#define BICOMON_UPLOAD_TASK_H

#include "cJSON.h"
#include "bicomon_shares.h"

cJSON *bicomon_share_to_json(const BicomonShare *share);

// Upload state for the web UI, never contains the keys themselves
cJSON *bicomon_status_to_json(void);

// Ask the server for a login number as soon as there is a share that proves the mining address
void bicomon_login_request(void);

void bicomon_upload_task(void *pvParameters);

#endif /* BICOMON_UPLOAD_TASK_H */
