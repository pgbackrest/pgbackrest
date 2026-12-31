/***********************************************************************************************************************************
Regular Expression Handler
***********************************************************************************************************************************/
#ifndef COMMON_REGEXP_H
#define COMMON_REGEXP_H

/***********************************************************************************************************************************
RegExp object
***********************************************************************************************************************************/
typedef struct RegExp RegExp;

#include "common/type/object.h"
#include "common/type/string.h"
#include "common/type/stringList.h"

/***********************************************************************************************************************************
Constructors
***********************************************************************************************************************************/
FN_EXTERN RegExp *regExpNew(const String *expression);

/***********************************************************************************************************************************
Functions
***********************************************************************************************************************************/
// Match on a regular expression
FN_EXTERN bool regExpMatch(RegExp *this, const String *string);

/***********************************************************************************************************************************
Helper functions
***********************************************************************************************************************************/
// Match a regular expression in one call for brevity
FN_EXTERN bool regExpMatchOne(const String *expression, const String *string);

// Return the common prefix of a regular expression, if it has one. The common prefix consists of fixed characters that must always
// be found at the beginning of the string to be matched. Escaped characters will not be included in the prefix. A character with a
// quantifier will not be included in the prefix. There is no usable prefix when the expression has an alternation outside of a
// group. If there is no usable prefix then NULL is returned.
FN_EXTERN String *regExpPrefix(const String *expression);

// Return the prefixes of a regular expression, if it has any. A string must begin with one of the prefixes to match. There is a
// prefix for each alternative of a group that follows the begin anchor and the common prefix. The group must not contain a nested
// group, a bracket expression or an escape and must not have a quantifier. Otherwise the only prefix is the common prefix. If there
// is no usable prefix then NULL is returned.
FN_EXTERN StringList *regExpPrefixList(const String *expression);

/***********************************************************************************************************************************
Destructor
***********************************************************************************************************************************/
FN_INLINE_ALWAYS void
regExpFree(RegExp *const this)
{
    objFree(this);
}

/***********************************************************************************************************************************
Macros for function logging
***********************************************************************************************************************************/
#define FUNCTION_LOG_REGEXP_TYPE                                                                                                   \
    RegExp *
#define FUNCTION_LOG_REGEXP_FORMAT(value, buffer, bufferSize)                                                                      \
    objNameToLog(value, "RegExp", buffer, bufferSize)

#endif
