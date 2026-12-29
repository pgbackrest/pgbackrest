/***********************************************************************************************************************************
Expire Command
***********************************************************************************************************************************/
#include <build.h>

#include "command/archive/common.h"
#include "command/backup/common.h"
#include "command/check/common.h"
#include "command/control/common.h"
#include "command/expire/expire.h"
#include "command/stanza/common.h"
#include "common/debug.h"
#include "common/format/cipherBlockFormat.h"
#include "common/regExp.h"
#include "common/time.h"
#include "common/type/convert.h"
#include "common/type/list.h"
#include "config/config.h"
#include "info/helper.h"
#include "info/infoArchive.h"
#include "info/infoBackup.h"
#include "protocol/helper.h"
#include "storage/helper.h"

#include <limits.h>
#include <stdlib.h>

/***********************************************************************************************************************************
Helper functions and structures
***********************************************************************************************************************************/
typedef struct ArchiveExpired
{
    uint64_t total;
    String *start;
    String *stop;
} ArchiveExpired;

typedef struct ArchiveRange
{
    const String *start;
    const String *stop;
} ArchiveRange;

/***********************************************************************************************************************************
Given a backup label, expire a backup and all its dependents (if any).
***********************************************************************************************************************************/
static StringList *
expireBackup(InfoBackup *const infoBackup, const String *const backupLabel, const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(STRING, backupLabel);
        FUNCTION_TEST_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);
    ASSERT(backupLabel != NULL);

    // Return a list of all backups being expired
    StringList *const result = strLstNew();

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Get the backup and all its dependents sorted from newest to oldest - that way if the process is aborted before all
        // dependencies have been dealt with, the backups remaining should still be usable.
        const StringList *const backupList = strLstSort(infoBackupDataDependentList(infoBackup, backupLabel), sortOrderDesc);

        // Expire each backup in the list
        for (unsigned int backupIdx = 0; backupIdx < strLstSize(backupList); backupIdx++)
        {
            const String *const removeBackupLabel = strLstGet(backupList, backupIdx);

            // Execute the real expiration and deletion only if the dry-run option is disabled
            if (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun))
            {
                // Remove the manifest files to invalidate the backup
                storageRemoveP(
                    storageRepoIdxWrite(repoIdx),
                    strNewFmt(STORAGE_REPO_BACKUP "/%s/" BACKUP_MANIFEST_FILE, strZ(removeBackupLabel)));
                storageRemoveP(
                    storageRepoIdxWrite(repoIdx),
                    strNewFmt(STORAGE_REPO_BACKUP "/%s/" BACKUP_MANIFEST_FILE INFO_COPY_EXT, strZ(removeBackupLabel)));
            }

            // Remove the backup from the info object
            infoBackupDataDelete(infoBackup, removeBackupLabel);
            strLstAdd(result, removeBackupLabel);
        }

        // Sort from oldest to newest and return the list of expired backups
        strLstSort(result, sortOrderAsc);
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(STRING_LIST, result);
}

/***********************************************************************************************************************************
Checks the given backup for checksum errors and throws an error or logs a warning depending on shouldFail
***********************************************************************************************************************************/
static void
expireChecksumErrorCheck(
    const InfoBackup *const infoBackup, const String *const backupLabel, const unsigned int repoIdx, const bool error)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(STRING, backupLabel);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
        FUNCTION_LOG_PARAM(BOOL, error);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);

    if (infoBackupDataTotal(infoBackup) > 0)
    {
        const InfoBackupData *const backupData = infoBackupDataByLabel(infoBackup, backupLabel);

        if (backupData->backupError != NULL && varBool(backupData->backupError))
        {
            MEM_CONTEXT_TEMP_BEGIN()
            {
                const String *message = strNewFmt(
                    "oldest retained backup %s contains invalid page checksum(s)\n"
                    "HINT: use info --set command to get details about errors in the backup.",
                    strZ(backupLabel));

                if (error)
                    THROW(ChecksumError, strZ(message));

                LOG_WARN_FMT("%s: %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(message));
            }
            MEM_CONTEXT_TEMP_END();
        }
    }

    FUNCTION_LOG_RETURN_VOID();
}

/***********************************************************************************************************************************
Function to expire a selected backup (and all its dependents) regardless of retention rules.
***********************************************************************************************************************************/
static unsigned int
expireAdhocBackup(InfoBackup *const infoBackup, const String *const backupLabel, const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(STRING, backupLabel);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);
    ASSERT(backupLabel != NULL);

    unsigned int result = 0;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Get a list of all full backups with most recent in position 0
        const StringList *const fullList = strLstSort(
            infoBackupDataLabelList(infoBackup, backupRegExpP(.full = true)), sortOrderDesc);

        // If the requested backup to expire is the latest full backup
        if (strCmp(strLstGet(fullList, 0), backupLabel) == 0)
        {
            // If the latest full backup requested is the only backup or the prior full backup is not for the same db-id
            // then the backup requested cannot be expired
            if (strLstSize(fullList) == 1 || infoBackupDataByLabel(infoBackup, backupLabel)->backupPgId !=
                infoBackupDataByLabel(infoBackup, strLstGet(fullList, 1))->backupPgId)
            {
                THROW_FMT(
                    BackupSetInvalidError,
                    "full backup %s cannot be expired until another full backup has been created on this repo", strZ(backupLabel));
            }
        }

        // Save off what is currently the latest backup (it may be removed if it is the adhoc backup or is a dependent of the
        // adhoc backup
        const String *const latestBackup = infoBackupData(infoBackup, infoBackupDataTotal(infoBackup) - 1).backupLabel;

        // Expire the requested backup and any dependents
        const StringList *const backupExpired = expireBackup(infoBackup, backupLabel, repoIdx);

        // If the latest backup was removed, then update the latest link if not a dry-run
        if (!infoBackupLabelExists(infoBackup, latestBackup))
        {
            // If retention settings have been configured, then there may be holes in the archives. For example, if the archive
            // for db-id=1 has 01,02,03,04,05 and F1 backup has archive start-stop 02-03 and retention-full=1
            // (hence retention-archive=1 and retention-archive-type=full), then when F2 backup is created and assuming its
            // archive start-stop=05-06 then archives 01 and 04 will be removed resulting in F1 not being able to play through
            // PITR, which is expected. Now adhoc expire is attempted on F2 - it will be allowed but now there will be no
            // backups that can be recovered through PITR until the next full backup is created. Same problem for differential
            // backups with retention-diff.
            LOG_WARN_FMT(
                "%s: expiring latest backup %s - the ability to perform point-in-time-recovery (PITR) may be affected\n"
                "HINT: non-default settings for '%s'/'%s' (even in prior expires) can cause gaps in the WAL.",
                cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(latestBackup),
                cfgOptionIdxName(cfgOptRepoRetentionArchive, repoIdx), cfgOptionIdxName(cfgOptRepoRetentionArchiveType, repoIdx));

            // Adhoc expire is never performed through backup command so only check to determine if dry-run has been set or not
            if (!cfgOptionBool(cfgOptDryRun))
                backupLinkLatest(infoBackupData(infoBackup, infoBackupDataTotal(infoBackup) - 1).backupLabel, repoIdx);
        }

        result = strLstSize(backupExpired);

        // Log the expired backup list (prepend "set:" if there were any dependents that were also expired)
        LOG_INFO_FMT(
            "%s: expire adhoc backup %s%s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), (result > 1 ? "set " : ""),
            strZ(strLstJoin(backupExpired, ", ")));
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(UINT, result);
}

/***********************************************************************************************************************************
Expire differential backups
***********************************************************************************************************************************/
static unsigned int
expireDiffBackup(InfoBackup *const infoBackup, const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);

    // Total of all backups being expired
    unsigned int result = 0;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        const unsigned int differentialRetention =
            cfgOptionIdxTest(cfgOptRepoRetentionDiff, repoIdx) ? cfgOptionIdxUInt(cfgOptRepoRetentionDiff, repoIdx) : 0;

        // Find all the expired differential backups
        if (differentialRetention > 0)
        {
            // Get a list of full and differential backups. Full are considered differential for the purpose of retention.
            // Example: F1, D1, D2, F2, repo-retention-diff=2, then F1,D2,F2 will be retained, not D2 and D1 as might be expected.
            const StringList *const currentBackupList = infoBackupDataLabelList(
                infoBackup, backupRegExpP(.full = true, .differential = true));

            // If there are more backups than the number to retain, then expire the oldest ones
            if (strLstSize(currentBackupList) > differentialRetention)
            {
                for (unsigned int diffIdx = 0; diffIdx < strLstSize(currentBackupList) - differentialRetention; diffIdx++)
                {
                    // Skip if this is a full backup. Full backups only count as differential when deciding which differential
                    // backups to expire.
                    if (regExpMatchOne(backupRegExpP(.full = true), strLstGet(currentBackupList, diffIdx)))
                        continue;

                    // Expire the differential and any dependent backups
                    const StringList *const backupExpired = expireBackup(
                        infoBackup, strLstGet(currentBackupList, diffIdx), repoIdx);
                    result += strLstSize(backupExpired);

                    // Log the expired backups. If there is more than one backup, then prepend "set:"
                    LOG_INFO_FMT(
                        "%s: expire diff backup %s%s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx),
                        (strLstSize(backupExpired) > 1 ? "set " : ""), strZ(strLstJoin(backupExpired, ", ")));
                }
            }
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(UINT, result);
}

