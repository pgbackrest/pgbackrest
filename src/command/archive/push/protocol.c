/***********************************************************************************************************************************
Archive Push Protocol Handler
***********************************************************************************************************************************/
#include <build.h>

#include "command/archive/push/file.h"
#include "command/archive/push/protocol.h"
#include "common/debug.h"
#include "common/io/io.h"
#include "common/log.h"
#include "common/memContext.h"
#include "config/config.h"
#include "storage/helper.h"

/**********************************************************************************************************************************/
FN_EXTERN ProtocolServerResult *
archivePushFileProtocol(PackRead *const param)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(PACK_READ, param);
    FUNCTION_LOG_END();

    ASSERT(param != NULL);

    ProtocolServerResult *const result = protocolServerResultNewP();

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // Read parameters
        const String *const walSource = pckReadStrP(param);
        const bool headerCheck = pckReadBoolP(param);
        const bool modeCheck = pckReadBoolP(param);
        const unsigned int pgVersion = pckReadU32P(param);
        const uint64_t pgSystemId = pckReadU64P(param);
        const String *const archiveFile = pckReadStrP(param);
        const CompressType compressType = pckReadU32P(param);
        const int compressLevel = pckReadI32P(param);
        const StringList *const priorErrorList = pckReadStrLstP(param);

        // Read repo data
        List *const repoList = lstNewP(sizeof(ArchivePushFileRepoData));

        pckReadArrayBeginP(param);

        while (!pckReadNullP(param))
        {
            pckReadObjBeginP(param);

            ArchivePushFileRepoData repo = {.repoIdx = pckReadU32P(param)};
            repo.repoKey = pckReadU32P(param);
            repo.repoType = pckReadStrIdP(param);
            repo.repoPath = pckReadStrP(param);
            repo.archiveId = pckReadStrP(param);
            repo.format = pckReadU32P(param);
            repo.cipherSpecArchive = cipherSpecNewPack(param);
            repo.cipherIdArchive = pckReadStrP(param);
            pckReadObjEndP(param);

            // Validate that the worker's repo config still matches the async coordinator so a config change while async
            // archive-push is running cannot write WAL to the wrong repository under another repository's cipher key
            if (repo.repoIdx >= cfgOptionGroupIdxTotal(cfgOptGrpRepo) ||
                cfgOptionGroupIdxToKey(cfgOptGrpRepo, repo.repoIdx) != repo.repoKey ||
                cfgOptionIdxStrId(cfgOptRepoType, repo.repoIdx) != repo.repoType ||
                !strEq(cfgOptionIdxStr(cfgOptRepoPath, repo.repoIdx), repo.repoPath))
            {
                THROW_FMT(
                    ConfigError,
                    "repository configuration changed while async '" CFGCMD_ARCHIVE_PUSH "' was running for repo%u (index %u)",
                    repo.repoKey, repo.repoIdx);
            }

            lstAdd(repoList, &repo);
        }

        pckReadArrayEndP(param);

        // Push file
        const ArchivePushFileResult fileResult = archivePushFile(
            walSource, headerCheck, modeCheck, pgVersion, pgSystemId, archiveFile, compressType, compressLevel, repoList,
            priorErrorList);

        // Return result
        PackWrite *const resultPack = protocolServerResultData(result);

        pckWriteStrLstP(resultPack, fileResult.warnList);
        pckWriteStrP(resultPack, fileResult.error);
        pckWriteArrayBeginP(resultPack);

        for (unsigned int repoErrorIdx = 0; repoErrorIdx < lstSize(fileResult.repoErrorList); repoErrorIdx++)
        {
            const ArchivePushFileRepoError *const repoError = lstGet(fileResult.repoErrorList, repoErrorIdx);

            pckWriteU32P(resultPack, repoError->repoIdx, .defaultWrite = true);
        }

        pckWriteArrayEndP(resultPack);
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(PROTOCOL_SERVER_RESULT, result);
}
