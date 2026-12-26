/***********************************************************************************************************************************
Archive Push File
***********************************************************************************************************************************/
#ifndef COMMAND_ARCHIVE_PUSH_FILE_H
#define COMMAND_ARCHIVE_PUSH_FILE_H

#include "common/compress/helper.h"
#include "common/crypto/spec.h"
#include "common/type/string.h"
#include "storage/storage.h"

/***********************************************************************************************************************************
Constants for log messages that are used multiple times to keep them consistent
***********************************************************************************************************************************/
#define ARCHIVE_PUSH_ERROR_MSG                                      CFGCMD_ARCHIVE_PUSH " command encountered error(s):\n%s"
#define ARCHIVE_PUSH_DUPLICATE_MSG                                                                                                 \
    "WAL file '%s' already exists in the %s archive with a different checksum"

/***********************************************************************************************************************************
Structure to hold information for each repository the archive file will be pushed to. An array of these must be passed to
archivePushFile() with size equal to cfgOptionGroupIdxTotal(cfgOptGrpRepo).
***********************************************************************************************************************************/
typedef struct ArchivePushFileRepoData
{
    unsigned int repoIdx;
    unsigned int repoKey;                                           // Repo key (e.g. 1 for repo1)
    StringId repoType;                                              // Repo type (e.g. posix, s3)
    const String *repoPath;                                         // Repo path
    const String *archiveId;
    unsigned int format;                                            // Repo format
    const CipherSpec *cipherSpecArchive;                            // Repo archive cipher spec
    const String *cipherIdArchive;                                  // Archive key id, NULL when no id
} ArchivePushFileRepoData;

/***********************************************************************************************************************************
Functions
***********************************************************************************************************************************/
typedef struct ArchivePushFileRepoError
{
    unsigned int repoIdx;                                           // Repo index
    const String *message;                                          // Error message
} ArchivePushFileRepoError;

typedef struct ArchivePushFileResult
{
    StringList *warnList;                                           // Warnings from a successful operation
    String *error;                                                  // Prior errors and repo errors, NULL when there are none
    List *repoErrorList;                                            // Errors from repos that failed (ArchivePushFileRepoError)
} ArchivePushFileResult;

// Get the checksum of a WAL segment
FN_EXTERN String *archivePushFileChecksum(const String *walSource);

// Copy a file from the source to the archive
FN_EXTERN ArchivePushFileResult archivePushFile(
    const String *walSource, bool headerCheck, bool modeCheck, unsigned int pgVersion, uint64_t pgSystemId,
    const String *archiveFile, CompressType compressType, int compressLevel, const List *repoList,
    const StringList *priorErrorList);

#endif