/***********************************************************************************************************************************
Expire incremental backups
***********************************************************************************************************************************/
static unsigned int
expireIncrBackup(InfoBackup *const infoBackup, const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);

    // Total of all backups being expired
    unsigned int result = 0;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        const unsigned int incrementalRetention =
            cfgOptionIdxTest(cfgOptRepoRetentionIncr, repoIdx) ? cfgOptionIdxUInt(cfgOptRepoRetentionIncr, repoIdx) : 0;

        // Find all the expired incremental backups
        if (incrementalRetention > 0)
        {
            // Get a list of the backups counted for retention. Full are considered differential for the purpose of retention.
            const StringList *const retentionBackupList = infoBackupDataLabelList(
                infoBackup,
                backupRegExpP(
                    .full = true,
                    .differential =
                        cfgOptionIdxStrId(cfgOptRepoRetentionIncrType, repoIdx) == CFGOPTVAL_REPO_RETENTION_INCR_TYPE_DIFF));

            // If there are more backups than the number to retain, then expire incrementals older than the oldest one retained
            if (strLstSize(retentionBackupList) > incrementalRetention)
            {
                const String *const retentionBackupLabel = strLstGet(
                    retentionBackupList, strLstSize(retentionBackupList) - incrementalRetention);
                const StringList *const currentBackupList = infoBackupDataLabelList(
                    infoBackup, backupRegExpP(.incremental = true));

                for (unsigned int incrIdx = 0; incrIdx < strLstSize(currentBackupList); incrIdx++)
                {
                    const String *const backupLabel = strLstGet(currentBackupList, incrIdx);

                    // Skip if retained or already expired as a dependent of a prior incremental
                    if (strCmp(backupLabel, retentionBackupLabel) > 0 || !infoBackupLabelExists(infoBackup, backupLabel))
                        continue;

                    // Expire the incremental and any dependent backups
                    const StringList *const backupExpired = expireBackup(infoBackup, backupLabel, repoIdx);
                    result += strLstSize(backupExpired);

                    // Log the expired backups. If there is more than one backup, then prepend "set:"
                    LOG_INFO_FMT(
                        "%s: expire incr backup %s%s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx),
                        (strLstSize(backupExpired) > 1 ? "set " : ""), strZ(strLstJoin(backupExpired, ", ")));
                }
            }
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(UINT, result);
}

/***********************************************************************************************************************************
Expire full backups
***********************************************************************************************************************************/
static unsigned int
expireFullBackup(InfoBackup *const infoBackup, const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);

    // Total of all backups being expired
    unsigned int result = 0;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        const unsigned int fullRetention =
            cfgOptionIdxTest(cfgOptRepoRetentionFull, repoIdx) ? cfgOptionIdxUInt(cfgOptRepoRetentionFull, repoIdx) : 0;

        // Find all the expired full backups
        if (fullRetention > 0)
        {
            // Get list of current full backups (default order is oldest to newest)
            const StringList *const currentBackupList = infoBackupDataLabelList(infoBackup, backupRegExpP(.full = true));

            // If there are more full backups then the number to retain, then expire the oldest ones
            if (strLstSize(currentBackupList) > fullRetention)
            {
                // If checksum-page-error is set, check the would-be-oldest retained backup and terminate with an error if it has
                // checksum errors.
                if (cfgOptionBool(cfgOptChecksumPageError))
                {
                    const String *const oldestRetainedBackupLabel = strLstGet(
                        currentBackupList, strLstSize(currentBackupList) - fullRetention);

                    expireChecksumErrorCheck(infoBackup, oldestRetainedBackupLabel, repoIdx, true);
                }

                // Expire all backups that depend on the full backup
                for (unsigned int fullIdx = 0; fullIdx < strLstSize(currentBackupList) - fullRetention; fullIdx++)
                {
                    // Expire the full backup and all its dependents
                    const StringList *const backupExpired = expireBackup(
                        infoBackup, strLstGet(currentBackupList, fullIdx), repoIdx);
                    result += strLstSize(backupExpired);

                    // Log the expired backups. If there is more than one backup, then prepend "set:"
                    LOG_INFO_FMT(
                        "%s: expire full backup %s%s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx),
                        (strLstSize(backupExpired) > 1 ? "set " : ""), strZ(strLstJoin(backupExpired, ", ")));
                }
            }
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(UINT, result);
}

/***********************************************************************************************************************************
Expire backups based on time
***********************************************************************************************************************************/
static unsigned int
expireTimeBasedBackup(InfoBackup *const infoBackup, const time_t minTimestamp, const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(TIME, minTimestamp);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);
    ASSERT(minTimestamp > 0);

    unsigned int result = 0;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Get the list of full backups
        const StringList *const currentBackupList = strLstSort(
            infoBackupDataLabelList(infoBackup, backupRegExpP(.full = true)), sortOrderAsc);
        unsigned int backupIdx = strLstSize(currentBackupList);

        // Find out the point where we will have to stop purging backups. Starting with the newest backup (the end of the list),
        // find the first backup that is older than the expire time period by checking the backup stop time. This way, if the
        // backups are F1 D1a D1b D1c F2 D2a D2b F3 D3a D3b and the expiration time period is at D2b, then purge only F1, D1a, D1b
        // and D1c, and keep the next full backups (F2 and F3) and all intermediate non-full backups.
        if (backupIdx > 0)
        {
            const String *retentionMetBackupLabel = NULL;

            do
            {
                backupIdx--;

                InfoBackupData *info = infoBackupDataByLabel(infoBackup, strLstGet(currentBackupList, backupIdx));

                // We can start deleting before this backup. This way, we keep one full backup and its dependents.
                if (info->backupTimestampStop < minTimestamp)
                {
                    retentionMetBackupLabel = info->backupLabel;
                    break;
                }
            }
            while (backupIdx != 0);

            // If retention has not been met there is nothing to expire
            if (retentionMetBackupLabel != NULL)
            {
                // If checksum-page-error is set, check the would-be-oldest retained backup and terminate with an error if it has
                // checksum errors.
                if (cfgOptionBool(cfgOptChecksumPageError))
                    expireChecksumErrorCheck(infoBackup, retentionMetBackupLabel, repoIdx, true);

                // Count number of full backups being expired
                unsigned int numFullExpired = 0;

                // Since expireBackup() will remove the requested entry from the backup list, we keep checking the first entry which
                // is always the oldest so if it is not the backup to retain then we can remove it
                while (!strEq(infoBackupData(infoBackup, 0).backupLabel, retentionMetBackupLabel))
                {
                    const StringList *const backupExpired = expireBackup(
                        infoBackup, infoBackupData(infoBackup, 0).backupLabel, repoIdx);

                    result += strLstSize(backupExpired);
                    numFullExpired++;

                    // Log the expired backups. If there is more than one backup, then prepend "set:"
                    LOG_INFO_FMT(
                        "%s: expire time-based backup %s%s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx),
                        (strLstSize(backupExpired) > 1 ? "set " : ""), strZ(strLstJoin(backupExpired, ", ")));
                }

                // Set archive retention (if it is not already set) based on the number of full backups retained
                if (cfgOptionIdxStrId(cfgOptRepoRetentionArchiveType, repoIdx) == backupTypeFull &&
                    !cfgOptionIdxTest(cfgOptRepoRetentionArchive, repoIdx))
                {
                    cfgOptionIdxSet(
                        cfgOptRepoRetentionArchive, repoIdx, cfgSourceDefault,
                        VARINT64(strLstSize(currentBackupList) - numFullExpired));
                }
            }
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(UINT, result);
}

