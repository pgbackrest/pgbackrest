/***********************************************************************************************************************************
Archive Push Command
***********************************************************************************************************************************/
#include <build.h>

#include <string.h>
#include <unistd.h>

#include "command/archive/common.h"
#include "command/archive/find.h"
#include "command/archive/push/file.h"
#include "command/archive/push/protocol.h"
#include "command/archive/push/push.h"
#include "command/command.h"
#include "command/control/common.h"
#include "command/lock.h"
#include "common/compress/helper.h"
#include "common/crypto/hash.h"
#include "common/debug.h"
#include "common/log.h"
#include "common/memContext.h"
#include "common/regExp.h"
#include "common/wait.h"
#include "config/config.h"
#include "config/exec.h"
#include "config/load.h"
#include "info/helper.h"
#include "postgres/interface.h"
#include "postgres/version.h"
#include "protocol/helper.h"
#include "protocol/parallel.h"
#include "storage/helper.h"

/***********************************************************************************************************************************
Constants for log messages that are used multiple times to keep them consistent
***********************************************************************************************************************************/
#define UNABLE_TO_FIND_VALID_REPO_MSG                               "unable to find a valid repository"

/***********************************************************************************************************************************
Ready file extension constants
***********************************************************************************************************************************/
#define STATUS_EXT_READY                                            ".ready"
#define STATUS_EXT_READY_SIZE                                       (sizeof(STATUS_EXT_READY) - 1)

/***********************************************************************************************************************************
Format the warning when a file is dropped
***********************************************************************************************************************************/
static String *
archivePushDropWarning(const String *const walFile, const uint64_t queueMax)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(STRING, walFile);
        FUNCTION_TEST_PARAM(UINT64, queueMax);
    FUNCTION_TEST_END();

    String *const size = strSizeFormat(queueMax);
    String *const result = strNewFmt("dropped WAL file '%s' because archive queue exceeded %s", strZ(walFile), strZ(size));

    strFree(size);

    FUNCTION_TEST_RETURN(STRING, result);
}

/***********************************************************************************************************************************
Determine if the WAL process list has become large enough to drop
***********************************************************************************************************************************/
static bool
archivePushDrop(const String *const walPath, const StringList *const processList)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(STRING, walPath);
        FUNCTION_LOG_PARAM(STRING_LIST, processList);
    FUNCTION_LOG_END();

    ASSERT(walPath != NULL);
    ASSERT(processList != NULL);

    const uint64_t queueMax = cfgOptionUInt64(cfgOptArchivePushQueueMax);
    uint64_t queueSize = 0;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        if (!strLstEmpty(processList))
        {
            queueSize = storageInfoP(
                storagePg(), strNewFmt("%s/%s", strZ(walPath), strZ(strLstGet(processList, 0)))).size * strLstSize(processList);
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(BOOL, queueSize > queueMax);
}

/***********************************************************************************************************************************
Get the list of WAL files ready to be pushed according to PostgreSQL
***********************************************************************************************************************************/
static StringList *
archivePushReadyList(const String *const walPath)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(STRING, walPath);
    FUNCTION_LOG_END();

    ASSERT(walPath != NULL);

    StringList *const result = strLstNew();

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Read the ready files from the archive_status directory
        const StringList *const readyListRaw = storageListP(
            storagePg(), strNewFmt("%s/" PG_PATH_ARCHIVE_STATUS, strZ(walPath)), .expression = STRDEF("\\" STATUS_EXT_READY "$"),
            .errorOnMissing = true);

        for (unsigned int readyIdx = 0; readyIdx < strLstSize(readyListRaw); readyIdx++)
        {
            const String *const ready = strLstGet(readyListRaw, readyIdx);
            strLstAddSub(result, ready, strSize(ready) - STATUS_EXT_READY_SIZE);
        }
    }
    MEM_CONTEXT_TEMP_END();

    // Sort without the extension
    FUNCTION_LOG_RETURN(STRING_LIST, strLstSort(result, sortOrderAsc));
}

