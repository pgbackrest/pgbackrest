/***********************************************************************************************************************************
Protocol Parallel Executor
***********************************************************************************************************************************/
#include <build.h>

#include <limits.h>
#include <poll.h>
#include <sys/select.h>

#include "common/debug.h"
#include "common/log.h"
#include "common/macro.h"
#include "common/type/keyValue.h"
#include "common/type/list.h"
#include "config/config.h"
#include "protocol/helper.h"
#include "protocol/parallel.h"

/***********************************************************************************************************************************
Object type
***********************************************************************************************************************************/
typedef struct ProtocolParallelJobData
{
    ProtocolParallelJob *job;                                       // Job
    ProtocolClientSession *session;                                 // Protocol session for the job
} ProtocolParallelJobData;

struct ProtocolParallel
{
    TimeMSec timeout;                                               // Max time to wait for jobs before returning
    ParallelJobCallback *callbackFunction;                          // Function to get new jobs
    void *callbackData;                                             // Data to pass to callback function

    List *clientList;                                               // List of clients to process jobs
    List *jobList;                                                  // List of jobs to be processed

    ProtocolParallelJobData *clientJobList;                         // Jobs being processed by each client
    bool usePoll;                                                   // Use poll() instead of select()
    struct pollfd *pollList;                                        // Read descriptors indexed by client

    ProtocolParallelJobState state;                                 // Overall state of job processing
};

/**********************************************************************************************************************************/
FN_EXTERN ProtocolParallel *
protocolParallelNew(const TimeMSec timeout, ParallelJobCallback *const callbackFunction, void *const callbackData)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(UINT64, timeout);
        FUNCTION_LOG_PARAM(FUNCTIONP, callbackFunction);
        FUNCTION_LOG_PARAM_P(VOID, callbackData);
    FUNCTION_LOG_END();

    ASSERT(callbackFunction != NULL);
    ASSERT(callbackData != NULL);

    const bool usePoll = cfgOptionBool(cfgOptProtocolPoll);

    ASSERT(!usePoll || timeout <= INT_MAX);

    OBJ_NEW_BEGIN(ProtocolParallel, .childQty = MEM_CONTEXT_QTY_MAX, .allocQty = MEM_CONTEXT_QTY_MAX)
    {
        *this = (ProtocolParallel)
        {
            .timeout = timeout,
            .callbackFunction = callbackFunction,
            .callbackData = callbackData,
            .usePoll = usePoll,
            .clientList = lstNewP(sizeof(ProtocolClient *)),
            .jobList = lstNewP(sizeof(ProtocolParallelJob *)),
            .state = protocolParallelJobStatePending,
        };
    }
    OBJ_NEW_END();

    FUNCTION_LOG_RETURN(PROTOCOL_PARALLEL, this);
}

/**********************************************************************************************************************************/
FN_EXTERN void
protocolParallelClientAdd(ProtocolParallel *const this, ProtocolClient *const client)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(PROTOCOL_PARALLEL, this);
        FUNCTION_LOG_PARAM(PROTOCOL_CLIENT, client);
    FUNCTION_LOG_END();

    ASSERT(this != NULL);
    ASSERT(client != NULL);
    ASSERT(this->state == protocolParallelJobStatePending);

    const int fd = protocolClientIoReadFd(client);

    if (fd < 0)
        THROW(AssertError, "client with read fd is required");

    // Reject unrepresentable descriptors before any jobs are dispatched
    if (!this->usePoll && fd >= FD_SETSIZE)
    {
        THROW_FMT(
            ProtocolError, "parallel client read descriptor %d exceeds the select() limit of %d\n"
            "HINT: reduce '" CFGOPT_PROCESS_MAX "' or enable '--" CFGOPT_BETA " --" CFGOPT_PROTOCOL_POLL "'.", fd, FD_SETSIZE - 1);
    }

    lstAdd(this->clientList, &client);

    FUNCTION_LOG_RETURN_VOID();
}