/***********************************************************************************************************************************
Log detailed information about archive logs removed
***********************************************************************************************************************************/
static void
logExpire(ArchiveExpired *const archiveExpire, const String *const archiveId, const unsigned int repoIdx)
{
    if (archiveExpire->start != NULL)
    {
        // Force out any remaining message
        LOG_INFO_FMT(
            "%s: %s remove archive, start = %s, stop = %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(archiveId),
            strZ(archiveExpire->start), strZ(archiveExpire->stop));

        archiveExpire->start = NULL;
    }
}

/***********************************************************************************************************************************
Expire WAL for a single archive id, removing everything not covered by the supplied retention ranges
***********************************************************************************************************************************/
static void
expireArchiveId(
    const String *const archiveId, const List *const archiveRangeList, const String *const archiveExpireMax,
    const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(STRING, archiveId);
        FUNCTION_LOG_PARAM(LIST, archiveRangeList);
        FUNCTION_LOG_PARAM(STRING, archiveExpireMax);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(archiveId != NULL);
    ASSERT(archiveRangeList != NULL);

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Initialize the expired archive information for this archive id
        ArchiveExpired archiveExpire = {.total = 0, .start = NULL, .stop = NULL};

        // Get all major archive paths (timeline and first 32 bits of LSN)
        const StringList *const walPathList = strLstSort(
            storageListP(
                storageRepoIdx(repoIdx), strNewFmt(STORAGE_REPO_ARCHIVE "/%s", strZ(archiveId)),
                .expression = STRDEF(WAL_SEGMENT_DIR_REGEXP)),
            sortOrderAsc);

        for (unsigned int walIdx = 0; walIdx < strLstSize(walPathList); walIdx++)
        {
            const String *const walPath = strLstGet(walPathList, walIdx);
            bool removeArchive = true;

            // Keep the path if it falls in the range of any backup in retention
            for (unsigned int rangeIdx = 0; rangeIdx < lstSize(archiveRangeList); rangeIdx++)
            {
                const ArchiveRange *const archiveRange = lstGet(archiveRangeList, rangeIdx);

                if (strCmp(walPath, strSubN(archiveRange->start, 0, 16)) >= 0 &&
                    (archiveRange->stop == NULL || strCmp(walPath, strSubN(archiveRange->stop, 0, 16)) <= 0))
                {
                    removeArchive = false;
                    break;
                }
            }

            // Remove the entire directory if all archive is expired
            if (removeArchive)
            {
                // Execute the real expiration and deletion only if the dry-run mode is disabled
                if (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun))
                {
                    storagePathRemoveP(
                        storageRepoIdxWrite(repoIdx), strNewFmt(STORAGE_REPO_ARCHIVE "/%s/%s", strZ(archiveId), strZ(walPath)),
                        .recurse = true);
                }

                LOG_DETAIL_FMT(
                    "%s: %s remove archive path %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(archiveId), strZ(walPath));

                archiveExpire.total++;
                archiveExpire.stop = strDup(walPath);

                // Update start for the first WAL path removed
                if (archiveExpire.start == NULL)
                    archiveExpire.start = strDup(walPath);
            }
            // Else delete individual files instead if the major path is at or below the scan boundary. This optimization prevents
            // scanning through major paths that could not possibly have anything to expire. When there is no retention backup
            // (archiveExpireMax is NULL, e.g. archive-expire-before with no backup) the optimization does not apply, so scan
            // whenever the path was not removed in bulk.
            else if (archiveExpireMax == NULL || strCmp(walPath, strSubN(archiveExpireMax, 0, 16)) <= 0)
            {
                // Look for files in the archive directory
                const StringList *const walSubPathList = strLstSort(
                    storageListP(
                        storageRepoIdx(repoIdx), strNewFmt(STORAGE_REPO_ARCHIVE "/%s/%s", strZ(archiveId), strZ(walPath)),
                        .expression = STRDEF("^[0-F]{24}.*$")),
                    sortOrderAsc);

                for (unsigned int subIdx = 0; subIdx < strLstSize(walSubPathList); subIdx++)
                {
                    removeArchive = true;
                    const String *const walSubPath = strLstGet(walSubPathList, subIdx);

                    // Determine if the individual archive log is used in a backup
                    for (unsigned int rangeIdx = 0; rangeIdx < lstSize(archiveRangeList); rangeIdx++)
                    {
                        const ArchiveRange *const archiveRange = lstGet(archiveRangeList, rangeIdx);

                        if (strCmp(strSubN(walSubPath, 0, 24), archiveRange->start) >= 0 &&
                            (archiveRange->stop == NULL || strCmp(strSubN(walSubPath, 0, 24), archiveRange->stop) <= 0))
                        {
                            removeArchive = false;
                            break;
                        }
                    }

                    // Remove archive log if it is not used in a backup
                    if (removeArchive)
                    {
                        // Execute the real expiration and deletion only if the dry-run mode is disabled
                        if (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun))
                        {
                            storageRemoveP(
                                storageRepoIdxWrite(repoIdx),
                                strNewFmt(STORAGE_REPO_ARCHIVE "/%s/%s/%s", strZ(archiveId), strZ(walPath), strZ(walSubPath)));
                        }

                        // Track that this archive was removed
                        archiveExpire.total++;
                        archiveExpire.stop = strDup(strSubN(walSubPath, 0, 24));

                        if (archiveExpire.start == NULL)
                            archiveExpire.start = strDup(strSubN(walSubPath, 0, 24));
                    }
                    else
                        logExpire(&archiveExpire, archiveId, repoIdx);
                }
            }
        }

        // Log if no archive was expired
        if (archiveExpire.total == 0)
            LOG_INFO_FMT("%s: %s no archive to remove", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(archiveId));
        // Log if there is more to log
        else
            logExpire(&archiveExpire, archiveId, repoIdx);
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN_VOID();
}

