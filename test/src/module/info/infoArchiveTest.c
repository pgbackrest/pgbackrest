/***********************************************************************************************************************************
Test Archive Info Handler
***********************************************************************************************************************************/
#include <stdio.h>

#include "common/io/bufferRead.h"
#include "common/io/bufferWrite.h"
#include "storage/posix/storage.h"

#include "harness/info.h"

/***********************************************************************************************************************************
Test Run
***********************************************************************************************************************************/
static void
testRun(void)
{
    // Create default storage object for testing
    Storage *storageTest = storagePosixNewP(TEST_PATH_STR, .write = true);

    // *****************************************************************************************************************************
    if (testBegin("InfoArchive"))
    {
        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("move infoArchive to new memory context");

        const Buffer *contentLoad = harnessInfoChecksumZ(
            "[db]\n"
            "db-id=1\n"
            "db-system-id=6569239123849665679\n"
            "db-version=\"10\"\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":6569239123849665679,\"db-version\":\"10\"}\n");

        InfoArchive *info = NULL;

        // Load and test move function
        MEM_CONTEXT_TEMP_BEGIN()
        {
            TEST_ASSIGN(info, infoArchiveNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone()), "load new archive info");
            TEST_RESULT_VOID(infoArchiveMove(info, memContextPrior()), "move info");
        }
        MEM_CONTEXT_TEMP_END();

        TEST_RESULT_STR_Z(infoArchiveId(info), "10-1", "archiveId set");
        TEST_RESULT_PTR(infoArchivePg(info), info->pub.infoPg, "infoPg set");
        TEST_RESULT_UINT(cipherSpecType(infoArchiveCipherSpec(info)), cipherTypeNone, "no cipher sub");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("infoArchive save (in memory)");

        // Save info and verify
        Buffer *contentSave = bufNew(0);

        TEST_RESULT_VOID(infoArchiveSave(info, ioBufferWriteNew(contentSave)), "info archive save");
        TEST_RESULT_STR(strNewBuf(contentSave), strNewBuf(contentLoad), "check save");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("create content via new object");

        // Create the same content by creating a new object
        TEST_ASSIGN(
            info, infoArchiveNew(
                PG_VERSION_10, 6569239123849665679, REPOSITORY_FORMAT_DEFAULT, NULL), "infoArchiveNew() - no sub cipher");
        TEST_RESULT_STR_Z(infoArchiveId(info), "10-1", "archiveId set");
        TEST_RESULT_PTR(infoArchivePg(info), info->pub.infoPg, "infoPg set");
        TEST_RESULT_UINT(cipherSpecType(infoArchiveCipherSpec(info)), cipherTypeNone, "no cipher sub");
        TEST_RESULT_INT(infoPgDataTotal(infoArchivePg(info)), 1, "history set");
        TEST_RESULT_UINT(infoArchiveFormat(info), REPOSITORY_FORMAT_DEFAULT, "format set");

        // Set the format and put it back so the save below is not affected
        TEST_RESULT_VOID(infoArchiveFormatSet(info, REPOSITORY_FORMAT_6), "set format");
        TEST_RESULT_UINT(infoArchiveFormat(info), REPOSITORY_FORMAT_6, "format updated");
        TEST_RESULT_VOID(infoArchiveFormatSet(info, REPOSITORY_FORMAT_DEFAULT), "reset format");

        Buffer *contentCompare = bufNew(0);

        TEST_RESULT_VOID(infoArchiveSave(info, ioBufferWriteNew(contentCompare)), "info archive save");
        TEST_RESULT_STR(strNewBuf(contentCompare), strNewBuf(contentSave), "check save");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("create with cipher");

        // Recreate from scratch with cipher
        CipherSpecMap *const cipherSpecMapSub = cipherSpecMapNew();
        cipherSpecMapAddP(
            cipherSpecMapSub, CIPHER_SPEC_MAP_ID_DEFAULT_STR,
            cipherSpecNewP(
                cipherTypeAes256Cbc, BUFSTRDEF("zWa/6Xtp-IVZC5444yXB+cgFDFl7MxGlgkZSaoPvTGirhPygu4jOKOXf9LO4vjfO"),
                .digest = hashTypeSha1));

        TEST_ASSIGN(
            info,
            infoArchiveNew(PG_VERSION_10, 6569239123849665999, REPOSITORY_FORMAT_DEFAULT, cipherSpecMapSub),
            "infoArchiveNew() - cipher sub");

        const CipherSpec *const cipherSpec = cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("x"));

        contentSave = bufNew(0);

        IoWrite *write = ioBufferWriteNew(contentSave);
        cipherBlockFormatFilterGroupWriteAddP(ioWriteFilterGroup(write), cipherSpec, REPOSITORY_FORMAT_DEFAULT);

        TEST_RESULT_VOID(infoArchiveSave(info, write), "save new with cipher");
        TEST_RESULT_BOOL(
            strBeginsWithZ(strNewBuf(contentSave), "PGBR"), false, "no header before the format that added it");

        IoRead *const read = ioBufferReadNew(contentSave);
        cipherBlockFormatFilterGroupReadAdd(ioReadFilterGroup(read), cipherSpec);

        TEST_ASSIGN(info, infoArchiveNewLoad(read, cipherSpec), "load encrypted archive info");
        TEST_RESULT_STR_Z(infoArchiveId(info), "10-1", "archiveId set");
        TEST_RESULT_PTR(infoArchivePg(info), infoArchivePg(info), "infoPg set");
        TEST_RESULT_STR_Z(
            strNewBuf(cipherSpecPass(infoArchiveCipherSpec(info))),
            "zWa/6Xtp-IVZC5444yXB+cgFDFl7MxGlgkZSaoPvTGirhPygu4jOKOXf9LO4vjfO", "cipher sub set");
        TEST_RESULT_INT(infoPgDataTotal(infoArchivePg(info)), 1, "history set");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("increment history");

        InfoPgData infoPgData = {0};
        TEST_RESULT_VOID(infoArchivePgSet(info, PG_VERSION_11, 6569239123849665679), "add another infoPg");
        TEST_RESULT_INT(infoPgDataTotal(infoArchivePg(info)), 2, "history incremented");
        TEST_ASSIGN(infoPgData, infoPgDataCurrent(infoArchivePg(info)), "get current infoPgData");
        TEST_RESULT_INT(infoPgData.version, PG_VERSION_11, "version set");
        TEST_RESULT_UINT(infoPgData.systemId, 6569239123849665679, "systemId set");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("rotate cipher key");

        const CipherSpec *const cipherSpecRotate = cipherSpecNewP(
            cipherTypeAes256Cbc, BUFSTRDEF("rotate"), .digest = hashTypeSha256);

        TEST_RESULT_VOID(infoArchiveFormatSet(info, REPOSITORY_FORMAT_6), "set format 6");
        TEST_RESULT_INT(infoArchiveCipherRotateTime(info), 0, "no rotation time");

        TEST_RESULT_VOID(infoArchiveCipherRotate(info, cipherSpecRotate, 1700000000), "rotate after migrated key");
        TEST_RESULT_STR_Z(cipherSpecMapIdCurrent(infoArchiveCipherSpecMap(info)), "1", "first key id");
        TEST_RESULT_INT(infoArchiveCipherRotateTime(info), 1700000000, "rotation time");

        // Ids increment as numbers rather than as text
        TEST_RESULT_VOID(infoCipherSpecAdd(infoPgInfo(infoArchivePg(info)), STRDEF("9"), cipherSpecRotate, 0), "add key 9");
        TEST_RESULT_VOID(infoArchiveCipherRotate(info, cipherSpecRotate, 1700086400), "rotate after key 9");
        TEST_RESULT_STR_Z(cipherSpecMapIdCurrent(infoArchiveCipherSpecMap(info)), "10", "key id after 9");
        TEST_RESULT_UINT(cipherSpecMapSize(infoArchiveCipherSpecMap(info)), 4, "all keys kept");
        TEST_RESULT_INT(infoArchiveCipherRotateTime(info), 1700086400, "rotation time");

        TEST_RESULT_VOID(infoArchiveCipherRemove(info, STRDEF("9")), "remove key 9");
        TEST_RESULT_UINT(cipherSpecMapSize(infoArchiveCipherSpecMap(info)), 3, "key 9 removed");

        // A rotation up to a day earlier than the current key is allowed and more than a day earlier is an error
        TEST_RESULT_VOID(
            infoArchiveCipherRotate(info, cipherSpecRotate, 1700086400 - INFO_ARCHIVE_CIPHER_SKEW_MAX), "rotate a day earlier");
        TEST_RESULT_STR_Z(cipherSpecMapIdCurrent(infoArchiveCipherSpecMap(info)), "11", "key id after 10");
        TEST_ERROR(
            infoArchiveCipherRotate(info, cipherSpecRotate, 1700000000 - INFO_ARCHIVE_CIPHER_SKEW_MAX - 1), ClockError,
            "unable to rotate archive key: the current time is more than a day earlier than the time key 11 was added\n"
            "HINT: is the system clock correct?");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("object free");

        TEST_RESULT_VOID(infoArchiveFree(info), "infoArchiveFree() - free archive info");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("infoArchiveIdHistoryMatch()");

        contentLoad = harnessInfoChecksumZ(
            "[db]\n"
            "db-id=2\n"
            "db-system-id=6626363367545678089\n"
            "db-version=\"17\"\n"
            "\n"
            "[db:history]\n"
            "1={\"db-id\":6625592122879095702,\"db-version\":\"9.6\"}\n"
            "2={\"db-id\":6626363367545678089,\"db-version\":\"17\"}\n");

        TEST_ASSIGN(info, infoArchiveNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone()), "new archive info");
        TEST_RESULT_STR_Z(infoArchiveIdHistoryMatch(info, 2, 170000, 6626363367545678089), "17-2", "full match found");

        TEST_RESULT_STR_Z(infoArchiveIdHistoryMatch(info, 2, 90600, 6625592122879095702), "9.6-1", "partial match found");

        TEST_ERROR(
            infoArchiveIdHistoryMatch(info, 2, 90600, 6625592122879095799), ArchiveMismatchError,
            "unable to retrieve the archive id for database version '9.6' and system-id '6625592122879095799'");

        TEST_ERROR(
            infoArchiveIdHistoryMatch(info, 2, 90600, 6626363367545678089), ArchiveMismatchError,
            "unable to retrieve the archive id for database version '9.6' and system-id '6626363367545678089'");
    }

    // *****************************************************************************************************************************
    if (testBegin("infoArchiveLoadFile() and infoArchiveSaveFile()"))
    {
        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("load archive info file - error");

        TEST_ERROR(
            infoArchiveLoadFile(storageTest, STRDEF(INFO_ARCHIVE_FILE), cipherSpecNewNone()), FileMissingError,
            "unable to load info file '" TEST_PATH "/archive.info' or '" TEST_PATH "/archive.info.copy':\n"
            "FileMissingError: unable to open missing file '" TEST_PATH "/archive.info' for read\n"
            "FileMissingError: unable to open missing file '" TEST_PATH "/archive.info.copy' for read\n"
            "HINT: archive.info cannot be opened but is required to push/get WAL segments.\n"
            "HINT: is archive_command configured correctly in postgresql.conf?\n"
            "HINT: has a stanza-create been performed?\n"
            "HINT: use --no-archive-check to disable archive checks during backup if you have an alternate archiving scheme.");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("save and load archive info file");

        InfoArchive *infoArchive = infoArchiveNew(PG_VERSION_10, 6569239123849665999, REPOSITORY_FORMAT_DEFAULT, NULL);
        TEST_RESULT_VOID(
            infoArchiveSaveFile(infoArchive, storageTest, STRDEF(INFO_ARCHIVE_FILE), cipherSpecNewNone()),
            "save archive info");

        TEST_ASSIGN(
            infoArchive, infoArchiveLoadFile(storageTest, STRDEF(INFO_ARCHIVE_FILE), cipherSpecNewNone()),
            "load main");
        TEST_RESULT_UINT(infoPgDataCurrent(infoArchivePg(infoArchive)).systemId, 6569239123849665999, "check file loaded");

        HRN_STORAGE_REMOVE(storageTest, INFO_ARCHIVE_FILE, .errorOnMissing = true, .comment = "remove main so only copy exists");
        TEST_ASSIGN(
            infoArchive, infoArchiveLoadFile(storageTest, STRDEF(INFO_ARCHIVE_FILE), cipherSpecNewNone()),
            "load copy");
        TEST_RESULT_UINT(infoPgDataCurrent(infoArchivePg(infoArchive)).systemId, 6569239123849665999, "check file loaded");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("save archive info file with the old and new passphrases");

        const CipherSpec *const cipherSpecOld = cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("old"));
        const CipherSpec *const cipherSpecRekey = cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("new"), .prior = cipherSpecOld);

        TEST_RESULT_VOID(
            infoArchiveSaveFile(infoArchive, storageTest, STRDEF(INFO_ARCHIVE_FILE), cipherSpecOld), "save archive info");

        TEST_ASSIGN(
            infoArchive, infoArchiveLoadFile(storageTest, STRDEF(INFO_ARCHIVE_FILE), cipherSpecRekey), "load old passphrase");
        TEST_RESULT_BOOL(infoArchiveCipherPrior(infoArchive), true, "decrypted with old passphrase");

        TEST_RESULT_VOID(
            infoArchiveSaveFile(infoArchive, storageTest, STRDEF(INFO_ARCHIVE_FILE), cipherSpecRekey), "save archive info");
        TEST_RESULT_BOOL(
            infoArchiveCipherPrior(infoArchiveLoadFile(storageTest, STRDEF(INFO_ARCHIVE_FILE), cipherSpecRekey)), true,
            "encrypted with old passphrase");

        TEST_RESULT_VOID(infoArchiveCipherPriorClear(infoArchive), "clear prior");
        TEST_RESULT_VOID(
            infoArchiveSaveFile(infoArchive, storageTest, STRDEF(INFO_ARCHIVE_FILE), cipherSpecRekey), "save archive info");
        TEST_RESULT_BOOL(
            infoArchiveCipherPrior(infoArchiveLoadFile(storageTest, STRDEF(INFO_ARCHIVE_FILE), cipherSpecRekey)), false,
            "encrypted with new passphrase");
    }
}
