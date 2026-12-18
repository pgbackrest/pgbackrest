/***********************************************************************************************************************************
Restore Filesystem Synchronization

A descriptor is retained for each filesystem containing a restored path before the workers write. After the workers finish, each
filesystem is synced with syncfs() before pg_control is written. syncfs() reports writeback errors that occur after the descriptor
was opened. Destination mounts and links must remain unchanged during the restore.
***********************************************************************************************************************************/
#ifdef HAVE_SYNCFS

#define FUNCTION_LOG_RESTORE_SYNC_TYPE                                                                                             \
    RestoreSync *
#define FUNCTION_LOG_RESTORE_SYNC_FORMAT(value, buffer, bufferSize)                                                                \
    objNameToLog(value, "RestoreSync", buffer, bufferSize)

typedef struct RestoreSyncFileSystem
{
    dev_t device;                                                   // Device that identifies the filesystem
    int fd;                                                         // Descriptor retained until the filesystem is synced
    const String *path;                                             // Path the descriptor was opened on, used in messages
} RestoreSyncFileSystem;

typedef struct RestoreSync
{
    List *fileSystemList;                                           // One descriptor per filesystem
} RestoreSync;

/***********************************************************************************************************************************
Close the descriptors without syncing them. Close errors are ignored.
***********************************************************************************************************************************/
static void
restoreSyncFreeResource(THIS_VOID)
{
    THIS(RestoreSync);

    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(RESTORE_SYNC, this);
    FUNCTION_LOG_END();

    ASSERT(this != NULL);

    for (unsigned int fileSystemIdx = 0; fileSystemIdx < lstSize(this->fileSystemList); fileSystemIdx++)
    {
        const RestoreSyncFileSystem *const fileSystem = lstGet(this->fileSystemList, fileSystemIdx);

        if (fileSystem->fd != -1)
            (void)close(fileSystem->fd);
    }

    FUNCTION_LOG_RETURN_VOID();
}

/***********************************************************************************************************************************
Retain a descriptor for the filesystem containing a path. No descriptor is opened when a descriptor for the filesystem is already
retained.
***********************************************************************************************************************************/
static void
restoreSyncPathAdd(RestoreSync *const this, const String *const path)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(RESTORE_SYNC, this);
        FUNCTION_LOG_PARAM(STRING, path);
    FUNCTION_LOG_END();

    ASSERT(this != NULL);
    ASSERT(path != NULL);

    struct stat info;
    THROW_ON_SYS_ERROR_FMT(stat(strZ(path), &info) == -1, FileInfoError, "unable to get info for path '%s'", strZ(path));

    bool found = false;

    for (unsigned int fileSystemIdx = 0; fileSystemIdx < lstSize(this->fileSystemList); fileSystemIdx++)
    {
        if (((RestoreSyncFileSystem *)lstGet(this->fileSystemList, fileSystemIdx))->device == info.st_dev)
        {
            found = true;
            break;
        }
    }

    if (!found)
    {
        RestoreSyncFileSystem *fileSystem;

        MEM_CONTEXT_OBJ_BEGIN(this->fileSystemList)
        {
            fileSystem = lstAdd(
                this->fileSystemList, &(RestoreSyncFileSystem){.device = info.st_dev, .fd = -1, .path = strDup(path)});
        }
        MEM_CONTEXT_OBJ_END();

        fileSystem->fd = open(strZ(path), O_RDONLY | O_CLOEXEC | O_DIRECTORY, 0);
        THROW_ON_SYS_ERROR_FMT(fileSystem->fd == -1, PathOpenError, "unable to open path '%s' for synchronization", strZ(path));
    }

    FUNCTION_LOG_RETURN_VOID();
}

/***********************************************************************************************************************************
Retain a descriptor for each filesystem containing a restored path. Paths on the same filesystem share one descriptor.
***********************************************************************************************************************************/
static RestoreSync *
restoreSyncNew(const Manifest *const manifest)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(MANIFEST, manifest);
    FUNCTION_LOG_END();

    ASSERT(manifest != NULL);

    OBJ_NEW_BEGIN(RestoreSync, .childQty = MEM_CONTEXT_QTY_MAX, .callbackQty = 1)
    {
        *this = (RestoreSync){.fileSystemList = lstNewP(sizeof(RestoreSyncFileSystem))};
        memContextCallbackSet(objMemContext(this), restoreSyncFreeResource, this);

        // Manifest paths include the data directory, tablespaces, path links, and directly mounted paths, e.g. pg_wal
        for (unsigned int pathIdx = 0; pathIdx < manifestPathTotal(manifest); pathIdx++)
        {
            MEM_CONTEXT_TEMP_BEGIN()
            {
                const String *const name = manifestPath(manifest, pathIdx)->name;

                if (!strEq(name, MANIFEST_TARGET_PGTBLSPC_STR))
                    restoreSyncPathAdd(this, storagePathP(storagePg(), manifestPathPg(name)));
            }
            MEM_CONTEXT_TEMP_END();
        }
    }
    OBJ_NEW_END();

    FUNCTION_LOG_RETURN(RESTORE_SYNC, this);
}

/***********************************************************************************************************************************
Sync each filesystem
***********************************************************************************************************************************/
static void
restoreFileSystemSync(RestoreSync *const this)
{
    FUNCTION_LOG_BEGIN(logLevelDebug);
        FUNCTION_LOG_PARAM(RESTORE_SYNC, this);
    FUNCTION_LOG_END();

    ASSERT(this != NULL);

    for (unsigned int fileSystemIdx = 0; fileSystemIdx < lstSize(this->fileSystemList); fileSystemIdx++)
    {
        const RestoreSyncFileSystem *const fileSystem = lstGet(this->fileSystemList, fileSystemIdx);

        LOG_DETAIL_FMT("sync filesystem containing '%s'", strZ(fileSystem->path));
        THROW_ON_SYS_ERROR_FMT(
            syncfs(fileSystem->fd) == -1, FileSyncError, "unable to sync filesystem containing '%s'", strZ(fileSystem->path));
    }

    FUNCTION_LOG_RETURN_VOID();
}

#endif