/***********************************************************************************************************************************
Process archive retention. Returns true when all retained WAL is newer than the oldest retained backup. Archive paths and history
files removed, or that would be removed in dry-run mode, are added to archiveRemoveList.
***********************************************************************************************************************************/
static bool
removeExpiredArchive(
    const InfoBackup *const infoBackup, const bool timeBasedFullRetention, StringList *const archiveRemoveList,
    const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(BOOL, timeBasedFullRetention);
        FUNCTION_LOG_PARAM(STRING_LIST, archiveRemoveList);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);
    ASSERT(archiveRemoveList != NULL);

    bool result = false;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Get the retention options. repo-archive-retention-type always has a value as it defaults to "full"
        const BackupType archiveRetentionType = (BackupType)cfgOptionIdxStrId(cfgOptRepoRetentionArchiveType, repoIdx);
        const unsigned int archiveRetention = cfgOptionIdxTest(
            cfgOptRepoRetentionArchive, repoIdx) ? cfgOptionIdxUInt(cfgOptRepoRetentionArchive, repoIdx) : 0;

        // If archive retention is undefined, then ignore archiving. The user does not have to set this - it will be defaulted in
        // cfgLoadUpdateOption based on certain rules.
        if (archiveRetention == 0)
        {
            const String *const msg = strNewZ("- archive logs will not be expired");

            // Only notify user if not time-based retention
            if (!timeBasedFullRetention)
                LOG_INFO_FMT("option '%s' is not set %s", cfgOptionIdxName(cfgOptRepoRetentionArchive, repoIdx), strZ(msg));
            else
            {
                LOG_INFO_FMT(
                    "%s: time-based archive retention not met %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(msg));
            }
        }
        else
        {
            // Determine which backup type to use for archive retention (full, differential, incremental) and get a list of the
            // remaining non-expired backups, from newest to oldest, based on the type.
            const StringList *globalBackupRetentionList = NULL;

            switch (archiveRetentionType)
            {
                case backupTypeFull:
                    globalBackupRetentionList = strLstSort(
                        infoBackupDataLabelList(infoBackup, backupRegExpP(.full = true)), sortOrderDesc);
                    break;

                case backupTypeDiff:
                    globalBackupRetentionList = strLstSort(
                        infoBackupDataLabelList(infoBackup, backupRegExpP(.full = true, .differential = true)), sortOrderDesc);
                    break;

                case backupTypeIncr:
                    // Incrementals can depend on Full or Diff so get a list of all incrementals
                    globalBackupRetentionList = strLstSort(
                        infoBackupDataLabelList(infoBackup, backupRegExpP(.full = true, .differential = true, .incremental = true)),
                        sortOrderDesc);
                    break;
            }

            // Cap removal at the requested segment when --archive-expire-before is set: only WAL strictly before it may be removed
            const String *const walExpireBefore =
                cfgOptionTest(cfgOptArchiveExpireBefore) ? cfgOptionStr(cfgOptArchiveExpireBefore) : NULL;

            // Expire archives. If no backups were found or the number of backups found is not enough to satisfy archive retention
            // then preserve current archive logs - too soon to expire them.
            if (walExpireBefore != NULL ||
                (!strLstEmpty(globalBackupRetentionList) && archiveRetention <= strLstSize(globalBackupRetentionList)))
            {
                // WAL from the requested segment is retained when --archive-expire-before is set
                result = walExpireBefore == NULL;

                // Attempt to load the archive info file
                const InfoArchive *const infoArchive = infoArchiveRepoIdx(repoIdx);
                const InfoPg *const infoArchivePgData = infoArchivePg(infoArchive);

                // Get a list of archive directories (e.g. 9.6-1, 10-2, etc) sorted by the db-id (number after the dash).
                const StringList *const listArchiveDisk = strLstSort(
                    strLstComparatorSet(
                        storageListP(
                            storageRepoIdx(repoIdx), STORAGE_REPO_ARCHIVE_STR, .expression = STRDEF(REGEX_ARCHIVE_DIR_DB_VERSION)),
                        archiveIdComparator),
                    sortOrderAsc);

                StringList *const globalBackupArchiveRetentionList = strLstNew();

                // globalBackupRetentionList is ordered newest to oldest backup, so create globalBackupArchiveRetentionList of the
                // newest backups whose archives will be retained
                const unsigned int retentionSize =
                    archiveRetention < strLstSize(globalBackupRetentionList) ?
                        archiveRetention : strLstSize(globalBackupRetentionList);

                for (unsigned int retentionIdx = 0; retentionIdx < retentionSize; retentionIdx++)
                    strLstAdd(globalBackupArchiveRetentionList, strLstGet(globalBackupRetentionList, retentionIdx));

                // From newest to oldest, confirm the pgVersion and pgSystemId from the archive.info history id match that of the
                // same history id of the backup.info and if not, there is a mismatch between the info files so do not continue.
                // NOTE: If the archive.info file was reconstructed and contains history 4: version 10, sys-id 456 and history 3:
                // version 9.6, sys-id 123, but backup.info contains history 4 and 3 (identical to archive.info) but also 2 and 1
                // then an error will not be thrown since only archive 4 and 3 would have existed and the others expired so
                // nothing really to do.
                for (unsigned int infoPgIdx = 0; infoPgIdx < infoPgDataTotal(infoArchivePgData); infoPgIdx++)
                {
                    const InfoPgData archiveInfoPgHistory = infoPgData(infoArchivePgData, infoPgIdx);
                    const InfoPgData backupInfoPgHistory = infoPgData(infoBackupPg(infoBackup), infoPgIdx);

                    if (archiveInfoPgHistory.id != backupInfoPgHistory.id ||
                        archiveInfoPgHistory.systemId != backupInfoPgHistory.systemId ||
                        archiveInfoPgHistory.version != backupInfoPgHistory.version)
                    {
                        THROW(
                            FormatError, "archive expiration cannot continue - archive and backup history lists do not match");
                    }
                }

                // Loop through the archive.info history from oldest to newest and if there is a corresponding directory on disk
                // then remove WAL that are not part of retention as long as the db:history id version/system-id matches backup.info
                for (unsigned int pgIdx = infoPgDataTotal(infoArchivePgData) - 1; (int)pgIdx >= 0; pgIdx--)
                {
                    const String *const archiveId = infoPgArchiveId(infoArchivePgData, pgIdx);
                    StringList *const localBackupRetentionList = strLstNew();

                    for (unsigned int archiveIdx = 0; archiveIdx < strLstSize(listArchiveDisk); archiveIdx++)
                    {
                        // Is there an archive directory for this archiveId? If not, move on to the next.
                        if (strCmp(archiveId, strLstGet(listArchiveDisk, archiveIdx)) != 0)
                            continue;

                        const unsigned int archivePgId = cvtZToUInt(strrchr(strZ(archiveId), '-') + 1);

                        // From the global list of backups to retain, create a list of backups, oldest to newest, associated with
                        // this archiveId (e.g. 9.6-1), e.g. If globalBackupRetention has 4F, 3F, 2F, 1F then
                        // localBackupRetentionList will have 1F, 2F, 3F, 4F (assuming they all have same history id)
                        for (unsigned int retentionIdx = strLstSize(globalBackupRetentionList) - 1;
                             (int)retentionIdx >= 0; retentionIdx--)
                        {
                            for (unsigned int backupIdx = 0; backupIdx < infoBackupDataTotal(infoBackup); backupIdx++)
                            {
                                InfoBackupData backupData = infoBackupData(infoBackup, backupIdx);

                                if (strCmp(backupData.backupLabel, strLstGet(globalBackupRetentionList, retentionIdx)) == 0 &&
                                    backupData.backupPgId == archivePgId)
                                {
                                    strLstAdd(localBackupRetentionList, backupData.backupLabel);
                                }
                            }
                        }

                        // If no backup to retain was found
                        if (strLstEmpty(localBackupRetentionList))
                        {
                            const InfoPgData currentPg = infoPgDataCurrent(infoArchivePgData);

                            // If archive-expire-before is set, remove only WAL earlier than the requested segment, keeping the
                            // segment and everything after it (still required to restart recovery). Model the boundary as a single
                            // open range [walExpireBefore, NULL] so the shared expiration logic keeps all WAL >= the segment.
                            if (walExpireBefore != NULL && currentPg.id == archivePgId)
                            {
                                List *const archiveRangeList = lstNewP(sizeof(ArchiveRange));
                                ArchiveRange archiveRange = {.start = strDup(walExpireBefore), .stop = NULL};
                                lstAdd(archiveRangeList, &archiveRange);

                                expireArchiveId(archiveId, archiveRangeList, NULL, repoIdx);
                            }
                            // Otherwise, if this is not the current database, delete the whole archive directory. The current DB
                            // archive directory is the live destination for archive-push and must not be deleted.
                            else if (currentPg.id != archivePgId)
                            {
                                String *fullPath = storagePathP(
                                    storageRepoIdx(repoIdx), strNewFmt(STORAGE_REPO_ARCHIVE "/%s", strZ(archiveId)));

                                LOG_INFO_FMT(
                                    "%s: remove archive path %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(fullPath));

                                // Execute the real expiration and deletion only if the dry-run option is disabled
                                if (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun))
                                    storagePathRemoveP(storageRepoIdxWrite(repoIdx), fullPath, .recurse = true);

                                strLstAdd(archiveRemoveList, strNewFmt(STORAGE_REPO_ARCHIVE "/%s", strZ(archiveId)));
                            }

                            // Continue to next directory
                            break;
                        }

                        // If we get here, then a local backup was found for retention
                        StringList *const localBackupArchiveRetentionList = strLstNew();

                        // From the full list of backups in archive retention, find the intersection of local backups to retain
                        // from oldest to newest
                        for (unsigned int globalIdx = strLstSize(globalBackupArchiveRetentionList) - 1;
                             (int)globalIdx >= 0; globalIdx--)
                        {
                            for (unsigned int localIdx = 0; localIdx < strLstSize(localBackupRetentionList); localIdx++)
                            {
                                if (strCmp(
                                        strLstGet(globalBackupArchiveRetentionList, globalIdx),
                                        strLstGet(localBackupRetentionList, localIdx)) == 0)
                                {
                                    strLstAdd(localBackupArchiveRetentionList, strLstGet(localBackupRetentionList, localIdx));
                                }
                            }
                        }

                        // If no local backups were found as part of retention then set the backup archive retention to the newest
                        // backup so that the database is fully recoverable (can be recovered from the last backup through pitr)
                        if (strLstEmpty(localBackupArchiveRetentionList))
                        {
                            strLstAdd(
                                localBackupArchiveRetentionList,
                                strLstGet(localBackupRetentionList, strLstSize(localBackupRetentionList) - 1));
                        }

                        // Get the data for the backup selected for retention and all backups associated with this archive id
                        List *const archiveIdBackupList = lstNewP(sizeof(InfoBackupData));
                        InfoBackupData archiveRetentionBackup = {0};

                        for (unsigned int infoBackupIdx = 0; infoBackupIdx < infoBackupDataTotal(infoBackup); infoBackupIdx++)
                        {
                            const InfoBackupData archiveIdBackup = infoBackupData(infoBackup, infoBackupIdx);

                            // If this is the backup selected for retention, store its data
                            if (strCmp(archiveIdBackup.backupLabel, strLstGet(localBackupArchiveRetentionList, 0)) == 0)
                                archiveRetentionBackup = infoBackupData(infoBackup, infoBackupIdx);

                            // If this is a backup associated with this archive Id, then add it to the list to check
                            if (archiveIdBackup.backupPgId == archivePgId)
                                lstAdd(archiveIdBackupList, &archiveIdBackup);
                        }

                        // Only expire if the selected backup has archive data - backups performed with --no-online will
                        // not have archive data and cannot be used for expiration.
                        if (archiveRetentionBackup.backupArchiveStart != NULL)
                        {
                            // Get archive ranges to preserve. Because archive retention can be less than total retention it is
                            // important to preserve archive that is required to make the older backups consistent even though they
                            // cannot be played any further forward with PITR.
                            const String *archiveExpireMax = NULL;
                            const String *historyExpireTimeline = NULL;
                            List *const archiveRangeList = lstNewP(sizeof(ArchiveRange));

                            // From the full list of backups, loop through those associated with this archiveId
                            for (unsigned int backupListIdx = 0; backupListIdx < lstSize(archiveIdBackupList); backupListIdx++)
                            {
                                const InfoBackupData *const backupData = lstGet(archiveIdBackupList, backupListIdx);

                                // If the backup is earlier than or the same as the retention backup and the backup has an
                                // archive start
                                if (strCmp(backupData->backupLabel, archiveRetentionBackup.backupLabel) <= 0 &&
                                    backupData->backupArchiveStart != NULL)
                                {
                                    ArchiveRange archiveRange =
                                    {
                                        .start = strDup(backupData->backupArchiveStart),
                                        .stop = NULL,
                                    };

                                    // If this is not the retention backup, then set the stop, otherwise set the expire max to
                                    // the archive start of the archive to retain
                                    if (strCmp(backupData->backupLabel, archiveRetentionBackup.backupLabel) != 0)
                                        archiveRange.stop = strDup(backupData->backupArchiveStop);
                                    else
                                        archiveExpireMax = strDup(archiveRange.start);

                                    LOG_DETAIL_FMT(
                                        "%s: %s archive retention on backup %s, start = %s%s",
                                        cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(archiveId), strZ(backupData->backupLabel),
                                        strZ(archiveRange.start),
                                        archiveRange.stop != NULL ? zNewFmt(", stop = %s", strZ(archiveRange.stop)) : "");

                                    // Add the archive range to the list
                                    lstAdd(archiveRangeList, &archiveRange);

                                    // Timeline of the oldest backup with an archive start
                                    if (historyExpireTimeline == NULL)
                                        historyExpireTimeline = strSubN(archiveRange.start, 0, 8);
                                }
                            }

                            // If --archive-expire-before is set, preserve everything from the requested segment up to the retention
                            // backup start, so that only WAL strictly before the segment is eligible for removal. The condition
                            // walExpireBefore < archiveExpireMax avoids an inverted range and skips the case where the segment is
                            // newer than the retention backup start (nothing extra to preserve there). archiveExpireMax is always
                            // set here: the retention backup is in archiveIdBackupList and has an archive start (checked above).
                            if (walExpireBefore != NULL && strCmp(walExpireBefore, archiveExpireMax) < 0)
                            {
                                ArchiveRange archiveRange =
                                {
                                    .start = strDup(walExpireBefore),
                                    .stop = strDup(archiveExpireMax),
                                };

                                lstAdd(archiveRangeList, &archiveRange);

                                // Timeline of the requested segment when it is earlier than the timeline of the oldest backup
                                if (strCmp(strSubN(walExpireBefore, 0, 8), historyExpireTimeline) < 0)
                                    historyExpireTimeline = strSubN(walExpireBefore, 0, 8);
                            }

                            // Expire WAL for this archive id according to the retention ranges computed above
                            expireArchiveId(archiveId, archiveRangeList, archiveExpireMax, repoIdx);

                            // Look for history files to expire
                            const StringList *const historyFilesList =
                                strLstSort(
                                    storageListP(
                                        storageRepoIdx(repoIdx), strNewFmt(STORAGE_REPO_ARCHIVE "/%s", strZ(archiveId)),
                                        .expression = WAL_TIMELINE_HISTORY_REGEXP_STR),
                                    sortOrderAsc);

                            for (unsigned int historyFileIdx = 0; historyFileIdx < strLstSize(historyFilesList); historyFileIdx++)
                            {
                                const String *const historyFile = strLstGet(historyFilesList, historyFileIdx);

                                // Expire history files at or before the timeline of the oldest backup, or of the requested
                                // segment when that is earlier
                                if (strCmp(strSubN(historyFile, 0, 8), historyExpireTimeline) <= 0)
                                {
                                    // Execute the real expiration and deletion only if the dry-run mode is disabled
                                    if (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun))
                                    {
                                        storageRemoveP(
                                            storageRepoIdxWrite(repoIdx),
                                            strNewFmt(STORAGE_REPO_ARCHIVE "/%s/%s", strZ(archiveId), strZ(historyFile)));
                                    }

                                    LOG_INFO_FMT(
                                        "%s: %s remove history file %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx),
                                        strZ(archiveId), strZ(historyFile));

                                    strLstAdd(
                                        archiveRemoveList,
                                        strNewFmt(STORAGE_REPO_ARCHIVE "/%s/%s", strZ(archiveId), strZ(historyFile)));
                                }
                            }
                        }
                        // Else WAL for this archive id is not expired
                        else
                            result = false;
                    }
                }
            }
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(BOOL, result);
}

