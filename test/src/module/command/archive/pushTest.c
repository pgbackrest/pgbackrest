/***********************************************************************************************************************************
Test Archive Push Command
***********************************************************************************************************************************/
#include "common/io/fdRead.h"
#include "common/io/fdWrite.h"
#include "common/time.h"
#include "postgres/version.h"
#include "storage/posix/storage.h"

#include "harness/config.h"
#include "harness/fork.h"
#include "harness/info.h"
#include "harness/postgres.h"
#include "harness/protocol.h"
#include "harness/storageHelper.h"

/***********************************************************************************************************************************
Test Run
***********************************************************************************************************************************/
static void
testRun(void)
{
    FUNCTION_HARNESS_VOID();

    // Create default storage object for testing
    Storage *storageTest = storagePosixNewP(TEST_PATH_STR, .write = true);

    // *****************************************************************************************************************************
    if (testBegin("archivePushReadyList(), archivePushProcessList(), and archivePushDrop()"))
    {
        StringList *argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "db");
        hrnCfgArgRawZ(argList, cfgOptPgPath, TEST_PATH "/db");
        hrnCfgArgRawZ(argList, cfgOptSpoolPath, TEST_PATH "/spool");
        hrnCfgArgRawBool(argList, cfgOptArchiveAsync, true);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .role = cfgCmdRoleAsync);

        HRN_STORAGE_PATH_CREATE(storagePgWrite(), "pg_wal/archive_status");
        HRN_STORAGE_PATH_CREATE(storageTest, "spool/archive/db/out");

        // Create ok files to indicate WAL that has already been archived
        HRN_STORAGE_PUT_EMPTY(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT "/000000010000000100000001.ok");
        HRN_STORAGE_PUT_EMPTY(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT "/000000010000000100000003.ok");
        HRN_STORAGE_PUT_EMPTY(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT "/000000010000000100000004.ok");
        HRN_STORAGE_PUT_EMPTY(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT "/000000010000000100000005.error");
        HRN_STORAGE_PUT_EMPTY(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT "/000000010000000100000006.error");
        HRN_STORAGE_PUT_EMPTY(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT "/global.error");

        // Create ready files for wal that still needs to be archived
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000002.ready");
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000003.ready");
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000005.ready");
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000006.ready");
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000003.00000028.backup.ready");
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/00000002.history.ready");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("ready list");

        TEST_RESULT_STRLST_Z(
            archivePushProcessList(STRDEF(TEST_PATH "/db/pg_wal")),
            "00000002.history\n000000010000000100000002\n000000010000000100000003.00000028.backup\n000000010000000100000005\n"
            "000000010000000100000006\n",
            "ready list");

        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT, "000000010000000100000003.ok\n", .comment = "remaining status list");

        HRN_STORAGE_REMOVE(storagePgWrite(), "pg_wal/archive_status/000000010000000100000003.00000028.backup.ready");
        HRN_STORAGE_REMOVE(storagePgWrite(), "pg_wal/archive_status/00000002.history.ready");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("WAL drop");

        StringList *argListDrop = strLstDup(argList);
        hrnCfgArgRawFmt(argListDrop, cfgOptArchivePushQueueMax, "%zu", (size_t)1024 * 1024 * 1024);
        HRN_CFG_LOAD(cfgCmdArchivePush, argListDrop, .role = cfgCmdRoleAsync);

        // Write the files that we claim are in pg_wal
        Buffer *walBuffer = bufNew((size_t)16 * 1024 * 1024);
        bufUsedSet(walBuffer, bufSize(walBuffer));
        memset(bufPtr(walBuffer), 0, bufSize(walBuffer));
        HRN_PG_WAL_TO_BUFFER(walBuffer, PG_VERSION_10);

        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000002", walBuffer);
        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000003", walBuffer);
        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000005", walBuffer);
        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000006", walBuffer);

        // Queue max is high enough that no WAL will be dropped
        TEST_RESULT_BOOL(
            archivePushDrop(STRDEF("pg_wal"), archivePushProcessList(STRDEF(TEST_PATH "/db/pg_wal"))), false, "wal is not dropped");

        // Now set queue max low enough that WAL will be dropped
        argListDrop = strLstDup(argList);
        hrnCfgArgRawFmt(argListDrop, cfgOptArchivePushQueueMax, "%zu", (size_t)16 * 1024 * 1024 * 2);
        HRN_CFG_LOAD(cfgCmdArchivePush, argListDrop, .role = cfgCmdRoleAsync);

        TEST_RESULT_BOOL(
            archivePushDrop(STRDEF("pg_wal"), archivePushProcessList(STRDEF(TEST_PATH "/db/pg_wal"))), true, "wal is dropped");

        // The queue must be measured against the ready list rather than the process list. WAL 3 has already been pushed (ok file)
        // but not yet acknowledged by PostgreSQL (ready file still present), so it is in the ready list but not the process list.
        // Set queue max so the process list ({2, 5, 6} = 48MB) does not exceed it but the ready list ({2, 3, 5, 6} = 64MB) does.
        argListDrop = strLstDup(argList);
        hrnCfgArgRawFmt(argListDrop, cfgOptArchivePushQueueMax, "%zu", (size_t)16 * 1024 * 1024 * 3);
        HRN_CFG_LOAD(cfgCmdArchivePush, argListDrop, .role = cfgCmdRoleAsync);

        TEST_RESULT_BOOL(
            archivePushDrop(STRDEF("pg_wal"), archivePushProcessList(STRDEF(TEST_PATH "/db/pg_wal"))), false,
            "process list does not exceed queue max");
        TEST_RESULT_BOOL(
            archivePushDrop(STRDEF("pg_wal"), archivePushReadyList(STRDEF(TEST_PATH "/db/pg_wal"))), true,
            "ready list exceeds queue max");

        // No WAL to be processed
        TEST_RESULT_BOOL(archivePushDrop(STRDEF("pg_wal"), strLstNew()), false, "no WAL to be processed");
    }

    // *****************************************************************************************************************************
    if (testBegin("archivePushCheck()"))
    {
        StringList *argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawZ(argList, cfgOptPgPath, TEST_PATH "/pg");
        hrnCfgArgRawZ(argList, cfgOptRepoPath, TEST_PATH "/repo");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("mismatched pg_control and archive.info - pg version");

        HRN_PG_CONTROL_PUT(storagePgWrite(), PG_VERSION_10);

        // Create incorrect archive info
        HRN_INFO_PUT(
            storageRepoIdxWrite(0), INFO_ARCHIVE_PATH_FILE,
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":5555555555555555555,\"db-version\":\"15\"}\n");

        TEST_ERROR(
            archivePushCheck(true), RepoInvalidError,
            "unable to find a valid repository:\n"
            "repo1: [ArchiveMismatchError] PostgreSQL version 10, system-id " HRN_PG_SYSTEMID_10_Z " do not match repo1 stanza"
            " version 15, system-id 5555555555555555555\n"
            "HINT: are you archiving to the correct stanza?");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("mismatched pg_control and archive.info - system-id");

        // Fix the version
        HRN_INFO_PUT(
            storageRepoIdxWrite(0), INFO_ARCHIVE_PATH_FILE,
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":5555555555555555555,\"db-version\":\"10\"}\n");

        TEST_ERROR(
            archivePushCheck(true), RepoInvalidError,
            "unable to find a valid repository:\n"
            "repo1: [ArchiveMismatchError] PostgreSQL version 10, system-id " HRN_PG_SYSTEMID_10_Z " do not match repo1 stanza"
            " version 10, system-id 5555555555555555555\n"
            "HINT: are you archiving to the correct stanza?");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("pg_control and archive.info match");

        // Fix archive info
        HRN_INFO_PUT(
            storageRepoIdxWrite(0), INFO_ARCHIVE_PATH_FILE,
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":" HRN_PG_SYSTEMID_10_Z ",\"db-version\":\"10\"}\n");

        ArchivePushCheckResult result = {0};
        TEST_ASSIGN(result, archivePushCheck(true), "get archive check result");

        TEST_RESULT_UINT(result.pgVersion, PG_VERSION_10, "check pg version");
        TEST_RESULT_UINT(result.pgSystemId, HRN_PG_SYSTEMID_10, "check pg system id");

        ArchivePushFileRepoData *repoData = lstGet(result.repoList, 0);
        TEST_RESULT_UINT(repoData->repoIdx, 0, "check repo idx");
        TEST_RESULT_STR_Z(repoData->archiveId, "10-1", "check archive id");
        TEST_RESULT_UINT(cipherSpecType(repoData->cipherSpecArchive), cipherTypeNone, "check cipher type");
        TEST_RESULT_PTR(cipherSpecPass(repoData->cipherSpecArchive), NULL, "check cipher pass (not set in this test)");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("mismatched repos when pg-path not present");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgKeyRawZ(argList, cfgOptRepoPath, 2, TEST_PATH "/repo2");
        hrnCfgArgKeyRawZ(argList, cfgOptRepoPath, 4, TEST_PATH "/repo4");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        // repo2 has correct info
        HRN_INFO_PUT(
            storageRepoIdxWrite(0), INFO_ARCHIVE_PATH_FILE,
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":" HRN_PG_SYSTEMID_10_Z ",\"db-version\":\"10\"}\n");

        // repo4 has incorrect info
        HRN_INFO_PUT(
            storageRepoIdxWrite(1), INFO_ARCHIVE_PATH_FILE,
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":5555555555555555555,\"db-version\":\"15\"}\n");

        TEST_ASSIGN(result, archivePushCheck(false), "get archive check result");

        TEST_RESULT_UINT(result.pgVersion, PG_VERSION_10, "check pg version");
        TEST_RESULT_UINT(result.pgSystemId, HRN_PG_SYSTEMID_10, "check pg system id");
        TEST_RESULT_STRLST_Z(
            result.errorList,
            "repo4: [ArchiveMismatchError] repo2 stanza version 10, system-id " HRN_PG_SYSTEMID_10_Z " do not match repo4 stanza"
            " version 15, system-id 5555555555555555555\n"
            "HINT: are you archiving to the correct stanza?\n",
            "check error list");

        repoData = lstGet(result.repoList, 0);
        TEST_RESULT_UINT(repoData->repoIdx, 0, "check repo idx");
        TEST_RESULT_STR_Z(repoData->archiveId, "10-1", "check archive id");
        TEST_RESULT_UINT(cipherSpecType(repoData->cipherSpecArchive), cipherTypeNone, "check cipher type");
        TEST_RESULT_PTR(cipherSpecPass(repoData->cipherSpecArchive), NULL, "check cipher pass (not set in this test)");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("matched repos when pg-path not present");

        // repo4 has correct info
        HRN_INFO_PUT(
            storageRepoIdxWrite(1), INFO_ARCHIVE_PATH_FILE,
            "[db]\n"
            "db-id=2\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":5555555555555555555,\"db-version\":\"16\"}\n"
            "2={\"db-id\":" HRN_PG_SYSTEMID_10_Z ",\"db-version\":\"10\"}\n");

        TEST_ASSIGN(result, archivePushCheck(false), "get archive check result");

        TEST_RESULT_UINT(result.pgVersion, PG_VERSION_10, "check pg version");
        TEST_RESULT_UINT(result.pgSystemId, HRN_PG_SYSTEMID_10, "check pg system id");

        repoData = lstGet(result.repoList, 0);
        TEST_RESULT_UINT(repoData->repoIdx, 0, "check repo idx");
        TEST_RESULT_STR_Z(repoData->archiveId, "10-1", "check repo2 archive id");
        TEST_RESULT_UINT(cipherSpecType(repoData->cipherSpecArchive), cipherTypeNone, "check repo2 cipher pass");
        TEST_RESULT_PTR(cipherSpecPass(repoData->cipherSpecArchive), NULL, "check repo2 cipher pass (not set in this test)");

        repoData = lstGet(result.repoList, 1);
        TEST_RESULT_UINT(repoData->repoIdx, 1, "check repo idx");
        TEST_RESULT_STR_Z(repoData->archiveId, "10-2", "check repo4 archive id");
        TEST_RESULT_UINT(cipherSpecType(repoData->cipherSpecArchive), cipherTypeNone, "check repo4 cipher type");
        TEST_RESULT_PTR(cipherSpecPass(repoData->cipherSpecArchive), NULL, "check repo4 cipher pass (not set in this test)");
    }

    // *****************************************************************************************************************************
    if (testBegin("Synchronous cmdArchivePush() and archivePushFile()"))
    {
        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("command must be run on the pg host");

        StringList *argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptPgHost, "host");
        hrnCfgArgRawZ(argList, cfgOptPgPath, "/pg");
        hrnCfgArgRawZ(argList, cfgOptStanza, "test2");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .role = cfgCmdRoleMain);

        TEST_ERROR(cmdArchivePush(), HostInvalidError, "archive-push command must be run on the PostgreSQL host");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("WAL segment not specified");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        TEST_ERROR(cmdArchivePush(), ParamRequiredError, "WAL segment to push required");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("pg-path not specified");

        StringList *argListTemp = strLstDup(argList);
        strLstAddZ(argListTemp, "pg_wal/000000010000000100000001");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        TEST_ERROR(
            cmdArchivePush(), OptionRequiredError,
            "option 'pg1-path' must be specified when relative wal paths are used"
            "\nHINT: is %f passed to archive-push instead of %p?"
            "\nHINT: PostgreSQL may pass relative paths even with %p depending on the environment.");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("attempt to push WAL with incorrect headers");

        // Create pg_control and archive.info
        hrnCfgArgRawZ(argList, cfgOptPgPath, TEST_PATH "/pg");
        hrnCfgArgRawZ(argList, cfgOptRepoPath, TEST_PATH "/repo");

        argListTemp = strLstDup(argList);
        strLstAddZ(argListTemp, "pg_wal/000000010000000100000001");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        HRN_PG_CONTROL_PUT(storagePgWrite(), PG_VERSION_11);

        HRN_INFO_PUT(
            storageRepoIdxWrite(0), INFO_ARCHIVE_PATH_FILE,
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":" HRN_PG_SYSTEMID_11_Z ",\"db-version\":\"11\"}\n");

        // Generate WAL with incorrect headers and try to push them
        Buffer *walBuffer1 = bufNew((size_t)16 * 1024 * 1024);
        bufUsedSet(walBuffer1, bufSize(walBuffer1));
        memset(bufPtr(walBuffer1), 0, bufSize(walBuffer1));
        HRN_PG_WAL_TO_BUFFER(walBuffer1, PG_VERSION_10);

        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000001", walBuffer1);

        THROW_ON_SYS_ERROR(chdir(strZ(cfgOptionStr(cfgOptPgPath))) != 0, PathMissingError, "unable to chdir()");

        TEST_ERROR(
            cmdArchivePush(), ArchiveMismatchError,
            "WAL file '" TEST_PATH "/pg/pg_wal/000000010000000100000001' version 10, system-id " HRN_PG_SYSTEMID_10_Z " do not"
            " match stanza version 11, system-id " HRN_PG_SYSTEMID_11_Z "");

        memset(bufPtr(walBuffer1), 0, bufSize(walBuffer1));
        HRN_PG_WAL_TO_BUFFER(walBuffer1, PG_VERSION_11, .systemId = 1);
        const char *walBuffer1Sha1 = strZ(strNewEncode(encodingHex, cryptoHashOne(hashTypeSha1, walBuffer1)));

        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000001", walBuffer1);

        TEST_ERROR(
            cmdArchivePush(), ArchiveMismatchError,
            "WAL file '" TEST_PATH "/pg/pg_wal/000000010000000100000001' version 11, system-id " HRN_PG_SYSTEMID_11_1_Z " do not"
            " match stanza version 11, system-id " HRN_PG_SYSTEMID_11_Z);

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("push by ignoring the invalid header");

        argListTemp = strLstDup(argList);
        hrnCfgArgRawBool(argListTemp, cfgOptArchiveHeaderCheck, false);
        strLstAddZ(argListTemp, "pg_wal/000000010000000100000001");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        TEST_RESULT_VOID(cmdArchivePush(), "push the WAL segment");
        TEST_RESULT_LOG("P00   INFO: pushed WAL file '000000010000000100000001' to the archive");

        TEST_STORAGE_EXISTS(
            storageRepoIdxWrite(0), zNewFmt(STORAGE_REPO_ARCHIVE "/11-1/000000010000000100000001-%s.gz", walBuffer1Sha1),
            .remove = true, .comment = "check repo for WAL file, then remove");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("generate valid WAL and push them, with parameter --no-archive-mode-check to suppress duplicate WAL warning");

        argListTemp = strLstDup(argList);
        hrnCfgArgRawNegate(argListTemp, cfgOptArchiveModeCheck);
        strLstAddZ(argListTemp, "pg_wal/000000010000000100000001");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        memset(bufPtr(walBuffer1), 0, bufSize(walBuffer1));
        HRN_PG_WAL_TO_BUFFER(walBuffer1, PG_VERSION_11);

        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000001", walBuffer1);

        TEST_RESULT_VOID(cmdArchivePush(), "push the WAL segment");
        TEST_RESULT_LOG("P00   INFO: pushed WAL file '000000010000000100000001' to the archive");

        // Check sha1 checksum against fixed values once to make sure they are not getting munged. After this we'll calculate them
        // directly from the buffers to reduce the cost of maintaining checksums.
        TEST_STORAGE_LIST(
            storageRepoIdx(0), STORAGE_REPO_ARCHIVE "/11-1/0000000100000001",
            zNewFmt(
                "000000010000000100000001-%s.gz\n",
                TEST_64BIT() ?
                    (TEST_BIG_ENDIAN() ? "4dc9df63290935f68f43b7d02005716a98800ce0" : "858a9ef24b79468eb2a61543b58140addfede0fc") :
                    "044ec0576dc4e59d460aa3a8ac796ba4874ddff3"),
            .comment = "check repo for WAL file");

        // No warning emitted re WAL file already existing with the same checksum due to --no-archive-mode-check
        TEST_RESULT_VOID(cmdArchivePush(), "push the WAL segment again");
        TEST_RESULT_LOG(
            "P00   INFO: pushed WAL file '000000010000000100000001' to the archive");

        // Now create a new WAL buffer with a different checksum to test checksum errors
        Buffer *walBuffer2 = bufNew((size_t)16 * 1024 * 1024);
        bufUsedSet(walBuffer2, bufSize(walBuffer2));
        memset(bufPtr(walBuffer2), 0xFF, bufSize(walBuffer2));
        HRN_PG_WAL_TO_BUFFER(walBuffer2, PG_VERSION_11);
        const char *walBuffer2Sha1 = strZ(strNewEncode(encodingHex, cryptoHashOne(hashTypeSha1, walBuffer2)));

        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000001", walBuffer2);

        TEST_ERROR(
            cmdArchivePush(), ArchiveDuplicateError,
            "WAL file '000000010000000100000001' already exists in the repo1 archive with a different checksum");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("WAL with absolute path and no pg1-path");

        argListTemp = strLstNew();
        hrnCfgArgRawZ(argListTemp, cfgOptStanza, "test");
        hrnCfgArgRawZ(argListTemp, cfgOptRepoPath, TEST_PATH "/repo");
        strLstAddZ(argListTemp, TEST_PATH "/pg/pg_wal/000000010000000100000002");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        HRN_STORAGE_PUT(storageTest, "pg/pg_wal/000000010000000100000002", walBuffer2, .comment = "write WAL");

        // Create tmp file to make it look like a prior push failed partway through to ensure that retries work
        HRN_STORAGE_PUT_Z(
            storageTest,
            zNewFmt("repo/archive/test/11-1/0000000100000001/000000010000000100000002-%s.gz.pgbackrest.tmp", walBuffer2Sha1),
            "PARTIAL", .comment = "write WAL tmp file");

        TEST_RESULT_VOID(cmdArchivePush(), "push the WAL segment");
        TEST_RESULT_LOG("P00   INFO: pushed WAL file '000000010000000100000002' to the archive");

        TEST_STORAGE_EXISTS(
            storageRepoIdxWrite(0),
            zNewFmt(STORAGE_REPO_ARCHIVE "/11-1/0000000100000001/000000010000000100000002-%s.gz", walBuffer2Sha1),
            .comment = "check repo for WAL file");
        TEST_RESULT_BOOL(
            storageExistsP(
                storageTest,
                strNewFmt("repo/archive/test/11-1/0000000100000001/000000010000000100000002-%s.gz.pgbackrest.tmp", walBuffer2Sha1)),
            false, "check WAL tmp file is gone");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("push a history file");

        argListTemp = strLstDup(argList);
        strLstAddZ(argListTemp, "pg_wal/00000001.history");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        HRN_STORAGE_PUT_Z(storagePgWrite(), "pg_wal/00000001.history", "FAKEHISTORY");

        TEST_RESULT_VOID(cmdArchivePush(), "push a history file");
        TEST_RESULT_LOG("P00   INFO: pushed WAL file '00000001.history' to the archive");

        TEST_STORAGE_EXISTS(
            storageRepoIdx(0), STORAGE_REPO_ARCHIVE "/11-1/00000001.history", .comment = "check repo for history file");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("check drop functionality");

        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000001.ready");
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000002.ready");

        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushQueueMax, "16m");
        strLstAddZ(argListTemp, "pg_wal/000000010000000100000002");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        TEST_RESULT_VOID(cmdArchivePush(), "drop WAL file");
        TEST_RESULT_LOG("P00   WARN: dropped WAL file '000000010000000100000002' because archive queue exceeded 16MB");

        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushQueueMax, "1GB");
        strLstAddZ(argListTemp, "pg_wal/000000010000000100000002");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        TEST_RESULT_VOID(cmdArchivePush(), "push WAL file again");
        TEST_RESULT_LOG(
            "P00   WARN: WAL file '000000010000000100000002' already exists in the repo1 archive with the same checksum\n"
            "            HINT: this is valid in some recovery scenarios but may also indicate a problem.\n"
            "P00   INFO: pushed WAL file '000000010000000100000002' to the archive");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("push WAL with modified control/catalog/magic using the --pg-version option");

        argListTemp = strLstDup(argList);
        strLstAddZ(argListTemp, "pg_wal/000000010000000100000003");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        memset(bufPtr(walBuffer1), 0, bufSize(walBuffer1));
        HRN_PG_WAL_OVERRIDE_TO_BUFFER(walBuffer1, PG_VERSION_11, 999);
        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000003", walBuffer1);

        TEST_ERROR(
            cmdArchivePush(), VersionNotSupportedError,
            "unexpected WAL magic 999\n"
            "HINT: is this version of PostgreSQL supported?\n"
            "HINT: is pgBackRest up to date on all hosts?");

        HRN_PG_CONTROL_OVERRIDE_VERSION_PUT(storagePgWrite(), PG_VERSION_11, 1501, .catalogVersion = 202211111);

        TEST_ERROR(
            cmdArchivePush(), VersionNotSupportedError,
            "unexpected control version = 1501 and catalog version = 202211111\n"
            "HINT: is this version of PostgreSQL supported?\n"
            "HINT: is pgBackRest up to date on all hosts?");

        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptPgVersionForce, "11");
        strLstAddZ(argListTemp, "pg_wal/000000010000000100000003");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        TEST_RESULT_VOID(cmdArchivePush(), "push the WAL segment with a modified control/catalog version");
        TEST_RESULT_LOG(
            "P00   INFO: pushed WAL file '000000010000000100000003' to the archive");

        // Reset control file
        HRN_PG_CONTROL_PUT(storagePgWrite(), PG_VERSION_11);

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("multiple repos, one encrypted");

        // Remove old repo
        HRN_STORAGE_PATH_REMOVE(storageTest, "repo", .errorOnMissing = true, .recurse = true);

        // Create an artificially small WAL file to save time on encryption
        walBuffer2 = bufNew(1024);
        bufUsedSet(walBuffer2, bufSize(walBuffer2));
        memset(bufPtr(walBuffer2), 0xFF, bufSize(walBuffer2));
        HRN_PG_WAL_TO_BUFFER(walBuffer2, PG_VERSION_11);
        walBuffer2Sha1 = strZ(strNewEncode(encodingHex, cryptoHashOne(hashTypeSha1, walBuffer2)));
        HRN_STORAGE_PUT(storageTest, "pg/pg_wal/000000010000000100000002", walBuffer2, .comment = "write WAL");

        argListTemp = strLstNew();
        hrnCfgArgRawZ(argListTemp, cfgOptStanza, "test");
        hrnCfgArgKeyRawZ(argListTemp, cfgOptPgPath, 1, TEST_PATH "/pg");
        hrnCfgArgKeyRawZ(argListTemp, cfgOptRepoPath, 2, TEST_PATH "/repo2");
        hrnCfgArgKeyRawStrId(argListTemp, cfgOptRepoCipherType, 2, cipherTypeAes256Cbc);
        hrnCfgEnvKeyRawZ(cfgOptRepoCipherPass, 2, "badpassphrase");
        hrnCfgArgKeyRawZ(argListTemp, cfgOptRepoPath, 3, TEST_PATH "/repo3");
        hrnCfgArgRawNegate(argListTemp, cfgOptCompress);
        strLstAddZ(argListTemp, "pg_wal/000000010000000100000002");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);
        hrnCfgEnvKeyRemoveRaw(cfgOptRepoCipherPass, 2);

        // repo2 is encrypted
        HRN_INFO_PUT(
            storageRepoIdxWrite(0), INFO_ARCHIVE_PATH_FILE,
            "[cipher]\n"
            "cipher-pass=\"badsubpassphrase\"\n"
            "\n"
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":" HRN_PG_SYSTEMID_11_Z ",\"db-version\":\"11\"}",
            .cipherSpec = TEST_CIPHER_SPEC_PASS("badpassphrase"));

        // repo3 is not encrypted
        HRN_INFO_PUT(
            storageRepoIdxWrite(1), INFO_ARCHIVE_PATH_FILE,
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":" HRN_PG_SYSTEMID_11_Z ",\"db-version\":\"11\"}");

        // Push encrypted WAL segment
        TEST_RESULT_VOID(cmdArchivePush(), "push the WAL segment");
        TEST_RESULT_LOG("P00   INFO: pushed WAL file '000000010000000100000002' to the archive");

        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo2/archive/test/11-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1),
            .remove = true, .comment = "check repo2 for WAL file then remove");

        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo3/archive/test/11-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1),
            .remove = true, .comment = "check repo3 for WAL file then remove");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("encrypted format 6 WAL segment begins with the format header");

        HRN_INFO_PUT(
            storageRepoIdxWrite(0), INFO_ARCHIVE_PATH_FILE,
            "[cipher]\n"
            "cipher-pass={\"1\":{\"digest\":\"sha256\",\"key\":\"YmFkc3VicGFzc3BocmFzZQ==\"}}\n"
            "cipher-pass-current=\"1\"\n"
            "\n"
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":" HRN_PG_SYSTEMID_11_Z ",\"db-version\":\"11\"}",
            .format = REPOSITORY_FORMAT_6, .header = true, .cipherSpec = TEST_CIPHER_SPEC_PASS("badpassphrase"));

        TEST_RESULT_VOID(cmdArchivePush(), "push the WAL segment");
        TEST_RESULT_LOG("P00   INFO: pushed WAL file '000000010000000100000002' to the archive");

        const Buffer *const walFormat6 = storageGetP(
            storageNewReadP(
                storageTest,
                strNewFmt("repo2/archive/test/11-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1)));

        TEST_RESULT_STR_Z(strNewZN((const char *)bufPtrConst(walFormat6), 8), "PGBR006K", "header contains the format");
        TEST_RESULT_UINT(bufPtrConst(walFormat6)[8], 1, "key id is one byte");
        TEST_RESULT_STR_Z(strNewZN((const char *)bufPtrConst(walFormat6) + 9, 1), "1", "header contains the key id");

        HRN_STORAGE_REMOVE(
            storageTest, zNewFmt("repo2/archive/test/11-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1));
        HRN_STORAGE_REMOVE(
            storageTest, zNewFmt("repo3/archive/test/11-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1));

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("write error on one repo but other repo succeeds");

        HRN_STORAGE_MODE(storageTest, "repo2/archive/test/11-1/0000000100000001", .mode = 0500);

        TEST_ERROR_FMT(
            cmdArchivePush(), CommandError,
            "archive-push command encountered error(s):\n"
            "repo2: [FileOpenError] unable to open file '" TEST_PATH "/repo2/archive/test/11-1/0000000100000001"
            "/000000010000000100000002-%s' for write: [13] Permission denied",
            walBuffer2Sha1);

        TEST_STORAGE_LIST_EMPTY(storageTest, "repo2/archive/test/11-1/0000000100000001", .comment = "check repo2 for no WAL file");
        TEST_STORAGE_LIST(
            storageTest, "repo3/archive/test/11-1/0000000100000001", zNewFmt("000000010000000100000002-%s\n", walBuffer2Sha1),
            .comment = "check repo3 for WAL file");

        HRN_STORAGE_MODE(storageTest, "repo2/archive/test/11-1/0000000100000001");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("push WAL to one repo");

        TEST_RESULT_VOID(cmdArchivePush(), "push the WAL segment");
        TEST_RESULT_LOG(
            "P00   WARN: WAL file '000000010000000100000002' already exists in the repo3 archive with the same checksum\n"
            "            HINT: this is valid in some recovery scenarios but may also indicate a problem.\n"
            "P00   INFO: pushed WAL file '000000010000000100000002' to the archive");

        TEST_STORAGE_LIST(
            storageTest, "repo2/archive/test/11-1/0000000100000001", zNewFmt("000000010000000100000002-%s\n", walBuffer2Sha1),
            .comment = "check repo2 for WAL file");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("WAL already exists in both repos");

        TEST_RESULT_VOID(cmdArchivePush(), "push the WAL segment");
        TEST_RESULT_LOG(
            "P00   WARN: WAL file '000000010000000100000002' already exists in the repo2 archive with the same checksum\n"
            "            HINT: this is valid in some recovery scenarios but may also indicate a problem.\n"
            "P00   WARN: WAL file '000000010000000100000002' already exists in the repo3 archive with the same checksum\n"
            "            HINT: this is valid in some recovery scenarios but may also indicate a problem.\n"
            "P00   INFO: pushed WAL file '000000010000000100000002' to the archive");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("push succeeds on one repo when other repo fails to load archive.info");

        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo2/archive/test/11-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1),
            .remove = true);
        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo3/archive/test/11-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1),
            .remove = true);
        HRN_STORAGE_MODE(storageTest, "repo2", .mode = 0200);

        TEST_ERROR(
            cmdArchivePush(), CommandError,
            "archive-push command encountered error(s):\n"
            "repo2: [FileOpenError] unable to load info file '" TEST_PATH "/repo2/archive/test/archive.info' or"
            " '" TEST_PATH "/repo2/archive/test/archive.info.copy':\n"
            "FileOpenError: unable to open file '" TEST_PATH "/repo2/archive/test/archive.info' for read: [13] Permission denied\n"
            "FileOpenError: unable to open file '" TEST_PATH "/repo2/archive/test/archive.info.copy' for read:"
            " [13] Permission denied\n"
            "HINT: archive.info cannot be opened but is required to push/get WAL segments.\n"
            "HINT: is archive_command configured correctly in postgresql.conf?\n"
            "HINT: has a stanza-create been performed?\n"
            "HINT: use --no-archive-check to disable archive checks during backup if you have an alternate archiving scheme.");

        // Make sure WAL got pushed to repo3
        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo3/archive/test/11-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1),
            .remove = true);

        HRN_STORAGE_MODE(storageTest, "repo2");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("push succeeds on one repo when other repo fails to read path");

        HRN_STORAGE_MODE(storageTest, "repo2/archive/test/11-1", .mode = 0200);

        TEST_ERROR(
            cmdArchivePush(), CommandError,
            "archive-push command encountered error(s):\n"
            "repo2: [PathOpenError] unable to list file info for path '" TEST_PATH "/repo2/archive/test/11-1/0000000100000001':"
            " [13] Permission denied");

        // Make sure WAL got pushed to repo3
        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo3/archive/test/11-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1),
            .remove = true);

        HRN_STORAGE_MODE(storageTest, "repo2/archive/test/11-1");
    }

    // *****************************************************************************************************************************
    if (testBegin("Asynchronous cmdArchivePush() and cmdArchivePushAsync()"))
    {
        harnessLogLevelSet(logLevelDetail);

        // Install local command handler shim
        static const ProtocolServerHandler testLocalHandlerList[] = {PROTOCOL_SERVER_HANDLER_ARCHIVE_PUSH_LIST};
        hrnProtocolLocalShimInstall(LSTDEF(testLocalHandlerList));

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("command must be run on the pg host");

        StringList *argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptPgHost, "host");
        hrnCfgArgRawZ(argList, cfgOptPgPath, "/pg");
        strLstAddZ(argList, "--" CFGOPT_SPOOL_PATH "=/spool");
        strLstAddZ(argList, "--" CFGOPT_STANZA "=test2");
        strLstAddZ(argList, "--" CFGOPT_ARCHIVE_ASYNC);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .role = cfgCmdRoleAsync);

        TEST_ERROR(cmdArchivePush(), HostInvalidError, "archive-push command must be run on the PostgreSQL host");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("pg1-path must be set when async");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptSpoolPath, "/spool");
        hrnCfgArgRawZ(argList, cfgOptStanza, "test2");
        hrnCfgArgRawBool(argList, cfgOptArchiveAsync, true);
        strLstAddZ(argList, "/000000010000000100000001");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .role = cfgCmdRoleAsync);

        TEST_ERROR(cmdArchivePush(), OptionRequiredError, "'archive-push' command in async mode requires option 'pg1-path'");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error when unable to create spool path in the foreground");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptSpoolPath, TEST_PATH "/spool");
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawBool(argList, cfgOptArchiveAsync, true);
        hrnCfgArgRawZ(argList, cfgOptPgPath, TEST_PATH "/pg");
        hrnCfgArgRawZ(argList, cfgOptRepoPath, TEST_PATH "/repo");
        strLstAddZ(argList, TEST_PATH "/pg/pg_wal/000000010000000100000001");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        // Make the spool path read-only so the foreground fails to create the spool out path and reports the error directly instead
        // of leaving it in the async log and timing out
        HRN_STORAGE_PATH_CREATE(storageTest, "spool", .mode = 0500);

        TEST_ERROR(
            cmdArchivePush(), PathCreateError, "unable to create path '" TEST_PATH "/spool/archive': [13] Permission denied");

        // The foreground holds the lock when it errors (as it does in production, where the process then exits), so release it and
        // restore the spool path mode for the following tests
        cmdLockReleaseP();
        HRN_STORAGE_MODE(storageTest, "spool");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("check timeout on async error");

        // Call with a bogus exe name so the async process will error out and we can make sure timeouts work
        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptSpoolPath, TEST_PATH "/spool");
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawBool(argList, cfgOptArchiveAsync, true);
        hrnCfgArgRawZ(argList, cfgOptPgPath, TEST_PATH "/pg");
        hrnCfgArgRawZ(argList, cfgOptRepoPath, TEST_PATH "/repo");
        hrnCfgArgRawZ(argList, cfgOptArchiveTimeout, "1");
        strLstAddZ(argList, "pg_wal/bogus");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .exeBogus = true);

        HRN_STORAGE_PATH_CREATE(storageTest, strZ(cfgOptionStr(cfgOptPgPath)));
        THROW_ON_SYS_ERROR(chdir(strZ(cfgOptionStr(cfgOptPgPath))) != 0, PathMissingError, "unable to chdir()");

        TEST_ERROR(
            cmdArchivePush(), ArchiveTimeoutError,
            "unable to push WAL file 'bogus' to the archive asynchronously after 1 second(s)\n"
            "HINT: check '" HRN_PATH "/test-archive-push-async.log' for errors.");

        // Create pg_control and archive.info for next set of tests
        // -------------------------------------------------------------------------------------------------------------------------
        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawBool(argList, cfgOptArchiveAsync, true);
        hrnCfgArgRawBool(argList, cfgOptCompress, false);
        hrnCfgArgRawZ(argList, cfgOptSpoolPath, TEST_PATH "/spool");
        hrnCfgArgRawZ(argList, cfgOptPgPath, TEST_PATH "/pg");
        hrnCfgArgRawZ(argList, cfgOptRepoPath, TEST_PATH "/repo");
        hrnCfgArgRawBool(argList, cfgOptLogSubprocess, true);

        HRN_PG_CONTROL_PUT(storagePgWrite(), PG_VERSION_18);

        HRN_INFO_PUT(
            storageTest, "repo/archive/test/archive.info",
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":" HRN_PG_SYSTEMID_18_Z ",\"db-version\":\"18\"}\n");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("async, ignore error file on first pass");

        // Write out an error file that will be ignored on the first pass, then the async process will write a new one
        StringList *argListTemp = strLstDup(argList);
        strLstAddZ(argListTemp, TEST_PATH "/pg/pg_wal/000000010000000100000001");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        HRN_STORAGE_PATH_CREATE(storagePgWrite(), "pg_wal/archive_status");

        HRN_STORAGE_PUT_Z(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT "/000000010000000100000001.error", "25\nbogus error");

        TEST_ERROR(cmdArchivePush(), AssertError, "no WAL files to process");

        TEST_STORAGE_EXISTS(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT "/global.error", .remove = true);

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("with lock, prevent async from running");

        // Acquire a lock so the async process will not be able to run -- this will result in a timeout
        argListTemp = strLstDup(argList);
        strLstAddZ(argListTemp, TEST_PATH "/pg/pg_wal/000000010000000100000001");
        hrnCfgArgRawZ(argListTemp, cfgOptArchiveTimeout, "1");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        THROW_ON_SYS_ERROR(chdir(strZ(cfgOptionStr(cfgOptPgPath))) != 0, PathMissingError, "unable to chdir()");

        HRN_FORK_BEGIN()
        {
            HRN_FORK_CHILD_BEGIN()
            {
                lockInit(cfgOptionStr(cfgOptLockPath), STRDEF("555-fefefefe"));
                cmdLockAcquireP(.returnOnNoLock = true);

                // Notify parent that lock has been acquired
                HRN_FORK_CHILD_NOTIFY_PUT();

                // Wait for parent to allow release lock
                HRN_FORK_CHILD_NOTIFY_GET();

                cmdLockReleaseP();
            }
            HRN_FORK_CHILD_END();

            HRN_FORK_PARENT_BEGIN()
            {
                // Wait for child to acquire lock
                HRN_FORK_PARENT_NOTIFY_GET(0);

                TEST_ERROR(
                    cmdArchivePush(), ArchiveTimeoutError,
                    "unable to push WAL file '000000010000000100000001' to the archive asynchronously after 1 second(s)\n"
                    "HINT: check '" HRN_PATH "/test-archive-push-async.log' for errors.");

                // Notify child to release lock
                HRN_FORK_PARENT_NOTIFY_PUT(0);
            }
            HRN_FORK_PARENT_END();
        }
        HRN_FORK_END();

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("async WAL push");

        // Actually push a WAL file
        argListTemp = strLstDup(argList);
        strLstAddZ(argListTemp, TEST_PATH "/pg/pg_wal/000000010000000100000001");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp);

        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000001.ready");

        Buffer *walBuffer1 = bufNew((size_t)16 * 1024 * 1024);
        bufUsedSet(walBuffer1, bufSize(walBuffer1));
        memset(bufPtr(walBuffer1), 0xFF, bufSize(walBuffer1));
        HRN_PG_WAL_TO_BUFFER(walBuffer1, PG_VERSION_18);
        const char *walBuffer1Sha1 = strZ(strNewEncode(encodingHex, cryptoHashOne(hashTypeSha1, walBuffer1)));

        HRN_STORAGE_PUT(storagePgWrite(),"pg_wal/000000010000000100000001", walBuffer1);

        TEST_RESULT_VOID(cmdArchivePush(), "push the WAL segment");
        TEST_RESULT_LOG("P00   INFO: pushed WAL file '000000010000000100000001' to the archive asynchronously");

        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo/archive/test/18-1/0000000100000001/000000010000000100000001-%s", walBuffer1Sha1),
            .comment = "check repo for WAL file");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("direct tests of the async function");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptSpoolPath, TEST_PATH "/spool");
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawBool(argList, cfgOptArchiveAsync, true);
        hrnCfgArgRawZ(argList, cfgOptPgPath, TEST_PATH "/pg");
        hrnCfgArgRawZ(argList, cfgOptRepoPath, TEST_PATH "/repo");
        hrnCfgArgRawBool(argList, cfgOptLogSubprocess, true);
        hrnCfgArgRawZ(argList, cfgOptCompressType, "none");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .role = cfgCmdRoleAsync);

        TEST_ERROR(cmdArchivePushAsync(), ParamRequiredError, "WAL path to push required");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("async, check that global.error is created");

        // Remove data from prior tests
        HRN_STORAGE_PATH_REMOVE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT, .recurse = true);
        HRN_STORAGE_PATH_CREATE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT);

        HRN_STORAGE_PATH_REMOVE(storagePgWrite(), "pg_wal/archive_status", .recurse = true);
        HRN_STORAGE_PATH_CREATE(storagePgWrite(), "pg_wal/archive_status");

        strLstAddZ(argList, TEST_PATH "/pg/pg_wal");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .role = cfgCmdRoleAsync);

        TEST_ERROR(cmdArchivePushAsync(), AssertError, "no WAL files to process");

        TEST_STORAGE_GET(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT "/global.error", "25\nno WAL files to process",
            .comment = "check global.error");

        TEST_STORAGE_LIST(storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT, "global.error\n", .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("add repo, push already pushed WAL and new WAL");

        // Add repo3
        hrnCfgArgKeyRawZ(argList, cfgOptRepoPath, 3, TEST_PATH "/repo3");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .role = cfgCmdRoleAsync, .jobRetry = 1);

        HRN_INFO_PUT(
            storageTest, "repo3/archive/test/archive.info",
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":" HRN_PG_SYSTEMID_18_Z ",\"db-version\":\"18\"}\n");

        // Recreate ready file for WAL 1
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000001.ready");

        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo/archive/test/18-1/0000000100000001/000000010000000100000001-%s", walBuffer1Sha1),
            .comment = "check repo1 for WAL 1 file");

        // Create a ready file for WAL 2 but don't create the segment yet -- this will test the file error
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000002.ready");

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push WAL segments");
        TEST_RESULT_LOG_FMT(
            "P00   INFO: push 2 WAL file(s) to archive: 000000010000000100000001...000000010000000100000002\n"
            "P01   WARN: WAL file '000000010000000100000001' already exists in the repo1 archive with the same checksum\n"
            "            HINT: this is valid in some recovery scenarios but may also indicate a problem.\n"
            "P01 DETAIL: pushed WAL file '000000010000000100000001' to the archive\n"
            "P01   WARN: could not push WAL file '000000010000000100000002' to the archive (will be retried): "
            "[55] raised from local-1 shim protocol: " STORAGE_ERROR_READ_MISSING "\n"
            "            [RETRY DETAIL OMITTED]\n"
            "P00   WARN: stopped archive-push after an error, remaining WAL will be processed on the next run",
            TEST_PATH "/pg/pg_wal/000000010000000100000002");

        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo/archive/test/18-1/0000000100000001/000000010000000100000001-%s", walBuffer1Sha1),
            .comment = "check repo1 for WAL 1 file");

        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo3/archive/test/18-1/0000000100000001/000000010000000100000001-%s", walBuffer1Sha1),
            .comment = "check repo3 for WAL 1 file");

        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT,
            "000000010000000100000001.ok\n"
            "000000010000000100000002.error\n",
            .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("create and push previously missing WAL");

        // Create WAL 2 segment
        Buffer *walBuffer2 = bufNew((size_t)16 * 1024 * 1024);
        bufUsedSet(walBuffer2, bufSize(walBuffer2));
        memset(bufPtr(walBuffer2), 0x0C, bufSize(walBuffer2));
        HRN_PG_WAL_TO_BUFFER(walBuffer2, PG_VERSION_18);
        const char *walBuffer2Sha1 = strZ(strNewEncode(encodingHex, cryptoHashOne(hashTypeSha1, walBuffer2)));

        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000002", walBuffer2);

        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushQueueMax, "1gb");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp, .role = cfgCmdRoleAsync);

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push WAL segments");
        TEST_RESULT_LOG(
            "P00   INFO: push 1 WAL file(s) to archive: 000000010000000100000002\n"
            "P01 DETAIL: pushed WAL file '000000010000000100000002' to the archive");

        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo/archive/test/18-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1),
            .comment = "check repo1 for WAL 2 file");
        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo3/archive/test/18-1/0000000100000001/000000010000000100000002-%s", walBuffer2Sha1),
            .comment = "check repo3 for WAL 2 file");

        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT,
            "000000010000000100000001.ok\n"
            "000000010000000100000002.ok\n",
            .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("push wal 2 again to get warnings from both repos");

        // Remove the OK file so the WAL gets pushed again
        HRN_STORAGE_REMOVE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT "/000000010000000100000002.ok");

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push WAL segments");
        TEST_RESULT_LOG(
            "P00   INFO: push 1 WAL file(s) to archive: 000000010000000100000002\n"
            "P01   WARN: WAL file '000000010000000100000002' already exists in the repo1 archive with the same checksum\n"
            "            HINT: this is valid in some recovery scenarios but may also indicate a problem.\n"
            "P01   WARN: WAL file '000000010000000100000002' already exists in the repo3 archive with the same checksum\n"
            "            HINT: this is valid in some recovery scenarios but may also indicate a problem.\n"
            "P01 DETAIL: pushed WAL file '000000010000000100000002' to the archive");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("create and push WAL 3 to both repos");

        // Create WAL 3 segment
        Buffer *walBuffer3 = bufNew((size_t)16 * 1024 * 1024);
        bufUsedSet(walBuffer3, bufSize(walBuffer3));
        memset(bufPtr(walBuffer3), 0x44, bufSize(walBuffer3));
        HRN_PG_WAL_TO_BUFFER(walBuffer3, PG_VERSION_18);
        const char *walBuffer3Sha1 = strZ(strNewEncode(encodingHex, cryptoHashOne(hashTypeSha1, walBuffer3)));

        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000003", walBuffer3);

        // Create ready file
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000003.ready");

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push WAL segment");
        TEST_RESULT_LOG(
            "P00   INFO: push 1 WAL file(s) to archive: 000000010000000100000003\n"
            "P01 DETAIL: pushed WAL file '000000010000000100000003' to the archive");

        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo/archive/test/18-1/0000000100000001/000000010000000100000003-%s", walBuffer3Sha1),
            .comment = "check repo1 for WAL 3 file");
        TEST_STORAGE_EXISTS(
            storageTest, zNewFmt("repo3/archive/test/18-1/0000000100000001/000000010000000100000003-%s", walBuffer3Sha1),
            .comment = "check repo3 for WAL 3 file");

        // Remove the ready file to prevent WAL 3 from being considered for the next test
        HRN_STORAGE_REMOVE(storagePgWrite(), "pg_wal/archive_status/000000010000000100000003.ready", .errorOnMissing = true);

        // Check that drop functionality works
        // -------------------------------------------------------------------------------------------------------------------------
        // Remove status files
        HRN_STORAGE_PATH_REMOVE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT, .recurse = true);
        HRN_STORAGE_PATH_CREATE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT);

        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushQueueMax, "16m");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp, .role = cfgCmdRoleAsync);

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push WAL segments");
        TEST_RESULT_LOG(
            "P00   INFO: push 2 WAL file(s) to archive: 000000010000000100000001...000000010000000100000002\n"
            "P00   WARN: dropped WAL file '000000010000000100000001' because archive queue exceeded 16MB\n"
            "P00   WARN: dropped WAL file '000000010000000100000002' because archive queue exceeded 16MB");

        TEST_STORAGE_GET(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT "/000000010000000100000001.ok",
            "0\ndropped WAL file '000000010000000100000001' because archive queue exceeded 16MB", .comment = "check WAL 1 warning");

        TEST_STORAGE_GET(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT "/000000010000000100000002.ok",
            "0\ndropped WAL file '000000010000000100000002' because archive queue exceeded 16MB", .comment = "check WAL 2 warning");

        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT,
            "000000010000000100000001.ok\n"
            "000000010000000100000002.ok\n",
            .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("limit WAL pushed per run to archive-push-batch-size");

        // Remove status and ready files to get a clean state
        HRN_STORAGE_PATH_REMOVE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT, .recurse = true);
        HRN_STORAGE_PATH_CREATE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT);
        HRN_STORAGE_PATH_REMOVE(storagePgWrite(), "pg_wal/archive_status", .recurse = true);
        HRN_STORAGE_PATH_CREATE(storagePgWrite(), "pg_wal/archive_status");

        // Create two valid WAL segments and ready files for four segments. With the batch size set to two segments (32MiB) only the
        // first two are pushed and the last two are left for the next run.
        Buffer *walBufferBatch = bufNew((size_t)16 * 1024 * 1024);
        bufUsedSet(walBufferBatch, bufSize(walBufferBatch));
        memset(bufPtr(walBufferBatch), 0x88, bufSize(walBufferBatch));
        HRN_PG_WAL_TO_BUFFER(walBufferBatch, PG_VERSION_18);
        const char *walBufferBatchSha1 = strZ(strNewEncode(encodingHex, cryptoHashOne(hashTypeSha1, walBufferBatch)));

        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000010", walBufferBatch);
        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000011", walBufferBatch);

        for (unsigned int walIdx = 16; walIdx <= 19; walIdx++)
            HRN_STORAGE_PUT_EMPTY(storagePgWrite(), zNewFmt("pg_wal/archive_status/0000000100000001%08X.ready", walIdx));

        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushBatchSize, "32MiB");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp, .role = cfgCmdRoleAsync);

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push WAL batch");
        TEST_RESULT_LOG(
            "P00   INFO: push 2 WAL file(s) to archive: 000000010000000100000010...000000010000000100000011\n"
            "P01 DETAIL: pushed WAL file '000000010000000100000010' to the archive\n"
            "P01 DETAIL: pushed WAL file '000000010000000100000011' to the archive");

        // Only the batch was processed; the remaining ready files are left for the next run
        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT,
            "000000010000000100000010.ok\n"
            "000000010000000100000011.ok\n",
            .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("always push at least one WAL file when batch size is below the segment size");

        // Remove status and ready files to get a clean state
        HRN_STORAGE_PATH_REMOVE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT, .recurse = true);
        HRN_STORAGE_PATH_CREATE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT);
        HRN_STORAGE_PATH_REMOVE(storagePgWrite(), "pg_wal/archive_status", .recurse = true);
        HRN_STORAGE_PATH_CREATE(storagePgWrite(), "pg_wal/archive_status");

        // Create one valid WAL segment and ready files for two segments. A batch size smaller than a single segment still pushes
        // one segment so that progress is always made.
        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000014", walBufferBatch);

        for (unsigned int walIdx = 20; walIdx <= 21; walIdx++)
            HRN_STORAGE_PUT_EMPTY(storagePgWrite(), zNewFmt("pg_wal/archive_status/0000000100000001%08X.ready", walIdx));

        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushBatchSize, "1MiB");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp, .role = cfgCmdRoleAsync);

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push single WAL");
        TEST_RESULT_LOG(
            "P00   INFO: push 1 WAL file(s) to archive: 000000010000000100000014\n"
            "P01 DETAIL: pushed WAL file '000000010000000100000014' to the archive");

        // Only one segment was processed; the other ready file is left for the next run
        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT, "000000010000000100000014.ok\n", .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error when the first ready segment has zero size");

        // Remove status and ready files to get a clean state
        HRN_STORAGE_PATH_REMOVE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT, .recurse = true);
        HRN_STORAGE_PATH_CREATE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT);
        HRN_STORAGE_PATH_REMOVE(storagePgWrite(), "pg_wal/archive_status", .recurse = true);
        HRN_STORAGE_PATH_CREATE(storagePgWrite(), "pg_wal/archive_status");

        // Create ready files for two segments with a zero-size first segment. A ready WAL segment should never be zero size, so the
        // command errors immediately instead of applying the batch size.
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/000000010000000100000016");

        for (unsigned int walIdx = 22; walIdx <= 23; walIdx++)
            HRN_STORAGE_PUT_EMPTY(storagePgWrite(), zNewFmt("pg_wal/archive_status/0000000100000001%08X.ready", walIdx));

        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushBatchSize, "1MiB");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp, .role = cfgCmdRoleAsync);

        TEST_ERROR(
            cmdArchivePushAsync(), FormatError, "size of WAL segment '000000010000000100000016' is 0");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("zero-size backup history file before the first ready segment");

        HRN_STORAGE_PATH_REMOVE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT, .recurse = true);
        HRN_STORAGE_PATH_CREATE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT);
        HRN_STORAGE_PATH_REMOVE(storagePgWrite(), "pg_wal/archive_status", .recurse = true);
        HRN_STORAGE_PATH_CREATE(storagePgWrite(), "pg_wal/archive_status");

        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/000000010000000100000018.00000028.backup");
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000018.00000028.backup.ready");
        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000019", walBufferBatch);
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000019.ready");

        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .role = cfgCmdRoleAsync);

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push backup history file and WAL segment");
        TEST_RESULT_LOG(
            "P00   INFO: push 2 WAL file(s) to archive: 000000010000000100000018.00000028.backup...000000010000000100000019\n"
            "P01 DETAIL: pushed WAL file '000000010000000100000018.00000028.backup' to the archive\n"
            "P01 DETAIL: pushed WAL file '000000010000000100000019' to the archive");

        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT,
            "000000010000000100000018.00000028.backup.ok\n"
            "000000010000000100000019.ok\n",
            .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("no ready segments");

        HRN_STORAGE_PATH_REMOVE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT, .recurse = true);
        HRN_STORAGE_PATH_CREATE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT);
        HRN_STORAGE_PATH_REMOVE(storagePgWrite(), "pg_wal/archive_status", .recurse = true);
        HRN_STORAGE_PATH_CREATE(storagePgWrite(), "pg_wal/archive_status");

        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/00000002.history");
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/00000002.history.ready");

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push history file");
        TEST_RESULT_LOG(
            "P00   INFO: push 1 WAL file(s) to archive: 00000002.history\n"
            "P01 DETAIL: pushed WAL file '00000002.history' to the archive");

        TEST_STORAGE_LIST(storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT, "00000002.history.ok\n", .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("archive-push-queue-max is checked against the full queue, not the batch");

        // Remove status and ready files to get a clean state
        HRN_STORAGE_PATH_REMOVE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT, .recurse = true);
        HRN_STORAGE_PATH_CREATE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT);
        HRN_STORAGE_PATH_REMOVE(storagePgWrite(), "pg_wal/archive_status", .recurse = true);
        HRN_STORAGE_PATH_CREATE(storagePgWrite(), "pg_wal/archive_status");

        // Create the first segment (used to size the queue) and ready files for four segments
        HRN_STORAGE_PUT(storagePgWrite(), "pg_wal/000000010000000100000010", walBufferBatch);

        for (unsigned int walIdx = 16; walIdx <= 19; walIdx++)
            HRN_STORAGE_PUT_EMPTY(storagePgWrite(), zNewFmt("pg_wal/archive_status/0000000100000001%08X.ready", walIdx));

        // The batch size (two segments = 32MiB) is under the queue-max but the full queue (four segments = 64MiB) exceeds it, so
        // the entire queue is dropped rather than truncated to the batch
        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushBatchSize, "32MiB");
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushQueueMax, "48MiB");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp, .role = cfgCmdRoleAsync);

        TEST_RESULT_VOID(cmdArchivePushAsync(), "drop entire queue");
        TEST_RESULT_LOG(
            "P00   INFO: push 4 WAL file(s) to archive: 000000010000000100000010...000000010000000100000013\n"
            "P00   WARN: dropped WAL file '000000010000000100000010' because archive queue exceeded 48MB\n"
            "P00   WARN: dropped WAL file '000000010000000100000011' because archive queue exceeded 48MB\n"
            "P00   WARN: dropped WAL file '000000010000000100000012' because archive queue exceeded 48MB\n"
            "P00   WARN: dropped WAL file '000000010000000100000013' because archive queue exceeded 48MB");

        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT,
            "000000010000000100000010.ok\n"
            "000000010000000100000011.ok\n"
            "000000010000000100000012.ok\n"
            "000000010000000100000013.ok\n",
            .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("stop async processing after an error");

        // Remove status and ready files to get a clean state
        HRN_STORAGE_PATH_REMOVE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT, .recurse = true);
        HRN_STORAGE_PATH_CREATE(storageSpoolWrite(), STORAGE_SPOOL_ARCHIVE_OUT);
        HRN_STORAGE_PATH_REMOVE(storagePgWrite(), "pg_wal/archive_status", .recurse = true);
        HRN_STORAGE_PATH_CREATE(storagePgWrite(), "pg_wal/archive_status");

        // Create WAL segments and ready files for six segments. There are more segments than will be processed to prove that
        // processing stops after an error and leaves the remaining WAL for the next run.
        for (unsigned int walIdx = 4; walIdx <= 9; walIdx++)
        {
            HRN_STORAGE_PUT(storagePgWrite(), zNewFmt("pg_wal/00000001000000010000000%u", walIdx), walBufferBatch);
            HRN_STORAGE_PUT_EMPTY(storagePgWrite(), zNewFmt("pg_wal/archive_status/00000001000000010000000%u.ready", walIdx));
        }

        // Make the repo archive paths read-only so each push errors when it writes, simulating unavailable repositories
        HRN_STORAGE_MODE(storageTest, "repo/archive/test/18-1/0000000100000001", .mode = 0500);
        HRN_STORAGE_MODE(storageTest, "repo3/archive/test/18-1/0000000100000001", .mode = 0500);

        argListTemp = strLstDup(argList);
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp, .role = cfgCmdRoleAsync);

        // The job that errors on all repos and the one already in flight (process-max is 1) both complete, then scheduling stops
        TEST_RESULT_VOID(cmdArchivePushAsync(), "push WAL segments");
        TEST_RESULT_LOG_FMT(
            "P00   INFO: push 6 WAL file(s) to archive: 000000010000000100000004...000000010000000100000009\n"
            "P01   WARN: could not push WAL file '000000010000000100000004' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: [FileOpenError] unable to open file '" TEST_PATH
            "/repo/archive/test/18-1/0000000100000001/000000010000000100000004-%s' for write: [13] Permission denied\n"
            "            repo3: [FileOpenError] unable to open file '" TEST_PATH
            "/repo3/archive/test/18-1/0000000100000001/000000010000000100000004-%s' for write: [13] Permission denied\n"
            "P01   WARN: could not push WAL file '000000010000000100000005' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: [FileOpenError] unable to open file '" TEST_PATH
            "/repo/archive/test/18-1/0000000100000001/000000010000000100000005-%s' for write: [13] Permission denied\n"
            "            repo3: [FileOpenError] unable to open file '" TEST_PATH
            "/repo3/archive/test/18-1/0000000100000001/000000010000000100000005-%s' for write: [13] Permission denied\n"
            "P00   WARN: stopped archive-push after an error, remaining WAL will be processed on the next run",
            walBufferBatchSha1, walBufferBatchSha1, walBufferBatchSha1, walBufferBatchSha1);

        // Only the segments processed before stopping have status files; the rest are left for the next run
        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT,
            "000000010000000100000004.error\n"
            "000000010000000100000005.error\n",
            .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("push past the batch to remaining repos when a repo fails the check");

        HRN_STORAGE_MODE(storageTest, "repo/archive/test/18-1/0000000100000001");
        HRN_STORAGE_MODE(storageTest, "repo3/archive/test/18-1/0000000100000001");

        // Add a backup history file. It is after WAL 4 in the ready list.
        HRN_STORAGE_PUT_Z(storagePgWrite(), "pg_wal/000000010000000100000004.00000028.backup", "BACKUP");
        HRN_STORAGE_PUT_EMPTY(
            storagePgWrite(), "pg_wal/archive_status/000000010000000100000004.00000028.backup.ready");

        // Write archive.info with the wrong system-id to repo1
        HRN_INFO_PUT(
            storageTest, "repo/archive/test/archive.info",
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":5555555555555555555,\"db-version\":\"18\"}\n");

        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushBatchSize, "16MiB");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp, .role = cfgCmdRoleAsync);

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push first batch");
        TEST_RESULT_LOG(
            "P00   INFO: push 1 WAL file(s) to archive: 000000010000000100000004\n"
            "P01   WARN: could not push WAL file '000000010000000100000004' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: [ArchiveMismatchError] PostgreSQL version 18, system-id " HRN_PG_SYSTEMID_18_Z " do not match repo1"
            " stanza version 18, system-id 5555555555555555555\n"
            "            HINT: are you archiving to the correct stanza?");

        TEST_STORAGE_LIST(
            storageTest, "repo3/archive/test/18-1/0000000100000001", zNewFmt("000000010000000100000004-%s\n", walBufferBatchSha1),
            .expression = "^00000001000000010000000[4-9]", .comment = "check repo3 WAL files");

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push second batch");
        TEST_RESULT_LOG(
            "P00   INFO: push 1 WAL file(s) to archive: 000000010000000100000004\n"
            "P00   WARN: skipped 1 WAL file(s) already in all remaining repos (will be retried): "
            "000000010000000100000004: [104] archive-push command encountered error(s):\n"
            "            repo1: [ArchiveMismatchError] PostgreSQL version 18, system-id " HRN_PG_SYSTEMID_18_Z " do not match repo1"
            " stanza version 18, system-id 5555555555555555555\n"
            "            HINT: are you archiving to the correct stanza?\n"
            "P01   WARN: could not push WAL file '000000010000000100000004.00000028.backup' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: [ArchiveMismatchError] PostgreSQL version 18, system-id " HRN_PG_SYSTEMID_18_Z " do not match repo1"
            " stanza version 18, system-id 5555555555555555555\n"
            "            HINT: are you archiving to the correct stanza?");

        TEST_STORAGE_LIST(
            storageTest, "repo3/archive/test/18-1/0000000100000001",
            zNewFmt(
                "000000010000000100000004-%s\n"
                "000000010000000100000004.00000028.backup\n",
                walBufferBatchSha1),
            .expression = "^00000001000000010000000[4-9]", .comment = "check repo3 WAL files");

        TEST_STORAGE_GET(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT "/global.error",
            "104\narchive-push command encountered error(s):\n"
            "repo1: [ArchiveMismatchError] PostgreSQL version 18, system-id " HRN_PG_SYSTEMID_18_Z " do not match repo1 stanza"
            " version 18, system-id 5555555555555555555\n"
            "HINT: are you archiving to the correct stanza?",
            .comment = "check global.error");

        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT,
            "000000010000000100000004.00000028.backup.error\n"
            "global.error\n",
            .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("push another batch to remaining repos when a repo errors at the end of a batch");

        HRN_INFO_PUT(
            storageTest, "repo/archive/test/archive.info",
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":" HRN_PG_SYSTEMID_18_Z ",\"db-version\":\"18\"}\n");

        HRN_STORAGE_MODE(storageTest, "repo/archive/test/18-1/0000000100000001", .mode = 0500);

        argListTemp = strLstDup(argList);
        hrnCfgArgRawZ(argListTemp, cfgOptArchivePushBatchSize, "32MiB");
        HRN_CFG_LOAD(cfgCmdArchivePush, argListTemp, .role = cfgCmdRoleAsync);

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push WAL segments");
        TEST_RESULT_LOG_FMT(
            "P00   INFO: push 2 WAL file(s) to archive: 000000010000000100000004...000000010000000100000004.00000028.backup\n"
            "P01   WARN: could not push WAL file '000000010000000100000004' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: [FileOpenError] unable to open file '" TEST_PATH
            "/repo/archive/test/18-1/0000000100000001/000000010000000100000004-%s' for write: [13] Permission denied\n"
            "P01   WARN: could not push WAL file '000000010000000100000004.00000028.backup' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: [FileOpenError] unable to open file '" TEST_PATH
            "/repo/archive/test/18-1/0000000100000001/000000010000000100000004.00000028.backup' for write: [13] Permission denied\n"
            "P01   WARN: could not push WAL file '000000010000000100000005' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: skipped after error pushing WAL file '000000010000000100000004'\n"
            "P01   WARN: could not push WAL file '000000010000000100000006' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: skipped after error pushing WAL file '000000010000000100000004'",
            walBufferBatchSha1);

        TEST_STORAGE_LIST(
            storageTest, "repo3/archive/test/18-1/0000000100000001",
            zNewFmt(
                "000000010000000100000004-%s\n"
                "000000010000000100000004.00000028.backup\n"
                "000000010000000100000005-%s\n"
                "000000010000000100000006-%s\n",
                walBufferBatchSha1, walBufferBatchSha1, walBufferBatchSha1),
            .expression = "^00000001000000010000000[4-9]", .comment = "check repo3 WAL files");

        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT,
            "000000010000000100000004.00000028.backup.error\n"
            "000000010000000100000004.error\n"
            "000000010000000100000005.error\n"
            "000000010000000100000006.error\n",
            .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("stop when the last remaining repo errors");

        // Create duplicates of WAL 7 in repo3
        HRN_STORAGE_PUT_EMPTY(
            storageTest,
            "repo3/archive/test/18-1/0000000100000001/000000010000000100000007-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
        HRN_STORAGE_PUT_EMPTY(
            storageTest,
            "repo3/archive/test/18-1/0000000100000001/000000010000000100000007-bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");

        // Create WAL 8 in repo3. Skipping stops at WAL 7 so this is not skipped.
        HRN_STORAGE_PUT_EMPTY(
            storageTest,
            zNewFmt("repo3/archive/test/18-1/0000000100000001/000000010000000100000008-%s", walBufferBatchSha1));

        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .role = cfgCmdRoleAsync);

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push WAL segments");
        TEST_RESULT_LOG_FMT(
            "P00   INFO: push 7 WAL file(s) to archive: 000000010000000100000004...000000010000000100000009\n"
            "P01   WARN: could not push WAL file '000000010000000100000004' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: [FileOpenError] unable to open file '" TEST_PATH
            "/repo/archive/test/18-1/0000000100000001/000000010000000100000004-%s' for write: [13] Permission denied\n"
            "P00   WARN: skipped 2 WAL file(s) already in all remaining repos (will be retried): "
            "000000010000000100000005...000000010000000100000006: [104] archive-push command encountered error(s):\n"
            "            repo1: skipped after error pushing WAL file '000000010000000100000004'\n"
            "P01   WARN: could not push WAL file '000000010000000100000004.00000028.backup' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: [FileOpenError] unable to open file '" TEST_PATH
            "/repo/archive/test/18-1/0000000100000001/000000010000000100000004.00000028.backup' for write: [13] Permission denied\n"
            "P01   WARN: could not push WAL file '000000010000000100000007' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: skipped after error pushing WAL file '000000010000000100000004'\n"
            "            repo3: [ArchiveDuplicateError] duplicates found in archive for WAL segment 000000010000000100000007:"
            " 000000010000000100000007-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa,"
            " 000000010000000100000007-bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb\n"
            "            HINT: are multiple primaries archiving to this stanza?\n"
            "P01   WARN: could not push WAL file '000000010000000100000008' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: skipped after error pushing WAL file '000000010000000100000004'\n"
            "P00   WARN: stopped archive-push after an error, remaining WAL will be processed on the next run",
            walBufferBatchSha1);

        // No global error is written for WAL files skipped after a job was scheduled
        TEST_STORAGE_LIST(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT,
            "000000010000000100000004.00000028.backup.error\n"
            "000000010000000100000004.error\n"
            "000000010000000100000007.error\n"
            "000000010000000100000008.error\n",
            .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("repo write storage error on the last WAL file");

        HRN_STORAGE_PATH_REMOVE(storagePgWrite(), "pg_wal/archive_status", .recurse = true);
        HRN_STORAGE_PUT_EMPTY(
            storagePgWrite(), "pg_wal/archive_status/000000010000000100000004.00000028.backup.ready");

        // Error when creating repo1 write storage
        hrnStorageHelperRepoWriteErrorSet(true, 0);

        TEST_RESULT_VOID(cmdArchivePushAsync(), "push backup history file");
        TEST_RESULT_LOG(
            "P00   INFO: push 1 WAL file(s) to archive: 000000010000000100000004.00000028.backup\n"
            "P01   WARN: could not push WAL file '000000010000000100000004.00000028.backup' to the archive (will be retried): "
            "[104] archive-push command encountered error(s):\n"
            "            repo1: [HostConnectError] unable to connect to repo host");

        hrnStorageHelperRepoWriteErrorSet(false, 0);

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("skip all WAL files");

        HRN_INFO_PUT(
            storageTest, "repo/archive/test/archive.info",
            "[db]\n"
            "db-id=1\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":5555555555555555555,\"db-version\":\"18\"}\n");

        TEST_RESULT_VOID(cmdArchivePushAsync(), "skip backup history file");
        TEST_RESULT_LOG(
            "P00   INFO: push 1 WAL file(s) to archive: 000000010000000100000004.00000028.backup\n"
            "P00   WARN: skipped 1 WAL file(s) already in all remaining repos (will be retried): "
            "000000010000000100000004.00000028.backup: [104] archive-push command encountered error(s):\n"
            "            repo1: [ArchiveMismatchError] PostgreSQL version 18, system-id " HRN_PG_SYSTEMID_18_Z " do not match repo1"
            " stanza version 18, system-id 5555555555555555555\n"
            "            HINT: are you archiving to the correct stanza?");

        TEST_STORAGE_LIST(storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT, "global.error\n", .comment = "check status files");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error when the newest skipped WAL segment has a different checksum");

        HRN_STORAGE_PATH_REMOVE(storagePgWrite(), "pg_wal/archive_status", .recurse = true);

        for (unsigned int walIdx = 4; walIdx <= 6; walIdx++)
            HRN_STORAGE_PUT_EMPTY(storagePgWrite(), zNewFmt("pg_wal/archive_status/00000001000000010000000%u.ready", walIdx));

        // The newest skipped WAL file is a backup history file after WAL 6
        HRN_STORAGE_PUT_Z(storagePgWrite(), "pg_wal/000000010000000100000006.00000028.backup", "BACKUP");
        HRN_STORAGE_PUT_EMPTY(storagePgWrite(), "pg_wal/archive_status/000000010000000100000006.00000028.backup.ready");
        HRN_STORAGE_PUT_Z(
            storageTest, "repo3/archive/test/18-1/0000000100000001/000000010000000100000006.00000028.backup", "BACKUP");

        // Replace WAL 6 in repo3 with a different checksum
        HRN_STORAGE_REMOVE(
            storageTest, zNewFmt("repo3/archive/test/18-1/0000000100000001/000000010000000100000006-%s", walBufferBatchSha1));
        HRN_STORAGE_PUT_EMPTY(
            storageTest,
            "repo3/archive/test/18-1/0000000100000001/000000010000000100000006-aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");

        TEST_ERROR(
            cmdArchivePushAsync(), ArchiveDuplicateError,
            "WAL file '000000010000000100000006' already exists in the repo3 archive with a different checksum");
        TEST_RESULT_LOG(
            "P00   INFO: push 4 WAL file(s) to archive: 000000010000000100000004...000000010000000100000006.00000028.backup");

        TEST_STORAGE_GET(
            storageSpool(), STORAGE_SPOOL_ARCHIVE_OUT "/global.error",
            "45\nWAL file '000000010000000100000006' already exists in the repo3 archive with a different checksum",
            .comment = "check global.error");

        // Restore the repo mode so later tests can write
        HRN_STORAGE_MODE(storageTest, "repo/archive/test/18-1/0000000100000001");

        // Uninstall local command handler shim
        hrnProtocolLocalShimUninstall();
    }

    // *****************************************************************************************************************************
    if (testBegin("archivePushFileProtocol() repo config validation"))
    {
        StringList *argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgKeyRawZ(argList, cfgOptRepoPath, 2, TEST_PATH "/repo2");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList, .role = cfgCmdRoleLocal);

        const struct
        {
            const char *title;
            unsigned int repoIdx;
            unsigned int repoKey;
            StringId repoType;
            const String *repoPath;
            const char *error;
        } testList[] =
        {
            {
                "repo index out of range",
                1, 2, cfgOptionIdxStrId(cfgOptRepoType, 0), STRDEF(TEST_PATH "/repo2"),
                "repository configuration changed while async 'archive-push' was running for repo2 (index 1)",
            },
            {
                "repo key mismatch",
                0, 1, cfgOptionIdxStrId(cfgOptRepoType, 0), STRDEF(TEST_PATH "/repo2"),
                "repository configuration changed while async 'archive-push' was running for repo1 (index 0)",
            },
            {
                "repo type mismatch",
                0, 2, CFGOPTVAL_REPO_TYPE_S3, STRDEF(TEST_PATH "/repo2"),
                "repository configuration changed while async 'archive-push' was running for repo2 (index 0)",
            },
            {
                "repo path mismatch",
                0, 2, cfgOptionIdxStrId(cfgOptRepoType, 0), STRDEF(TEST_PATH "/repo1"),
                "repository configuration changed while async 'archive-push' was running for repo2 (index 0)",
            },
        };

        for (unsigned int testIdx = 0; testIdx < LENGTH_OF(testList); testIdx++)
        {
            TEST_TITLE(testList[testIdx].title);

            PackWrite *const param = protocolPackNew();
            pckWriteStrP(param, STRDEF(TEST_PATH "/pg/pg_wal/000000010000000100000001"));
            pckWriteBoolP(param, false);
            pckWriteBoolP(param, false);
            pckWriteU32P(param, PG_VERSION_18);
            pckWriteU64P(param, HRN_PG_SYSTEMID_18);
            pckWriteStrP(param, STRDEF("000000010000000100000001"));
            pckWriteU32P(param, compressTypeNone);
            pckWriteI32P(param, 0);
            pckWriteStrLstP(param, strLstNew());

            pckWriteArrayBeginP(param);
            pckWriteObjBeginP(param);
            pckWriteU32P(param, testList[testIdx].repoIdx);
            pckWriteU32P(param, testList[testIdx].repoKey);
            pckWriteStrIdP(param, testList[testIdx].repoType);
            pckWriteStrP(param, testList[testIdx].repoPath);
            pckWriteStrP(param, STRDEF("18-1"));
            pckWriteU32P(param, 5);
            cipherSpecPack(param, cipherSpecNewNone());
            pckWriteStrP(param, NULL);
            pckWriteObjEndP(param);
            pckWriteArrayEndP(param);
            pckWriteEndP(param);

            TEST_ERROR(archivePushFileProtocol(pckReadNew(pckWriteResult(param))), ConfigError, testList[testIdx].error);
        }
    }

    FUNCTION_HARNESS_RETURN_VOID();
}
