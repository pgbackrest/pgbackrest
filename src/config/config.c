/***********************************************************************************************************************************
Command and Option Configuration
***********************************************************************************************************************************/
#include <build.h>

#include <limits.h>
#include <string.h>

#include "common/debug.h"
#include "common/memContext.h"
#include "config/config.intern.h"
#include "config/parse.h"

/***********************************************************************************************************************************
Data for the currently loaded configuration
***********************************************************************************************************************************/
static Config *configLocal = NULL;

// Total times the configuration has been initialized
static unsigned int configInitTotal = 0;

/**********************************************************************************************************************************/
FN_EXTERN void
cfgInit(Config *const config)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM_P(VOID, config);
    FUNCTION_TEST_END();

    ASSERT(config != NULL);

    // Free the old context
    if (configLocal != NULL)
        memContextFree(configLocal->memContext);

    // Set config and move context to top so it persists for the life of the program
    configLocal = config;
    memContextMove(configLocal->memContext, memContextTop());

    configInitTotal++;

    FUNCTION_TEST_RETURN_VOID();
}

FN_EXTERN bool
cfgInited(void)
{
    FUNCTION_TEST_VOID();
    FUNCTION_TEST_RETURN(ENUM, configLocal != NULL);
}

FN_EXTERN unsigned int
cfgInitTotal(void)
{
    FUNCTION_TEST_VOID();
    FUNCTION_TEST_RETURN(UINT, configInitTotal);
}

/**********************************************************************************************************************************/
FN_EXTERN ConfigCommand
cfgCommand(void)
{
    FUNCTION_TEST_VOID();
    ASSERT(cfgInited());
    FUNCTION_TEST_RETURN(ENUM, configLocal->command);
}

FN_EXTERN ConfigCommandRole
cfgCommandRole(void)
{
    FUNCTION_TEST_VOID();
    ASSERT(cfgInited());
    FUNCTION_TEST_RETURN(ENUM, configLocal->commandRole);
}

FN_EXTERN void
cfgCommandSet(ConfigCommand commandId, ConfigCommandRole commandRoleId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, commandId);
        FUNCTION_TEST_PARAM(ENUM, commandRoleId);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(commandId < CFG_COMMAND_TOTAL);

    configLocal->command = commandId;
    configLocal->commandRole = commandRoleId;

    FUNCTION_TEST_RETURN_VOID();
}

/**********************************************************************************************************************************/
FN_EXTERN bool
cfgCommandHelp(void)
{
    FUNCTION_TEST_VOID();
    ASSERT(configLocal != NULL);
    FUNCTION_TEST_RETURN(BOOL, configLocal->help);
}

/**********************************************************************************************************************************/
FN_EXTERN VariantList *
cfgCommandJobRetry(void)
{
    FUNCTION_TEST_VOID();

    ASSERT(cfgInited());

    // Return NULL if no retries
    const unsigned int retryTotal = cfgOptionUInt(cfgOptJobRetry);

    if (retryTotal == 0)
        FUNCTION_TEST_RETURN(VARIANT_LIST, NULL);

    // Build retry list
    VariantList *const result = varLstNew();

    MEM_CONTEXT_BEGIN(lstMemContext((List *)result))
    {
        for (unsigned int retryIdx = 0; retryIdx < cfgOptionUInt(cfgOptJobRetry); retryIdx++)
            varLstAdd(result, varNewUInt64(retryIdx == 0 ? 0 : cfgOptionUInt64(cfgOptJobRetryInterval)));
    }
    MEM_CONTEXT_END();

    FUNCTION_TEST_RETURN(VARIANT_LIST, result);
}

/**********************************************************************************************************************************/
FN_EXTERN const char *
cfgCommandName(void)
{
    FUNCTION_TEST_VOID();

    ASSERT(cfgInited());
    ASSERT(configLocal->command < CFG_COMMAND_TOTAL);

    FUNCTION_TEST_RETURN_CONST(STRINGZ, cfgParseCommandName(configLocal->command));
}

FN_EXTERN String *
cfgCommandRoleName(void)
{
    FUNCTION_TEST_VOID();
    FUNCTION_TEST_RETURN(STRING, cfgParseCommandRoleName(cfgCommand(), cfgCommandRole()));
}

/**********************************************************************************************************************************/
FN_EXTERN const StringList *
cfgCommandParam(void)
{
    FUNCTION_TEST_VOID();

    ASSERT(cfgInited());

    if (configLocal->paramList == NULL)
    {
        MEM_CONTEXT_BEGIN(configLocal->memContext)
        {
            configLocal->paramList = strLstNew();
        }
        MEM_CONTEXT_END();
    }

    FUNCTION_TEST_RETURN(STRING_LIST, configLocal->paramList);
}

