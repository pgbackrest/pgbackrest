/***********************************************************************************************************************************
Timeline Management
***********************************************************************************************************************************/
#ifndef COMMAND_RESTORE_TIMELINE_H
#define COMMAND_RESTORE_TIMELINE_H

#include "common/format/cipherSpecMap.h"
#include "storage/storage.h"

/***********************************************************************************************************************************
Functions
***********************************************************************************************************************************/
// Verify that target timeline is valid for a backup. Returns true when the target timeline is a number equal to the backup
// timeline.
FN_EXTERN bool timelineVerify(
    const Storage *storageRepo, const String *archiveId, unsigned int pgVersion, unsigned int timelineBackup, uint64_t lsnBackup,
    const String *timelineTargetStr, unsigned int recoveryType, const CipherSpecMap *cipherSpecArchive);

#endif