/***********************************************************************************************************************************
Determine which WAL files need to be pushed to the archive when in async mode

This is the heart of the "look ahead" functionality in async archiving. Any files in the out directory that do not end in ok are
removed and any ok files that do not have a corresponding ready file in archive_status (meaning it has been acknowledged by
PostgreSQL) are removed. Then all ready files that do not have a corresponding ok file (meaning it has already been processed) are
returned for processing.
***********************************************************************************************************************************/
static StringList *
archivePushProcessList(const String *const walPath)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(STRING, walPath);
    FUNCTION_LOG_END();

    ASSERT(walPath != NULL);

    StringList *result;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Read the status files from the spool directory, then remove any files that do not end in ok and create a list of the
        // ok files for further processing. The spool out path is created by the foreground process before the async process is
        // forked.
        const StringList *const statusList = storageListP(storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT_STR, .errorOnMissing = true);
        StringList *const okList = strLstNew();

        for (unsigned int statusIdx = 0; statusIdx < strLstSize(statusList); statusIdx++)
        {
            const String *const statusFile = strLstGet(statusList, statusIdx);

            if (strEndsWithZ(statusFile, STATUS_EXT_OK))
                strLstAddSub(okList, statusFile, strSize(statusFile) - STATUS_EXT_OK_SIZE);
            else
            {
                storageRemoveP(
                    storageSpoolWrite(), strNewFmt(STORAGE_SPOOL_ARCHIVE_OUT "/%s", strZ(statusFile)), .errorOnMissing = true);
            }
        }

        // Sort without the extension
        strLstSort(okList, sortOrderAsc);

        // Read the ready files from the archive_status directory
        const StringList *const readyList = archivePushReadyList(walPath);

        // Remove ok files that are not in the ready list
        const StringList *const okRemoveList = strLstMergeAnti(okList, readyList);

        for (unsigned int okRemoveIdx = 0; okRemoveIdx < strLstSize(okRemoveList); okRemoveIdx++)
        {
            storageRemoveP(
                storageSpoolWrite(),
                strNewFmt(STORAGE_SPOOL_ARCHIVE_OUT "/%s" STATUS_EXT_OK, strZ(strLstGet(okRemoveList, okRemoveIdx))),
                .errorOnMissing = true);
        }

        // Return all ready files that are not in the ok list in the order PostgreSQL archives them: timeline history files first,
        // then all other files by name
        StringList *const processList = strLstMergeAnti(readyList, okList);
        RegExp *const historyExp = regExpNew(WAL_TIMELINE_HISTORY_REGEXP_STR);
        unsigned int historyTotal = 0;

        for (unsigned int processIdx = 0; processIdx < strLstSize(processList); processIdx++)
        {
            const String *const walFile = strLstGet(processList, processIdx);

            // Move the history file after the history files already found
            if (regExpMatch(historyExp, walFile))
            {
                strLstInsert(processList, historyTotal, walFile);
                strLstRemoveIdx(processList, processIdx + 1);
                historyTotal++;
            }
        }

        result = strLstMove(processList, memContextPrior());
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(STRING_LIST, result);
}

/***********************************************************************************************************************************
Check that pg_control and archive.info match and get the archive id and archive cipher passphrase (if present)

As much information as possible is collected here so that async archiving has as little work as possible to do for each file. Sync
archiving does not benefit but it makes sense to use the same function.
***********************************************************************************************************************************/
typedef struct ArchivePushCheckResult
{
    unsigned int pgVersion;                                         // PostgreSQL version
    uint64_t pgSystemId;                                            // PostgreSQL system id
    List *repoList;                                                 // Data for each repo
    StringList *errorList;                                          // Errors while checking repos
} ArchivePushCheckResult;

