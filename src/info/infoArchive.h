/***********************************************************************************************************************************
Archive Info Handler
***********************************************************************************************************************************/
#ifndef INFO_INFOARCHIVE_H
#define INFO_INFOARCHIVE_H

/***********************************************************************************************************************************
Object type
***********************************************************************************************************************************/
typedef struct InfoArchive InfoArchive;

#include "common/crypto/spec.h"
#include "common/type/object.h"
#include "common/type/string.h"
#include "info/infoPg.h"
#include "storage/storage.h"

/***********************************************************************************************************************************
Archive info filename
***********************************************************************************************************************************/
#define INFO_ARCHIVE_FILE                                           "archive.info"
#define REGEX_ARCHIVE_DIR_DB_VERSION                                "^[0-9]+(\\.[0-9]+)*-[0-9]+$"

#define INFO_ARCHIVE_PATH_FILE                                      STORAGE_REPO_ARCHIVE "/" INFO_ARCHIVE_FILE
STRING_DECLARE(INFO_ARCHIVE_PATH_FILE_STR);
#define INFO_ARCHIVE_PATH_FILE_COPY                                 INFO_ARCHIVE_PATH_FILE INFO_COPY_EXT
STRING_DECLARE(INFO_ARCHIVE_PATH_FILE_COPY_STR);

/***********************************************************************************************************************************
Max difference between host clocks for the times of archive keys, one day in seconds
***********************************************************************************************************************************/
#define INFO_ARCHIVE_CIPHER_SKEW_MAX                                86400

/***********************************************************************************************************************************
Constructors
***********************************************************************************************************************************/
FN_EXTERN InfoArchive *infoArchiveNew(
    const unsigned int pgVersion, const uint64_t pgSystemId, unsigned int format, const CipherSpecMap *cipherSpecMapSub);

// Create new object and load contents from IoRead
FN_EXTERN InfoArchive *infoArchiveNewLoad(IoRead *read, const CipherSpec *cipherSpec);

/***********************************************************************************************************************************
Getters/Setters
***********************************************************************************************************************************/
typedef struct InfoArchivePub
{
    MemContext *memContext;                                         // Mem context
    InfoPg *infoPg;                                                 // Contents of the DB data
} InfoArchivePub;

// PostgreSQL info
FN_INLINE_ALWAYS InfoPg *
infoArchivePg(const InfoArchive *const this)
{
    return THIS_PUB(InfoArchive)->infoPg;
}

FN_EXTERN InfoArchive *infoArchivePgSet(InfoArchive *this, unsigned int pgVersion, uint64_t pgSystemId);

// Current archive id
FN_INLINE_ALWAYS const String *
infoArchiveId(const InfoArchive *const this)
{
    return infoPgArchiveId(infoArchivePg(this), infoPgDataCurrentId(infoArchivePg(this)));
}

// Cipher spec for dependent files
FN_INLINE_ALWAYS const CipherSpec *
infoArchiveCipherSpec(const InfoArchive *const this)
{
    return infoPgCipherSpec(infoArchivePg(this));
}

// Cipher keys for dependent files
FN_INLINE_ALWAYS const CipherSpecMap *
infoArchiveCipherSpecMap(const InfoArchive *const this)
{
    return infoCipherSpecMap(infoPgInfo(infoArchivePg(this)));
}

// Time of the last archive key rotation, zero when none
FN_INLINE_ALWAYS time_t
infoArchiveCipherRotateTime(const InfoArchive *const this)
{
    return infoCipherRotateTime(infoPgInfo(infoArchivePg(this)));
}

// Repository format
FN_INLINE_ALWAYS unsigned int
infoArchiveFormat(const InfoArchive *const this)
{
    return infoPgFormat(infoArchivePg(this));
}

FN_EXTERN void infoArchiveFormatSet(InfoArchive *this, unsigned int format);

// Was the file decrypted with the prior cipher spec?
FN_INLINE_ALWAYS bool
infoArchiveCipherPrior(const InfoArchive *const this)
{
    return infoCipherPrior(infoPgInfo(infoArchivePg(this)));
}

// Encrypt with the cipher spec on the next save
FN_EXTERN void infoArchiveCipherPriorClear(InfoArchive *this);

/***********************************************************************************************************************************
Functions
***********************************************************************************************************************************/
// Add a cipher key for WAL at the next key id, make it current, and record the time of the rotation. Key ids are sequential from
// one and are never reused. Id zero is reserved for a key migrated from format 5. Errors when the time of the rotation is more than
// INFO_ARCHIVE_CIPHER_SKEW_MAX earlier than the time the current key was added.
FN_EXTERN void infoArchiveCipherRotate(InfoArchive *this, const CipherSpec *cipherSpec, time_t rotateTime);

// Remove a cipher key for WAL. The current key cannot be removed.
FN_EXTERN void infoArchiveCipherRemove(InfoArchive *this, const String *id);

// Given a backrest history id and postgres systemId and version, return the archiveId of the best match
FN_EXTERN const String *infoArchiveIdHistoryMatch(
    const InfoArchive *this, const unsigned int historyId, const unsigned int pgVersion, const uint64_t pgSystemId);

// Move to a new parent mem context
FN_INLINE_ALWAYS InfoArchive *
infoArchiveMove(InfoArchive *const this, MemContext *const parentNew)
{
    return objMove(this, parentNew);
}

/***********************************************************************************************************************************
Destructor
***********************************************************************************************************************************/
FN_INLINE_ALWAYS void
infoArchiveFree(InfoArchive *const this)
{
    objFree(this);
}

/***********************************************************************************************************************************
Helper functions
***********************************************************************************************************************************/
// Load archive info
FN_EXTERN InfoArchive *infoArchiveLoadFile(const Storage *storage, const String *fileName, const CipherSpec *cipherSpec);

/***********************************************************************************************************************************
Macros for function logging
***********************************************************************************************************************************/
#define FUNCTION_LOG_INFO_ARCHIVE_TYPE                                                                                             \
    InfoArchive *
#define FUNCTION_LOG_INFO_ARCHIVE_FORMAT(value, buffer, bufferSize)                                                                \
    objNameToLog(value, "InfoArchive", buffer, bufferSize)

#endif