/**********************************************************************************************************************************/
FN_EXTERN const String *
cfgBin(void)
{
    FUNCTION_TEST_VOID();
    ASSERT(cfgInited());
    FUNCTION_TEST_RETURN(STRING, configLocal->bin);
}

/**********************************************************************************************************************************/
FN_EXTERN bool
cfgLockRequired(void)
{
    FUNCTION_TEST_VOID();

    ASSERT(cfgInited());
    ASSERT(configLocal->command < CFG_COMMAND_TOTAL);

    // Local roles never take a lock and the remote role has special logic for locking
    FUNCTION_TEST_RETURN(
        BOOL,
        // If a lock is required for the command and the role is main
        (configLocal->lockRequired && cfgCommandRole() == cfgCmdRoleMain) ||
        // Or any command when the role is async
        cfgCommandRole() == cfgCmdRoleAsync);
}

/**********************************************************************************************************************************/
FN_EXTERN bool
cfgLockRemoteRequired(void)
{
    FUNCTION_TEST_VOID();

    ASSERT(cfgInited());
    ASSERT(configLocal->command < CFG_COMMAND_TOTAL);

    FUNCTION_TEST_RETURN(BOOL, configLocal->lockRemoteRequired);
}

/**********************************************************************************************************************************/
FN_EXTERN LockType
cfgLockType(void)
{
    FUNCTION_TEST_VOID();

    ASSERT(cfgInited());
    ASSERT(configLocal->command < CFG_COMMAND_TOTAL);

    FUNCTION_TEST_RETURN(ENUM, configLocal->lockType);
}

/**********************************************************************************************************************************/
FN_EXTERN bool
cfgLogFile(void)
{
    FUNCTION_TEST_VOID();

    ASSERT(cfgInited());
    ASSERT(configLocal->command < CFG_COMMAND_TOTAL);

    FUNCTION_TEST_RETURN(
        BOOL,
        // If the command always logs to a file
        configLocal->logFile ||
        // Or log-level-file was explicitly set as a param/env var
        (cfgOptionValid(cfgOptLogLevelFile) && cfgOptionSource(cfgOptLogLevelFile) == cfgSourceParam) ||
        // Or the role is async
        cfgCommandRole() == cfgCmdRoleAsync);
}

/**********************************************************************************************************************************/
FN_EXTERN LogLevel
cfgLogLevelDefault(void)
{
    FUNCTION_TEST_VOID();

    ASSERT(cfgInited());
    ASSERT(configLocal->command < CFG_COMMAND_TOTAL);

    FUNCTION_TEST_RETURN(ENUM, configLocal->logLevelDefault);
}

/**********************************************************************************************************************************/
FN_EXTERN bool
cfgOptionGroup(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(optionId < CFG_OPTION_TOTAL);

    FUNCTION_TEST_RETURN(BOOL, configLocal->option[optionId].group);
}

/**********************************************************************************************************************************/
FN_EXTERN const char *
cfgOptionGroupName(const ConfigOptionGroup groupId, const unsigned int groupIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, groupId);
        FUNCTION_TEST_PARAM(UINT, groupIdx);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(groupId < CFG_OPTION_GROUP_TOTAL);
    ASSERT(groupIdx < configLocal->optionGroup[groupId].indexTotal);

    // Generate names for the group the first time one is requested
    ConfigOptionGroupData *const group = &configLocal->optionGroup[groupId];

    if (group->indexName == NULL)
    {
        MEM_CONTEXT_BEGIN(configLocal->memContext)
        {
            group->indexName = memNew(sizeof(String *) * group->indexTotal);

            for (unsigned int groupIdx = 0; groupIdx < group->indexTotal; groupIdx++)
                group->indexName[groupIdx] = strNewFmt("%s%u", group->name, group->indexMap[groupIdx] + 1);
        }
        MEM_CONTEXT_END();
    }

    FUNCTION_TEST_RETURN_CONST(STRINGZ, strZ(group->indexName[groupIdx]));
}

/**********************************************************************************************************************************/
FN_EXTERN unsigned int
cfgOptionGroupId(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(configLocal->option[optionId].group);

    FUNCTION_TEST_RETURN(UINT, configLocal->option[optionId].groupId);
}

/**********************************************************************************************************************************/
static bool
cfgOptionSequence(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(optionId < CFG_OPTION_TOTAL);

    FUNCTION_TEST_RETURN(BOOL, configLocal->option[optionId].sequence);
}

/**********************************************************************************************************************************/
FN_EXTERN unsigned int
cfgOptionGroupIdxDefault(const ConfigOptionGroup groupId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, groupId);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(groupId < CFG_OPTION_GROUP_TOTAL);
    ASSERT(configLocal->optionGroup[groupId].indexDefaultExists);

    FUNCTION_TEST_RETURN(UINT, configLocal->optionGroup[groupId].indexDefault);
}