static ArchivePushCheckResult
archivePushCheck(const bool pgPathSet)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(BOOL, pgPathSet);
    FUNCTION_LOG_END();

    FUNCTION_AUDIT_STRUCT();

    ArchivePushCheckResult result = {.repoList = lstNewP(sizeof(ArchivePushFileRepoData)), .errorList = strLstNew()};

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // If we have access to pg_control then load it to get the pg version and system id. If we can't load pg_control then we'll
        // still compare the pg info stored in the repo to the WAL segment and also all the repos against each other.
        if (pgPathSet)
        {
            // Get info from pg_control
            PgControl pgControl = pgControlFromFile(storagePg(), cfgOptionStrNull(cfgOptPgVersionForce));
            result.pgVersion = pgControl.version;
            result.pgSystemId = pgControl.systemId;
        }

        for (unsigned int repoIdx = 0; repoIdx < cfgOptionGroupIdxTotal(cfgOptGrpRepo); repoIdx++)
        {
            TRY_BEGIN()
            {
                // Attempt to load the archive info file
                const InfoArchive *const info = infoArchiveRepoIdx(repoIdx);

                // Get archive id for the most recent version -- archive-push will only operate against the most recent version
                const String *const archiveId = infoPgArchiveId(infoArchivePg(info), infoPgDataCurrentId(infoArchivePg(info)));
                const InfoPgData archiveInfo = infoPgData(infoArchivePg(info), infoPgDataCurrentId(infoArchivePg(info)));

                // Ensure that stanza version and system identifier match pg_control when available or the other repos when
                // pg_control is not available
                if (pgPathSet || repoIdx > 0)
                {
                    if (result.pgVersion != archiveInfo.version || result.pgSystemId != archiveInfo.systemId)
                    {
                        THROW_FMT(
                            ArchiveMismatchError,
                            "%s version %s, system-id %" PRIu64 " do not match %s stanza version %s, system-id %" PRIu64
                            "\nHINT: are you archiving to the correct stanza?",
                            pgPathSet ? PG_NAME : zNewFmt("%s stanza", cfgOptionGroupName(cfgOptGrpRepo, 0)),
                            strZ(pgVersionToStr(result.pgVersion)), result.pgSystemId,
                            cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(pgVersionToStr(archiveInfo.version)),
                            archiveInfo.systemId);
                    }
                }

                // Get the current archive key. Format >= 6 also requires the key id.
                const CipherSpecMap *const archiveCipherSpecMap = infoArchiveCipherSpecMap(info);
                const String *const archiveCipherId = cipherSpecMapIdCurrent(archiveCipherSpecMap);
                const CipherSpec *const archiveCipherSpec =
                    archiveCipherId == NULL ?
                        infoArchiveCipherSpec(info) : cipherSpecMapGet(archiveCipherSpecMap, archiveCipherId);

                MEM_CONTEXT_PRIOR_BEGIN()
                {
                    result.pgVersion = archiveInfo.version;
                    result.pgSystemId = archiveInfo.systemId;

                    const ArchivePushFileRepoData archivePushFileRepoData =
                    {
                        .repoIdx = repoIdx,
                        .repoKey = cfgOptionGroupIdxToKey(cfgOptGrpRepo, repoIdx),
                        .repoType = cfgOptionIdxStrId(cfgOptRepoType, repoIdx),
                        .repoPath = strDup(cfgOptionIdxStr(cfgOptRepoPath, repoIdx)),
                        .archiveId = strDup(archiveId),
                        .format = infoArchiveFormat(info),
                        .cipherSpecArchive = cipherSpecDupP(archiveCipherSpec),
                        .cipherIdArchive = strDup(archiveCipherId),
                    };

                    lstAdd(result.repoList, &archivePushFileRepoData);
                }
                MEM_CONTEXT_PRIOR_END();
            }
            CATCH_ANY()
            {
                strLstAddFmt(
                    result.errorList, "%s: [%s] %s", cfgOptionGroupName(cfgOptGrpRepo, repoIdx), errorTypeName(errorType()),
                    errorMessage());
            }
            TRY_END();
        }
    }
    MEM_CONTEXT_TEMP_END();

    // If no valid repos were found then error
    if (lstEmpty(result.repoList))
    {
        ASSERT(strLstSize(result.errorList) > 0);

        THROW_FMT(RepoInvalidError, UNABLE_TO_FIND_VALID_REPO_MSG ":\n%s", strZ(strLstJoin(result.errorList, "\n")));
    }

    FUNCTION_LOG_RETURN_STRUCT(result);
}

