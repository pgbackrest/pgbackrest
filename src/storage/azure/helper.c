/***********************************************************************************************************************************
Azure Storage Helper
***********************************************************************************************************************************/
#include <build.h>

#include <stdlib.h>

#include "common/debug.h"
#include "common/io/http/url.h"
#include "common/io/io.h"
#include "common/log.h"
#include "config/config.h"
#include "storage/azure/helper.h"
#include "storage/helper.h"

/**********************************************************************************************************************************/
FN_EXTERN Storage *
storageAzureHelper(const unsigned int repoIdx, const bool write, StoragePathExpressionCallback pathExpressionCallback)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(UINT, repoIdx);
        FUNCTION_LOG_PARAM(BOOL, write);
        FUNCTION_LOG_PARAM_P(VOID, pathExpressionCallback);
    FUNCTION_LOG_END();

    ASSERT(cfgOptionIdxStrId(cfgOptRepoType, repoIdx) == STORAGE_AZURE_TYPE);

    Storage *result = NULL;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Parse the endpoint url
        const HttpUrl *const url = httpUrlNewParseP(
            cfgOptionIdxStr(cfgOptRepoAzureEndpoint, repoIdx), .type = httpProtocolTypeAny, .defaultType = httpProtocolTypeHttps);
        const String *endpoint = httpUrlHost(url);
        unsigned int port = httpUrlPort(url);
        HttpProtocolType protocolType = httpUrlProtocolType(url);
        StorageAzureUriStyle uriStyle = (StorageAzureUriStyle)cfgOptionIdxSeq(cfgOptRepoAzureUriStyle, repoIdx);

        // If the host is set then set it as the endpoint. The host option is used to set path-style URIs when working with Azurite.
        // This was ill-advised, so the uri-style option was added to allow the user to select the URI style used by the server.
        // Preserve the old behavior when uri-style is defaulted.
        if (cfgOptionIdxStrNull(cfgOptRepoStorageHost, repoIdx) != NULL)
        {
            const HttpUrl *const url = httpUrlNewParseP(
                cfgOptionIdxStr(cfgOptRepoStorageHost, repoIdx), .type = httpProtocolTypeAny, .defaultType = httpProtocolTypeHttps);

            endpoint = httpUrlHost(url);
            port = httpUrlPort(url);
            protocolType = httpUrlProtocolType(url);

            if (cfgOptionIdxSource(cfgOptRepoAzureUriStyle, repoIdx) == cfgSourceDefault)
                uriStyle = storageAzureUriStylePath;
        }

        // Ensure the key is valid base64 when key type is shared
        const StorageAzureKeyType keyType = (StorageAzureKeyType)cfgOptionIdxSeq(cfgOptRepoAzureKeyType, repoIdx);
        const String *const key = cfgOptionIdxStrNull(cfgOptRepoAzureKey, repoIdx);

        if (keyType == storageAzureKeyTypeShared)
        {
            TRY_BEGIN()
            {
                bufNewDecode(encodingBase64, key);
            }
            CATCH(FormatError)
            {
                THROW_FMT(
                    OptionInvalidValueError, "invalid value for '%s' option: %s\n"
                    "HINT: value must be valid base64 when '%s = " CFGOPTVAL_REPO_AZURE_KEY_TYPE_SHARED_Z "'.",
                    cfgOptionIdxName(cfgOptRepoAzureKey, repoIdx), errorMessage(),
                    cfgOptionIdxName(cfgOptRepoAzureKeyType, repoIdx));
            }
            TRY_END();
        }

        const String *tenantId = NULL;
        const String *clientId = NULL;
        const String *authorityHost = NULL;
        const String *federatedTokenFile = NULL;

        // If web identity authentication then load the tenant, client, authority host, and token filename from environment
        // variables documented here:
        // https://azure.github.io/azure-workload-identity/docs/installation/mutating-admission-webhook.html
        if (keyType == storageAzureKeyTypeWebId)
        {
            #define AZURE_ENV_TENANT_ID                             "AZURE_TENANT_ID"
            #define AZURE_ENV_CLIENT_ID                             "AZURE_CLIENT_ID"
            #define AZURE_ENV_AUTHORITY_HOST                        "AZURE_AUTHORITY_HOST"
            #define AZURE_ENV_FEDERATED_TOKEN_FILE                  "AZURE_FEDERATED_TOKEN_FILE"

            const char *const tenantIdZ = getenv(AZURE_ENV_TENANT_ID);
            const char *const clientIdZ = getenv(AZURE_ENV_CLIENT_ID);
            const char *const authorityHostZ = getenv(AZURE_ENV_AUTHORITY_HOST);
            const char *const federatedTokenFileZ = getenv(AZURE_ENV_FEDERATED_TOKEN_FILE);

            if (tenantIdZ == NULL || clientIdZ == NULL || authorityHostZ == NULL || federatedTokenFileZ == NULL)
            {
                THROW_FMT(
                    OptionInvalidError,
                    "option '%s' is '" CFGOPTVAL_REPO_AZURE_KEY_TYPE_WEB_ID_Z "' but some of '" AZURE_ENV_TENANT_ID "',"
                    " '" AZURE_ENV_CLIENT_ID "', '" AZURE_ENV_AUTHORITY_HOST "' and '" AZURE_ENV_FEDERATED_TOKEN_FILE "' are not"
                    " set",
                    cfgOptionIdxName(cfgOptRepoAzureKeyType, repoIdx));
            }

            tenantId = strNewZ(tenantIdZ);
            clientId = strNewZ(clientIdZ);
            authorityHost = strNewZ(authorityHostZ);
            federatedTokenFile = strNewZ(federatedTokenFileZ);
        }

        // If port was specified, overwrite the parsed/default port
        if (cfgOptionIdxSource(cfgOptRepoStoragePort, repoIdx) != cfgSourceDefault)
            port = cfgOptionIdxUInt(cfgOptRepoStoragePort, repoIdx);

        MEM_CONTEXT_PRIOR_BEGIN()
        {
            result = storageAzureNew(
                cfgOptionIdxStr(cfgOptRepoPath, repoIdx), write, storageRepoTargetTime(), pathExpressionCallback,
                cfgOptionIdxStr(cfgOptRepoAzureContainer, repoIdx), cfgOptionIdxStr(cfgOptRepoAzureAccount, repoIdx), keyType, key,
                tenantId, clientId, authorityHost, federatedTokenFile,
                (size_t)cfgOptionIdxUInt64(cfgOptRepoStorageUploadChunkSize, repoIdx),
                cfgOptionIdxKvNull(cfgOptRepoStorageTag, repoIdx), endpoint, uriStyle, port, ioTimeoutMs(), protocolType,
                cfgOptionIdxBool(cfgOptRepoStorageVerifyTls, repoIdx), cfgOptionIdxStrNull(cfgOptRepoStorageCaFile, repoIdx),
                cfgOptionIdxStrNull(cfgOptRepoStorageCaPath, repoIdx), cfgOptionIdxUInt(cfgOptRepoStoragePrefetch, repoIdx),
                cfgOptionIdxUInt64(cfgOptRepoStorageReadOver, repoIdx));
        }
        MEM_CONTEXT_PRIOR_END();
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(STORAGE, result);
}