/**********************************************************************************************************************************/
FN_EXTERN unsigned int
cfgOptionGroupIdxToKey(const ConfigOptionGroup groupId, const unsigned int groupIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, groupId);
        FUNCTION_TEST_PARAM(UINT, groupIdx);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(groupId < CFG_OPTION_GROUP_TOTAL);
    ASSERT(groupIdx < configLocal->optionGroup[groupId].indexTotal);

    FUNCTION_TEST_RETURN(UINT, configLocal->optionGroup[groupId].indexMap[groupIdx] + 1);
}

/**********************************************************************************************************************************/
FN_EXTERN unsigned int
cfgOptionKeyToIdx(const ConfigOption optionId, const unsigned int key)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, key);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(optionId < CFG_OPTION_TOTAL);

    unsigned int result = 0;

    // If then option is in a group then search for the key, else the index is 0
    if (cfgOptionGroup(optionId))
    {
        const unsigned int groupId = cfgOptionGroupId(optionId);

        // Search the group for the key
        for (; result < cfgOptionGroupIdxTotal(groupId); result++)
        {
            if (configLocal->optionGroup[groupId].indexMap[result] == key - 1)
                break;
        }

        // Error when the key is not found
        if (result == cfgOptionGroupIdxTotal(groupId))
            THROW_FMT(AssertError, "key '%u' is not valid for '%s' option", key, configLocal->option[optionId].name);
    }

    FUNCTION_TEST_RETURN(UINT, result);
}

/**********************************************************************************************************************************/
FN_EXTERN unsigned int
cfgOptionGroupIdxTotal(const ConfigOptionGroup groupId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, groupId);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(groupId < CFG_OPTION_GROUP_TOTAL);

    FUNCTION_TEST_RETURN(UINT, configLocal->optionGroup[groupId].indexTotal);
}

/**********************************************************************************************************************************/
FN_EXTERN unsigned int
cfgOptionIdxDefault(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(
        !configLocal->option[optionId].group || configLocal->optionGroup[configLocal->option[optionId].groupId].indexDefaultExists);

    const ConfigOptionData *const option = &configLocal->option[optionId];

    FUNCTION_TEST_RETURN(UINT, option->group ? configLocal->optionGroup[option->groupId].indexDefault : 0);
}

/**********************************************************************************************************************************/
FN_EXTERN unsigned int
cfgOptionIdxTotal(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(optionId < CFG_OPTION_TOTAL);

    const ConfigOptionData *const option = &configLocal->option[optionId];

    FUNCTION_TEST_RETURN(UINT, option->group ? configLocal->optionGroup[option->groupId].indexTotal : 1);
}

/**********************************************************************************************************************************/
FN_EXTERN const String *
cfgOptionIdxDefaultValue(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT_DECLARE(const bool group = configLocal->option[optionId].group);
    ASSERT_DECLARE(const unsigned int indexTotal = configLocal->optionGroup[configLocal->option[optionId].groupId].indexTotal);
    ASSERT((!group && optionIdx == 0) || (group && optionIdx < indexTotal));

    FUNCTION_TEST_RETURN_CONST(STRING, configLocal->option[optionId].index[optionIdx].defaultValue);
}

/**********************************************************************************************************************************/
FN_EXTERN const String *
cfgOptionFormatDefaultValue(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(optionId < CFG_OPTION_TOTAL);

    FUNCTION_TEST_RETURN_CONST(STRING, configLocal->option[optionId].formatDefaultRaw);
}

FN_EXTERN unsigned int
cfgOptionFormatDefault(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(optionId < CFG_OPTION_TOTAL);

    FUNCTION_TEST_RETURN(UINT, configLocal->option[optionId].formatDefault);
}

/**********************************************************************************************************************************/
FN_EXTERN const String *
cfgOptionDisplayVar(const Variant *const value, const ConfigOptionType optionType)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(VARIANT, value);
        FUNCTION_TEST_PARAM(UINT, optionType);
    FUNCTION_TEST_END();

    ASSERT(value != NULL);
    ASSERT(optionType != cfgOptTypeHash && optionType != cfgOptTypeList);

    if (varType(value) == varTypeString)
    {
        FUNCTION_TEST_RETURN_CONST(STRING, varStr(value));
    }
    else if (optionType == cfgOptTypeBoolean)
    {
        FUNCTION_TEST_RETURN_CONST(STRING, varBool(value) ? TRUE_STR : FALSE_STR);
    }
    else if (optionType == cfgOptTypeTime)
    {
        FUNCTION_TEST_RETURN_CONST(STRING, strNewDivP(varUInt64Force(value), MSEC_PER_SEC, .precision = 3, .trim = true));
    }
    else if (optionType == cfgOptTypeStringId)
    {
        FUNCTION_TEST_RETURN_CONST(STRING, strNewStrId(varUInt64(value)));
    }

    FUNCTION_TEST_RETURN(STRING, varStrForce(value));
}