/**********************************************************************************************************************************/
FN_EXTERN void
cmdArchivePush(void)
{
    FUNCTION_LOG_VOID(logLevelDebug);

    ASSERT(cfgCommand() == cfgCmdArchivePush);

    // PostgreSQL must be local
    pgIsLocalVerify();

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Make sure there is a parameter to retrieve the WAL segment from
        const StringList *const commandParam = cfgCommandParam();

        if (strLstSize(commandParam) != 1)
            THROW(ParamRequiredError, "WAL segment to push required");

        // Test for stop file
        lockStopTest();

        // Get the segment name
        const String *const walFile = walPath(strLstGet(commandParam, 0), cfgOptionStrNull(cfgOptPgPath), STR(cfgCommandName()));
        const String *const archiveFile = strBase(walFile);

        if (cfgOptionBool(cfgOptArchiveAsync))
        {
            bool pushed = false;                                        // Has the WAL segment been pushed yet?
            bool forked = false;                                        // Has the async process been forked yet?
            bool throwOnError = false;                                  // Should we throw errors?

            // pg1-path is not optional for async mode
            if (!cfgOptionTest(cfgOptPgPath))
            {
                THROW_FMT(
                    OptionRequiredError, "'" CFGCMD_ARCHIVE_PUSH "' command in async mode requires option '%s'",
                    cfgOptionName(cfgOptPgPath));
            }

            // Loop and wait for the WAL segment to be pushed
            Wait *const wait = waitNew(cfgOptionUInt64(cfgOptArchiveTimeout));

            do
            {
                // Check if the WAL segment has been pushed. Errors will not be thrown on the first try to allow the async process
                // a chance to fix them.
                pushed = archiveAsyncStatus(archiveModePush, archiveFile, throwOnError, true);

                // If the WAL segment has not already been pushed then start the async process to push it. There's no point in
                // forking the async process off more than once so track that as well. Use an archive lock to prevent more than one
                // async process being launched.
                if (!pushed && !forked && cmdLockAcquireP(.returnOnNoLock = true))
                {
                    // The async process should not output on the console at all
                    KeyValue *const optionReplace = kvNew();

                    kvPut(optionReplace, VARSTRDEF(CFGOPT_LOG_LEVEL_CONSOLE), VARSTRDEF("off"));
                    kvPut(optionReplace, VARSTRDEF(CFGOPT_LOG_LEVEL_STDERR), VARSTRDEF("off"));

                    // Generate command options
                    StringList *const commandExec = cfgExecParam(cfgCmdArchivePush, cfgCmdRoleAsync, optionReplace, true, false);
                    strLstInsert(commandExec, 0, cfgBin());
                    strLstAdd(commandExec, strPath(walFile));

                    // Create the spool out path in the foreground. If this fails (e.g. permission denied) the error is thrown here
                    // and reaches the PostgreSQL log immediately, rather than only in the async process, where it cannot be written
                    // to the spool as a status file and only appears as an archive timeout.
                    storagePathCreateP(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT_STR);

                    // Clear errors for the current archive file
                    archiveAsyncErrorClear(archiveModePush, archiveFile);

                    // Release the lock so the child process can acquire it
                    cmdLockReleaseP();

                    // Execute the async process
                    cmdAsyncExec(CFGCMD_ARCHIVE_PUSH, commandExec);

                    // Mark the async process as forked so it doesn't get forked again. A single run of the async process should be
                    // enough to do the job, running it again won't help anything.
                    forked = true;
                }

                // Now that the async process has been launched, throw any errors that are found
                throwOnError = true;
            }
            while (!pushed && waitMore(wait));

            // If the WAL segment was not pushed then error
            if (!pushed)
            {
                THROW_FMT(
                    ArchiveTimeoutError,
                    "unable to push WAL file '%s' to the archive asynchronously after %s second(s)\n"
                    "HINT: check '%s' for errors.",
                    strZ(archiveFile), strZ(cfgOptionDisplay(cfgOptArchiveTimeout)), strZ(cfgLoadLogFileName(cfgCmdRoleAsync)));
            }

            // Log success
            LOG_INFO_FMT("pushed WAL file '%s' to the archive asynchronously", strZ(archiveFile));
        }
        else
        {
            // Check if the push queue has been exceeded
            if (cfgOptionTest(cfgOptArchivePushQueueMax) &&
                archivePushDrop(strPath(walFile), archivePushReadyList(strPath(walFile))))
            {
                LOG_WARN(strZ(archivePushDropWarning(archiveFile, cfgOptionUInt64(cfgOptArchivePushQueueMax))));
            }
            // Else push the file
            else
            {
                // Check archive info for each repo
                const ArchivePushCheckResult archiveInfo = archivePushCheck(cfgOptionTest(cfgOptPgPath));

                // Push the file to the archive
                const ArchivePushFileResult fileResult = archivePushFile(
                    walFile, cfgOptionBool(cfgOptArchiveHeaderCheck), cfgOptionBool(cfgOptArchiveModeCheck), archiveInfo.pgVersion,
                    archiveInfo.pgSystemId, archiveFile, compressTypeEnum(cfgOptionStrId(cfgOptCompressType)),
                    cfgOptionInt(cfgOptCompressLevel), archiveInfo.repoList, archiveInfo.errorList);

                // Throw any errors, even if some pushes were successful. It is important that PostgreSQL receives an error so it
                // does not remove the file.
                if (fileResult.error != NULL)
                    THROW(CommandError, strZ(fileResult.error));

                // If a warning was returned then log it
                for (unsigned int warnIdx = 0; warnIdx < strLstSize(fileResult.warnList); warnIdx++)
                    LOG_WARN(strZ(strLstGet(fileResult.warnList, warnIdx)));

                // Log success
                LOG_INFO_FMT("pushed WAL file '%s' to the archive", strZ(archiveFile));
            }
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN_VOID();
}

/**********************************************************************************************************************************/
typedef struct ArchivePushAsyncData
{
    const String *walPath;                                          // Path to pg_wal
    StringList *walFileList;                                        // List of wal files to process
    unsigned int walFileIdx;                                        // Current index in the list to be processed
    unsigned int batchMax;                                          // Maximum WAL files in a batch
    unsigned int batchTotal;                                        // Total WAL files scheduled in the current batch
    CompressType compressType;                                      // Type of compression for WAL segments
    int compressLevel;                                              // Compression level for wal files
    ArchivePushCheckResult archiveInfo;                             // Archive info
    bool repoRemoved;                                               // Was a repo removed since WAL files were last skipped?
    bool errorFound;                                                // Stop scheduling jobs when a job errored or no repos remain
} ArchivePushAsyncData;

// Find the WAL file in all remaining repos. Return the WAL segment file found in each repo, an empty list when the WAL file is not
// a segment, or NULL when the WAL file is missing from a repo.
static StringList *
archivePushAsyncFind(const List *const repoList, WalSegmentFind *const *const walFindList, const String *const walFile)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(LIST, repoList);
        FUNCTION_TEST_PARAM_P(VOID, walFindList);
        FUNCTION_TEST_PARAM(STRING, walFile);
    FUNCTION_TEST_END();

    ASSERT(!lstEmpty(repoList));

    StringList *result = NULL;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        StringList *const fileList = strLstNew();
        bool found = true;

        for (unsigned int repoListIdx = 0; found && repoListIdx < lstSize(repoList); repoListIdx++)
        {
            const ArchivePushFileRepoData *const repoData = lstGet(repoList, repoListIdx);

            TRY_BEGIN()
            {
                // Find a WAL segment by prefix and any other file by name
                if (walIsSegment(walFile))
                {
                    const String *const walSegmentFile = walSegmentFind(walFindList[repoListIdx], walFile);

                    if (walSegmentFile == NULL)
                        found = false;
                    else
                        strLstAdd(fileList, walSegmentFile);
                }
                else
                {
                    found = storageExistsP(
                        storageRepoIdx(repoData->repoIdx),
                        strNewFmt(STORAGE_REPO_ARCHIVE "/%s/%s", strZ(repoData->archiveId), strZ(walFile)));
                }
            }
            // Treat an error as missing
            CATCH_ANY()
            {
                found = false;
            }
            TRY_END();
        }

        if (found)
            result = strLstMove(fileList, memContextPrior());
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_TEST_RETURN(STRING_LIST, result);
}

