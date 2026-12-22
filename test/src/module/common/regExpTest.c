/***********************************************************************************************************************************
Test Regular Expression Handler
***********************************************************************************************************************************/

/***********************************************************************************************************************************
Test Run
***********************************************************************************************************************************/
static void
testRun(void)
{
    FUNCTION_HARNESS_VOID();

    // *****************************************************************************************************************************
    if (testBegin("regExpNew(), regExpMatch(), and regExpFree()"))
    {
        TEST_ERROR_MULTI(
            regExpNew(STRDEF("[[[")), FormatError,
            // Older glibc
            "Unmatched [ or [^",
            // Newer glibc
            "Unmatched [, [^, [:, [., or [=",
            // MacOS
            "brackets ([ ]) not balanced",
            // Musl libc
            "Missing ']'");

        TEST_ERROR_MULTI(
            regExpErrorCheck(REG_BADBR), FormatError,
            // glibc
            "Invalid content of \\{\\}",
            // MacOS
            "invalid repetition count(s)",
            // Musl libc
            "Invalid contents of {}");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("new regexp");

        RegExp *regExp = NULL;
        TEST_ASSIGN(regExp, regExpNew(STRDEF("^abc")), "new regexp");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("regexp match");

        const String *string = STRDEF("abcdef");
        TEST_RESULT_BOOL(regExpMatch(regExp, string), true, "match regexp");
        TEST_RESULT_PTR(hrnRegExpMatchPtr(regExp, string), strZ(string), "check ptr");
        TEST_RESULT_STR_Z(hrnRegExpMatchStr(regExp, string), "abc", "check str");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("no regexp match");

        TEST_RESULT_BOOL(regExpMatch(regExp, STRDEF("bcdef")), false, "no match regexp");
        TEST_RESULT_PTR(hrnRegExpMatchPtr(regExp, STRDEF("bcdef")), NULL, "check ptr");
        TEST_RESULT_STR(hrnRegExpMatchStr(regExp, STRDEF("bcdef")), NULL, "check str");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("free regexp");

        TEST_RESULT_VOID(regExpFree(regExp), "free regexp");
    }

    // *****************************************************************************************************************************
    if (testBegin("regExpPrefix() and regExpPrefixList()"))
    {
        TEST_RESULT_STR(regExpPrefix(NULL), NULL, "null expression has no prefix");
        TEST_RESULT_STR(regExpPrefix(strNew()), NULL, "empty expression has no prefix");
        TEST_RESULT_STR(regExpPrefix(STRDEF("ABC")), NULL, "expression without begin anchor has no prefix");
        TEST_RESULT_STR(regExpPrefix(STRDEF("^.")), NULL, "expression with no regular character has no prefix");

        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC$")), "ABC", "prefix stops at special character");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC*")), "AB", "prefix stops before character with quantifier");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC+")), "AB", "prefix stops before character with quantifier");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC-")), "ABC", "prefix stops at special character");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC?")), "AB", "prefix stops before character with quantifier");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC(")), "ABC", "prefix stops at special character");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC[")), "ABC", "prefix stops at special character");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC{")), "AB", "prefix stops before character with quantifier");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC ")), "ABC", "prefix stops at special character");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC\\")), "ABC", "prefix stops at special character");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^A*")), NULL, "no prefix when the only character is optional");

        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC^")), NULL, "no prefix when more than one begin anchor");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC|^DEF")), NULL, "no prefix when more than one begin anchor");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC[^DEF]")), "ABC", "prefix when ^ used for exclusion");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC\\^DEF]")), "ABC", "prefix when ^ is escaped");

        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC|DEF")), NULL, "no prefix when alternation");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC(D)|EF")), NULL, "no prefix when alternation after group");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC.)|DEF")), NULL, "no prefix when alternation after unmatched )");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC[[:digit:]]")), NULL, "no prefix when class in bracket expression");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC(D|E)F")), "ABC", "prefix when alternation in group");
        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABC[]|]DEF")), "ABC", "prefix when | in bracket expression");

        TEST_RESULT_STR_Z(regExpPrefix(STRDEF("^ABCDEF")), "ABCDEF", "prefix is entire expression");

        TEST_RESULT_PTR(regExpPrefixList(NULL), NULL, "null expression has no prefix");
        TEST_RESULT_PTR(regExpPrefixList(STRDEF("ABC")), NULL, "expression without begin anchor has no prefix");
        TEST_RESULT_PTR(regExpPrefixList(STRDEF("^(A|.B)")), NULL, "no prefix when an alternative has no prefix");
        TEST_RESULT_STRLST_Z(regExpPrefixList(STRDEF("^ABC")), "ABC\n", "prefix when no group");
        TEST_RESULT_STRLST_Z(regExpPrefixList(STRDEF("^AB(C")), "AB\n", "prefix when group is not closed");
        TEST_RESULT_STRLST_Z(regExpPrefixList(STRDEF("^A.(B|C)")), "A\n", "prefix when group does not follow the prefix");
        TEST_RESULT_STRLST_Z(regExpPrefixList(STRDEF("^AB(C|D)*")), "AB\n", "prefix when group has a quantifier");
        TEST_RESULT_STRLST_Z(regExpPrefixList(STRDEF("^AB(C|D)+")), "AB\n", "prefix when group has a quantifier");
        TEST_RESULT_STRLST_Z(regExpPrefixList(STRDEF("^AB(C|D)?")), "AB\n", "prefix when group has a quantifier");
        TEST_RESULT_STRLST_Z(regExpPrefixList(STRDEF("^AB(C|D){0,1}")), "AB\n", "prefix when group has a quantifier");
        TEST_RESULT_STRLST_Z(regExpPrefixList(STRDEF("^(AB|CD)/")), "AB/\nCD/\n", "prefix for each alternative");
        TEST_RESULT_STRLST_Z(regExpPrefixList(STRDEF("^AB(C|D)/E.")), "ABC/E\nABD/E\n", "prefix for each alternative");
    }

    // *****************************************************************************************************************************
    if (testBegin("regExpMatchOne()"))
    {
        TEST_RESULT_BOOL(regExpMatchOne(STRDEF("^abc"), STRDEF("abcdef")), true, "match regexp");
        TEST_RESULT_BOOL(regExpMatchOne(STRDEF("^abc"), STRDEF("bcdef")), false, "no match regexp");
    }

    FUNCTION_HARNESS_RETURN_VOID();
}