/***********************************************************************************************************************************
Remove expired backups from repo
***********************************************************************************************************************************/
static void
removeExpiredBackup(const InfoBackup *const infoBackup, const String *const adhocBackupLabel, const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(STRING, adhocBackupLabel);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Get all the current backups in backup.info - these will not be expired
        const StringList *const currentBackupList = strLstSort(infoBackupDataLabelList(infoBackup, NULL), sortOrderDesc);

        // Get all the backups on disk
        const StringList *const backupList = strLstSort(
            storageListP(
                storageRepoIdx(repoIdx), STORAGE_REPO_BACKUP_STR,
                .expression = backupRegExpP(.full = true, .differential = true, .incremental = true)),
            sortOrderDesc);

        // Initialize the index to the latest backup on disk
        unsigned int backupIdx = 0;

        // The latest backup on disk may be resumable or in-progress (has a backup.manifest.copy but no backup.manifest). A backup
        // in this state must not be removed by default: it may be a crashed backup that the next backup will resume or clean, or it
        // may be actively running on another host (e.g. backup runs on the primary while expire runs on a standby). Removing it in
        // the latter case corrupts the in-progress backup. Only the latest backup can be in this state.
        if (!strLstEmpty(backupList))
        {
            const String *const manifestFileName = strNewFmt(
                STORAGE_REPO_BACKUP "/%s/" BACKUP_MANIFEST_FILE, strZ(strLstGet(backupList, 0)));
            const String *const manifestCopyFileName = strNewFmt("%s" INFO_COPY_EXT, strZ(manifestFileName));

            // If the latest backup is resumable (has a backup.manifest.copy but no backup.manifest)
            if (!storageExistsP(storageRepoIdx(repoIdx), manifestFileName) &&
                storageExistsP(storageRepoIdx(repoIdx), manifestCopyFileName))
            {
                // Protect the resumable/in-progress backup by default
                backupIdx = 1;

                // During adhoc expiration the resumable backup may be a dependent of the label being expired, in which case it
                // should be removed along with it -- but only when its ancestor no longer exists in backup.info
                if (adhocBackupLabel != NULL && strBeginsWith(strLstGet(backupList, 0), strSubN(adhocBackupLabel, 0, 16)))
                {
                    const Manifest *const manifestResume = manifestLoadFile(
                        storageRepoIdx(repoIdx), manifestFileName,
                        infoBackupCipherSpecManifest(infoBackup, strLstGet(backupList, 0)));

                    // If the ancestor of the resumable backup no longer exists in backup.info then it can be removed
                    if (!infoBackupLabelExists(infoBackup, manifestData(manifestResume)->backupLabelPrior))
                        backupIdx = 0;
                }
            }
        }

        // Remove non-current backups from disk
        for (; backupIdx < strLstSize(backupList); backupIdx++)
        {
            if (!strLstExists(currentBackupList, strLstGet(backupList, backupIdx)))
            {
                LOG_INFO_FMT(
                    "%s: remove expired backup %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx),
                    strZ(strLstGet(backupList, backupIdx)));

                // Execute the real expiration and deletion only if the dry-run mode is disabled
                if (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun))
                {
                    storagePathRemoveP(
                        storageRepoIdxWrite(repoIdx), strNewFmt(STORAGE_REPO_BACKUP "/%s", strZ(strLstGet(backupList, backupIdx))),
                        .recurse = true);
                }
            }
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN_VOID();
}

