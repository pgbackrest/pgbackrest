/***********************************************************************************************************************************
Storage Helper Test Harness

Helper functions for testing storage and related functions.
***********************************************************************************************************************************/
#ifndef TEST_HARNESS_STORAGE_HELPER_H
#define TEST_HARNESS_STORAGE_HELPER_H

/***********************************************************************************************************************************
Functions
***********************************************************************************************************************************/
// Enable/disable test storage driver for repo storage
void hrnStorageHelperRepoShimSet(bool enabled);

// Enable/disable an error when creating write storage for a repo
void hrnStorageHelperRepoWriteErrorSet(bool enabled, unsigned int repoIdx);

#endif
