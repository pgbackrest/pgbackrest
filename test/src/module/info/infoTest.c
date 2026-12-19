/***********************************************************************************************************************************
Test Info Handler
***********************************************************************************************************************************/
#include "common/crypto/cipherBlock.h"
#include "common/format/cipherBlockFormat.h"
#include "common/io/bufferRead.h"
#include "common/io/bufferWrite.h"
#include "storage/posix/storage.h"

#include "harness/info.h"

/***********************************************************************************************************************************
Read a buffer through the filter that reads the header, as a caller loading a file that has one does
***********************************************************************************************************************************/
static IoRead *
testInfoReadHeader(const Buffer *const buffer, const CipherSpec *const cipherSpec)
{
    IoRead *const result = ioBufferReadNew(buffer);
    cipherBlockFormatFilterGroupReadAdd(ioReadFilterGroup(result), cipherSpec);

    return result;
}

/***********************************************************************************************************************************
The key an info file holds under the default id
***********************************************************************************************************************************/
static const CipherSpec *
testInfoCipherSpec(const Info *const info)
{
    return infoCipherSpec(info);
}

/***********************************************************************************************************************************
Test load callback
***********************************************************************************************************************************/
typedef struct TestInfoLoad
{
    unsigned int test;
} TestInfoLoad;

static bool
testInfoLoadCallback(void *data, unsigned int try)
{
    TestInfoLoad *testInfoLoad = (TestInfoLoad *)data;

    if (testInfoLoad->test == 1)
    {
        if (try == 0)
            THROW(ChecksumError, "checksum error");
        else
            return false;
    }

    if (testInfoLoad->test == 2)
    {
        if (try < 2)
            THROW(FormatError, "format error");
        else
            return false;
    }

    if (testInfoLoad->test == 3)
    {
        if (try == 0)
            THROW(FileMissingError, "file missing error");
        else if (try == 1)
            THROW(ChecksumError, "checksum error\nHINT: have you checked the thing?");
        else if (try == 2)
            THROW(FormatError, "format error");
        else if (try == 3)
            THROW(FileMissingError, "file missing error");
        else
            return false;
    }

    return true;
}

/***********************************************************************************************************************************
Test load file callback
***********************************************************************************************************************************/
static String *testInfoLoadFileContent = NULL;

static void *
testInfoLoadFileNew(IoRead *const read, const CipherSpec *const cipherSpec, const bool prior)
{
    Info *const result = infoNewLoad(read, cipherSpec, harnessInfoLoadNewCallback, testInfoLoadFileContent);
    infoCipherPriorSet(result, prior);

    return result;
}

/***********************************************************************************************************************************
Test save callbacks
***********************************************************************************************************************************/
static void
testInfoSaveCallback(void *data, const String *sectionNext, InfoSave *infoSaveData)
{
    if (infoSaveSection(infoSaveData, "c", sectionNext))
        infoSaveValue(infoSaveData, "c", "key", (String *)data);

    if (infoSaveSection(infoSaveData, "d", sectionNext))
        infoSaveValue(infoSaveData, "d", "key", (String *)data);
}

static void
testInfoSaveEscapeCallback(void *const data, const String *const sectionNext, InfoSave *const infoSaveData)
{
    if (infoSaveSection(infoSaveData, "c", sectionNext))
        infoSaveValue(infoSaveData, "c", "key\"\\", (String *)data);
}