/***********************************************************************************************************************************
Remove expired backup history manifests from repo. Returns the history paths and manifests removed, or that would be removed in
dry-run mode.
***********************************************************************************************************************************/
static StringList *
removeExpiredHistory(const InfoBackup *const infoBackup, const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);

    StringList *const result = strLstNew();

    MEM_CONTEXT_TEMP_BEGIN()
    {
        const time_t timeNow = time(NULL);

        // Retention >= days since the epoch retains all history
        if (cfgOptionIdxTest(cfgOptRepoRetentionHistory, repoIdx) &&
            cfgOptionIdxUInt(cfgOptRepoRetentionHistory, repoIdx) < (unsigned int)(timeNow / SEC_PER_DAY))
        {
            // Get current backups in backup.info - these will not be expired
            const StringList *const currentBackupList = strLstSort(infoBackupDataLabelList(infoBackup, NULL), sortOrderDesc);

            // If the full backup history manifests are expired, we should expire diff and incr too. So, format the oldest full
            // backup label to retain.
            const time_t minTimestamp = timeNow - (time_t)cfgOptionIdxUInt(cfgOptRepoRetentionHistory, repoIdx) * SEC_PER_DAY;
            const String *const minBackupLabel = backupLabelFormat(backupTypeFull, NULL, minTimestamp);

            // Get the years of current backups
            StringList *const currentYearList = strLstNew();

            for (unsigned int currentIdx = 0; currentIdx < strLstSize(currentBackupList); currentIdx++)
                strLstAddIfMissing(currentYearList, strSubN(strLstGet(currentBackupList, currentIdx), 0, 4));

            // Get all history years
            const StringList *const historyYearList = strLstSort(
                storageListP(
                    storageRepoIdx(repoIdx), STRDEF(STORAGE_REPO_BACKUP "/" BACKUP_PATH_HISTORY),
                    .expression = STRDEF("^2[0-9]{3}$")),
                sortOrderAsc);

            for (unsigned int historyYearIdx = 0; historyYearIdx < strLstSize(historyYearList); historyYearIdx++)
            {
                // Get all the backup history manifests
                const String *const historyYear = strLstGet(historyYearList, historyYearIdx);

                // Remove the year path when the year is before the year of the minimum backup to retain and has no current backups
                if (strCmp(historyYear, strSubN(minBackupLabel, 0, 4)) < 0 && !strLstExists(currentYearList, historyYear))
                {
                    LOG_INFO_FMT(
                        "%s: remove expired backup history path %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(historyYear));

                    // Execute the real expiration and deletion only if the dry-run mode is disabled
                    if (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun))
                    {
                        storagePathRemoveP(
                            storageRepoIdxWrite(repoIdx),
                            strNewFmt(STORAGE_REPO_BACKUP "/" BACKUP_PATH_HISTORY "/%s", strZ(historyYear)), .recurse = true);
                    }

                    strLstAdd(result, strNewFmt(STORAGE_REPO_BACKUP "/" BACKUP_PATH_HISTORY "/%s", strZ(historyYear)));
                }
                // Else find and remove individual files
                else if (strCmp(historyYear, strSubN(minBackupLabel, 0, 4)) <= 0)
                {
                    const StringList *const historyList = strLstSort(
                        storageListP(
                            storageRepoIdx(repoIdx),
                            strNewFmt(STORAGE_REPO_BACKUP "/" BACKUP_PATH_HISTORY "/%s", strZ(historyYear)),
                            .expression = strNewFmt(
                                "%s\\.manifest\\.%s$",
                                strZ(backupRegExpP(.full = true, .differential = true, .incremental = true, .noAnchorEnd = true)),
                                strZ(compressTypeStr(compressTypeGz)))),
                        sortOrderDesc);

                    for (unsigned int historyIdx = 0; historyIdx < strLstSize(historyList); historyIdx++)
                    {
                        const String *const historyBackupFile = strLstGet(historyList, historyIdx);
                        const String *const historyBackupLabel = strLstGet(strLstNewSplitZ(historyBackupFile, "."), 0);

                        // Keep backup history manifests for unexpired backups and backups newer than the oldest backup to retain
                        if (!strLstExists(currentBackupList, historyBackupLabel) && strCmp(historyBackupLabel, minBackupLabel) < 0)
                        {
                            LOG_INFO_FMT(
                                "%s: remove expired backup history manifest %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx),
                                strZ(historyBackupFile));

                            // Execute the real expiration and deletion only if the dry-run mode is disabled
                            if (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun))
                            {
                                storageRemoveP(
                                    storageRepoIdxWrite(repoIdx),
                                    strNewFmt(
                                        STORAGE_REPO_BACKUP "/" BACKUP_PATH_HISTORY "/%s/%s",
                                        strZ(historyYear), strZ(historyBackupFile)));
                            }

                            strLstAdd(
                                result,
                                strNewFmt(
                                    STORAGE_REPO_BACKUP "/" BACKUP_PATH_HISTORY "/%s/%s", strZ(historyYear),
                                    strZ(historyBackupFile)));
                        }
                    }
                }
                else
                    break;
            }
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(STRING_LIST, result);
}

/***********************************************************************************************************************************
Remove backup set keys not used by backups in backup.info or by backup history manifests. A backup set with no key of its own uses
the shared key. History paths and manifests in historyRemoveList are not retained. The current key is never removed.
***********************************************************************************************************************************/
static void
expireBackupCipher(InfoBackup *const infoBackup, const StringList *const historyRemoveList, const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(STRING_LIST, historyRemoveList);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);
    ASSERT(historyRemoveList != NULL);

    MEM_CONTEXT_TEMP_BEGIN()
    {
        const CipherSpecMap *const cipherSpecMap = infoBackupCipherSpecMap(infoBackup);
        const String *const keyIdCurrent = cipherSpecMapIdCurrent(cipherSpecMap);

        // Get the key ids of current backup sets. The key id of a backup set is the label of its full backup.
        StringList *const keyIdUsedList = infoBackupDataLabelList(infoBackup, backupRegExpP(.full = true));
        bool keyRemoveCandidate = false;

        // Find a key that is not current and not used by a current backup set. There is no current key before format 6.
        if (keyIdCurrent != NULL)
        {
            for (unsigned int keyIdx = 0; keyIdx < cipherSpecMapSize(cipherSpecMap); keyIdx++)
            {
                const String *const keyId = cipherSpecMapGetIdx(cipherSpecMap, keyIdx)->id;

                if (!strEq(keyId, keyIdCurrent) && !strLstExists(keyIdUsedList, keyId))
                {
                    keyRemoveCandidate = true;
                    break;
                }
            }
        }

        if (keyRemoveCandidate)
        {
            // Add the key ids of backup history manifests
            const StringList *const historyYearList = storageListP(
                storageRepoIdx(repoIdx), STRDEF(STORAGE_REPO_BACKUP "/" BACKUP_PATH_HISTORY), .expression = STRDEF("^2[0-9]{3}$"));

            for (unsigned int historyYearIdx = 0; historyYearIdx < strLstSize(historyYearList); historyYearIdx++)
            {
                const String *const historyPath = strNewFmt(
                    STORAGE_REPO_BACKUP "/" BACKUP_PATH_HISTORY "/%s", strZ(strLstGet(historyYearList, historyYearIdx)));

                // Skip a history path removed by history retention. In dry-run mode it is still on disk.
                if (strLstExists(historyRemoveList, historyPath))
                    continue;

                const StringList *const historyList = storageListP(
                    storageRepoIdx(repoIdx), historyPath,
                    .expression = strNewFmt(
                        "%s\\.manifest\\.%s$",
                        strZ(backupRegExpP(.full = true, .differential = true, .incremental = true, .noAnchorEnd = true)),
                        strZ(compressTypeStr(compressTypeGz))));

                for (unsigned int historyIdx = 0; historyIdx < strLstSize(historyList); historyIdx++)
                {
                    const String *const historyFile = strLstGet(historyList, historyIdx);

                    // Skip a history manifest removed by history retention. In dry-run mode it is still on disk.
                    if (!strLstExists(historyRemoveList, strNewFmt("%s/%s", strZ(historyPath), strZ(historyFile))))
                        strLstAddIfMissing(keyIdUsedList, strSubN(historyFile, 0, DATE_TIME_LEN + 1));
                }
            }

            // A backup set with no key of its own uses the shared key
            for (unsigned int keyIdx = 0; keyIdx < strLstSize(keyIdUsedList); keyIdx++)
            {
                if (cipherSpecMapFind(cipherSpecMap, strLstGet(keyIdUsedList, keyIdx)) == NULL)
                {
                    strLstAdd(keyIdUsedList, CIPHER_SPEC_MAP_ID_DEFAULT_STR);
                    break;
                }
            }

            // Remove keys that are not current and not used
            StringList *const keyIdRemoveList = strLstNew();

            for (unsigned int keyIdx = 0; keyIdx < cipherSpecMapSize(cipherSpecMap); keyIdx++)
            {
                const String *const keyId = cipherSpecMapGetIdx(cipherSpecMap, keyIdx)->id;

                if (!strEq(keyId, keyIdCurrent) && !strLstExists(keyIdUsedList, keyId))
                    strLstAdd(keyIdRemoveList, keyId);
            }

            for (unsigned int keyIdx = 0; keyIdx < strLstSize(keyIdRemoveList); keyIdx++)
            {
                infoBackupCipherRemove(infoBackup, strLstGet(keyIdRemoveList, keyIdx));

                LOG_INFO_FMT(
                    "%s: remove backup key id %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx),
                    strZ(strLstGet(keyIdRemoveList, keyIdx)));
            }

            // Store the new backup info only if the dry-run mode is disabled
            if (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun))
                infoBackupRepoIdxSave(repoIdx);
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN_VOID();
}