FN_EXTERN const String *
cfgOptionIdxDisplay(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(cfgInited());
    ASSERT_DECLARE(const bool group = configLocal->option[optionId].group);
    ASSERT_DECLARE(const unsigned int indexTotal = configLocal->optionGroup[configLocal->option[optionId].groupId].indexTotal);
    ASSERT((!group && optionIdx == 0) || (group && optionIdx < indexTotal));

    // Check that the option is valid for the current command
    if (!cfgOptionValid(optionId))
        THROW_FMT(AssertError, "option '%s' is not valid for the current command", cfgOptionIdxName(optionId, optionIdx));

    // If there is already a display value set then return that
    ConfigOptionValue *const option = &configLocal->option[optionId].index[optionIdx];

    if (option->display != NULL)
        FUNCTION_TEST_RETURN_CONST(STRING, option->display);

    // Generate the display value based on the type
    MEM_CONTEXT_BEGIN(configLocal->memContext)
    {
        option->display = cfgOptionDisplayVar(cfgOptionIdxVar(optionId, optionIdx), cfgParseOptionType(optionId));
    }
    MEM_CONTEXT_END();

    FUNCTION_TEST_RETURN_CONST(STRING, option->display);
}

FN_EXTERN const String *
cfgOptionDisplay(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    FUNCTION_TEST_RETURN_CONST(STRING, cfgOptionIdxDisplay(optionId, cfgOptionIdxDefault(optionId)));
}

/***********************************************************************************************************************************
Get option name by id
***********************************************************************************************************************************/
FN_EXTERN const char *
cfgOptionName(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);

    FUNCTION_TEST_RETURN_CONST(STRINGZ, cfgOptionIdxName(optionId, cfgOptionIdxDefault(optionId)));
}

FN_EXTERN const char *
cfgOptionIdxName(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(cfgInited());
    ASSERT_DECLARE(const bool group = cfgParseOptionGroup(optionId));
    ASSERT_DECLARE(
        const unsigned int indexTotal = group ? configLocal->optionGroup[cfgParseOptionGroupId(optionId)].indexTotal : 0);
    ASSERT((!group && optionIdx == 0) || (group && optionIdx < indexTotal));

    // If an indexed option that is valid for the command. Group data is only set for valid options so the name is generated and
    // cached here, where the group index total is known to be stable.
    ConfigOptionData *const option = &configLocal->option[optionId];

    if (option->group)
    {
        const ConfigOptionGroupData *const group = &configLocal->optionGroup[option->groupId];

        // Generate indexed names for the option the first time one is requested
        if (option->indexName == NULL)
        {
            MEM_CONTEXT_BEGIN(configLocal->memContext)
            {
                option->indexName = memNew(sizeof(String *) * group->indexTotal);

                for (unsigned int optionIdx = 0; optionIdx < group->indexTotal; optionIdx++)
                {
                    option->indexName[optionIdx] = strNewFmt(
                        "%s%u%s", group->name, group->indexMap[optionIdx] + 1, option->name + strlen(group->name));
                }
            }
            MEM_CONTEXT_END();
        }

        FUNCTION_TEST_RETURN_CONST(STRINGZ, strZ(option->indexName[optionIdx]));
    }

    // Else if an indexed option that is not valid for the command. Error messages may need to name an option the command does not
    // accept itself, e.g. a hint that points at a repository option, so build the name from the parse rules.
    if (cfgParseOptionGroup(optionId))
    {
        FUNCTION_TEST_RETURN_CONST(
            STRINGZ,
            cfgParseOptionKeyIdxName(optionId, cfgOptionGroupIdxToKey(cfgParseOptionGroupId(optionId), optionIdx) - 1));
    }

    // Else not indexed
    FUNCTION_TEST_RETURN_CONST(STRINGZ, option->name);
}

/**********************************************************************************************************************************/
FN_EXTERN bool
cfgOptionIdxNegate(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(cfgInited());
    ASSERT_DECLARE(const bool group = configLocal->option[optionId].group);
    ASSERT_DECLARE(const unsigned int indexTotal = configLocal->optionGroup[configLocal->option[optionId].groupId].indexTotal);
    ASSERT((!group && optionIdx == 0) || (group && optionIdx < indexTotal));

    FUNCTION_TEST_RETURN(BOOL, configLocal->option[optionId].index[optionIdx].negate);
}