/**********************************************************************************************************************************/
FN_EXTERN unsigned int
protocolParallelProcess(ProtocolParallel *const this)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(PROTOCOL_PARALLEL, this);
    FUNCTION_LOG_END();

    ASSERT(this != NULL);
    ASSERT(this->state != protocolParallelJobStateDone);

    unsigned int result = 0;

    MEM_CONTEXT_TEMP_BEGIN()
    {
        // If called for the first time, initialize processing
        if (this->state == protocolParallelJobStatePending)
        {
            MEM_CONTEXT_OBJ_BEGIN(this)
            {
                this->clientJobList = memNew(lstSize(this->clientList) * sizeof(ProtocolParallelJobData));

                if (this->usePoll)
                    this->pollList = memNew(lstSize(this->clientList) * sizeof(struct pollfd));

                for (unsigned int jobIdx = 0; jobIdx < lstSize(this->clientList); jobIdx++)
                    this->clientJobList[jobIdx] = (ProtocolParallelJobData){0};
            }
            MEM_CONTEXT_OBJ_END();

            this->state = protocolParallelJobStateRunning;
        }

        fd_set selectSet;
        int fdMax = -1;

        if (!this->usePoll)
            FD_ZERO(&selectSet);

        // Find clients that are running jobs
        for (unsigned int clientIdx = 0; clientIdx < lstSize(this->clientList); clientIdx++)
        {
            if (this->clientJobList[clientIdx].job != NULL)
            {
                const int fd = protocolClientIoReadFd(*(ProtocolClient **)lstGet(this->clientList, clientIdx));

                if (this->usePoll)
                    this->pollList[clientIdx] = (struct pollfd){.fd = fd, .events = POLLIN};
                else
                    FD_SET(fd, &selectSet);

                MAX_ASSIGN(fdMax, fd);
            }
            // Keep the client index stable. poll() ignores negative descriptors for idle and released clients.
            else if (this->usePoll)
            {
                this->pollList[clientIdx] = (struct pollfd){.fd = -1};
            }
        }

        // If clients are running then wait for one to finish
        if (fdMax >= 0)
        {
            int ready;

            if (this->usePoll)
            {
                ready = poll(this->pollList, lstSize(this->clientList), (int)this->timeout);
                THROW_ON_SYS_ERROR(ready == -1, AssertError, "unable to poll parallel client(s)");
            }
            else
            {
                // Recreate the timeout each time because select() may modify it
                struct timeval timeoutSelect =
                {
                    .tv_sec = (time_t)(this->timeout / MSEC_PER_SEC),
                    .tv_usec = (suseconds_t)(this->timeout % MSEC_PER_SEC * 1000),
                };

                ready = select(fdMax + 1, &selectSet, NULL, NULL, &timeoutSelect);
                THROW_ON_SYS_ERROR(ready == -1, AssertError, "unable to select from parallel client(s)");
            }

            if (ready > 0)
            {
                for (unsigned int clientIdx = 0; clientIdx < lstSize(this->clientList); clientIdx++)
                {
                    ProtocolParallelJob *const job = this->clientJobList[clientIdx].job;

                    if (job == NULL)
                        continue;

                    if (this->usePoll)
                    {
                        const short events = this->pollList[clientIdx].revents;

                        if (events == 0)
                            continue;

                        if (events & POLLNVAL)
                            THROW_FMT(AssertError, "invalid read descriptor for parallel client %u", clientIdx + 1);
                    }
                    else if (!FD_ISSET(protocolClientIoReadFd(*(ProtocolClient **)lstGet(this->clientList, clientIdx)), &selectSet))
                        continue;

                    // Read on hangup too so buffered responses are preserved and EOF is detected
                    MEM_CONTEXT_TEMP_BEGIN()
                    {
                        TRY_BEGIN()
                        {
                            protocolParallelJobResultSet(
                                job, protocolClientSessionResponse(this->clientJobList[clientIdx].session));
                        }
                        CATCH_ANY()
                        {
                            protocolParallelJobErrorSet(job, errorCode(), STR(errorMessage()));
                        }
                        TRY_END();

                        protocolParallelJobStateSet(job, protocolParallelJobStateDone);
                        this->clientJobList[clientIdx].job = NULL;
                        protocolClientSessionFree(this->clientJobList[clientIdx].session);
                    }
                    MEM_CONTEXT_TEMP_END();

                    result++;
                }
            }
        }

        // Find new jobs to be run
        for (unsigned int clientIdx = 0; clientIdx < lstSize(this->clientList); clientIdx++)
        {
            ProtocolClient **const clientRef = lstGet(this->clientList, clientIdx);

            // If nothing is running for this client and it has not already been freed
            if (this->clientJobList[clientIdx].job == NULL && *clientRef != NULL)
            {
                MEM_CONTEXT_BEGIN(lstMemContext(this->jobList))
                {
                    // Get a new job
                    ProtocolParallelJob *const job = this->callbackFunction(this->callbackData, clientIdx);
                    ProtocolClient *const client = *clientRef;

                    // If a new job was found
                    if (job != NULL)
                    {
                        // Add to the job list
                        lstAdd(this->jobList, &job);

                        // Put command
                        ProtocolClientSession *const session = protocolClientSessionNewP(
                            client, protocolParallelJobCommand(job), .async = true);
                        protocolClientSessionRequestAsyncP(session, .param = protocolParallelJobParam(job));

                        // Set client id and running state
                        protocolParallelJobProcessIdSet(job, clientIdx + 1);
                        protocolParallelJobStateSet(job, protocolParallelJobStateRunning);

                        this->clientJobList[clientIdx].job = job;
                        this->clientJobList[clientIdx].session = session;
                    }
                    // Else no more jobs for this client so free it. Clear the client reference so it is not freed again (and its
                    // freed memory read while logging) on a subsequent call.
                    else
                    {
                        protocolHelperFree(client);
                        *clientRef = NULL;
                    }
                }
                MEM_CONTEXT_END();
            }
        }
    }
    MEM_CONTEXT_TEMP_END();

    FUNCTION_LOG_RETURN(UINT, result);
}