/***********************************************************************************************************************************
Remove archive keys not used by retained files and rotate the archive key when it is older than the rotation period. A key is
removed when a newer key was added at least EXPIRE_ARCHIVE_KEY_GRACE before the oldest retained backup started and the key is older
than every key that encrypts a retained history file. Archive paths and history files in archiveRemoveList are not retained. Keys
are only removed when keyRemove is true.
***********************************************************************************************************************************/
#define EXPIRE_ARCHIVE_KEY_GRACE                                    (30 * SEC_PER_DAY)

static void
expireArchiveCipher(
    const InfoBackup *const infoBackup, const bool keyRemove, const StringList *const archiveRemoveList, const unsigned int repoIdx)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(INFO_BACKUP, infoBackup);
        FUNCTION_LOG_PARAM(BOOL, keyRemove);
        FUNCTION_LOG_PARAM(STRING_LIST, archiveRemoveList);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
    FUNCTION_LOG_END();

    ASSERT(infoBackup != NULL);
    ASSERT(archiveRemoveList != NULL);
    ASSERT(!keyRemove || infoBackupDataTotal(infoBackup) > 0);

    MEM_CONTEXT_TEMP_BEGIN()
    {
        InfoArchive *const infoArchive = infoArchiveRepoIdx(repoIdx);
        const time_t timeNow = time(NULL);
        bool save = false;

        if (keyRemove)
        {
            const CipherSpecMap *const cipherSpecMap = infoArchiveCipherSpecMap(infoArchive);
            const time_t timeLimit = infoBackupData(infoBackup, 0).backupTimestampStart - EXPIRE_ARCHIVE_KEY_GRACE;
            unsigned int keyIdLimit = 0;
            unsigned int keyIdMin = UINT_MAX;

            // Find the newest key added before the time limit and the oldest key. Keys older than the limit can be removed.
            for (unsigned int keyIdx = 0; keyIdx < cipherSpecMapSize(cipherSpecMap); keyIdx++)
            {
                const CipherSpecMapItem *const key = cipherSpecMapGetIdx(cipherSpecMap, keyIdx);
                const unsigned int keyId = cvtZToUInt(strZ(key->id));

                if (key->time < timeLimit && keyId > keyIdLimit)
                    keyIdLimit = keyId;

                if (keyId < keyIdMin)
                    keyIdMin = keyId;
            }

            // Keep the oldest key that encrypts a retained history file and every newer key. WAL on the timeline of a history file
            // is encrypted with the key of the history file or a newer key.
            if (keyIdMin < keyIdLimit)
            {
                const StringList *const archiveIdList = storageListP(
                    storageRepoIdx(repoIdx), STORAGE_REPO_ARCHIVE_STR, .expression = STRDEF(REGEX_ARCHIVE_DIR_DB_VERSION));

                for (unsigned int archiveIdx = 0; archiveIdx < strLstSize(archiveIdList); archiveIdx++)
                {
                    const String *const archivePath = strNewFmt(
                        STORAGE_REPO_ARCHIVE "/%s", strZ(strLstGet(archiveIdList, archiveIdx)));

                    // Skip an archive path removed by archive retention. In dry-run mode it is still on disk.
                    if (strLstExists(archiveRemoveList, archivePath))
                        continue;

                    const StringList *const historyList = strLstSort(
                        storageListP(storageRepoIdx(repoIdx), archivePath, .expression = WAL_TIMELINE_HISTORY_REGEXP_STR),
                        sortOrderAsc);

                    for (unsigned int historyIdx = 0; historyIdx < strLstSize(historyList); historyIdx++)
                    {
                        const String *const historyFile = strNewFmt(
                            "%s/%s", strZ(archivePath), strZ(strLstGet(historyList, historyIdx)));

                        // Skip a history file removed by archive retention. In dry-run mode it is still on disk.
                        if (strLstExists(archiveRemoveList, historyFile))
                            continue;

                        // Read only as much of the file as the header requires. Keep every key when the key id cannot be read.
                        TRY_BEGIN()
                        {
                            const unsigned int keyId = cvtZToUInt(
                                strZ(
                                    cipherBlockFormatKeyId(
                                        storageGetP(
                                            storageNewReadP(
                                                storageRepoIdx(repoIdx), historyFile,
                                                .limit = VARUINT64(CIPHER_BLOCK_FORMAT_HEADER_SIZE_MAX))))));

                            if (keyId < keyIdLimit)
                                keyIdLimit = keyId;
                        }
                        CATCH_ANY()
                        {
                            LOG_WARN_FMT(
                                "%s: unable to read archive key id from '%s': %s\n"
                                "HINT: archive keys are not removed while a history file cannot be read.",
                                cfgOptionGroupName(cfgOptGrpRepo, repoIdx),
                                strZ(storagePathP(storageRepoIdx(repoIdx), historyFile)), errorMessage());

                            keyIdLimit = 0;
                        }
                        TRY_END();
                    }
                }
            }

            // Remove keys older than the limit
            StringList *const keyIdList = strLstNew();

            for (unsigned int keyIdx = 0; keyIdx < cipherSpecMapSize(cipherSpecMap); keyIdx++)
            {
                const CipherSpecMapItem *const key = cipherSpecMapGetIdx(cipherSpecMap, keyIdx);

                if (cvtZToUInt(strZ(key->id)) < keyIdLimit)
                    strLstAdd(keyIdList, key->id);
            }

            for (unsigned int keyIdx = 0; keyIdx < strLstSize(keyIdList); keyIdx++)
            {
                infoArchiveCipherRemove(infoArchive, strLstGet(keyIdList, keyIdx));

                LOG_INFO_FMT(
                    "%s: remove archive key id %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(strLstGet(keyIdList, keyIdx)));

                save = true;
            }
        }

        // Rotate the archive key when it is older than the rotation period
        if (cfgOptionIdxTest(cfgOptRepoCipherRotate, repoIdx))
        {
            if (infoArchiveCipherRotateTime(infoArchive) <
                timeNow - (time_t)(cfgOptionIdxUInt64(cfgOptRepoCipherRotate, repoIdx) / MSEC_PER_SEC))
            {
                infoArchiveCipherRotate(
                    infoArchive, cipherSpecGen(cfgOptionIdxStrId(cfgOptRepoCipherType, repoIdx), infoArchiveFormat(infoArchive)),
                    cipherRotateTime(infoBackup));

                LOG_INFO_FMT(
                    "%s: rotate archive key to id %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx),
                    strZ(cipherSpecMapIdCurrent(infoArchiveCipherSpecMap(infoArchive))));

                save = true;
            }
        }

        // Store the new archive info only if the dry-run mode is disabled
        if (save && (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun)))
            infoArchiveRepoIdxSave(repoIdx);
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN_VOID();
}