/**********************************************************************************************************************************/
FN_EXTERN bool
cfgOptionIdxReset(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(cfgInited());
    ASSERT_DECLARE(const bool group = configLocal->option[optionId].group);
    ASSERT_DECLARE(const unsigned int indexTotal = configLocal->optionGroup[configLocal->option[optionId].groupId].indexTotal);
    ASSERT((!group && optionIdx == 0) || (group && optionIdx < indexTotal));

    FUNCTION_TEST_RETURN(BOOL, configLocal->option[optionId].index[optionIdx].reset);
}

/**********************************************************************************************************************************/
// Error when an option with a minimum repository format or a format default is accessed before the format of its repo is set
static void
cfgOptionIdxFormatCheck(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
    FUNCTION_TEST_END();

    if ((configLocal->option[optionId].format != 0 || configLocal->option[optionId].formatDefault != 0) &&
        (configLocal->repoFormat == NULL || configLocal->repoFormat[optionIdx] == 0))
    {
        THROW_FMT(
            AssertError, "repository format must be set before accessing option '%s'", cfgOptionIdxName(optionId, optionIdx));
    }

    FUNCTION_TEST_RETURN_VOID();
}

/**********************************************************************************************************************************/
// Helper to enforce constraints when getting options
static ConfigOptionValue *
cfgOptionIdxInternal(
    const ConfigOption optionId, const unsigned int optionIdx, const ConfigOptionDataType typeRequested, const bool nullAllowed)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
        FUNCTION_TEST_PARAM(ENUM, typeRequested);
        FUNCTION_TEST_PARAM(BOOL, nullAllowed);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(cfgInited());
    ASSERT_DECLARE(const bool group = configLocal->option[optionId].group);
    ASSERT_DECLARE(const unsigned int indexTotal = configLocal->optionGroup[configLocal->option[optionId].groupId].indexTotal);
    ASSERT((!group && optionIdx == 0) || (group && optionIdx < indexTotal));

    // Check that the option is valid for the current command
    if (!cfgOptionValid(optionId))
        THROW_FMT(AssertError, "option '%s' is not valid for the current command", cfgOptionIdxName(optionId, optionIdx));

    cfgOptionIdxFormatCheck(optionId, optionIdx);

    // If the option is not NULL then check it is the requested type
    const ConfigOptionData *const option = &configLocal->option[optionId];
    ConfigOptionValue *const result = &option->index[optionIdx];

    if (result->set)
    {
        if (option->dataType != typeRequested)
        {
            THROW_FMT(
                AssertError, "option '%s' is type %u but %u was requested", cfgOptionIdxName(optionId, optionIdx),
                option->dataType, typeRequested);
        }
    }
    // Else check the option is allowed to be NULL
    else if (!nullAllowed)
        THROW_FMT(AssertError, "option '%s' is null but non-null was requested", cfgOptionIdxName(optionId, optionIdx));

    FUNCTION_TEST_RETURN_TYPE_P(ConfigOptionValue, result);
}

FN_EXTERN Variant *
cfgOptionIdxVar(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT_DECLARE(const bool group = configLocal->option[optionId].group);
    ASSERT_DECLARE(const unsigned int indexTotal = configLocal->optionGroup[configLocal->option[optionId].groupId].indexTotal);
    ASSERT((!group && optionIdx == 0) || (group && optionIdx < indexTotal));

    const ConfigOptionData *const option = &configLocal->option[optionId];

    if (option->index[optionIdx].set)
    {
        const ConfigOptionValueType *const optionValueType = &option->index[optionIdx].value;

        switch (option->dataType)
        {
            case cfgOptDataTypeBoolean:
                FUNCTION_TEST_RETURN(VARIANT, varNewBool(optionValueType->boolean));

            case cfgOptDataTypeHash:
                FUNCTION_TEST_RETURN(VARIANT, varNewKv(kvDup(optionValueType->keyValue)));

            case cfgOptDataTypeInteger:
                FUNCTION_TEST_RETURN(VARIANT, varNewInt64(optionValueType->integer));

            case cfgOptDataTypeList:
                FUNCTION_TEST_RETURN(VARIANT, varNewVarLst(optionValueType->list));

            case cfgOptDataTypeStringId:
                cfgOptionIdxStrId(optionId, optionIdx);
                FUNCTION_TEST_RETURN(VARIANT, varNewUInt64(optionValueType->stringId));

            default:
                ASSERT(option->dataType == cfgOptDataTypeString);
                break;
        }

        FUNCTION_TEST_RETURN(VARIANT, varNewStr(optionValueType->string));
    }

    FUNCTION_TEST_RETURN(VARIANT, NULL);
}

FN_EXTERN bool
cfgOptionIdxBool(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    FUNCTION_LOG_RETURN(BOOL, cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeBoolean, false)->value.boolean);
}