/**********************************************************************************************************************************/
FN_EXTERN ProtocolParallelJob *
protocolParallelResult(ProtocolParallel *const this)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(PROTOCOL_PARALLEL, this);
    FUNCTION_LOG_END();

    ASSERT(this != NULL);
    ASSERT(this->state == protocolParallelJobStateRunning);

    ProtocolParallelJob *result = NULL;

    // Find the next completed job
    for (unsigned int jobIdx = 0; jobIdx < lstSize(this->jobList); jobIdx++)
    {
        ProtocolParallelJob *job = *(ProtocolParallelJob **)lstGet(this->jobList, jobIdx);

        if (protocolParallelJobState(job) == protocolParallelJobStateDone)
        {
            result = protocolParallelJobMove(job, memContextCurrent());
            lstRemoveIdx(this->jobList, jobIdx);
            break;
        }
    }

    FUNCTION_LOG_RETURN(PROTOCOL_PARALLEL_JOB, result);
}

/**********************************************************************************************************************************/
FN_EXTERN bool
protocolParallelDone(ProtocolParallel *const this)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(PROTOCOL_PARALLEL, this);
    FUNCTION_LOG_END();

    ASSERT(this != NULL);
    ASSERT(this->state != protocolParallelJobStatePending);

    // If there are no jobs left then we are done
    if (this->state != protocolParallelJobStateDone && lstEmpty(this->jobList))
        this->state = protocolParallelJobStateDone;

    FUNCTION_LOG_RETURN(BOOL, this->state == protocolParallelJobStateDone);
}

/**********************************************************************************************************************************/
FN_EXTERN void
protocolParallelToLog(const ProtocolParallel *const this, StringStatic *const debugLog)
{
    strStcCat(debugLog, "{state: ");
    strStcResultSizeInc(debugLog, strIdToLog(this->state, strStcRemains(debugLog), strStcRemainsSize(debugLog)));
    strStcFmt(debugLog, ", clientTotal: %u, jobTotal: %u}", lstSize(this->clientList), lstSize(this->jobList));
}