/**********************************************************************************************************************************/
FN_EXTERN void
cmdExpire(void)
{
    FUNCTION_LOG_VOID(logLevelDebug);

    // Test for stop file
    lockStopTest();

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Initialize the repo index
        unsigned int repoIdxMin = 0;
        unsigned int repoIdxMax = cfgOptionGroupIdxTotal(cfgOptGrpRepo) - 1;

        // If the repo was specified then set index to the array location and max to loop only once
        if (cfgOptionTest(cfgOptRepo))
        {
            repoIdxMin = cfgOptionGroupIdxDefault(cfgOptGrpRepo);
            repoIdxMax = repoIdxMin;
        }

        // Get the backup label if specified
        const String *adhocBackupLabel = NULL;
        bool adhocBackupFound = false;

        // Check if this run should expire the --oldest backup set
        const bool expireOldest = cfgOptionValid(cfgOptOldest) ? cfgOptionBool(cfgOptOldest) : false;

        // If the --set option is valid (i.e. expire is called on its own) then check the label format
        if (cfgOptionTest(cfgOptSet))
        {
            adhocBackupLabel = cfgOptionStr(cfgOptSet);

            // Conflict check with the --oldest option
            if (expireOldest)
                THROW(OptionInvalidError, "--oldest and --set cannot be used together");

            // If the label format is invalid, then error
            if (!regExpMatchOne(backupRegExpP(.full = true, .differential = true, .incremental = true), adhocBackupLabel))
                THROW_FMT(OptionInvalidValueError, "'%s' is not a valid backup label format", strZ(adhocBackupLabel));
        }

        // If --archive-expire-before is set, the value must be an exact WAL segment name. Match the strict segment expression
        // rather than walIsSegment(), which also accepts a .partial suffix that would shift the removal boundary by a segment.
        if (cfgOptionTest(cfgOptArchiveExpireBefore) &&
            !regExpMatchOne(WAL_SEGMENT_REGEXP_STR, cfgOptionStr(cfgOptArchiveExpireBefore)))
        {
            THROW_FMT(
                OptionInvalidValueError, "'%s' is not a valid WAL segment name for option '--archive-expire-before'",
                strZ(cfgOptionStr(cfgOptArchiveExpireBefore)));
        }

        // Track any errors that may occur
        unsigned int errorTotal = 0;

        for (unsigned int repoIdx = repoIdxMin; repoIdx <= repoIdxMax; repoIdx++)
        {
            InfoBackup *infoBackup = NULL;

            // Is full retention time-based?
            bool timeBasedFullRetention =
                cfgOptionIdxSeq(cfgOptRepoRetentionFullType, repoIdx) == CFGOPTVAL_REPO_RETENTION_FULL_TYPE_TIME;

            TRY_BEGIN()
            {
                // Load backup.info for this repo
                infoBackup = infoBackupRepoIdxP(repoIdx, .reconstruct = true);

                // Check that archive.info is at the same format as backup.info
                checkStanzaInfoFormat(repoIdx, infoArchivePg(infoArchiveRepoIdx(repoIdx)), infoBackupPg(infoBackup));

                // When expire oldest requested, expire the oldest full backup by lowering retention for this execution
                if (expireOldest)
                {
                    // Count full backups in this repo (we want to expire the oldest one)
                    const unsigned int fullLstSize = strLstSize(infoBackupDataLabelList(infoBackup, backupRegExpP(.full = true)));

                    // If there is more than one full, temporarily keep one fewer
                    if (fullLstSize > 1)
                    {
                        // If time-based retention is configured, force count-based behaviour for this run
                        if (timeBasedFullRetention)
                        {
                            LOG_INFO_FMT(
                                "repo%u: expire oldest overrides configured time-based retention with count-based retention for"
                                " this execution",
                                repoIdx + 1);

                            timeBasedFullRetention = false;
                        }

                        cfgOptionIdxSet(cfgOptRepoRetentionFull, repoIdx, cfgSourceParam, VARINT64(fullLstSize - 1));

                        // Also lower archive retention so WAL for the expired backups will be removed
                        cfgOptionIdxSet(cfgOptRepoRetentionArchiveType, repoIdx, cfgSourceParam, VARSTRDEF("full"));
                        cfgOptionIdxSet(cfgOptRepoRetentionArchive, repoIdx, cfgSourceParam, VARINT64(fullLstSize - 1));

                        LOG_DETAIL_FMT(
                            "repo%u: expire oldest enforcing %s=" CFGOPTVAL_REPO_RETENTION_FULL_TYPE_COUNT_Z ", %s=%u, %s="
                            CFGOPTVAL_DETAIL_LEVEL_FULL_Z ", and %s=%u for this execution",
                            repoIdx + 1, cfgOptionIdxName(cfgOptRepoRetentionFullType, repoIdx),
                            cfgOptionIdxName(cfgOptRepoRetentionFull, repoIdx), fullLstSize - 1,
                            cfgOptionIdxName(cfgOptRepoRetentionArchiveType, repoIdx),
                            cfgOptionIdxName(cfgOptRepoRetentionArchive, repoIdx), fullLstSize - 1);
                    }
                    else
                        LOG_WARN_FMT("repo%u: expire oldest requested but no eligible full backup to expire", repoIdx + 1);
                }

                // If a backupLabel was set, then attempt to expire the requested backup
                if (adhocBackupLabel != NULL)
                {
                    if (infoBackupLabelExists(infoBackup, adhocBackupLabel))
                    {
                        adhocBackupFound = true;
                        expireAdhocBackup(infoBackup, adhocBackupLabel, repoIdx);
                    }

                    // If the adhoc backup was not found and this was the last repo to check, then log a warning but continue to
                    // process the expiration based on retention
                    if (!adhocBackupFound && repoIdx == repoIdxMax)
                    {
                        LOG_WARN_FMT(
                            "backup %s does not exist\nHINT: run the info command and confirm the backup is listed",
                            strZ(adhocBackupLabel));
                    }
                }
                else
                {
                    // If time-based retention for full backups is set, then expire based on time period
                    if (timeBasedFullRetention)
                    {
                        // If a time period was provided then run time-based expiration otherwise do nothing (the user has already
                        // been warned by the config system that retention-full was not set)
                        if (cfgOptionIdxTest(cfgOptRepoRetentionFull, repoIdx))
                        {
                            expireTimeBasedBackup(
                                infoBackup, time(NULL) - (time_t)(cfgOptionIdxUInt(cfgOptRepoRetentionFull, repoIdx) * SEC_PER_DAY),
                                repoIdx);
                        }
                    }
                    else
                        expireFullBackup(infoBackup, repoIdx);

                    expireDiffBackup(infoBackup, repoIdx);

                    // Expire incrementals after full and differential backups
                    expireIncrBackup(infoBackup, repoIdx);
                }

                // Store the new backup info only if the dry-run mode is disabled
                if (!cfgOptionValid(cfgOptDryRun) || !cfgOptionBool(cfgOptDryRun))
                    infoBackupRepoIdxSave(repoIdx);

                // Remove all files on disk that are now expired
                removeExpiredBackup(infoBackup, adhocBackupLabel, repoIdx);
                StringList *const archiveRemoveList = strLstNew();
                const bool archiveNewer = removeExpiredArchive(infoBackup, timeBasedFullRetention, archiveRemoveList, repoIdx);
                const StringList *const historyRemoveList = removeExpiredHistory(infoBackup, repoIdx);

                // Remove backup set keys not used by backups in backup.info or by backup history manifests
                expireBackupCipher(infoBackup, historyRemoveList, repoIdx);

                // Remove archive keys when all retained WAL is newer than the oldest retained backup and rotate the archive key
                expireArchiveCipher(infoBackup, archiveNewer, archiveRemoveList, repoIdx);

                // Check the oldest retained backup for page checksum errors and issue a warning if any
                if (infoBackupDataTotal(infoBackup) > 0)
                    expireChecksumErrorCheck(infoBackup, infoBackupData(infoBackup, 0).backupLabel, repoIdx, false);
            }
            CATCH_ANY()
            {
                LOG_ERROR_FMT(errorTypeCode(errorType()), "%s: %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), errorMessage());
                errorTotal++;
            }
            TRY_END();
        }

        // Error if any errors encountered on one or more repos
        if (errorTotal > 0)
            THROW_FMT(CommandError, CFGCMD_EXPIRE " command encountered %u error(s), check the log file for details", errorTotal);
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN_VOID();
}