FN_EXTERN int
cfgOptionIdxInt(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    ASSERT(cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeInteger, false)->value.integer >= INT_MIN);
    ASSERT(cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeInteger, false)->value.integer <= INT_MAX);

    FUNCTION_LOG_RETURN(INT, (int)cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeInteger, false)->value.integer);
}

FN_EXTERN int64_t
cfgOptionIdxInt64(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    FUNCTION_LOG_RETURN(INT64, cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeInteger, false)->value.integer);
}

FN_EXTERN unsigned int
cfgOptionIdxUInt(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    ASSERT(cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeInteger, false)->value.integer >= 0);
    ASSERT(cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeInteger, false)->value.integer <= UINT_MAX);

    FUNCTION_LOG_RETURN(UINT, (unsigned int)cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeInteger, false)->value.integer);
}

FN_EXTERN uint64_t
cfgOptionIdxUInt64(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    ASSERT(cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeInteger, false)->value.integer >= 0);

    FUNCTION_LOG_RETURN(UINT64, (uint64_t)cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeInteger, false)->value.integer);
}

FN_EXTERN const KeyValue *
cfgOptionIdxKv(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    FUNCTION_LOG_RETURN_CONST(KEY_VALUE, cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeHash, false)->value.keyValue);
}

FN_EXTERN const KeyValue *
cfgOptionIdxKvNull(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    FUNCTION_LOG_RETURN_CONST(KEY_VALUE, cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeHash, true)->value.keyValue);
}

FN_EXTERN const VariantList *
cfgOptionIdxLst(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    ASSERT(cfgInited());

    const VariantList *optionValue = cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeList, true)->value.list;

    if (optionValue == NULL)
    {
        MEM_CONTEXT_BEGIN(configLocal->memContext)
        {
            optionValue = varLstNew();
            configLocal->option[optionId].index[optionIdx].value.list = optionValue;
        }
        MEM_CONTEXT_END();
    }

    FUNCTION_LOG_RETURN_CONST(VARIANT_LIST, optionValue);
}

FN_EXTERN const String *
cfgOptionIdxStr(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    FUNCTION_LOG_RETURN_CONST(STRING, cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeString, false)->value.string);
}

FN_EXTERN const String *
cfgOptionIdxStrNull(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    FUNCTION_LOG_RETURN_CONST(STRING, cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeString, true)->value.string);
}

FN_EXTERN StringId
cfgOptionIdxStrId(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    ConfigOptionValue *const optionValue = cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeStringId, false);
    ConfigOptionValueType *const optionValueType = &optionValue->value;

    if (optionValueType->stringId == 0)
    {
        optionValueType->stringId = strIdFromZN(
            strZ(optionValue->display), strSize(optionValue->display),
            cfgOptionSequence(optionId) ? optionValue->sequence : STRING_ID_SEQ_NONE);
    }

    FUNCTION_LOG_RETURN(STRING_ID, optionValueType->stringId);
}

/**********************************************************************************************************************************/
FN_EXTERN unsigned int
cfgOptionIdxSeq(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_LOG_BEGIN(logLevelTrace);
        FUNCTION_LOG_PARAM(ENUM, optionId);
        FUNCTION_LOG_PARAM(UINT, optionIdx);
    FUNCTION_LOG_END();

    ASSERT(cfgOptionSequence(optionId));

    FUNCTION_LOG_RETURN(UINT, cfgOptionIdxInternal(optionId, optionIdx, cfgOptDataTypeStringId, false)->sequence);
}

/**********************************************************************************************************************************/
FN_EXTERN void
cfgOptionSet(const ConfigOption optionId, const ConfigSource source, const Variant *const value)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(ENUM, source);
        FUNCTION_TEST_PARAM(VARIANT, value);
    FUNCTION_TEST_END();

    cfgOptionIdxSet(optionId, cfgOptionIdxDefault(optionId), source, value);

    FUNCTION_TEST_RETURN_VOID();
}

