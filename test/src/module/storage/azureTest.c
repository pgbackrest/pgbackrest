/***********************************************************************************************************************************
Test Azure Storage
***********************************************************************************************************************************/
#include "common/io/fdRead.h"
#include "common/io/fdWrite.h"
#include "common/io/http/client.h"
#include "common/io/socket/client.h"
#include "storage/helper.h"

#include "harness/config.h"
#include "harness/fork.h"
#include "harness/server.h"
#include "harness/storage.h"

/***********************************************************************************************************************************
Constants
***********************************************************************************************************************************/
#define TEST_ACCOUNT                                                "account"
STRING_STATIC(TEST_ACCOUNT_STR,                                     TEST_ACCOUNT);
#define TEST_CONTAINER                                              "container"
STRING_STATIC(TEST_CONTAINER_STR,                                   TEST_CONTAINER);
#define TEST_KEY_SAS                                                "?sig=key"
STRING_STATIC(TEST_KEY_SAS_STR,                                     TEST_KEY_SAS);
#define TEST_KEY_SHARED                                             "YXpLZXk="
STRING_STATIC(TEST_KEY_SHARED_STR,                                  TEST_KEY_SHARED);
#define TEST_ACCESS_TOKEN                                           "test-access-token-12345"

/***********************************************************************************************************************************
Helper to build test requests
***********************************************************************************************************************************/
static StorageAzure *driver;

typedef struct TestRequestParam
{
    VAR_PARAM_HEADER;
    const char *content;
    const char *blobType;
    const char *range;
    const char *tag;
    bool multiPart;
} TestRequestParam;

#define testRequestP(write, verb, path, ...)                                                                                       \
    testRequest(write, verb, path, (TestRequestParam){VAR_PARAM_INIT, __VA_ARGS__})

static void
testRequest(IoWrite *write, const char *verb, const char *path, TestRequestParam param)
{
    String *const request = strCatFmt(strNew(), "%s /" TEST_ACCOUNT "/" TEST_CONTAINER, verb);

    // When SAS spit out the query and merge in the SAS key
    if (driver->sasKey != NULL)
    {
        HttpQuery *query = httpQueryNewP();
        StringList *pathQuery = strLstNewSplitZ(STR(path), "?");

        if (strLstSize(pathQuery) == 2)
            query = httpQueryNewStr(strLstGet(pathQuery, 1));

        httpQueryMerge(query, driver->sasKey);

        strCat(request, strLstGet(pathQuery, 0));
        strCatZ(request, "?");
        strCat(request, httpQueryRenderP(query));
    }
    // Else just output path as is
    else
        strCatZ(request, path);

    // Add HTTP version and user agent
    strCatZ(request, " HTTP/1.1\r\nuser-agent:" PROJECT_NAME "/" PROJECT_VERSION "\r\n");

    // Add authorization string
    if (driver->credHttpClient)
        strCatZ(request, "authorization:Bearer " TEST_ACCESS_TOKEN "\r\n");
    else if (driver->sharedKey != NULL)
        strCatZ(request, "authorization:SharedKey account:????????????????????????????????????????????\r\n");

    // Add content-length
    strCatFmt(request, "content-length:%zu\r\n", param.content == NULL ? 0 : strlen(param.content));

    // Add md5. When the content contains wildcards (a shared-key batch with non-deterministic embedded signatures) the md5 is also
    // wildcarded since it cannot be computed from the wildcarded content.
    if (param.content != NULL)
    {
        if (strchr(param.content, '?') != NULL)
            strCatZ(request, "content-md5:????????????????????????\r\n");
        else
        {
            strCatFmt(
                request, "content-md5:%s\r\n",
                strZ(strNewEncode(encodingBase64, cryptoHashOne(hashTypeMd5, BUFSTRZ(param.content)))));
        }
    }

    // Add multipart content-type
    if (param.multiPart)
        strCatZ(request, "content-type:multipart/mixed; boundary=" HTTP_MULTIPART_BOUNDARY_INIT "\r\n");

    // Add date
    if (driver->sharedKey != NULL)
        strCatZ(request, "date:???, ?? ??? ???? ??:??:?? GMT\r\n");

    // Add host
    strCatFmt(request, "host:%s\r\n", strZ(hrnServerHost()));

    // Add range
    if (param.range != NULL)
        strCatFmt(request, "range:bytes=%s\r\n", param.range);

    // Add blob type
    if (param.blobType != NULL)
        strCatFmt(request, "x-ms-blob-type:%s\r\n", param.blobType);

    // Add tags
    if (param.tag != NULL)
        strCatFmt(request, "x-ms-tags:%s\r\n", param.tag);

    // Add version
    strCatZ(request, "x-ms-version:2024-08-04\r\n");

    // Complete headers
    strCatZ(request, "\r\n");

    // Add content
    if (param.content != NULL)
        strCatZ(request, param.content);

    hrnServerScriptExpect(write, request);
}

/***********************************************************************************************************************************
Helper to build test responses
***********************************************************************************************************************************/
typedef struct TestResponseParam
{
    VAR_PARAM_HEADER;
    unsigned int code;
    const char *header;
    const char *content;
    bool multiPart;
    const Variant *contentSize;
} TestResponseParam;

#define testResponseP(write, ...)                                                                                                  \
    testResponse(write, (TestResponseParam){VAR_PARAM_INIT, __VA_ARGS__})

static void
testResponse(IoWrite *write, TestResponseParam param)
{
    // Set code to 200 if not specified
    param.code = param.code == 0 ? 200 : param.code;

    // Output header and code
    String *response = strCatFmt(strNew(), "HTTP/1.1 %u ", param.code);

    // Add reason for some codes
    switch (param.code)
    {
        case 200:
            strCatZ(response, "OK");
            break;

        case 403:
            strCatZ(response, "Forbidden");
            break;
    }

    // End header
    strCatZ(response, "\r\n");

    // Headers
    if (param.header != NULL)
        strCatFmt(response, "%s\r\n", param.header);

    // Add multipart content-type
    if (param.multiPart)
        strCatZ(response, "content-type:multipart/mixed; boundary=" HTTP_MULTIPART_BOUNDARY_INIT "\r\n");

    // Content
    if (param.content != NULL)
    {
        strCatFmt(
            response,
            "content-length:%zu\r\n"
            "\r\n"
            "%s",
            param.contentSize != NULL ? varUInt(param.contentSize) : strlen(param.content), param.content);
    }
    else
        strCatZ(response, "\r\n");

    hrnServerScriptReply(write, response);
}

