/***********************************************************************************************************************************
Harness for Restore Testing
***********************************************************************************************************************************/
#ifndef TEST_HARNESS_RESTORE_H
#define TEST_HARNESS_RESTORE_H

#include <stdbool.h>
#include <sys/types.h>

#include "common/macro.h"

/***********************************************************************************************************************************
Scripted filesystem calls for restore sync
***********************************************************************************************************************************/
#ifdef HAVE_SYNCFS

typedef enum
{
    hrnRestoreSyncOpOpen,
    hrnRestoreSyncOpStat,
    hrnRestoreSyncOpSync,
    hrnRestoreSyncOpClose,
} HrnRestoreSyncOp;

typedef struct HrnRestoreSyncScript
{
    HrnRestoreSyncOp op;                                            // Operation expected
    const char *path;                                               // Expected path for open and stat
    int fd;                                                         // Descriptor returned by open or passed to other operations
    dev_t device;                                                   // Device returned by stat
    int errNo;                                                      // Return -1 with this errno when errNo != 0
    void (*callback)(void);                                         // Function called at this operation
} HrnRestoreSyncScript;

#define HRN_RESTORE_SYNC_SCRIPT_SET(...)                                                                                           \
    do                                                                                                                             \
    {                                                                                                                              \
        const HrnRestoreSyncScript HRN_RESTORE_SYNC_SCRIPT_SET_script[] = {__VA_ARGS__};                                           \
        hrnRestoreSyncScriptSet(                                                                                                   \
            HRN_RESTORE_SYNC_SCRIPT_SET_script, LENGTH_OF(HRN_RESTORE_SYNC_SCRIPT_SET_script));                                    \
    }                                                                                                                              \
    while (0)

void hrnRestoreSyncScriptSet(const HrnRestoreSyncScript *script, unsigned int scriptSize);
bool hrnRestoreSyncScriptDone(void);
void hrnRestoreSyncScriptClear(void);

#endif

/***********************************************************************************************************************************
Check the sync setting of restore writes to a file. NULL disables the check. The file must remain valid until the next call. Only
writes from the shim modules are checked.
***********************************************************************************************************************************/
void hrnRestoreWriteSyncSet(const char *file, bool syncFile);
unsigned int hrnRestoreWriteSyncTotal(void);

/***********************************************************************************************************************************
Functions
***********************************************************************************************************************************/
// Restore the database from the test backup and handle all the required locking. The restore configuration must already be loaded.
void hrnCmdRestore(void);

#endif