FN_EXTERN void
cfgOptionIdxSet(
    const ConfigOption optionId, const unsigned int optionIdx, const ConfigSource source, const Variant *const value)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
        FUNCTION_TEST_PARAM(ENUM, source);
        FUNCTION_TEST_PARAM(VARIANT, value);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(cfgInited());
    ASSERT_DECLARE(const bool group = configLocal->option[optionId].group);
    ASSERT_DECLARE(const unsigned int indexTotal = configLocal->optionGroup[configLocal->option[optionId].groupId].indexTotal);
    ASSERT((!group && optionIdx == 0) || (group && optionIdx < indexTotal));

    // Set the source
    const ConfigOptionData *const option = &configLocal->option[optionId];
    ConfigOptionValue *const optionValue = &option->index[optionIdx];
    optionValue->source = source;

    // Only set value if it is not null
    ConfigOptionValueType *const optionValueType = &optionValue->value;

    if (value != NULL)
    {
        switch (option->dataType)
        {
            case cfgOptDataTypeBoolean:
                optionValueType->boolean = varBool(value);
                break;

            case cfgOptDataTypeInteger:
                optionValueType->integer = varInt64(value);
                break;

            case cfgOptDataTypeString:
            {
                if (varType(value) == varTypeString)
                {
                    MEM_CONTEXT_BEGIN(configLocal->memContext)
                    {
                        optionValueType->string = strDup(varStr(value));
                    }
                    MEM_CONTEXT_END();
                }
                else
                {
                    THROW_FMT(
                        AssertError, "option '%s' must be set with String variant", cfgOptionIdxName(optionId, optionIdx));
                }

                break;
            }

            case cfgOptDataTypeStringId:
            {
                if (varType(value) == varTypeUInt64)
                {
                    optionValueType->stringId = varUInt64(value);

                    if (option->sequence)
                        optionValue->sequence = (uint8_t)strIdSeq(optionValueType->stringId);
                }
                else
                {
                    ASSERT(!option->sequence);
                    optionValueType->stringId = strStrId(varStr(value));
                }

                break;
            }

            default:
                THROW_FMT(AssertError, "set not available for option data type %u", option->dataType);
        }

        optionValue->set = true;
    }
    else
    {
        optionValue->set = false;

        // Pointer values need to be set to null since they can be accessed when the option is not set, e.g. cfgOptionStrNull().
        // Setting string to NULL suffices to set the other pointers in the union to NULL.
        optionValueType->string = NULL;
    }

    // Set the default when specified
    if (source == cfgSourceDefault)
    {
        if (value != NULL)
        {
            MEM_CONTEXT_BEGIN(configLocal->memContext)
            {
                optionValue->defaultValue = cfgOptionDisplayVar(value, cfgParseOptionType(optionId));
            }
            MEM_CONTEXT_END();
        }
        else
            optionValue->defaultValue = NULL;
    }

    // Clear the display value, which will be generated when needed
    optionValue->display = NULL;

    FUNCTION_TEST_RETURN_VOID();
}

/**********************************************************************************************************************************/
FN_EXTERN ConfigSource
cfgOptionSource(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    FUNCTION_TEST_RETURN(ENUM, cfgOptionIdxSource(optionId, cfgOptionIdxDefault(optionId)));
}

FN_EXTERN ConfigSource
cfgOptionIdxSource(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(cfgInited());
    ASSERT_DECLARE(const bool group = configLocal->option[optionId].group);
    ASSERT_DECLARE(const unsigned int indexTotal = configLocal->optionGroup[configLocal->option[optionId].groupId].indexTotal);
    ASSERT((!group && optionIdx == 0) || (group && optionIdx < indexTotal));

    FUNCTION_TEST_RETURN(ENUM, configLocal->option[optionId].index[optionIdx].source);
}

/**********************************************************************************************************************************/
FN_EXTERN bool
cfgOptionTest(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    FUNCTION_TEST_RETURN(BOOL, cfgOptionIdxTest(optionId, cfgOptionIdxDefault(optionId)));
}

FN_EXTERN bool
cfgOptionIdxTest(const ConfigOption optionId, const unsigned int optionIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
        FUNCTION_TEST_PARAM(UINT, optionIdx);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(cfgInited());
    ASSERT_DECLARE(const bool group = configLocal->option[optionId].group);
    ASSERT_DECLARE(const unsigned int indexTotal = configLocal->optionGroup[configLocal->option[optionId].groupId].indexTotal);
    ASSERT(!cfgOptionValid(optionId) || ((!group && optionIdx == 0) || (group && optionIdx < indexTotal)));

    if (!cfgOptionValid(optionId))
        FUNCTION_TEST_RETURN(BOOL, false);

    cfgOptionIdxFormatCheck(optionId, optionIdx);

    FUNCTION_TEST_RETURN(BOOL, configLocal->option[optionId].index[optionIdx].set);
}

/**********************************************************************************************************************************/
FN_EXTERN bool
cfgOptionValid(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(cfgInited());

    FUNCTION_TEST_RETURN(BOOL, configLocal->option[optionId].valid);
}

FN_EXTERN void
cfgOptionInvalidate(const ConfigOption optionId)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(ENUM, optionId);
    FUNCTION_TEST_END();

    ASSERT(optionId < CFG_OPTION_TOTAL);
    ASSERT(cfgInited());

    configLocal->option[optionId].valid = false;

    FUNCTION_TEST_RETURN_VOID();
}