// Skip WAL files that are already in all remaining repos
static void
archivePushAsyncSkip(ArchivePushAsyncData *const jobData)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM_P(VOID, jobData);
    FUNCTION_TEST_END();

    MEM_CONTEXT_TEMP_BEGIN()
    {
        const List *const repoList = jobData->archiveInfo.repoList;
        const unsigned int skipIdx = jobData->walFileIdx;

        // Create WAL segment find for each remaining repo
        WalSegmentFind **const walFindList = memNewPtrArray(lstSize(repoList));

        for (unsigned int repoListIdx = 0; repoListIdx < lstSize(repoList); repoListIdx++)
        {
            const ArchivePushFileRepoData *const repoData = lstGet(repoList, repoListIdx);

            walFindList[repoListIdx] = walSegmentFindNew(storageRepoIdx(repoData->repoIdx), repoData->archiveId, false, 0);
        }

        // Skip to the first WAL file that is missing from a remaining repo
        const String *walSegment = NULL;                            // Newest skipped WAL segment
        StringList *walSegmentFileList = NULL;                      // WAL segment file found in each repo for the newest segment

        MEM_CONTEXT_TEMP_RESET_BEGIN()
        {
            while (jobData->walFileIdx < strLstSize(jobData->walFileList))
            {
                const String *const walFile = strLstGet(jobData->walFileList, jobData->walFileIdx);
                StringList *const fileList = archivePushAsyncFind(repoList, walFindList, walFile);

                if (fileList == NULL)
                    break;

                // Keep the files found for the newest WAL segment
                if (walIsSegment(walFile))
                {
                    strLstFree(walSegmentFileList);
                    walSegment = walFile;
                    walSegmentFileList = strLstMove(fileList, memContextPrior());
                }

                jobData->walFileIdx++;

                // Reset the memory context every 1000 WAL files
                MEM_CONTEXT_TEMP_RESET(1000);
            }
        }
        MEM_CONTEXT_TEMP_END();

        // Error when the newest skipped WAL segment has a different checksum in a repo
        if (walSegment != NULL)
        {
            const String *const checksum = archivePushFileChecksum(strNewFmt("%s/%s", strZ(jobData->walPath), strZ(walSegment)));

            for (unsigned int repoListIdx = 0; repoListIdx < lstSize(repoList); repoListIdx++)
            {
                const ArchivePushFileRepoData *const repoData = lstGet(repoList, repoListIdx);
                const String *const walSegmentFile = strLstGet(walSegmentFileList, repoListIdx);

                if (!strEq(checksum, strSubN(walSegmentFile, strSize(walSegment) + 1, HASH_TYPE_SHA1_SIZE_HEX)))
                {
                    THROW_FMT(
                        ArchiveDuplicateError, ARCHIVE_PUSH_DUPLICATE_MSG, strZ(walSegment),
                        cfgOptionGroupName(cfgOptGrpRepo, repoData->repoIdx));
                }
            }
        }

        const unsigned int skipTotal = jobData->walFileIdx - skipIdx;

        if (skipTotal > 0)
        {
            const int errorCode = errorTypeCode(&CommandError);
            const String *const errorMessage = strNewFmt(
                ARCHIVE_PUSH_ERROR_MSG, strZ(strLstJoin(jobData->archiveInfo.errorList, "\n")));

            LOG_WARN_FMT(
                "skipped %u WAL file(s) already in all remaining repos (will be retried): %s%s: [%d] %s", skipTotal,
                strZ(strLstGet(jobData->walFileList, skipIdx)),
                skipTotal == 1 ? "" : zNewFmt("...%s", strZ(strLstGet(jobData->walFileList, jobData->walFileIdx - 1))), errorCode,
                strZ(errorMessage));

            // Write the global error when no job has been scheduled. Otherwise an earlier WAL file has an error from the job that
            // removed the repo.
            if (skipIdx == 0)
                archiveAsyncStatusErrorWrite(archiveModePush, NULL, errorCode, errorMessage);
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_TEST_RETURN_VOID();
}

static ProtocolParallelJob *
archivePushAsyncCallback(void *const data, const unsigned int clientIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM_P(VOID, data);
        FUNCTION_TEST_PARAM(UINT, clientIdx);
    FUNCTION_TEST_END();

    ProtocolParallelJob *result = NULL;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // No special logic based on the client, we'll just get the next job
        (void)clientIdx;

        // Get a new job if there are any left. Stop scheduling new jobs as soon as a job errors, no repos remain, or the batch is
        // full so the async process exits and the next run rechecks the queue. Continuing past an error does not relieve disk
        // pressure since PostgreSQL cannot recycle any WAL past the oldest unarchived segment, so the sooner the queue is rechecked
        // the sooner WAL can be dropped if needed.
        ArchivePushAsyncData *const jobData = data;
        const bool schedule = !jobData->errorFound && jobData->batchTotal < jobData->batchMax;

        // Skip WAL files once when a repo has been removed
        if (schedule && jobData->repoRemoved)
        {
            archivePushAsyncSkip(jobData);
            jobData->repoRemoved = false;
        }

        if (schedule && jobData->walFileIdx < strLstSize(jobData->walFileList))
        {
            const String *const walFile = strLstGet(jobData->walFileList, jobData->walFileIdx);
            jobData->walFileIdx++;
            jobData->batchTotal++;

            PackWrite *const param = protocolPackNew();

            pckWriteStrP(param, strNewFmt("%s/%s", strZ(jobData->walPath), strZ(walFile)));
            pckWriteBoolP(param, cfgOptionBool(cfgOptArchiveHeaderCheck));
            pckWriteBoolP(param, cfgOptionBool(cfgOptArchiveModeCheck));
            pckWriteU32P(param, jobData->archiveInfo.pgVersion);
            pckWriteU64P(param, jobData->archiveInfo.pgSystemId);
            pckWriteStrP(param, walFile);
            pckWriteU32P(param, jobData->compressType);
            pckWriteI32P(param, jobData->compressLevel);
            pckWriteStrLstP(param, jobData->archiveInfo.errorList);

            // Add data for each repo to push to
            pckWriteArrayBeginP(param);

            for (unsigned int repoListIdx = 0; repoListIdx < lstSize(jobData->archiveInfo.repoList); repoListIdx++)
            {
                ArchivePushFileRepoData *data = lstGet(jobData->archiveInfo.repoList, repoListIdx);

                pckWriteObjBeginP(param);
                pckWriteU32P(param, data->repoIdx);
                pckWriteU32P(param, data->repoKey);
                pckWriteStrIdP(param, data->repoType);
                pckWriteStrP(param, data->repoPath);
                pckWriteStrP(param, data->archiveId);
                pckWriteU32P(param, data->format);
                cipherSpecPack(param, data->cipherSpecArchive);
                pckWriteStrP(param, data->cipherIdArchive);
                pckWriteObjEndP(param);
            }

            pckWriteArrayEndP(param);

            MEM_CONTEXT_PRIOR_BEGIN()
            {
                result = protocolParallelJobNew(VARSTR(walFile), PROTOCOL_COMMAND_ARCHIVE_PUSH_FILE, param);
            }
            MEM_CONTEXT_PRIOR_END();
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_TEST_RETURN(PROTOCOL_PARALLEL_JOB, result);
}

// Remove repos that errored from the repo list and add an error for each to the error list
static void
archivePushAsyncRepoRemove(ArchivePushAsyncData *const jobData, PackRead *const jobResult, const String *const walFile)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM_P(VOID, jobData);
        FUNCTION_TEST_PARAM(PACK_READ, jobResult);
        FUNCTION_TEST_PARAM(STRING, walFile);
    FUNCTION_TEST_END();

    ArchivePushCheckResult *const archiveInfo = &jobData->archiveInfo;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        pckReadArrayBeginP(jobResult);

        while (!pckReadNullP(jobResult))
        {
            const unsigned int repoIdx = pckReadU32P(jobResult);

            // Remove the repo when it is in the repo list
            for (unsigned int repoListIdx = 0; repoListIdx < lstSize(archiveInfo->repoList); repoListIdx++)
            {
                if (((const ArchivePushFileRepoData *)lstGet(archiveInfo->repoList, repoListIdx))->repoIdx == repoIdx)
                {
                    lstRemoveIdx(archiveInfo->repoList, repoListIdx);
                    strLstAddFmt(
                        archiveInfo->errorList, "%s: skipped after error pushing WAL file '%s'",
                        cfgOptionGroupName(cfgOptGrpRepo, repoIdx), strZ(walFile));
                    jobData->repoRemoved = true;
                    break;
                }
            }
        }

        pckReadArrayEndP(jobResult);
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_TEST_RETURN_VOID();
}

FN_EXTERN void
cmdArchivePushAsync(void)
{
    FUNCTION_LOG_VOID(logLevelDebug);

    ASSERT(cfgCommand() == cfgCmdArchivePush && cfgCommandRole() == cfgCmdRoleAsync);

    // PostgreSQL must be local
    pgIsLocalVerify();

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Make sure there is a parameter with the wal path
        const StringList *const commandParam = cfgCommandParam();

        if (strLstSize(commandParam) != 1)
            THROW(ParamRequiredError, "WAL path to push required");

        ArchivePushAsyncData jobData =
        {
            .walPath = strLstGet(commandParam, 0),
            .compressType = compressTypeEnum(cfgOptionStrId(cfgOptCompressType)),
            .compressLevel = cfgOptionInt(cfgOptCompressLevel),
        };

        TRY_BEGIN()
        {
            // Test for stop file
            lockStopTest();

            // Get a list of WAL files that are ready for processing
            jobData.walFileList = archivePushProcessList(jobData.walPath);

            // The archive-push:async command should not have been called unless there are WAL files to process
            if (strLstEmpty(jobData.walFileList))
                THROW(AssertError, "no WAL files to process");

            // Determine if the queue has grown large enough that all WAL should be dropped. The queue is measured against the ready
            // list (all WAL that PostgreSQL is waiting to archive) rather than the process list (WAL not yet pushed). If an earlier
            // WAL file errors repeatedly then PostgreSQL keeps retrying it and never acknowledges the later files that look-ahead
            // has already pushed, so those files drop out of the process list even though their WAL remains in pg_wal. Using the
            // process list here would let the queue grow without bound in that case, exactly when dropping is most needed.
            const bool drop =
                cfgOptionTest(cfgOptArchivePushQueueMax) && archivePushDrop(jobData.walPath, archivePushReadyList(jobData.walPath));

            // Push all WAL files by default
            jobData.batchMax = strLstSize(jobData.walFileList);

            // If not dropping then limit the number of WAL files pushed in a batch to archive-push-batch-size. The queue is
            // only rechecked at the start of each run so this bounds how large it can grow before the next run rechecks it. Convert
            // the size to a segment count using the size of the first ready segment and always push at least one file. Files that
            // are not segments also count against the batch, so a run may push only those files when the batch size is small, but
            // they are acknowledged and drop out of the list for the next run or are skipped when a repo has errored.
            if (!drop)
            {
                // Find the first ready WAL segment. The ready list also contains backup and timeline history files, which are
                // smaller than a segment and may even be zero size when PostgreSQL did not sync them before the cluster was
                // copied, so they cannot be used to determine the segment size.
                const String *walSegment = NULL;

                for (unsigned int walFileIdx = 0; walFileIdx < strLstSize(jobData.walFileList); walFileIdx++)
                {
                    if (walIsSegment(strLstGet(jobData.walFileList, walFileIdx)))
                    {
                        walSegment = strLstGet(jobData.walFileList, walFileIdx);
                        break;
                    }
                }

                // Apply the batch size when a segment is ready. When none is ready every file is small so there is nothing to
                // limit. A ready WAL segment should never be missing or zero size, so error immediately if it is.
                if (walSegment != NULL)
                {
                    const uint64_t segmentSize = storageInfoP(
                        storagePg(), strNewFmt("%s/%s", strZ(jobData.walPath), strZ(walSegment))).size;
                    CHECK_FMT(FormatError, segmentSize != 0, "size of WAL segment '%s' is 0", strZ(walSegment));

                    const uint64_t batchMax = cfgOptionUInt64(cfgOptArchivePushBatchSize) / segmentSize;

                    if (batchMax < jobData.batchMax)
                        jobData.batchMax = batchMax == 0 ? 1 : (unsigned int)batchMax;
                }
            }

            LOG_INFO_FMT(
                "push %u WAL file(s) to archive: %s%s", jobData.batchMax, strZ(strLstGet(jobData.walFileList, 0)),
                jobData.batchMax == 1 ? "" : zNewFmt("...%s", strZ(strLstGet(jobData.walFileList, jobData.batchMax - 1))));

            // Drop files if queue max has been exceeded
            if (drop)
            {
                for (unsigned int walFileIdx = 0; walFileIdx < strLstSize(jobData.walFileList); walFileIdx++)
                {
                    const String *const walFile = strLstGet(jobData.walFileList, walFileIdx);
                    const String *const warning = archivePushDropWarning(walFile, cfgOptionUInt64(cfgOptArchivePushQueueMax));

                    archiveAsyncStatusOkWrite(archiveModePush, walFile, warning);
                    LOG_WARN(strZ(warning));
                }
            }
            // Else continue processing
            else
            {
                // Check archive info for each repo. Repos that fail the check are not in the repo list.
                jobData.archiveInfo = archivePushCheck(true);
                jobData.repoRemoved = !strLstEmpty(jobData.archiveInfo.errorList);

                // Process a batch. Process another batch when a repo was removed after the last job in the batch was scheduled.
                do
                {
                    jobData.batchTotal = 0;

                    // Create the parallel executor
                    ProtocolParallel *const parallelExec = protocolParallelNew(
                        cfgOptionUInt64(cfgOptProtocolTimeout) / 2, archivePushAsyncCallback, &jobData);

                    for (unsigned int processIdx = 1; processIdx <= cfgOptionUInt(cfgOptProcessMax); processIdx++)
                        protocolParallelClientAdd(parallelExec, protocolLocalGet(protocolStorageTypeRepo, 0, processIdx));

                    // Process jobs
                    MEM_CONTEXT_TEMP_RESET_BEGIN()
                    {
                        do
                        {
                            const unsigned int completed = protocolParallelProcess(parallelExec);

                            for (unsigned int jobIdx = 0; jobIdx < completed; jobIdx++)
                            {
                                protocolKeepAlive();

                                // Get the job and job key
                                ProtocolParallelJob *const job = protocolParallelResult(parallelExec);
                                const unsigned int processId = protocolParallelJobProcessId(job);
                                const String *const walFile = varStr(protocolParallelJobKey(job));
                                int errorCode = protocolParallelJobErrorCode(job);
                                const String *errorMessage = protocolParallelJobErrorMessage(job);

                                // The job was successful
                                if (errorCode == 0)
                                {
                                    PackRead *const jobResult = protocolParallelJobResult(job);
                                    const StringList *const fileWarnList = pckReadStrLstP(jobResult);
                                    const String *const fileError = pckReadStrP(jobResult);

                                    // The WAL file was pushed to all repos
                                    if (fileError == NULL)
                                    {
                                        // Output file warnings
                                        for (unsigned int warnIdx = 0; warnIdx < strLstSize(fileWarnList); warnIdx++)
                                            LOG_WARN_PID(processId, strZ(strLstGet(fileWarnList, warnIdx)));

                                        // Log success
                                        LOG_DETAIL_PID_FMT(processId, "pushed WAL file '%s' to the archive", strZ(walFile));

                                        // Write the status file
                                        archiveAsyncStatusOkWrite(
                                            archiveModePush, walFile,
                                            strLstEmpty(fileWarnList) ? NULL : strLstJoin(fileWarnList, "\n"));
                                    }
                                    // Else one or more repos errored
                                    else
                                    {
                                        archivePushAsyncRepoRemove(&jobData, jobResult, walFile);

                                        if (lstEmpty(jobData.archiveInfo.repoList))
                                            jobData.errorFound = true;

                                        errorCode = errorTypeCode(&CommandError);
                                        errorMessage = fileError;
                                    }
                                }
                                // Else the job errored
                                else
                                    jobData.errorFound = true;

                                // Log the error and write the status file
                                if (errorCode != 0)
                                {
                                    LOG_WARN_PID_FMT(
                                        processId,
                                        "could not push WAL file '%s' to the archive (will be retried): [%d] %s", strZ(walFile),
                                        errorCode, strZ(errorMessage));

                                    archiveAsyncStatusErrorWrite(archiveModePush, walFile, errorCode, errorMessage);
                                }

                                protocolParallelJobFree(job);
                            }

                            // Reset the memory context occasionally so we don't use too much memory or slow down processing
                            MEM_CONTEXT_TEMP_RESET(1000);
                        }
                        while (!protocolParallelDone(parallelExec));
                    }
                    MEM_CONTEXT_TEMP_END();
                }
                while (jobData.repoRemoved && !jobData.errorFound && jobData.walFileIdx < strLstSize(jobData.walFileList));

                // If processing was stopped early because a job errored then log a warning. The remaining WAL is left for the next
                // run, which will recheck the queue and drop WAL if it now exceeds queue-max.
                if (jobData.errorFound)
                    LOG_WARN("stopped archive-push after an error, remaining WAL will be processed on the next run");
            }
        }
        // On any global error write a single error file to cover all unprocessed files
        CATCH_FATAL()
        {
            archiveAsyncStatusErrorWrite(archiveModePush, NULL, errorCode(), STR(errorMessage()));
            RETHROW();
        }
        TRY_END();
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN_VOID();
}