/***********************************************************************************************************************************
Test Run
***********************************************************************************************************************************/
static void
testRun(void)
{
    FUNCTION_HARNESS_VOID();

    // Set storage helper
    static const StorageHelper storageHelperList[] = {STORAGE_AZURE_HELPER, STORAGE_END_HELPER};
    storageHelperInit(storageHelperList);

    // *****************************************************************************************************************************
    if (testBegin("storageRepoGet()"))
    {
        // Test without the host option since that can't be run in a unit test without updating dns or /etc/hosts
        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("storage with default options");

        StringList *argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
        hrnCfgArgRawZ(argList, cfgOptRepoPath, "/repo");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
        hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
        hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SHARED);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        Storage *storage = NULL;
        TEST_ASSIGN(storage, storageRepoGet(0, false), "get repo storage");
        TEST_RESULT_STR_Z(storage->path, "/repo", "check path");
        TEST_RESULT_STR(((StorageAzure *)storageDriver(storage))->account, TEST_ACCOUNT_STR, "check account");
        TEST_RESULT_STR(((StorageAzure *)storageDriver(storage))->container, TEST_CONTAINER_STR, "check container");
        TEST_RESULT_STR(
            strNewEncode(encodingBase64, ((StorageAzure *)storageDriver(storage))->sharedKey), TEST_KEY_SHARED_STR, "check key");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->host, TEST_ACCOUNT ".blob.core.windows.net", "check host");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->pathPrefix, "/" TEST_CONTAINER, "check path prefix");
        TEST_RESULT_UINT(((StorageAzure *)storageDriver(storage))->blockSize, 4 * 1024 * 1024, "check block size");
        TEST_RESULT_BOOL(storageFeature(storage, storageFeaturePath), false, "check path feature");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("storage with host but force host-style uri");

        hrnCfgArgRawZ(argList, cfgOptRepoStorageHost, "https://test-host");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureUriStyle, "host");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        TEST_ASSIGN(storage, storageRepoGet(0, false), "get repo storage");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->host, TEST_ACCOUNT ".test-host", "check host");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->pathPrefix, "/" TEST_CONTAINER, "check path prefix");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("storage with https protocol, appended port, uristylepath");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
        hrnCfgArgRawZ(argList, cfgOptRepoPath, "/repo");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
        hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
        hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SHARED);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        hrnCfgArgRawZ(argList, cfgOptRepoStorageHost, "https://test-host:443");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureUriStyle, "path");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        TEST_ASSIGN(storage, storageRepoGet(0, false), "get repo storage");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->host, "test-host", "check host");
        TEST_RESULT_STR_Z(
            ((StorageAzure *)storageDriver(storage))->pathPrefix, "/" TEST_ACCOUNT "/" TEST_CONTAINER, "check path prefix");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("storage with no protocol, appended port, uristylepath");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
        hrnCfgArgRawZ(argList, cfgOptRepoPath, "/repo");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
        hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
        hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SHARED);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        hrnCfgArgRawZ(argList, cfgOptRepoStorageHost, "test-host:443");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureUriStyle, "path");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        TEST_ASSIGN(storage, storageRepoGet(0, false), "get repo storage");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->host, "test-host", "check host");
        TEST_RESULT_STR_Z(
            ((StorageAzure *)storageDriver(storage))->pathPrefix, "/" TEST_ACCOUNT "/" TEST_CONTAINER, "check path prefix");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("storage with https protocol, appended port, uristylehost");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
        hrnCfgArgRawZ(argList, cfgOptRepoPath, "/repo");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
        hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
        hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SHARED);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        hrnCfgArgRawZ(argList, cfgOptRepoStorageHost, "https://test-host:443");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureUriStyle, "host");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        TEST_ASSIGN(storage, storageRepoGet(0, false), "get repo storage");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->host, TEST_ACCOUNT ".test-host", "check host");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->pathPrefix, "/" TEST_CONTAINER, "check path prefix");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("storage with no protocol, appended port, uristylehost");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
        hrnCfgArgRawZ(argList, cfgOptRepoPath, "/repo");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
        hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
        hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SHARED);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        hrnCfgArgRawZ(argList, cfgOptRepoStorageHost, "test-host:443");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureUriStyle, "host");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        TEST_ASSIGN(storage, storageRepoGet(0, false), "get repo storage");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->host, TEST_ACCOUNT ".test-host", "check host");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->pathPrefix, "/" TEST_CONTAINER, "check path prefix");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("storage with no protocol, with appended port, default uristyle ");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
        hrnCfgArgRawZ(argList, cfgOptRepoPath, "/repo");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
        hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
        hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SHARED);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        hrnCfgArgRawZ(argList, cfgOptRepoStorageHost, "test-host:443");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        TEST_ASSIGN(storage, storageRepoGet(0, false), "get repo storage");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->host, "test-host", "check host");
        TEST_RESULT_STR_Z(
            ((StorageAzure *)storageDriver(storage))->pathPrefix, "/" TEST_ACCOUNT "/" TEST_CONTAINER, "check path prefix");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("storage with no protocol, specified port, uristylehost");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
        hrnCfgArgRawZ(argList, cfgOptRepoPath, "/repo");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
        hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
        hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SHARED);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        hrnCfgArgRawZ(argList, cfgOptRepoStorageHost, "test-host");
        hrnCfgArgRawFmt(argList, cfgOptRepoStoragePort, "%u", (const unsigned int) 443);
        hrnCfgArgRawZ(argList, cfgOptRepoAzureUriStyle, "host");
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        TEST_ASSIGN(storage, storageRepoGet(0, false), "get repo storage");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->host, TEST_ACCOUNT ".test-host", "check host");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->pathPrefix, "/" TEST_CONTAINER, "check path prefix");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("storage with no protocol, appended port, specified port");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
        hrnCfgArgRawZ(argList, cfgOptRepoPath, "/repo");
        hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
        hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
        hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SHARED);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        hrnCfgArgRawZ(argList, cfgOptRepoStorageHost, "test-host:8443");
        hrnCfgArgRawFmt(argList, cfgOptRepoStoragePort, "%u", (const unsigned int) 8443);
        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        TEST_ASSIGN(storage, storageRepoGet(0, false), "get repo storage");
        TEST_RESULT_STR_Z(((StorageAzure *)storageDriver(storage))->host, "test-host", "check host");
        TEST_RESULT_STR_Z(
            ((StorageAzure *)storageDriver(storage))->pathPrefix, "/" TEST_ACCOUNT "/" TEST_CONTAINER, "check path prefix");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("invalid shared key base64");

        argList = strLstNew();
        hrnCfgArgRawZ(argList, cfgOptStanza, "test");
        hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
        hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
        hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
        hrnCfgEnvRawZ(cfgOptRepoAzureKey, BOGUS_STR);

        HRN_CFG_LOAD(cfgCmdArchivePush, argList);

        TEST_ERROR(
            storageRepoGet(0, false), OptionInvalidValueError,
            "invalid value for 'repo1-azure-key' option: base64 size 5 is not evenly divisible by 4\n"
            "HINT: value must be valid base64 when 'repo1-azure-key-type = shared'.");
    }

    // *****************************************************************************************************************************
    if (testBegin("storageAzureAuth()"))
    {
        char logBuf[STACK_TRACE_PARAM_MAX];

        StorageAzure *storage = NULL;
        HttpHeader *header = NULL;
        const String *dateTime = STRDEF("Sun, 21 Jun 2020 12:46:19 GMT");

        TEST_ASSIGN(
            storage,
            (StorageAzure *)storageDriver(
                storageAzureNew(
                    STRDEF("/repo"), false, 0, NULL, TEST_CONTAINER_STR, TEST_ACCOUNT_STR, storageAzureKeyTypeShared,
                    TEST_KEY_SHARED_STR, NULL, NULL, NULL, NULL, 16, NULL, STRDEF("blob.core.windows.net"),
                    storageAzureUriStyleHost, 443, 1000, httpProtocolTypeHttps, true, NULL, NULL, 1, 0)),
            "new azure storage - shared key");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("minimal auth");

        header = httpHeaderAdd(httpHeaderNew(NULL), HTTP_HEADER_CONTENT_LENGTH_STR, ZERO_STR);

        TEST_RESULT_VOID(storageAzureAuth(storage, HTTP_VERB_GET_STR, STRDEF("/path"), NULL, dateTime, header, false), "auth");
        TEST_RESULT_VOID(FUNCTION_LOG_OBJECT_FORMAT(header, httpHeaderToLog, logBuf, sizeof(logBuf)), "httpHeaderToLog");
        TEST_RESULT_Z(
            logBuf,
            "{content-length: '0', host: 'account.blob.core.windows.net', date: 'Sun, 21 Jun 2020 12:46:19 GMT'"
            ", x-ms-version: '2024-08-04', authorization: 'SharedKey account:h9heYMD+ErrcIkJATG97G3L9gwom0TQYx/cEj4lAJG4='}",
            "check headers");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("auth with md5 and query");

        header = httpHeaderAdd(httpHeaderNew(NULL), HTTP_HEADER_CONTENT_LENGTH_STR, STRDEF("44"));
        httpHeaderAdd(header, HTTP_HEADER_CONTENT_MD5_STR, STRDEF("b64f49553d5c441652e95697a2c5949e"));

        HttpQuery *query = httpQueryAdd(httpQueryNewP(), STRDEF("a"), STRDEF("b"));

        TEST_RESULT_VOID(
            storageAzureAuth(storage, HTTP_VERB_GET_STR, STRDEF("/path/file"), query, dateTime, header, false), "auth");
        TEST_RESULT_VOID(FUNCTION_LOG_OBJECT_FORMAT(header, httpHeaderToLog, logBuf, sizeof(logBuf)), "httpHeaderToLog");
        TEST_RESULT_Z(
            logBuf,
            "{content-length: '44', content-md5: 'b64f49553d5c441652e95697a2c5949e', host: 'account.blob.core.windows.net'"
            ", date: 'Sun, 21 Jun 2020 12:46:19 GMT', x-ms-version: '2024-08-04'"
            ", authorization: 'SharedKey account:GrE62U88ziaAGq+chejwUKmaBOAsyj+QCjrykcE+O+c='}",
            "check headers");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("SAS auth");

        TEST_ASSIGN(
            storage,
            (StorageAzure *)storageDriver(
                storageAzureNew(
                    STRDEF("/repo"), false, 0, NULL, TEST_CONTAINER_STR, TEST_ACCOUNT_STR, storageAzureKeyTypeSas, TEST_KEY_SAS_STR,
                    NULL, NULL, NULL, NULL,
                    16, NULL, STRDEF("blob.core.usgovcloudapi.net"), storageAzureUriStyleHost, 443, 1000, httpProtocolTypeHttps,
                    true, NULL, NULL, 1, 0)),
            "new azure storage - sas key");

        query = httpQueryAdd(httpQueryNewP(), STRDEF("a"), STRDEF("b"));
        header = httpHeaderAdd(httpHeaderNew(NULL), HTTP_HEADER_CONTENT_LENGTH_STR, STRDEF("66"));

        TEST_RESULT_VOID(
            storageAzureAuth(storage, HTTP_VERB_GET_STR, STRDEF("/path/file"), query, dateTime, header, false), "auth");
        TEST_RESULT_VOID(FUNCTION_LOG_OBJECT_FORMAT(header, httpHeaderToLog, logBuf, sizeof(logBuf)), "httpHeaderToLog");
        TEST_RESULT_Z(
            logBuf, "{content-length: '66', host: 'account.blob.core.usgovcloudapi.net', x-ms-version: '2024-08-04'}",
            "check headers");
        TEST_RESULT_STR_Z(httpQueryRenderP(query), "a=b&sig=key", "check query");
    }

    // *****************************************************************************************************************************
    if (testBegin("StorageAzure, StorageReadAzure, and StorageWriteAzure with HTTPS"))
    {
        HRN_FORK_BEGIN()
        {
            const unsigned int testPort = hrnServerPortNext();
            const unsigned int testPortAuth = hrnServerPortNext();

            HRN_FORK_CHILD_BEGIN(.prefix = "azure server", .timeout = 5000)
            {
                TEST_RESULT_VOID(hrnServerRunP(HRN_FORK_CHILD_READ(), hrnServerProtocolTls, testPort), "azure server");
            }
            HRN_FORK_CHILD_END();

            HRN_FORK_CHILD_BEGIN(.prefix = "azure auth server", .timeout = 5000)
            {
                TEST_RESULT_VOID(hrnServerRunP(HRN_FORK_CHILD_READ(), hrnServerProtocolSocket, testPortAuth), "azure auth server");
            }
            HRN_FORK_CHILD_END();

            HRN_FORK_PARENT_BEGIN(.prefix = "azure client")
            {
                IoWrite *service = hrnServerScriptBegin(
                    ioFdWriteNewOpen(STRDEF("s3 client write"), HRN_FORK_PARENT_WRITE_FD(0), 2000));
                IoWrite *auth = hrnServerScriptBegin(
                    ioFdWriteNewOpen(STRDEF("azure auth client write"), HRN_FORK_PARENT_WRITE_FD(1), 2000));

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("test against local host with path-style URIs");

                StringList *argList = strLstNew();
                hrnCfgArgRawZ(argList, cfgOptStanza, "test");
                hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
                hrnCfgArgRawZ(argList, cfgOptRepoPath, "/");
                hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
                hrnCfgArgRawFmt(argList, cfgOptRepoStorageHost, "https://%s:%u", strZ(hrnServerHost()), testPort);
                hrnCfgArgRawBool(argList, cfgOptRepoStorageVerifyTls, TEST_IN_CONTAINER);
                hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
                hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SHARED);
                hrnCfgArgRawZ(argList, cfgOptRepoStorageTag, "Key1=Value1");
                hrnCfgArgRawZ(argList, cfgOptRepoStorageTag, " Key 2= Value 2");
                HRN_CFG_LOAD(cfgCmdArchivePush, argList);

                Storage *storage = NULL;
                TEST_ASSIGN(storage, storageRepoGet(0, true), "get repo storage");

                driver = (StorageAzure *)storageDriver(storage);
                TEST_RESULT_STR(driver->host, hrnServerHost(), "check host");
                TEST_RESULT_STR_Z(driver->pathPrefix, "/" TEST_ACCOUNT "/" TEST_CONTAINER, "check path prefix");
                TEST_RESULT_BOOL(driver->fileId == 0, false, "check file id");

                // Tests need the block size to be 16
                driver->blockSize = 16;

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("ignore missing file");

                hrnServerScriptAccept(service);
                testRequestP(service, HTTP_VERB_GET, "/fi%26le.txt");
                testResponseP(service, .code = 404);

                TEST_RESULT_PTR(
                    storageGetP(storageNewReadP(storage, STRDEF("fi&le.txt"), .ignoreMissing = true)), NULL, "get file");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("get file with retry");

                testRequestP(service, HTTP_VERB_GET, "/file.txt");
                testResponseP(service, .content = "12345678911234567892", .contentSize = VARUINT(30));

                hrnServerScriptClose(service);
                hrnServerScriptAccept(service);

                testRequestP(service, HTTP_VERB_GET, "/file.txt", .range = "20-");
                testResponseP(service, .content = "1234567893");

                const size_t ioBufferSizeDefault = ioBufferSize();
                ioBufferSizeSet(20);

                StorageReadMulti *readMulti;
                TEST_ASSIGN(readMulti, storageNewReadMultiP(storage), "new read multi");
                TEST_RESULT_VOID(
                    storageReadMultiAddP(readMulti, STRDEF("file.txt"), .offset = 0, .limit = NULL), "add read");
                TEST_RESULT_VOID(ioReadOpen(storageReadMultiIo(readMulti)), "open read");

                Buffer *buffer = bufNew(256);
                TEST_RESULT_VOID(ioRead(storageReadMultiIo(readMulti), buffer), "read");
                TEST_RESULT_STR_Z(strNewBuf(buffer), "123456789112345678921234567893", "check read");
                TEST_RESULT_VOID(ioReadClose(storageReadMultiIo(readMulti)), "close read");

                ioBufferSizeSet(ioBufferSizeDefault);

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("get file with retry and ranges");

                testRequestP(service, HTTP_VERB_GET, "/file.txt", .range = "1-29");
                testResponseP(service, .content = "12345678901234567890X", .contentSize = VARUINT(30));

                hrnServerScriptAbort(service);
                hrnServerScriptAccept(service);

                testRequestP(service, HTTP_VERB_GET, "/file.txt", .range = "21-29");
                testResponseP(service, .content = "ABCDEFG-");

                testRequestP(service, HTTP_VERB_GET, "/file.txt", .range = "35-37");
                testResponseP(service, .content = "YY-");

                testRequestP(service, HTTP_VERB_GET, "/file.txt", .range = "50-85");
                testResponseP(service, .content = "ZZZ-!!M-S-!!01234567890123456789-!T-");

                testRequestP(service, HTTP_VERB_GET, "/file2.txt");
                testResponseP(service, .content = "X");

                ioBufferSizeSet(20);

                TEST_ASSIGN(readMulti, storageReadMultiNew(storage, 0, 2), "new read multi");
                TEST_RESULT_VOID(
                    storageReadMultiAddP(readMulti, STRDEF("file.txt"), .offset = 1, .limit = VARUINT64(20)), "add read");
                TEST_RESULT_VOID(
                    storageReadMultiAddP(readMulti, STRDEF("file.txt"), .offset = 21, .limit = VARUINT64(9)), "add read");
                TEST_RESULT_VOID(
                    storageReadMultiAddP(readMulti, STRDEF("file.txt"), .offset = 35, .limit = VARUINT64(3)), "add read");
                TEST_RESULT_VOID(
                    storageReadMultiAddP(readMulti, STRDEF("file.txt"), .offset = 50, .limit = VARUINT64(4)), "add read");
                TEST_RESULT_VOID(
                    storageReadMultiAddP(readMulti, STRDEF("file.txt"), .offset = 56, .limit = VARUINT64(2)), "add read");
                TEST_RESULT_VOID(
                    storageReadMultiAddP(readMulti, STRDEF("file.txt"), .offset = 58, .limit = VARUINT64(2)), "add read");
                TEST_RESULT_VOID(
                    storageReadMultiAddP(readMulti, STRDEF("file.txt"), .offset = 62, .limit = VARUINT64(21)), "add read");
                TEST_RESULT_VOID(
                    storageReadMultiAddP(readMulti, STRDEF("file.txt"), .offset = 84, .limit = VARUINT64(2)), "add read");
                TEST_RESULT_VOID(storageReadMultiAddP(readMulti, STRDEF("file2.txt")), "add read");
                TEST_RESULT_VOID(ioReadOpen(storageReadMultiIo(readMulti)), "open read");

                buffer = bufNew(256);
                TEST_RESULT_VOID(ioRead(storageReadMultiIo(readMulti), buffer), "read");
                TEST_RESULT_STR_Z(
                    strNewBuf(buffer), "12345678901234567890ABCDEFG-YY-ZZZ-M-S-01234567890123456789-T-X", "check read");
                TEST_RESULT_VOID(ioReadClose(storageReadMultiIo(readMulti)), "close read");

                ioBufferSizeSet(ioBufferSizeDefault);

                // Close to reset buffer size
                hrnServerScriptClose(service);
                hrnServerScriptAccept(service);

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("get zero-length file");

                testRequestP(service, HTTP_VERB_GET, "/file0.txt");
                testResponseP(service);

                TEST_RESULT_STR_Z(
                    strNewBuf(storageGetP(storageNewReadP(storage, STRDEF("file0.txt")))), "", "get zero-length file");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("non-404 error");

                testRequestP(service, HTTP_VERB_GET, "/file.txt");
                testResponseP(service, .code = 303, .content = "CONTENT");

                StorageRead *read = NULL;
                TEST_ASSIGN(read, storageNewReadP(storage, STRDEF("file.txt"), .ignoreMissing = true), "new read file");
                TEST_RESULT_BOOL(storageReadIgnoreMissing(read), true, "check ignore missing");
                TEST_RESULT_STR_Z(storageReadName(read), "/file.txt", "check name");

                TEST_ERROR_FMT(
                    ioReadOpen(storageReadIo(read)), ProtocolError,
                    "HTTP request failed with 303:\n"
                    "*** Path/Query ***:\n"
                    "GET /account/container/file.txt\n"
                    "*** Request Headers ***:\n"
                    "authorization: <redacted>\n"
                    "content-length: 0\n"
                    "date: <redacted>\n"
                    "host: %s\n"
                    "x-ms-version: 2024-08-04\n"
                    "*** Response Headers ***:\n"
                    "content-length: 7\n"
                    "*** Response Content ***:\n"
                    "CONTENT",
                    strZ(hrnServerHost()));

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("write error");

                testRequestP(
                    service, HTTP_VERB_PUT, "/file.txt", .blobType = "BlockBlob", .content = "ABCD",
                    .tag = "%20Key%202=%20Value%202&Key1=Value1");
                testResponseP(service, .code = 403);

                TEST_ERROR_FMT(
                    storagePutP(storageNewWriteP(storage, STRDEF("file.txt")), BUFSTRDEF("ABCD")), ProtocolError,
                    "HTTP request failed with 403 (Forbidden):\n"
                    "*** Path/Query ***:\n"
                    "PUT /account/container/file.txt\n"
                    "*** Request Headers ***:\n"
                    "authorization: <redacted>\n"
                    "content-length: 4\n"
                    "content-md5: ywjKSnu1+Wg8GRM6hIcspw==\n"
                    "date: <redacted>\n"
                    "host: %s\n"
                    "x-ms-blob-type: BlockBlob\n"
                    "x-ms-tags: %%20Key%%202=%%20Value%%202&Key1=Value1\n"
                    "x-ms-version: 2024-08-04",
                    strZ(hrnServerHost()));

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("write file in one part (with retry)");

                testRequestP(
                    service, HTTP_VERB_PUT, "/file.txt", .blobType = "BlockBlob", .content = "ABCD",
                    .tag = "%20Key%202=%20Value%202&Key1=Value1");
                testResponseP(service, .code = 503);
                testRequestP(
                    service, HTTP_VERB_PUT, "/file.txt", .blobType = "BlockBlob", .content = "ABCD",
                    .tag = "%20Key%202=%20Value%202&Key1=Value1");
                testResponseP(service);

                StorageWrite *write = NULL;
                TEST_ASSIGN(write, storageNewWriteP(storage, STRDEF("file.txt")), "new write");
                TEST_RESULT_VOID(storagePutP(write, BUFSTRDEF("ABCD")), "write");

                TEST_RESULT_BOOL(storageWriteAtomic(write), true, "write is atomic");
                TEST_RESULT_BOOL(storageWriteCreatePath(write), true, "path will be created");
                TEST_RESULT_UINT(storageWriteModeFile(write), 0, "file mode is 0");
                TEST_RESULT_UINT(storageWriteModePath(write), 0, "path mode is 0");
                TEST_RESULT_STR_Z(storageWriteName(write), "/file.txt", "check file name");
                TEST_RESULT_BOOL(storageWriteSyncFile(write), true, "file is synced");
                TEST_RESULT_BOOL(storageWriteSyncPath(write), true, "path is synced");
                TEST_RESULT_BOOL(storageWriteTruncate(write), true, "file will be truncated");

                TEST_RESULT_VOID(storageWriteAzureClose(write->driver), "close file again");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("write zero-length file");

                testRequestP(
                    service, HTTP_VERB_PUT, "/file.txt", .blobType = "BlockBlob", .content = "",
                    .tag = "%20Key%202=%20Value%202&Key1=Value1");
                testResponseP(service);

                TEST_ASSIGN(write, storageNewWriteP(storage, STRDEF("file.txt")), "new write");
                TEST_RESULT_VOID(storagePutP(write, NULL), "write");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("write file in chunks with nothing left over on close");

                testRequestP(
                    service, HTTP_VERB_PUT, "/file.txt?blockid=0AAAAAAACCCCCCCCx0000000&comp=block", .content = "1234567890123456");
                testResponseP(service);

                testRequestP(
                    service, HTTP_VERB_PUT, "/file.txt?blockid=0AAAAAAACCCCCCCCx0000001&comp=block", .content = "7890123456789012");
                testResponseP(service);

                testRequestP(
                    service, HTTP_VERB_PUT, "/file.txt?comp=blocklist",
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                        "<BlockList>"
                        "<Uncommitted>0AAAAAAACCCCCCCCx0000000</Uncommitted>"
                        "<Uncommitted>0AAAAAAACCCCCCCCx0000001</Uncommitted>"
                        "</BlockList>\n",
                    .tag = "%20Key%202=%20Value%202&Key1=Value1");
                testResponseP(service);

                // Test needs a predictable file id
                driver->fileId = 0x0AAAAAAACCCCCCCC;

                TEST_ASSIGN(write, storageNewWriteP(storage, STRDEF("file.txt")), "new write");
                TEST_RESULT_VOID(storagePutP(write, BUFSTRDEF("12345678901234567890123456789012")), "write");

                // Stop writing tags
                driver->tag = NULL;

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("info for / does not exist");

                TEST_RESULT_BOOL(storageInfoP(storage, NULL, .ignoreMissing = true).exists, false, "info for /");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("remove files with shared key batched one per request");

                // Force one delete per batch to exercise the deleteMax flush with shared-key signed sub-requests
                driver->deleteMax = 1;

                testRequestP(service, HTTP_VERB_GET, "?comp=list&prefix=path%2F&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>path/test1.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <Blob>"
                        "            <Name>path/test2.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                testRequestP(
                    service, HTTP_VERB_POST, "?comp=batch&restype=container", .multiPart = true,
                    .content =
                        "--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "Content-Type: application/http\r\n"
                        "Content-Transfer-Encoding: binary\r\n"
                        "Content-ID: 0\r\n"
                        "\r\n"
                        "DELETE /account/container/path/test1.txt HTTP/1.1\r\n"
                        "authorization: SharedKey account:????????????????????????????????????????????\r\n"
                        "content-length: 0\r\n"
                        "date: ???, ?? ??? ???? ??:??:?? GMT\r\n"
                        "\r\n\r\n"
                        "--" HTTP_MULTIPART_BOUNDARY_INIT "--\r\n");
                testResponseP(
                    service, .multiPart = true,
                    .content =
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "content-type:application/http\r\n"
                        "content-id:0\r\n"
                        "\r\n"
                        "HTTP/1.1 202 Accepted\r\n\r\n"
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "--\r\n");

                testRequestP(
                    service, HTTP_VERB_POST, "?comp=batch&restype=container", .multiPart = true,
                    .content =
                        "--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "Content-Type: application/http\r\n"
                        "Content-Transfer-Encoding: binary\r\n"
                        "Content-ID: 0\r\n"
                        "\r\n"
                        "DELETE /account/container/path/test2.txt HTTP/1.1\r\n"
                        "authorization: SharedKey account:????????????????????????????????????????????\r\n"
                        "content-length: 0\r\n"
                        "date: ???, ?? ??? ???? ??:??:?? GMT\r\n"
                        "\r\n\r\n"
                        "--" HTTP_MULTIPART_BOUNDARY_INIT "--\r\n");
                testResponseP(
                    service, .multiPart = true,
                    .content =
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "content-type:application/http\r\n"
                        "content-id:0\r\n"
                        "\r\n"
                        "HTTP/1.1 202 Accepted\r\n\r\n"
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "--\r\n");

                TEST_RESULT_VOID(storagePathRemoveP(storage, STRDEF("/path"), .recurse = true), "remove");

                driver->deleteMax = STORAGE_AZURE_DELETE_MAX;

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("switch to managed identity");

                argList = strLstNew();
                hrnCfgArgRawZ(argList, cfgOptStanza, "test");
                hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
                hrnCfgArgRawZ(argList, cfgOptRepoPath, "/");
                hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
                hrnCfgArgRawFmt(argList, cfgOptRepoStorageHost, "%s:%u", strZ(hrnServerHost()), testPort);
                hrnCfgArgRawBool(argList, cfgOptRepoStorageVerifyTls, TEST_IN_CONTAINER);
                hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
                hrnCfgEnvRawZ(cfgOptRepoAzureKeyType, "auto");
                HRN_CFG_LOAD(cfgCmdArchivePush, argList);
                hrnCfgEnvRemoveRaw(cfgOptRepoAzureKeyType);

                TEST_ASSIGN(storage, storageRepoGet(0, true), "get repo storage");
                driver = (StorageAzure *)storageDriver(storage);

                // Override cred http client to point to our test server
                // Note: In real usage, this would connect to 169.254.169.254:80, but for testing we use our mock server
                driver->credHttpClient = httpClientNew(sckClientNew(hrnServerHost(), testPortAuth, 1000, 1000), 1000);

                // Update credHost to match test server host since we're using a mock server
                driver->credHost = hrnServerHost();

                hrnServerScriptAccept(service);

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("managed Identity token fetch error");

                hrnServerScriptAccept(auth);

                // Mock error response from metadata endpoint
                String *credRequest = strCatFmt(
                    strNew(),
                    "GET /metadata/identity/oauth2/token?api-version=2018-02-01&resource=https%%3A%%2F%%2F%s HTTP/1.1\r\n"
                    "user-agent:" PROJECT_NAME "/" PROJECT_VERSION "\r\n"
                    "Metadata:true\r\n"
                    "content-length:0\r\n"
                    "host:%s\r\n",
                    strZ(hrnServerHost()), strZ(hrnServerHost()));
                hrnServerScriptExpect(auth, credRequest);

                testResponseP(auth, .code = 403, .content = "");
                hrnServerScriptClose(auth);

                TEST_ERROR_FMT(
                    storageInfoP(storage, STRDEF("BOGUS"), .ignoreMissing = true), ProtocolError,
                    "HTTP request failed with 403 (Forbidden):\n"
                    "*** Path/Query ***:\n"
                    "GET /metadata/identity/oauth2/token?api-version=2018-02-01&resource="
                    "https%%3A%%2F%%2F%s\n"
                    "*** Request Headers ***:\n"
                    "Metadata: true\n"
                    "content-length: 0\n"
                    "host: %s\n"
                    "*** Response Headers ***:\n"
                    "content-length: 0",
                    strZ(hrnServerHost()), strZ(hrnServerHost()));

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("info for missing file");

                // Check initial credential settings
                TEST_RESULT_STR_Z(driver->accessToken, "", "check access token value not set");
                TEST_RESULT_INT(driver->accessTokenExpirationTime, 0, "check expiration time not set");

                // Get managed identity credentials
                hrnServerScriptAccept(auth);
                hrnServerScriptExpect(auth, credRequest);
                testResponseP(auth, .content = "{\"access_token\":\"" TEST_ACCESS_TOKEN "\",\"expires_in\":\"3600\"}");

                // Info for missing file
                testRequestP(service, HTTP_VERB_HEAD, "/BOGUS");
                testResponseP(service, .code = 404);

                TEST_RESULT_BOOL(
                    storageInfoP(storage, STRDEF("BOGUS"), .ignoreMissing = true).exists, false, "file does not exist");

                // Check credential settings after auth (time is a bit imprecise since it is changing but verifies the range)
                TEST_RESULT_STR_Z(driver->accessToken, TEST_ACCESS_TOKEN, "check access token value");
                TEST_RESULT_BOOL(driver->accessTokenExpirationTime > time(NULL), true, "check expiration time min");
                TEST_RESULT_BOOL(driver->accessTokenExpirationTime < time(NULL) + 3600, true, "check expiration time max");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("info for file");

                testRequestP(service, HTTP_VERB_HEAD, "/subdir/file1.txt");
                testResponseP(service, .header = "content-length:9999\r\nLast-Modified: Wed, 21 Oct 2015 07:28:00 GMT");

                StorageInfo info;
                TEST_ASSIGN(info, storageInfoP(storage, STRDEF("subdir/file1.txt")), "file exists");
                TEST_RESULT_BOOL(info.exists, true, "check exists");
                TEST_RESULT_UINT(info.type, storageTypeFile, "check type");
                TEST_RESULT_UINT(info.size, 9999, "check exists");
                TEST_RESULT_INT(info.timeModified, 1445412480, "check time");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("info check existence only");

                testRequestP(service, HTTP_VERB_HEAD, "/subdir/file2.txt");
                testResponseP(service, .header = "content-length:777\r\nLast-Modified: Wed, 22 Oct 2015 07:28:00 GMT");

                TEST_ASSIGN(
                    info, storageInfoP(storage, STRDEF("subdir/file2.txt"), .level = storageInfoLevelExists), "file exists");
                TEST_RESULT_BOOL(info.exists, true, "check exists");
                TEST_RESULT_UINT(info.type, storageTypeFile, "check type");
                TEST_RESULT_UINT(info.size, 0, "check exists");
                TEST_RESULT_INT(info.timeModified, 0, "check time");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("list basic level");

                testRequestP(service, HTTP_VERB_GET, "?comp=list&delimiter=%2F&prefix=path%2Fto%2F&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>path/to/test_file</Name>"
                        "            <Properties>"
                        "                <Last-Modified>Mon, 12 Oct 2009 17:50:30 GMT</Last-Modified>"
                        "                <Content-Length>787</Content-Length>"
                        "            </Properties>"
                        "        </Blob>"
                        "        <BlobPrefix>"
                        "           <Name>path/to/test_path/</Name>"
                        "       </BlobPrefix>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                TEST_ERROR(
                    storageNewItrP(storage, STRDEF("/"), .errorOnMissing = true), AssertError,
                    "assertion '!param.errorOnMissing || storageFeature(this, storageFeaturePath)' failed");

                TEST_STORAGE_LIST(
                    storage, "/path/to",
                    "test_file {s=787, t=1255369830}\n"
                    "test_path/\n",
                    .level = storageInfoLevelBasic, .noRecurse = true);

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("list exists level");

                testRequestP(service, HTTP_VERB_GET, "?comp=list&delimiter=%2F&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>test1.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <BlobPrefix>"
                        "            <Name>path1/</Name>"
                        "        </BlobPrefix>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                TEST_STORAGE_LIST(
                    storage, "/",
                    "path1/\n"
                    "test1.txt\n",
                    .noRecurse = true);

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("list a file in root with expression");

                testRequestP(service, HTTP_VERB_GET, "?comp=list&delimiter=%2F&prefix=test&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>test1.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                TEST_STORAGE_LIST(
                    storage, "/",
                    "test1.txt\n",
                    .noRecurse = true, .expression = "^test.*$");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("list files with continuation");

                testRequestP(service, HTTP_VERB_GET, "?comp=list&delimiter=%2F&prefix=path%2Fto%2F&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>path/to/test1.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <Blob>"
                        "            <Name>path/to/test2.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <BlobPrefix>"
                        "            <Name>path/to/path1/</Name>"
                        "        </BlobPrefix>"
                        "    </Blobs>"
                        "    <NextMarker>ueGcxLPRx1Tr</NextMarker>"
                        "</EnumerationResults>");

                testRequestP(
                    service, HTTP_VERB_GET, "?comp=list&delimiter=%2F&marker=ueGcxLPRx1Tr&prefix=path%2Fto%2F&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>path/to/test3.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <BlobPrefix>"
                        "            <Name>path/to/path2/</Name>"
                        "        </BlobPrefix>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                TEST_STORAGE_LIST(
                    storage, "/path/to",
                    "path1/\n"
                    "path2/\n"
                    "test1.txt\n"
                    "test2.txt\n"
                    "test3.txt\n",
                    .noRecurse = true);

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("list files with expression");

                testRequestP(service, HTTP_VERB_GET, "?comp=list&delimiter=%2F&prefix=path%2Fto%2Ftest&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>path/to/test1.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <Blob>"
                        "            <Name>path/to/test2.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <Blob>"
                        "            <Name>path/to/test3.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <BlobPrefix>"
                        "            <Name>path/to/test1.path/</Name>"
                        "        </BlobPrefix>"
                        "        <BlobPrefix>"
                        "            <Name>path/to/test2.path/</Name>"
                        "        </BlobPrefix>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                TEST_STORAGE_LIST(
                    storage, "/path/to",
                    "test1.path\n"
                    "test1.txt\n"
                    "test3.txt\n",
                    .level = storageInfoLevelExists, .noRecurse = true, .expression = "^test(1|3)");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("switch to SAS auth");

                hrnServerScriptClose(service);

                hrnCfgArgRawZ(argList, cfgOptRepoAzureKeyType, "sas");
                hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SAS);
                HRN_CFG_LOAD(cfgCmdArchivePush, argList);

                TEST_ASSIGN(storage, storageRepoGet(0, true), "get repo storage");

                driver = (StorageAzure *)storageDriver(storage);
                TEST_RESULT_PTR_NE(driver->sasKey, NULL, "check sas key");

                hrnServerScriptAccept(service);

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("remove file");

                testRequestP(service, HTTP_VERB_DELETE, "/path/to/test.txt");
                testResponseP(service);

                TEST_RESULT_VOID(storageRemoveP(storage, STRDEF("/path/to/test.txt")), "remove");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("remove missing file");

                testRequestP(service, HTTP_VERB_DELETE, "/path/to/missing.txt");
                testResponseP(service, .code = 404);

                TEST_RESULT_VOID(storageRemoveP(storage, STRDEF("/path/to/missing.txt")), "remove");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("remove files error to check redacted sig");

                testRequestP(service, HTTP_VERB_GET, "?comp=list&restype=container");
                testResponseP(service, .code = 403);

                TEST_ERROR_FMT(
                    storagePathRemoveP(storage, STRDEF("/"), .recurse = true), ProtocolError,
                    "HTTP request failed with 403 (Forbidden):\n"
                    "*** Path/Query ***:\n"
                    "GET /account/container?comp=list&restype=container&sig=<redacted>\n"
                    "*** Request Headers ***:\n"
                    "content-length: 0\n"
                    "host: %s\n"
                    "x-ms-version: 2024-08-04",
                    strZ(hrnServerHost()));

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("remove files from root");

                testRequestP(service, HTTP_VERB_GET, "?comp=list&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>test1.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <Blob>"
                        "            <Name>path1/xxx.zzz</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <Blob>"
                        "            <Name>path2/file2</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <BlobPrefix>"
                        "            <Name>not-deleted/</Name>"
                        "        </BlobPrefix>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                testRequestP(
                    service, HTTP_VERB_POST, "?comp=batch&restype=container", .multiPart = true,
                    .content =
                        "--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "Content-Type: application/http\r\n"
                        "Content-Transfer-Encoding: binary\r\n"
                        "Content-ID: 0\r\n"
                        "\r\n"
                        "DELETE /account/container/test1.txt?sig=key HTTP/1.1\r\n"
                        "content-length: 0\r\n"
                        "\r\n"
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "Content-Type: application/http\r\n"
                        "Content-Transfer-Encoding: binary\r\n"
                        "Content-ID: 1\r\n"
                        "\r\n"
                        "DELETE /account/container/path1/xxx.zzz?sig=key HTTP/1.1\r\n"
                        "content-length: 0\r\n"
                        "\r\n"
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "Content-Type: application/http\r\n"
                        "Content-Transfer-Encoding: binary\r\n"
                        "Content-ID: 2\r\n"
                        "\r\n"
                        "DELETE /account/container/path2/file2?sig=key HTTP/1.1\r\n"
                        "content-length: 0\r\n"
                        "\r\n\r\n"
                        "--" HTTP_MULTIPART_BOUNDARY_INIT "--\r\n");
                testResponseP(
                    service, .multiPart = true,
                    .content =
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "content-type:application/http\r\n"
                        "content-id:0\r\n"
                        "\r\n"
                        "HTTP/1.1 404 Missing\r\n\r\n"
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "content-type:application/http\r\n"
                        "content-id:1\r\n"
                        "\r\n"
                        "HTTP/1.1 200 OK\r\n\r\n"
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "content-type:application/http\r\n"
                        // No content-id on the error part (as Azure omits it on some errors) to verify the retry maps by position
                        "\r\n"
                        "HTTP/1.1 300 Error\r\n\r\n"
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "--\r\n");

                testRequestP(service, HTTP_VERB_DELETE, "/path2/file2");
                testResponseP(service);

                TEST_RESULT_VOID(storagePathRemoveP(storage, STRDEF("/"), .recurse = true), "remove");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("remove files from path when the entire batch is rejected");

                testRequestP(service, HTTP_VERB_GET, "?comp=list&prefix=path%2F&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>path/test1.txt</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <Blob>"
                        "            <Name>path/path1/xxx.zzz</Name>"
                        "            <Properties/>"
                        "        </Blob>"
                        "        <BlobPrefix>"
                        "            <Name>path/not-deleted/</Name>"
                        "        </BlobPrefix>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                testRequestP(
                    service, HTTP_VERB_POST, "?comp=batch&restype=container", .multiPart = true,
                    .content =
                        "--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "Content-Type: application/http\r\n"
                        "Content-Transfer-Encoding: binary\r\n"
                        "Content-ID: 0\r\n"
                        "\r\n"
                        "DELETE /account/container/path/test1.txt?sig=key HTTP/1.1\r\n"
                        "content-length: 0\r\n"
                        "\r\n"
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "Content-Type: application/http\r\n"
                        "Content-Transfer-Encoding: binary\r\n"
                        "Content-ID: 1\r\n"
                        "\r\n"
                        "DELETE /account/container/path/path1/xxx.zzz?sig=key HTTP/1.1\r\n"
                        "content-length: 0\r\n"
                        "\r\n\r\n"
                        "--" HTTP_MULTIPART_BOUNDARY_INIT "--\r\n");
                // Reject the entire batch as Azure does when it is unable to parse the request, i.e. a single error part with no
                // content-id for all the sub-requests. The first sub-request is retried because its part reports an error and the
                // rest are retried because they have no part at all.
                testResponseP(
                    service, .multiPart = true,
                    .content =
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "\r\n"
                        "content-type:application/http\r\n"
                        "\r\n"
                        "HTTP/1.1 400 One of the request inputs is not valid.\r\n"
                        "x-ms-error-code:InvalidInput\r\n\r\n"
                        "\r\n--" HTTP_MULTIPART_BOUNDARY_INIT "--\r\n");

                testRequestP(service, HTTP_VERB_DELETE, "/path/test1.txt");
                testResponseP(service);
                testRequestP(service, HTTP_VERB_DELETE, "/path/path1/xxx.zzz");
                testResponseP(service);

                TEST_RESULT_VOID(storagePathRemoveP(storage, STRDEF("/path"), .recurse = true), "remove");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("remove files in empty subpath (nothing to do)");

                testRequestP(service, HTTP_VERB_GET, "?comp=list&prefix=path%2F&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                TEST_RESULT_VOID(storagePathRemoveP(storage, STRDEF("/path"), .recurse = true), "remove");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("switch to time limited");

                hrnServerScriptClose(service);

                hrnCfgArgRawZ(argList, cfgOptPgPath, "/pg1");
                hrnCfgArgRawZ(argList, cfgOptRepo, "1");
                hrnCfgArgRawZ(argList, cfgOptRepoTargetTime, "2024-08-04 02:54:09+00");
                HRN_CFG_LOAD(cfgCmdArchiveGet, argList);

                TEST_ASSIGN(storage, storageRepoGet(0, false), "get repo storage");

                hrnServerScriptAccept(service);

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("list with time limit");

                testRequestP(
                    service, HTTP_VERB_GET, "?comp=list&delimiter=%2F&include=versions&prefix=path%2Fto%2F&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>path/to/test1.txt</Name>"
                        "            <VersionId>2008-10-12T17:50:30.0000000Z</VersionId>"
                        "            <Properties>"
                        "                <Last-Modified>Mon, 12 Oct 2008 17:50:30 GMT</Last-Modified>"
                        "                <Content-Length>787</Content-Length>"
                        "            </Properties>"
                        "        </Blob>"
                        "        <BlobPrefix>"
                        "            <Name>path/to/path1/</Name>"
                        "        </BlobPrefix>"
                        "    </Blobs>"
                        "    <NextMarker>ueGcxLPRx1Tr</NextMarker>"
                        "</EnumerationResults>");

                testRequestP(
                    service, HTTP_VERB_GET,
                    "?comp=list&delimiter=%2F&include=versions&marker=ueGcxLPRx1Tr&prefix=path%2Fto%2F&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>path/to/test1.txt</Name>"
                        "            <VersionId>2009-10-12T17:50:30.0000000Z</VersionId>"
                        "            <Properties>"
                        "                <Last-Modified>Mon, 12 Oct 2009 17:50:30 GMT</Last-Modified>"
                        "                <Content-Length>787</Content-Length>"
                        "            </Properties>"
                        "        </Blob>"
                        "        <Blob>"
                        "            <Name>path/to/test1.txt</Name>"
                        "            <Properties>"
                        "                <Last-Modified>Mon, 12 Oct 2025 17:50:30 GMT</Last-Modified>"
                        "            </Properties>"
                        "        </Blob>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                TEST_STORAGE_LIST(
                    storage, "/path/to",
                    "path1/\n"
                    "test1.txt {s=787, t=1760291430, v=2009-10-12T17:50:30.0000000Z}\n",
                    .level = storageInfoLevelBasic, .noRecurse = true);

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("get file with time limit");

                testRequestP(
                    service, HTTP_VERB_GET, "?comp=list&delimiter=%2F&include=versions&restype=container");
                testResponseP(
                    service,
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
                        "<EnumerationResults>"
                        "    <Blobs>"
                        "        <Blob>"
                        "            <Name>file.txt</Name>"
                        "            <VersionId>2009-10-12T17:50:30.0000000Z</VersionId>"
                        "            <Properties>"
                        "                <Last-Modified>Mon, 12 Oct 2009 17:50:30 GMT</Last-Modified>"
                        "                <Content-Length>787</Content-Length>"
                        "            </Properties>"
                        "        </Blob>"
                        "    </Blobs>"
                        "    <NextMarker/>"
                        "</EnumerationResults>");

                testRequestP(service, HTTP_VERB_GET, "/file.txt?versionid=2009-10-12T17%3A50%3A30.0000000Z");
                testResponseP(service, .content = "123456");

                TEST_RESULT_STR_Z(strNewBuf(storageGetP(storageNewReadP(storage, STRDEF("file.txt")))), "123456", "get file");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("get missing file with time limit");

                TEST_RESULT_PTR(
                    storageGetP(storageNewReadP(storage, STRDEF("missing_file"), .ignoreMissing = true)), NULL, "missing file");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("switch to web-id auth");

                hrnServerScriptClose(service);

                #define TEST_SERVICE_TENANT_ID                      "tenant1234"
                #define TEST_SERVICE_CLIENT_ID                      "client1234"
                // {uncrustify_off - comment inside string}
                #define TEST_SERVICE_AUTHORITY_HOST                 "https://login.microsoftonline.com/"
                // {uncrustify_on}
                #define TEST_SERVICE_TOKEN                          "token1234"
                #define TEST_SERVICE_TOKEN_FILE                     TEST_PATH "/web-id-token"

                HRN_STORAGE_PUT_Z(storagePosixNewP(TEST_PATH_STR, .write = true), TEST_SERVICE_TOKEN_FILE, TEST_SERVICE_TOKEN);

                argList = strLstNew();
                hrnCfgArgRawZ(argList, cfgOptStanza, "test");
                hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
                hrnCfgArgRawZ(argList, cfgOptRepoPath, "/");
                hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
                hrnCfgArgRawFmt(argList, cfgOptRepoStorageHost, "%s:%u", strZ(hrnServerHost()), testPort);
                hrnCfgArgRawBool(argList, cfgOptRepoStorageVerifyTls, TEST_IN_CONTAINER);
                hrnCfgEnvRawZ(cfgOptRepoAzureKeyType, "web-id");
                HRN_CFG_LOAD(cfgCmdArchivePush, argList);
                hrnCfgEnvRemoveRaw(cfgOptRepoAzureKeyType);

                // Initialization should fail until all env variables are set.
                TEST_ERROR(
                    storageRepoGet(0, true), OptionInvalidError,
                    "option 'repo1-azure-key-type' is 'web-id' but some of 'AZURE_TENANT_ID', 'AZURE_CLIENT_ID', " \
                    "'AZURE_AUTHORITY_HOST' and 'AZURE_FEDERATED_TOKEN_FILE' are not set");

                setenv("AZURE_TENANT_ID", TEST_SERVICE_TENANT_ID, true);
                TEST_ERROR(
                    storageRepoGet(0, true), OptionInvalidError,
                    "option 'repo1-azure-key-type' is 'web-id' but some of 'AZURE_TENANT_ID', 'AZURE_CLIENT_ID', " \
                    "'AZURE_AUTHORITY_HOST' and 'AZURE_FEDERATED_TOKEN_FILE' are not set");

                setenv("AZURE_CLIENT_ID", TEST_SERVICE_CLIENT_ID, true);
                TEST_ERROR(
                    storageRepoGet(0, true), OptionInvalidError,
                    "option 'repo1-azure-key-type' is 'web-id' but some of 'AZURE_TENANT_ID', 'AZURE_CLIENT_ID', " \
                    "'AZURE_AUTHORITY_HOST' and 'AZURE_FEDERATED_TOKEN_FILE' are not set");

                setenv("AZURE_AUTHORITY_HOST", TEST_SERVICE_AUTHORITY_HOST, true);
                TEST_ERROR(
                    storageRepoGet(0, true), OptionInvalidError,
                    "option 'repo1-azure-key-type' is 'web-id' but some of 'AZURE_TENANT_ID', 'AZURE_CLIENT_ID', " \
                    "'AZURE_AUTHORITY_HOST' and 'AZURE_FEDERATED_TOKEN_FILE' are not set");

                setenv("AZURE_FEDERATED_TOKEN_FILE", TEST_SERVICE_TOKEN_FILE, true);

                storage = storageRepoGet(0, true);
                driver = (StorageAzure *)storageDriver(storage);

                TEST_RESULT_STR_Z(driver->tenantId, TEST_SERVICE_TENANT_ID, "check tenant_id");
                TEST_RESULT_STR_Z(driver->clientId, TEST_SERVICE_CLIENT_ID, "check client_id");
                TEST_RESULT_STR_Z(driver->federatedTokenFile, TEST_SERVICE_TOKEN_FILE, "check token file");
                TEST_RESULT_STR_Z(driver->credHost, "login.microsoftonline.com", "check cred_host");

                // Override cred http client to point to our test server
                driver->credHttpClient = httpClientNew(sckClientNew(hrnServerHost(), testPortAuth, 1000, 1000), 1000);
                driver->credHost = hrnServerHost();

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("web-id token fetch error");

                hrnServerScriptAccept(auth);

                credRequest = strCatFmt(
                    strNew(),
                    "POST /%s/oauth2/v2.0/token HTTP/1.1\r\n"
                    "user-agent:" PROJECT_NAME "/" PROJECT_VERSION "\r\n"
                    "content-length:213\r\n"
                    "content-type:application/x-www-form-urlencoded\r\n"
                    "host:%s\r\n"
                    "\r\n"
                    "client_assertion=" TEST_SERVICE_TOKEN
                    "&client_assertion_type=urn%%3Aietf%%3Aparams%%3Aoauth%%3Aclient-assertion-type%%3Ajwt-bearer"
                    "&client_id=" TEST_SERVICE_CLIENT_ID
                    "&grant_type=client_credentials"
                    "&scope=https%%3A%%2F%%2Fstorage.azure.com%%2F.default",
                    TEST_SERVICE_TENANT_ID, strZ(hrnServerHost()));

                // Mock error response from metadata endpoint
                hrnServerScriptExpect(auth, credRequest);

                testResponseP(auth, .code = 403, .content = "");
                hrnServerScriptClose(auth);

                TEST_ERROR_FMT(
                    storageInfoP(storage, STRDEF("BOGUS"), .ignoreMissing = true), ProtocolError,
                    "HTTP request failed with 403 (Forbidden):\n"
                    "*** Path/Query ***:\n"
                    "POST /%s/oauth2/v2.0/token\n"
                    "*** Request Headers ***:\n"
                    "content-length: 213\n"
                    "content-type: application/x-www-form-urlencoded\n"
                    "host: %s\n"
                    "*** Response Headers ***:\n"
                    "content-length: 0",
                    TEST_SERVICE_TENANT_ID, strZ(hrnServerHost()));

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("info for missing file");

                // Check initial credential settings
                TEST_RESULT_STR_Z(driver->accessToken, "", "check access token value not set");
                TEST_RESULT_INT(driver->accessTokenExpirationTime, 0, "check expiration time not set");

                // Allow a successful token fetch
                hrnServerScriptAccept(auth);
                hrnServerScriptExpect(auth, credRequest);
                testResponseP(auth, .content = "{\"access_token\":\"" TEST_ACCESS_TOKEN "\",\"expires_in\":3600}");

                // Info for missing file
                hrnServerScriptAccept(service);
                testRequestP(service, HTTP_VERB_HEAD, "/BOGUS");
                testResponseP(service, .code = 404);

                TEST_RESULT_BOOL(
                    storageInfoP(storage, STRDEF("BOGUS"), .ignoreMissing = true).exists, false, "file does not exist");

                // Check credential settings after auth (time is a bit imprecise since it is changing but verifies the range)
                TEST_RESULT_STR_Z(driver->accessToken, TEST_ACCESS_TOKEN, "check access token value");
                TEST_RESULT_BOOL(driver->accessTokenExpirationTime > time(NULL), true, "check expiration time min");
                TEST_RESULT_BOOL(driver->accessTokenExpirationTime < time(NULL) + 3600, true, "check expiration time max");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("info for file");

                testRequestP(service, HTTP_VERB_HEAD, "/subdir/file1.txt");
                testResponseP(service, .header = "content-length:9999\r\nLast-Modified: Wed, 21 Oct 2015 07:28:00 GMT");

                TEST_ASSIGN(info, storageInfoP(storage, STRDEF("subdir/file1.txt")), "file exists");
                TEST_RESULT_BOOL(info.exists, true, "check exists");
                TEST_RESULT_UINT(info.type, storageTypeFile, "check type");
                TEST_RESULT_UINT(info.size, 9999, "check exists");
                TEST_RESULT_INT(info.timeModified, 1445412480, "check time");

                // Auth service no longer needed
                hrnServerScriptEnd(auth);

                // -----------------------------------------------------------------------------------------------------------------
                hrnServerScriptEnd(service);
            }
            HRN_FORK_PARENT_END();
        }
        HRN_FORK_END();
    }

    // *****************************************************************************************************************************
    if (testBegin("StorageAzure, StorageReadAzure, and StorageWriteAzure with HTTP"))
    {
        HRN_FORK_BEGIN()
        {
            const unsigned int testPort = hrnServerPortNext();

            HRN_FORK_CHILD_BEGIN(.prefix = "azure http server", .timeout = 5000)
            {
                TEST_RESULT_VOID(hrnServerRunP(HRN_FORK_CHILD_READ(), hrnServerProtocolSocket, testPort), "azure http server");
            }
            HRN_FORK_CHILD_END();

            HRN_FORK_PARENT_BEGIN()
            {
                IoWrite *service = hrnServerScriptBegin(
                    ioFdWriteNewOpen(STRDEF("azure http client"), HRN_FORK_PARENT_WRITE_FD(0), 2000));

                StringList *argList = strLstNew();
                hrnCfgArgRawZ(argList, cfgOptStanza, "test");
                hrnCfgArgRawStrId(argList, cfgOptRepoType, STORAGE_AZURE_TYPE);
                hrnCfgArgRawZ(argList, cfgOptRepoPath, "/");
                hrnCfgArgRawZ(argList, cfgOptRepoAzureContainer, TEST_CONTAINER);
                hrnCfgArgRawFmt(argList, cfgOptRepoStorageHost, "http://%s:%u", strZ(hrnServerHost()), testPort);
                hrnCfgArgRawBool(argList, cfgOptRepoStorageVerifyTls, false);
                hrnCfgEnvRawZ(cfgOptRepoAzureAccount, TEST_ACCOUNT);
                hrnCfgEnvRawZ(cfgOptRepoAzureKey, TEST_KEY_SHARED);
                HRN_CFG_LOAD(cfgCmdArchivePush, argList);

                Storage *storage = NULL;
                TEST_ASSIGN(storage, storageRepoGet(0, true), "get repo storage");

                // Tests need the block size to be 16
                driver = (StorageAzure *)storageDriver(storage);
                driver->blockSize = 16;

                // Test needs a predictable file id
                driver->fileId = 0x0AAAAAAACCCCCCCD;

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("error on missing file");

                hrnServerScriptAccept(service);
                testRequestP(service, HTTP_VERB_GET, "/file.txt");
                testResponseP(service, .code = 404);

                TEST_ERROR(
                    storageGetP(storageNewReadP(storage, STRDEF("file.txt"))), FileMissingError,
                    "unable to open missing file '/file.txt' for read");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("get file with offset and limit");

                testRequestP(service, HTTP_VERB_GET, "/file.txt", .range = "1-21");
                testResponseP(service, .content = "this is a sample file");

                TEST_RESULT_STR_Z(
                    strNewBuf(storageGetP(storageNewReadP(storage, STRDEF("file.txt"), .offset = 1, .limit = VARUINT64(21)))),
                    "this is a sample file", "get file");

                // -----------------------------------------------------------------------------------------------------------------
                TEST_TITLE("write file in chunks with something left over on close");

                testRequestP(
                    service, HTTP_VERB_PUT, "/file.txt?blockid=0AAAAAAACCCCCCCDx0000000&comp=block",
                    .content = "1234567890123456");
                testResponseP(service);

                testRequestP(
                    service, HTTP_VERB_PUT, "/file.txt?blockid=0AAAAAAACCCCCCCDx0000001&comp=block", .content = "7890");
                testResponseP(service);

                testRequestP(
                    service, HTTP_VERB_PUT, "/file.txt?comp=blocklist",
                    .content =
                        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                        "<BlockList>"
                        "<Uncommitted>0AAAAAAACCCCCCCDx0000000</Uncommitted>"
                        "<Uncommitted>0AAAAAAACCCCCCCDx0000001</Uncommitted>"
                        "</BlockList>\n");
                testResponseP(service);

                // Check that block size is updated during write
                const size_t ioBufferSizeDefault = ioBufferSize();
                ioBufferSizeSet(6);

                StorageWrite *write = NULL;
                TEST_ASSIGN(write, storageNewWriteP(storage, STRDEF("file.txt")), "new write");

                ioWriteOpen(storageWriteIo(write));

                // Shrink the block buffer to make sure it is resized to hold the entire input buffer
                TEST_RESULT_VOID(bufResize(((StorageWriteAzure *)write->driver)->blockBuffer, 1), "resize block buffer to 1");

                ioWrite(storageWriteIo(write), BUFSTRDEF("123456789012345678"));

                TEST_RESULT_VOID(bufResize(((StorageWriteAzure *)write->driver)->blockBuffer, 17), "resize part buffer to 17");

                ioWrite(storageWriteIo(write), BUFSTRDEF("90"));

                TEST_RESULT_UINT(((StorageWriteAzure *)write->driver)->blockSize, 16, "part buffer reset to 16 (default)");

                ioWriteClose(storageWriteIo(write));
                ioBufferSizeSet(ioBufferSizeDefault);

                hrnServerScriptEnd(service);
            }
            HRN_FORK_PARENT_END();
        }
        HRN_FORK_END();
    }

    FUNCTION_HARNESS_RETURN_VOID();
}