/**********************************************************************************************************************************/
FN_EXTERN const CipherSpec *
cfgCipherSpecMainIdx(const unsigned int repoIdx)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(UINT, repoIdx);
    FUNCTION_TEST_END();

    ASSERT(repoIdx < cfgOptionGroupIdxTotal(cfgOptGrpRepo));

    // Allocate a slot per repo. Each repo has its own cipher type and passphrase so cipher spec cannot be shared between them.
    if (configLocal->cipherSpecMain == NULL)
    {
        MEM_CONTEXT_BEGIN(configLocal->memContext)
        {
            configLocal->cipherSpecMain = memNewPtrArray(cfgOptionGroupIdxTotal(cfgOptGrpRepo));
        }
        MEM_CONTEXT_END();
    }

    // Get cipher spec if it doesn't exist
    if (configLocal->cipherSpecMain[repoIdx] == NULL)
    {
        MEM_CONTEXT_BEGIN(configLocal->memContext)
        {
            const CipherType cipherType = cfgOptionIdxStrId(cfgOptRepoCipherType, repoIdx);
            CipherSpec *prior = NULL;

            // The old passphrase decrypts info files that have not been rekeyed
            if (cipherType != cipherTypeNone && cfgOptionIdxTest(cfgOptRepoCipherPassOld, repoIdx))
                prior = cipherSpecNewP(cipherType, BUFSTR(cfgOptionIdxStr(cfgOptRepoCipherPassOld, repoIdx)));

            // The digest is unset because the format of the file this pass opens determines it
            configLocal->cipherSpecMain[repoIdx] = cipherSpecNewP(
                cipherType, cipherType == cipherTypeNone ? NULL : BUFSTR(cfgOptionIdxStr(cfgOptRepoCipherPass, repoIdx)),
                .prior = prior);

            cipherSpecFree(prior);
        }
        MEM_CONTEXT_END();
    }

    FUNCTION_TEST_RETURN_CONST(CIPHER_SPEC, configLocal->cipherSpecMain[repoIdx]);
}

/**********************************************************************************************************************************/
FN_EXTERN void
cfgRepoFormatSet(const unsigned int repoIdx, const unsigned int format)
{
    FUNCTION_TEST_BEGIN();
        FUNCTION_TEST_PARAM(UINT, repoIdx);
        FUNCTION_TEST_PARAM(UINT, format);
    FUNCTION_TEST_END();

    ASSERT(cfgInited());
    ASSERT(repoIdx < cfgOptionGroupIdxTotal(cfgOptGrpRepo));
    ASSERT(format != 0);

    // Allocate a format per repo, initialized to not set
    if (configLocal->repoFormat == NULL)
    {
        const unsigned int repoTotal = cfgOptionGroupIdxTotal(cfgOptGrpRepo);

        MEM_CONTEXT_BEGIN(configLocal->memContext)
        {
            configLocal->repoFormat = memNew(sizeof(unsigned int) * repoTotal);
        }
        MEM_CONTEXT_END();

        memset(configLocal->repoFormat, 0, sizeof(unsigned int) * repoTotal);
    }

    CHECK(
        AssertError, configLocal->repoFormat[repoIdx] == 0 || configLocal->repoFormat[repoIdx] == format,
        "repository format cannot be changed");

    if (configLocal->repoFormat[repoIdx] == 0)
    {
        // Unset options with a minimum format > format and set format defaults
        for (ConfigOption optionId = 0; optionId < CFG_OPTION_TOTAL; optionId++)
        {
            ConfigOptionData *const option = &configLocal->option[optionId];

            if (option->valid && option->format > format)
            {
                ASSERT(option->group && option->groupId == cfgOptGrpRepo);

                ConfigOptionValue *const optionValue = &option->index[repoIdx];

                // Error when the option is from the command line
                if (optionValue->source == cfgSourceParam)
                {
                    THROW_FMT(
                        OptionInvalidError, "option '%s' requires repository format %u or higher",
                        cfgOptionIdxName(optionId, repoIdx), option->format);
                }

                // Warn when the option is from the config file or environment
                if (optionValue->source == cfgSourceConfig)
                {
                    LOG_WARN_FMT(
                        "option '%s' requires repository format %u or higher", cfgOptionIdxName(optionId, repoIdx),
                        option->format);
                }

                // Unset the option
                *optionValue = (ConfigOptionValue){0};
            }
            // Else set the format default when format >= formatDefault and the option is not set
            else if (option->valid && option->formatDefault != 0 && option->formatDefault <= format)
            {
                ConfigOptionValue *const optionValue = &option->index[repoIdx];

                if (optionValue->source == cfgSourceDefault)
                {
                    optionValue->set = true;
                    optionValue->value = option->formatDefaultValue;
                    optionValue->display = option->formatDefaultRaw;
                    optionValue->defaultValue = option->formatDefaultRaw;
                }
            }
        }

        // Set the format after the options. An error above leaves the format unset.
        configLocal->repoFormat[repoIdx] = format;
    }

    FUNCTION_TEST_RETURN_VOID();
}