/***********************************************************************************************************************************
Test Run
***********************************************************************************************************************************/
static void
testRun(void)
{
    // *****************************************************************************************************************************
    if (testBegin("infoNew() and infoNewInternal()"))
    {
        Info *info = NULL;

        TEST_ASSIGN(
            info,
            infoNew(
                REPOSITORY_FORMAT_DEFAULT, cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("123xyz"), .digest = hashTypeSha1)),
            "infoNew(cipher)");
        TEST_RESULT_STR_Z(strNewBuf(cipherSpecPass(testInfoCipherSpec(info))), "123xyz", "    cipherPass is set");

        TEST_ASSIGN(info, infoNew(REPOSITORY_FORMAT_DEFAULT, NULL), "infoNew(NULL)");
        TEST_RESULT_UINT(cipherSpecType(testInfoCipherSpec(info)), cipherTypeNone, "    cipher spec is none");

        TEST_ASSIGN(info, infoNew(REPOSITORY_FORMAT_DEFAULT, cipherSpecNewNone()), "infoNew(none)");
        TEST_RESULT_BOOL(cipherSpecMapEmpty(infoCipherSpecMap(info)), true, "    no cipher keys");
    }

    // *****************************************************************************************************************************
    if (testBegin("infoNewLoad() and infoSave()"))
    {
        // Format error
        // -------------------------------------------------------------------------------------------------------------------------
        const Buffer *contentLoad = BUFSTRDEF(
            "[backrest]\n"
            "backrest-format=4\n");

        String *callbackContent = strNew();

        TEST_ERROR(
            infoNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone(), harnessInfoLoadNewCallback, callbackContent),
            FormatError,
            "repository format 4 is no longer supported by pgBackRest\n"
            "HINT: pgBackRest " PROJECT_VERSION " supports repository format 5 to 6.");
        TEST_RESULT_STR_Z(callbackContent, "", "    check callback content");

        // Format newer than supported
        // -------------------------------------------------------------------------------------------------------------------------
        contentLoad = BUFSTRDEF(
            "[backrest]\n"
            "backrest-format=7\n");

        TEST_ERROR(
            infoNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone(), harnessInfoLoadNewCallback, callbackContent),
            FormatError,
            "repository format 7 requires a newer version of pgBackRest\n"
            "HINT: pgBackRest " PROJECT_VERSION " supports repository format 5 to 6.");

        // Checksum not found
        // -------------------------------------------------------------------------------------------------------------------------
        contentLoad = BUFSTRDEF(
            "[backrest]\n"
            "backrest-format=5\n");

        TEST_ERROR(
            infoNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone(), harnessInfoLoadNewCallback, callbackContent),
            ChecksumError, "invalid checksum, actual 'a3765a8c2c1e5d35274a0b0ce118f4031faff0bd' but no checksum found");
        TEST_RESULT_STR_Z(callbackContent, "", "    check callback content");

        // Checksum invalid
        // -------------------------------------------------------------------------------------------------------------------------
        contentLoad = BUFSTRDEF(
            "[backrest]\n"
            "backrest-checksum=\"BOGUS\"\n"
            "backrest-format=5\n"
            "backrest-version=\"2.17\"\n"
            "bogus=\"BOGUS\"\n");

        TEST_ERROR(
            infoNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone(), harnessInfoLoadNewCallback, callbackContent),
            ChecksumError, "invalid checksum, actual 'fe989a75dcf7a0261e57d210707c0db741462763' but expected 'BOGUS'");
        TEST_RESULT_STR_Z(callbackContent, "", "    check callback content");

        // Format not found. The checksum must be valid since it is verified before the format is checked.
        // -------------------------------------------------------------------------------------------------------------------------
        contentLoad = BUFSTRDEF(
            "[backrest]\n"
            "backrest-checksum=\"be4f04bf9a8346d387bb254c48aeee2cbb5d46d0\"\n"
            "backrest-version=\"2.17\"\n");

        TEST_ERROR(
            infoNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone(), harnessInfoLoadNewCallback, callbackContent),
            FormatError,
            "repository format not found\n"
            "HINT: is this a valid pgBackRest info file?");
        TEST_RESULT_STR_Z(callbackContent, "", "    check callback content");

        // Crypto expected
        // -------------------------------------------------------------------------------------------------------------------------
        contentLoad = BUFSTRDEF(
            "[backrest]\n"
            "backrest-checksum=\"BOGUS\"\n"
            "backrest-format=5\n"
            "backrest-version=\"2.17\"\n");

        IoRead *read = ioBufferReadNew(contentLoad);
        ioFilterGroupAdd(
            ioReadFilterGroup(read),
            cipherBlockNewP(cipherModeDecrypt, cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("X"), .digest = hashTypeSha1)));

        TEST_ERROR(
            infoNewLoad(read, cipherSpecNewNone(), harnessInfoLoadNewCallback, callbackContent), CryptoError,
            "cipher header invalid\n"
            "HINT: is or was the repo encrypted?");
        TEST_RESULT_STR_Z(callbackContent, "", "    check callback content");

        // Base file with other content in cipher (this is to test that future additions don't break the code)
        // -------------------------------------------------------------------------------------------------------------------------
        contentLoad = harnessInfoChecksumZ(
            "[cipher]\n"
            "cipher-other=1\n");

        Info *info = NULL;
        callbackContent = strNew();

        TEST_ASSIGN(
            info, infoNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone(), harnessInfoLoadNewCallback, callbackContent),
            "info with other cipher");
        TEST_RESULT_STR_Z(callbackContent, "", "    check callback content");
        TEST_RESULT_UINT(cipherSpecType(testInfoCipherSpec(info)), cipherTypeNone, "    check cipher pass not set");

        // Base file with content
        // -------------------------------------------------------------------------------------------------------------------------
        contentLoad = harnessInfoChecksumZ(
            "[c]\n"
            "key=1\n"
            "\n"
            "[d]\n"
            "key=1\n");

        callbackContent = strNew();

        TEST_ASSIGN(
            info, infoNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone(), harnessInfoLoadNewCallback, callbackContent),
            "info with content");
        TEST_RESULT_STR_Z(callbackContent, "[c] key=1\n[d] key=1\n", "    check callback content");
        TEST_RESULT_UINT(cipherSpecType(testInfoCipherSpec(info)), cipherTypeNone, "    check cipher pass not set");

        Buffer *contentSave = bufNew(0);

        TEST_RESULT_VOID(infoSave(info, ioBufferWriteNew(contentSave), testInfoSaveCallback, strNewZ("1")), "info save");
        TEST_RESULT_STR(strNewBuf(contentSave), strNewBuf(contentLoad), "   check save");
        TEST_RESULT_UINT(infoFormat(info), REPOSITORY_FORMAT_DEFAULT, "    check format");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("key that needs escaping");

        contentLoad = harnessInfoChecksumZ(
            "[c]\n"
            "key\"\\=1\n");

        TEST_ASSIGN(
            info, infoNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone(), harnessInfoLoadNewCallback, strNew()),
            "load matches the harness checksum");

        contentSave = bufNew(0);

        TEST_RESULT_VOID(infoSave(info, ioBufferWriteNew(contentSave), testInfoSaveEscapeCallback, strNewZ("1")), "save");
        TEST_RESULT_STR(strNewBuf(contentSave), strNewBuf(contentLoad), "check save");

        // The format is read from the file rather than assumed, and written back out as read
        // -------------------------------------------------------------------------------------------------------------------------
        contentLoad = harnessInfoChecksumFormat(
            REPOSITORY_FORMAT_6,
            STRDEF(
                "[c]\n"
                "key=1\n"
                "\n"
                "[d]\n"
                "key=1\n"));

        callbackContent = strNew();

        TEST_ASSIGN(
            info, infoNewLoad(ioBufferReadNew(contentLoad), cipherSpecNewNone(), harnessInfoLoadNewCallback, callbackContent),
            "info format 6");
        TEST_RESULT_UINT(infoFormat(info), REPOSITORY_FORMAT_6, "    check format");

        contentSave = bufNew(0);

        TEST_RESULT_VOID(infoSave(info, ioBufferWriteNew(contentSave), testInfoSaveCallback, strNewZ("1")), "info save");
        TEST_RESULT_STR(strNewBuf(contentSave), strNewBuf(contentLoad), "    check save preserves format");

        // Set the format
        // -------------------------------------------------------------------------------------------------------------------------
        TEST_RESULT_VOID(infoFormatSet(info, REPOSITORY_FORMAT_5), "set format");
        TEST_RESULT_UINT(infoFormat(info), REPOSITORY_FORMAT_5, "    check format");

        // File with content and cipher
        // -------------------------------------------------------------------------------------------------------------------------
        contentLoad = harnessInfoChecksumZ(
            "[c]\n"
            "key=1\n"
            "\n"
            "[cipher]\n"
            "cipher-pass=\"somepass\"\n"
            "\n"
            "[d]\n"
            "key=1\n");

        callbackContent = strNew();

        const CipherSpec *const cipherSpec = cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("x"));

        const CipherSpec *const cipherSpecNoHeader = cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("x"), .digest = hashTypeSha1);

        IoRead *const readNoHeader = ioBufferReadNew(harnessInfoEncryptP(contentLoad, cipherSpecNoHeader));
        cipherBlockFilterGroupAdd(ioReadFilterGroup(readNoHeader), cipherModeDecrypt, cipherSpecNoHeader);

        TEST_ASSIGN(
            info, infoNewLoad(readNoHeader, cipherSpecNoHeader, harnessInfoLoadNewCallback, callbackContent),
            "info with content and cipher");
        TEST_RESULT_STR_Z(callbackContent, "[c] key=1\n[d] key=1\n", "    check callback content");
        TEST_RESULT_STR_Z(strNewBuf(cipherSpecPass(testInfoCipherSpec(info))), "somepass", "    check cipher pass set");
        TEST_RESULT_UINT(cipherSpecDigest(testInfoCipherSpec(info)), hashTypeSha1, "    check cipher sub digest");
        TEST_RESULT_STR_Z(infoBackrestVersion(info), PROJECT_VERSION, "    check backrest version");

        contentSave = bufNew(0);

        TEST_RESULT_VOID(infoSave(info, ioBufferWriteNew(contentSave), testInfoSaveCallback, strNewZ("1")), "info save");
        TEST_RESULT_STR(strNewBuf(contentSave), strNewBuf(contentLoad), "   check save");

        // Migrating to a format that stores the digest does not change the digest the pass derives with, since the files the pass
        // encrypted before the migration are not rewritten
        contentSave = bufNew(0);

        TEST_RESULT_VOID(infoFormatSet(info, REPOSITORY_FORMAT_6), "migrate to format 6");
        TEST_RESULT_VOID(
            infoSave(info, ioBufferWriteNew(contentSave), testInfoSaveCallback, strNewZ("1")), "save migrated info");
        TEST_RESULT_BOOL(
            strstr(strZ(strNewBuf(contentSave)), "cipher-pass={\"0\":{\"digest\":\"sha1\",\"key\":\"somepass\"}}") != NULL,
            true, "    check key stored by id with its digest");

        TEST_ASSIGN(
            info,
            infoNewLoad(
                testInfoReadHeader(harnessInfoEncryptP(contentSave, cipherSpec, .format = REPOSITORY_FORMAT_6), cipherSpec),
                cipherSpec, harnessInfoLoadNewCallback, strNew()),
            "load migrated info");
        TEST_RESULT_UINT(infoFormat(info), REPOSITORY_FORMAT_6, "    check format");
        TEST_RESULT_UINT(cipherSpecDigest(testInfoCipherSpec(info)), hashTypeSha1, "    check cipher sub digest unchanged");

        // Header
        // -------------------------------------------------------------------------------------------------------------------------
        // An unencrypted file has no header no matter the format, since the format is read from the content
        contentSave = bufNew(0);

        IoWrite *const writeNone = ioBufferWriteNew(contentSave);
        cipherBlockFormatFilterGroupWriteAddP(ioWriteFilterGroup(writeNone), cipherSpecNewNone(), REPOSITORY_FORMAT_6);

        TEST_RESULT_VOID(infoSave(info, writeNone, testInfoSaveCallback, strNewZ("1")), "info save");
        TEST_RESULT_BOOL(strBeginsWithZ(strNewBuf(contentSave), "PGBR"), false, "    check no header");

        contentLoad = harnessInfoChecksumFormat(
            REPOSITORY_FORMAT_6,
            STRDEF(
                "[cipher]\n"
                "cipher-pass={\"0\":{\"digest\":\"sha256\",\"key\":\"c29tZXBhc3M=\"}}\n"));

        callbackContent = strNew();

        TEST_ASSIGN(
            info,
            infoNewLoad(
                testInfoReadHeader(harnessInfoEncryptP(contentLoad, cipherSpec, .format = REPOSITORY_FORMAT_6), cipherSpec),
                cipherSpec, harnessInfoLoadNewCallback, callbackContent),
            "info with header");
        TEST_RESULT_UINT(infoFormat(info), REPOSITORY_FORMAT_6, "    check format");
        TEST_RESULT_UINT(cipherSpecDigest(testInfoCipherSpec(info)), hashTypeSha256, "    check cipher sub digest");

        // A pass migrated from a format that could not store the digest keeps deriving with SHA-1, so the files it encrypted
        // before the migration are still readable
        const Buffer *const contentMigrated = harnessInfoChecksumFormat(
            REPOSITORY_FORMAT_6,
            STRDEF(
                "[cipher]\n"
                "cipher-pass={\"0\":{\"digest\":\"sha1\",\"key\":\"somepass\"}}\n"));

        TEST_ASSIGN(
            info,
            infoNewLoad(
                testInfoReadHeader(harnessInfoEncryptP(contentMigrated, cipherSpec, .format = REPOSITORY_FORMAT_6), cipherSpec),
                cipherSpec, harnessInfoLoadNewCallback, callbackContent),
            "info migrated to the format that stores the digest");
        TEST_RESULT_UINT(cipherSpecDigest(testInfoCipherSpec(info)), hashTypeSha1, "    check cipher sub digest");
        TEST_RESULT_INT(infoCipherRotateTime(info), 0, "    check no rotation time");

        // Two keys, as rotation stores them. The last key added is current.
        CipherSpecMap *const cipherSpecMapMulti = cipherSpecMapNew();
        cipherSpecMapAddP(
            cipherSpecMapMulti, CIPHER_SPEC_MAP_ID_DEFAULT_STR,
            cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("oldpass"), .digest = hashTypeSha1));

        TEST_RESULT_VOID(infoCipherSpecMapSet(info, cipherSpecMapMulti), "set migrated key");
        TEST_RESULT_VOID(
            infoCipherSpecAdd(
                info, STRDEF("9"), cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("newpass"), .digest = hashTypeSha256),
                1700000000),
            "add second key");

        contentSave = bufNew(0);

        TEST_RESULT_VOID(infoSave(info, ioBufferWriteNew(contentSave), testInfoSaveCallback, strNewZ("1")), "save two keys");
        TEST_RESULT_BOOL(
            strstr(
                strZ(strNewBuf(contentSave)),
                "cipher-pass={\"0\":{\"digest\":\"sha1\",\"key\":\"oldpass\"}"
                ",\"9\":{\"digest\":\"sha256\",\"key\":\"bmV3cGFzcw==\",\"time\":1700000000}}\n"
                "cipher-pass-current=\"9\"\n") != NULL,
            true, "    check both keys stored by id");

        TEST_ASSIGN(
            info,
            infoNewLoad(
                testInfoReadHeader(harnessInfoEncryptP(contentSave, cipherSpec, .format = REPOSITORY_FORMAT_6), cipherSpec),
                cipherSpec, harnessInfoLoadNewCallback, strNew()),
            "load two keys");

        const CipherSpecMap *const cipherSpecMapLoad = infoCipherSpecMap(info);

        TEST_RESULT_UINT(cipherSpecMapSize(cipherSpecMapLoad), 2, "    check two keys");
        TEST_RESULT_STR_Z(cipherSpecMapIdCurrent(cipherSpecMapLoad), "9", "    check current key id");
        TEST_RESULT_INT(infoCipherRotateTime(info), 1700000000, "    check rotation time");
        TEST_RESULT_STR_Z(strNewBuf(cipherSpecPass(testInfoCipherSpec(info))), "oldpass", "    check default key");
        TEST_RESULT_UINT(cipherSpecDigest(testInfoCipherSpec(info)), hashTypeSha1, "    check default key digest");
        TEST_RESULT_STR_Z(
            strNewBuf(cipherSpecPass(cipherSpecMapGet(cipherSpecMapLoad, STRDEF("9")))), "newpass", "    check key 9");
        TEST_RESULT_UINT(
            cipherSpecDigest(cipherSpecMapGet(cipherSpecMapLoad, STRDEF("9"))), hashTypeSha256, "    check key 9 digest");

        TEST_RESULT_VOID(infoCipherSpecRemove(info, CIPHER_SPEC_MAP_ID_DEFAULT_STR), "remove key 0");
        TEST_RESULT_UINT(cipherSpecMapSize(infoCipherSpecMap(info)), 1, "    check one key");

        // The content on its own, which is how a caller that wants the file rather than the values in it reads an info file
        IoRead *const infoRead = ioBufferReadNew(harnessInfoEncryptP(contentLoad, cipherSpec, .format = REPOSITORY_FORMAT_6));

        cipherBlockFormatFilterGroupReadAdd(ioReadFilterGroup(infoRead), cipherSpec);
        ioReadOpen(infoRead);

        TEST_RESULT_STR(strNewBuf(ioReadBuf(infoRead)), strNewBuf(contentLoad), "info content read");

        // A file written before the header existed is read as the format that had none
        contentLoad = harnessInfoChecksumZ("[c]\nkey=1\n");

        TEST_ASSIGN(
            info,
            infoNewLoad(
                testInfoReadHeader(harnessInfoEncryptP(contentLoad, cipherSpec, .format = REPOSITORY_FORMAT_5), cipherSpec),
                cipherSpec, harnessInfoLoadNewCallback, callbackContent),
            "info with no header");
        TEST_RESULT_UINT(infoFormat(info), REPOSITORY_FORMAT_5, "    check format");

        // A file too short to hold a header cannot have one
        TEST_ERROR(
            infoNewLoad(
                testInfoReadHeader(BUFSTRDEF("PGBR"), cipherSpec), cipherSpec, harnessInfoLoadNewCallback, callbackContent),
            CryptoError,
            "cipher header missing\n"
            "HINT: is or was the repo encrypted?");

        // A file with neither header was never encrypted, which is reported the way the cipher reports it
        TEST_ERROR(
            infoNewLoad(
                testInfoReadHeader(BUFSTRDEF("[backrest]\nbackrest-format=5\n"), cipherSpec), cipherSpec,
                harnessInfoLoadNewCallback, callbackContent),
            CryptoError,
            "cipher header invalid\n"
            "HINT: is or was the repo encrypted?");

        // Header uses the byte held back for later, so this version does not know what it is looking at
        Buffer *contentHeader = harnessInfoEncryptP(contentLoad, cipherSpec, .format = REPOSITORY_FORMAT_6);
        bufPtr(contentHeader)[7] = 'X';

        TEST_ERROR(
            infoNewLoad(
                testInfoReadHeader(contentHeader, cipherSpec), cipherSpec, harnessInfoLoadNewCallback, callbackContent),
            FormatError, "invalid cipher header");

        // Header damaged where the format should be
        contentHeader = harnessInfoEncryptP(contentLoad, cipherSpec, .format = REPOSITORY_FORMAT_6);
        bufPtr(contentHeader)[5] = 'X';

        TEST_ERROR(
            infoNewLoad(
                testInfoReadHeader(contentHeader, cipherSpec), cipherSpec, harnessInfoLoadNewCallback, callbackContent),
            FormatError, "invalid cipher header");

        // Header names a format this version cannot read, which is reported before anything is decrypted
        contentHeader = harnessInfoEncryptP(contentLoad, cipherSpec, .format = REPOSITORY_FORMAT_6);
        bufPtr(contentHeader)[6] = '7';

        TEST_ERROR(
            infoNewLoad(
                testInfoReadHeader(contentHeader, cipherSpec), cipherSpec, harnessInfoLoadNewCallback, callbackContent),
            FormatError,
            "repository format 7 requires a newer version of pgBackRest\n"
            "HINT: pgBackRest " PROJECT_VERSION " supports repository format 5 to 6.");

        // Header and content disagree about the format
        TEST_ERROR(
            infoNewLoad(
                testInfoReadHeader(harnessInfoEncryptP(contentLoad, cipherSpec, .format = REPOSITORY_FORMAT_6), cipherSpec),
                cipherSpec, harnessInfoLoadNewCallback, callbackContent),
            FormatError, "repository format 5 does not match header format 6");
    }

    // *****************************************************************************************************************************
    if (testBegin("infoLoad()"))
    {
        // One error
        // -------------------------------------------------------------------------------------------------------------------------
        TestInfoLoad testInfoLoad = {.test = 1};

        TEST_ERROR(
            infoLoad(STRDEF("unable to load info file"), testInfoLoadCallback, &testInfoLoad), ChecksumError,
            "unable to load info file:\n"
            "ChecksumError: checksum error");

        // Two errors (same error reported once)
        // -------------------------------------------------------------------------------------------------------------------------
        testInfoLoad = (TestInfoLoad){.test = 2};

        TEST_ERROR(
            infoLoad(STRDEF("unable to load info file(s)"), testInfoLoadCallback, &testInfoLoad), FormatError,
            "unable to load info file(s):\n"
            "FormatError: format error");

        // Four errors (mixed, repeated error reported once)
        // -------------------------------------------------------------------------------------------------------------------------
        testInfoLoad = (TestInfoLoad){.test = 3};

        TEST_ERROR(
            infoLoad(STRDEF("unable to load info file(s)"), testInfoLoadCallback, &testInfoLoad), FileOpenError,
            "unable to load info file(s):\n"
            "FileMissingError: file missing error\n"
            "ChecksumError: checksum error\n"
            "HINT: have you checked the thing?\n"
            "FormatError: format error");

        // Success
        // -------------------------------------------------------------------------------------------------------------------------
        testInfoLoad = (TestInfoLoad){0};

        infoLoad(STRDEF("SHOULD BE NO ERROR"), testInfoLoadCallback, &testInfoLoad);

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("infoLoadFile()");

        const Storage *const storageTest = storagePosixNewP(TEST_PATH_STR, .write = true);
        testInfoLoadFileContent = strNew();

        TEST_ERROR(
            infoLoadFile(storageTest, STRDEF("test.info"), cipherSpecNewNone(), testInfoLoadFileNew), FileMissingError,
            "unable to load info file '" TEST_PATH "/test.info' or '" TEST_PATH "/test.info.copy':\n"
            "FileMissingError: unable to open missing file '" TEST_PATH "/test.info' for read\n"
            "FileMissingError: unable to open missing file '" TEST_PATH "/test.info.copy' for read");

        HRN_INFO_PUT(storageTest, "test.info.copy", "[c]\nkey=\"copy\"\n");

        Info *infoLoaded;

        TEST_ASSIGN(
            infoLoaded, infoLoadFile(storageTest, STRDEF("test.info"), cipherSpecNewNone(), testInfoLoadFileNew), "load copy");
        TEST_RESULT_STR_Z(testInfoLoadFileContent, "[c] key=\"copy\"\n", "copy content");
        TEST_RESULT_BOOL(infoCipherPrior(infoLoaded), false, "not decrypted with old passphrase");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("infoLoadFile() with the old passphrase");

        const CipherSpec *const cipherSpecOld = cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("old"));
        const CipherSpec *const cipherSpecRekey = cipherSpecNewP(cipherTypeAes256Cbc, BUFSTRDEF("new"), .prior = cipherSpecOld);

        TEST_ERROR(
            infoLoadFile(storageTest, STRDEF("missing.info"), cipherSpecRekey, testInfoLoadFileNew), FileMissingError,
            "unable to load info file '" TEST_PATH "/missing.info' or '" TEST_PATH "/missing.info.copy':\n"
            "FileMissingError: unable to open missing file '" TEST_PATH "/missing.info' for read\n"
            "FileMissingError: unable to open missing file '" TEST_PATH "/missing.info.copy' for read");

        HRN_INFO_PUT(storageTest, "test.info", "[c]\nkey=\"old\"\n", .header = true, .cipherSpec = cipherSpecOld);
        testInfoLoadFileContent = strNew();

        TEST_ASSIGN(
            infoLoaded, infoLoadFile(storageTest, STRDEF("test.info"), cipherSpecRekey, testInfoLoadFileNew),
            "load with old passphrase");
        TEST_RESULT_STR_Z(testInfoLoadFileContent, "[c] key=\"old\"\n", "old passphrase content");
        TEST_RESULT_BOOL(infoCipherPrior(infoLoaded), true, "decrypted with old passphrase");
    }
}
