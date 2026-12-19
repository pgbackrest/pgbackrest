/***********************************************************************************************************************************
Test JSON read/write
***********************************************************************************************************************************/

/***********************************************************************************************************************************
Test Run
***********************************************************************************************************************************/
static void
testRun(void)
{
    FUNCTION_HARNESS_VOID();

    // *****************************************************************************************************************************
    if (testBegin("JsonRead"))
    {
        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on no data");

        TEST_ERROR(jsonReadStr(jsonReadNew(STRDEF(""))), JsonFormatError, "expected data");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on invalid type");

        TEST_ERROR(jsonReadStr(jsonReadNew(STRDEF("x"))), JsonFormatError, "invalid type at: x");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on missing comma");

        JsonRead *read = NULL;

        TEST_ASSIGN(read, jsonReadNew(STRDEF("\r[\ttrue true]")), "new read");

        TEST_RESULT_VOID(jsonReadArrayBegin(read), "array begin");
        TEST_RESULT_BOOL(jsonReadBool(read), true, "bool true");
        jsonReadConsumeWhiteSpace(read);
        TEST_ERROR(jsonReadBool(read), JsonFormatError, "missing comma at: true]");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("reuse a reader across container and scalar values");

        String *const input = strNewZ("true");
        JsonRead *const reuse = jsonReadNew(input);
        TEST_RESULT_BOOL(jsonReadBool(reuse), true, "read scalar without stack");
        strFree(input);
        TEST_RESULT_PTR(jsonReadReset(reuse, STRDEF("{}")), reuse, "reset after freeing the prior input");
        jsonReadObjectBegin(reuse);
        jsonReadObjectEnd(reuse);
        const List *const stack = reuse->stack;
        TEST_RESULT_BOOL(jsonReadBool(jsonReadReset(reuse, STRDEF("false"))), false, "read scalar after object");
        TEST_RESULT_PTR(reuse->stack, stack, "retain stack allocation");
        jsonReadObjectBegin(jsonReadReset(reuse, STRDEF("{\"a\":1}")));
        jsonReadKeyRequireZ(reuse, "a");
        jsonReadObjectBegin(jsonReadReset(reuse, STRDEF("{\"b\":2}")));
        TEST_RESULT_STR_Z(jsonReadKey(reuse), "b", "read key after reset with the value of a key unread");
        TEST_RESULT_VOID(jsonReadValidate(jsonReadReset(reuse, STRDEF("{\"a\":[1,true,null]} "))), "validate after reset");
        jsonReadArrayBegin(jsonReadReset(reuse, STRDEF("[1")));
        TEST_ERROR(
            jsonReadValidate(reuse), AssertError,
            "assertion '!this->complete && (this->stack == NULL || lstEmpty(this->stack))' failed");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("expect a key after skipping values that move and grow a reused stack");

        // Each object read moves the stack up one item, so the next object is stored in the last allocated item
        JsonRead *const moved = jsonReadNew(EMPTY_STR);

        for (unsigned int readIdx = 1; readIdx < LIST_INITIAL_SIZE; readIdx++)
            jsonReadValidate(jsonReadReset(moved, STRDEF("{}")));

        // Skipping the first array moves the object to the first allocated item and skipping the second array grows the stack
        jsonReadObjectBegin(jsonReadReset(moved, STRDEF("{\"a\":[],\"b\":[[[[[[[[]]]]]]]],\"d\":1}")));
        const void *const objectItem = lstGetLast(moved->stack);
        TEST_RESULT_BOOL(jsonReadKeyExpectZ(moved, "c"), false, "key not found");
        TEST_RESULT_BOOL(lstGetLast(moved->stack) != objectItem, true, "object moved in the stack");
        TEST_RESULT_UINT(jsonReadUInt(jsonReadKeyRequireZ(moved, "d")), 1, "read next key");
        TEST_RESULT_VOID(jsonReadObjectEnd(moved), "object end");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on unexpected comma");

        TEST_ERROR(jsonReadStr(jsonReadNew(STRDEF(" ,\"a\""))), JsonFormatError, "unexpected comma at: ,\"a\"");

        TEST_ASSIGN(read, jsonReadNew(STRDEF("[,true]")), "new read");

        TEST_RESULT_VOID(jsonReadArrayBegin(read), "array begin");
        TEST_ERROR(jsonReadBool(read), JsonFormatError, "unexpected comma at: ,true]");

        TEST_ERROR(jsonReadValidate(jsonReadNew(STRDEF("{\"a\":,\"b\"}"))), JsonFormatError, "unexpected comma at: ,\"b\"}");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on mismatched container end");

        TEST_ASSIGN(read, jsonReadNew(STRDEF("\r{ ] ")), "new read");

        TEST_RESULT_VOID(jsonReadObjectBegin(read), "object begin");
        jsonReadConsumeWhiteSpace(read);
        TEST_ERROR(jsonReadObjectEnd(read), JsonFormatError, "expected } but found ] at: ] ");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on no digits in number");

        TEST_ERROR(jsonReadNumber(jsonReadNew(STRDEF("a"))), JsonFormatError, "no digits found at: a");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on number larger than available buffer");

        TEST_ERROR(
            jsonReadNumber(jsonReadNew(STRDEF("9999999999999999999999999999999999999999999999999999999999999999"))),
            JsonFormatError, "invalid number at: 9999999999999999999999999999999999999999999999999999999999999999");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on invalid ascii encoding");

        TEST_ERROR(jsonReadStr(jsonReadNew(STRDEF("\"\\u1111"))), JsonFormatError, "unable to decode at: \\u1111");
        TEST_ERROR(jsonReadStr(jsonReadNew(STRDEF("\"\\u00x1"))), JsonFormatError, "unable to decode at: \\u00x1");
        TEST_ERROR(jsonReadStr(jsonReadNew(STRDEF("\"\\u00a"))), JsonFormatError, "unable to decode at: \\u00a");
        TEST_ERROR(jsonReadStr(jsonReadNew(STRDEF("\"\\u0000\""))), JsonFormatError, "unable to decode at: \\u0000\"");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on maximum depth");

        String *const depthArray = strNew();
        String *const depthObject = strNew();

        for (unsigned int depthIdx = 0; depthIdx < 32; depthIdx++)
        {
            strCatChr(depthArray, '[');
            strCatZ(depthObject, "{\"a\":");
        }

        TEST_ERROR(jsonToVar(strNewFmt("%s{", strZ(depthArray))), JsonFormatError, "maximum depth of 32 exceeded at: {");
        TEST_ERROR(
            jsonReadValidate(jsonReadNew(strNewFmt("%s[", strZ(depthObject)))), JsonFormatError,
            "maximum depth of 32 exceeded at: [");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on invalid escape");

        TEST_ERROR(jsonReadStr(jsonReadNew(STRDEF("\"\\xy"))), JsonFormatError, "invalid escape character at: \\xy");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on unterminated string");

        TEST_ERROR(jsonReadStr(jsonReadNew(STRDEF("\""))), JsonFormatError, "expected '\"' but found null delimiter");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on invalid bool");

        TEST_ERROR(jsonReadBool(jsonReadNew(STRDEF("fase"))), JsonFormatError, "expected boolean at: fase");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on invalid integers");

        TEST_ERROR(
            jsonReadInt(jsonReadNew(strNewFmt("%" PRId64, (int64_t)INT_MIN - 1))), JsonFormatError,
            "-2147483649 is out of range for int");
        TEST_ERROR(
            jsonReadInt(jsonReadNew(strNewFmt("%" PRId64, (int64_t)INT_MAX + 1))), JsonFormatError,
            "2147483648 is out of range for int");
        TEST_ERROR(
            jsonReadInt64(jsonReadNew(strNewFmt("%" PRIu64, (uint64_t)INT64_MAX + 1))), JsonFormatError,
            "9223372036854775808 is out of range for int64");
        TEST_ERROR(jsonReadUInt(jsonReadNew(STRDEF("-1"))), JsonFormatError, "-1 is out of range for uint");
        TEST_ERROR(
            jsonReadUInt(jsonReadNew(strNewFmt("%" PRIu64, (uint64_t)UINT_MAX + 1))), JsonFormatError,
            "4294967296 is out of range for uint");
        TEST_ERROR(jsonReadUInt64(jsonReadNew(STRDEF("-1"))), JsonFormatError, "-1 is out of range for uint64");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on invalid null");

        TEST_ERROR(jsonReadNull(jsonReadNew(STRDEF("nil"))), JsonFormatError, "expected null at: nil");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on escape characters in key");

        TEST_ASSIGN(read, jsonReadNew(STRDEF("{\"\\\"")), "new read");

        TEST_RESULT_VOID(jsonReadObjectBegin(read), "object begin");
        jsonReadConsumeWhiteSpace(read);
        TEST_ERROR(jsonReadKey(read), JsonFormatError, "escape character not allowed in key at: \\\"");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on unterminated key");

        TEST_ASSIGN(read, jsonReadNew(STRDEF("{\"")), "new read");

        TEST_RESULT_VOID(jsonReadObjectBegin(read), "object begin");
        jsonReadConsumeWhiteSpace(read);
        TEST_ERROR(jsonReadKey(read), JsonFormatError, "expected '\"' but found null delimiter");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("error on missing : after key");

        TEST_ASSIGN(read, jsonReadNew(STRDEF("\r{ \"key1\"xxx")), "new read");

        TEST_RESULT_VOID(jsonReadObjectBegin(read), "object begin");
        TEST_ERROR(jsonReadKey(read), JsonFormatError, "expected : after key 'key1' at: xxx");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("scalar");

        TEST_ASSIGN(read, jsonReadNew(STRDEF("\rtrue\t")), "new read");

        TEST_RESULT_BOOL(jsonReadBool(read), true, "bool true");
        TEST_ERROR(jsonReadBool(read), FormatError, "JSON read is complete");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("complex");

        #define TEST_VARIANT                                        "[-1,true,\"zxv\",{\"key1\":null,\"key2\":777}]"

        const String *json = STRDEF(
            "\t\r\n "                                               // Leading whitespace
            "[\n"
            "    {"
            "        \"key1\"\t: \"\\u0076\\na\\tlu e\\f\\b\\/\\\\\\\"\\r1\","
            "        \"key2\"\t: 777,"
            "        \"key3\"\t: 777,"
            "        \"key4\"\t: 9223372036854775807"
            "    },"
            "    \"abc\\/\","
            "    \"def\","
            "    null,"
            "    [\"a\", \"b\"],"
            "    123,"
            "    18446744073709551615,"
            "    -1,"
            "    -9223372036854775807,"
            "    [true, {\"key1\":null,\"key1\":\"value1\"}],"
            "    true,"
            "    " TEST_VARIANT ","
            "    false\n"
            "]"
            " ");                                                  // Extra whitespace at the end

        TEST_ASSIGN(read, jsonReadNew(strNewFmt("%s]", strZ(json))), "new read");

        TEST_RESULT_VOID(jsonReadArrayBegin(read), "array begin");
        jsonReadConsumeWhiteSpace(read);
        TEST_ERROR_FMT(jsonReadArrayEnd(read), JsonFormatError, "expected ] but found { at: %s", read->json);

        TEST_RESULT_VOID(jsonReadObjectBegin(read), "object begin");
        TEST_RESULT_BOOL(jsonReadKeyExpect(read, STRDEF("key0")), false, "expect key0");
        TEST_RESULT_STR_Z(jsonReadKey(read), "key1", "key1");
        jsonReadConsumeWhiteSpace(read);
        TEST_ERROR_FMT(jsonReadKey(read), AssertError, "key has already been read at: %s", read->json);
        TEST_RESULT_STR_Z(jsonReadStr(read), "v\na\tlu e\f\b/\\\"\r1", "str");
        TEST_ERROR_FMT(jsonReadStr(read), AssertError, "key has not been read at: %s", read->json);
        TEST_ERROR(jsonReadKeyRequire(read, STRDEF("key1")), JsonFormatError, "required key 'key1' not found");
        TEST_RESULT_VOID(jsonReadKeyRequire(read, STRDEF("key2")), "key2");
        jsonReadConsumeWhiteSpace(read);
        TEST_ERROR_FMT(jsonReadStr(read), JsonFormatError, "expected 'str' but found 'nmbr' at: %s", read->json);
        TEST_RESULT_INT(jsonReadInt(read), 777, "int");
        TEST_RESULT_BOOL(jsonReadKeyExpectZ(read, "key4"), true, "expect key4");
        TEST_RESULT_INT(jsonReadInt64(read), INT64_MAX, "int");
        TEST_RESULT_BOOL(jsonReadKeyExpectStrId(read, STRID5("key5", 0xee4ab0)), false, "do not expect key5");
        TEST_ERROR(jsonReadKeyRequireStrId(read, STRID5("key5", 0xee4ab0)), JsonFormatError, "required key 'key5' not found");
        TEST_ERROR(jsonReadKeyRequireZ(read, "key5"), JsonFormatError, "required key 'key5' not found");
        TEST_RESULT_VOID(jsonReadObjectEnd(read), "object end");

        TEST_RESULT_STR_Z(jsonReadStr(read), "abc/", "str");
        TEST_RESULT_STR_Z(strNewStrId(jsonReadStrId(read)), "def", "strid");
        TEST_RESULT_STR_Z(jsonReadStr(read), NULL, "str null");
        TEST_RESULT_STRLST_Z(jsonReadStrLst(read), "a\nb\n", "str list");
        TEST_RESULT_UINT(jsonReadUInt(read), 123, "uint");
        TEST_RESULT_UINT(jsonReadUInt64(read), 18446744073709551615U, "uint64");
        TEST_RESULT_INT(jsonReadInt(read), -1, "int");
        TEST_RESULT_INT(jsonReadInt64(read), -9223372036854775807L, "int64");
        TEST_RESULT_VOID(jsonReadSkip(read), "skip");
        TEST_RESULT_BOOL(jsonReadBool(read), true, "bool true");
        TEST_RESULT_STR_Z(jsonFromVar(jsonReadVar(read)), TEST_VARIANT, "var");
        TEST_RESULT_BOOL(jsonReadBool(read), false, "bool false");

        TEST_RESULT_VOID(jsonReadArrayEnd(read), "array end");
        TEST_ERROR(jsonReadArrayEnd(read), FormatError, "JSON read is complete");

        TEST_RESULT_VOID(jsonReadFree(read), "free");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("variant");

        TEST_RESULT_STR_Z(varStr(jsonToVar(STRDEF("\"test\""))), "test", "var");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("validate");

        TEST_RESULT_VOID(jsonReadValidate(jsonReadNew(json)), "valid");
        TEST_RESULT_VOID(jsonReadValidate(jsonReadNew(STRDEF("[\"\\u0041\",\"\\u1234\"]"))), "valid escapes before end of string");
        TEST_RESULT_VOID(jsonReadValidate(jsonReadNew(STRDEF("[\"\\u003c\",\"\\uFFFF\"]"))), "valid hex escapes");
        TEST_ERROR(jsonReadValidate(jsonReadNew(STRDEF("\"\\u0041"))), JsonFormatError, "expected '\"' but found null delimiter");
        TEST_ERROR(jsonReadValidate(jsonReadNew(STRDEF("\"\\u000"))), JsonFormatError, "unable to decode at: \\u000");
        TEST_ERROR(jsonReadValidate(jsonReadNew(STRDEF("\""))), JsonFormatError, "expected '\"' but found null delimiter");
        TEST_ERROR(jsonReadValidate(jsonReadNew(STRDEF("\"\\"))), JsonFormatError, "expected '\"' but found null delimiter");
        TEST_ERROR(jsonReadValidate(jsonReadNew(STRDEF("{\"key\"x"))), JsonFormatError, "expected : after key at: x");
        TEST_ERROR(jsonReadValidate(jsonReadNew(strNewFmt("%s]", strZ(json)))), JsonFormatError, "characters after JSON at: ]");
    }

    // *****************************************************************************************************************************
    if (testBegin("JsonWrite"))
    {
        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("complex");

        JsonWrite *write = NULL;

        TEST_ASSIGN(write, jsonWriteNewP(), "new write");

        TEST_RESULT_VOID(jsonWriteArrayBegin(write), "array begin");
        TEST_RESULT_VOID(jsonWriteBool(write, true), "bool true");
        TEST_RESULT_VOID(jsonWriteInt(write, 55), "int 55");
        TEST_RESULT_VOID(jsonWriteInt64(write, INT64_MIN), "int64 min");
        TEST_RESULT_VOID(jsonWriteStr(write, STRDEF("two\nlines")), "str with two lines");

        TEST_RESULT_VOID(jsonWriteObjectBegin(write), "object begin");
        TEST_ERROR(jsonWriteBool(write, false), JsonFormatError, "key has not been written");
        TEST_ERROR(
            jsonWriteKeyZ(write, "1234567890123456789012345678901234567890123456789012345678901234567"), AssertError,
            "key '1234567890123456789012345678901234567890123456789012345678901234567' must not be longer than 66 bytes");
        TEST_RESULT_VOID(jsonWriteKey(write, STRDEF("flag")), "key 'flag'");
        TEST_ERROR(jsonWriteKey(write, STRDEF("flag")), JsonFormatError, "key has already been written");
        TEST_RESULT_VOID(jsonWriteBool(write, false), "bool false");
        TEST_ERROR(jsonWriteKey(write, STRDEF("flag")), JsonFormatError, "key 'flag' is not after prior key 'flag'");
        TEST_RESULT_VOID(jsonWriteKeyStrId(write, STRID5("key5", 0xee4ab0)), "key 'key5'");
        TEST_RESULT_VOID(jsonWriteStrFmt(write, "%d", 898), "str fmt");
        TEST_RESULT_VOID(jsonWriteKeyZ(write, "val"), "key 'val'");
        TEST_RESULT_VOID(jsonWriteUInt64(write, UINT64_MAX), "uint64 max");
        TEST_RESULT_VOID(jsonWriteObjectEnd(write), "object end");

        StringList *list = strLstNew();
        strLstAddZ(list, "a");
        strLstAddZ(list, "\n\"a\\\r\t\bbc");

        TEST_RESULT_VOID(jsonWriteStrLst(write, list), "write str list");

        TEST_RESULT_VOID(jsonWriteUInt(write, 66), "write int 66");
        TEST_RESULT_VOID(jsonWriteJson(write, NULL), "null json");
        TEST_RESULT_VOID(jsonWriteJson(write, STRDEF("{}")), "json");
        TEST_RESULT_VOID(jsonWriteZ(write, NULL), "null z");
        TEST_RESULT_VOID(jsonWriteZ(write, "a string\f"), "z");
        TEST_RESULT_VOID(jsonWriteStrId(write, strIdFromZ("hilly")), "strid");
        TEST_RESULT_VOID(jsonWriteVar(write, varNewKv(NULL)), "null kv");
        TEST_RESULT_VOID(jsonWriteStr(write, NULL), "null str");
        TEST_RESULT_VOID(jsonWriteArrayEnd(write), "array end");

        TEST_ERROR(jsonWriteUInt(write, 66), JsonFormatError, "JSON write is complete");

        TEST_RESULT_STR_Z(
            jsonWriteResult(write),
            // {uncrustify_off - indentation}
            "["
                "true,"
                "55,"
                "-9223372036854775808,"
                "\"two\\nlines\","
                "{"
                    "\"flag\":false,"
                    "\"key5\":\"898\","
                    "\"val\":18446744073709551615"
                "},"
                "[\"a\",\"\\n\\\"a\\\\\\r\\t\\bbc\"],"
                "66,"
                "null,"
                "{},"
                "null,"
                "\"a string\\f\","
                "\"hilly\","
                "null,"
                "null"
            "]",
            // {uncrustify_on}
            "json result");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("reuse a writer across container and scalar values");

        const List *const stack = write->stack;
        TEST_RESULT_PTR(jsonWriteReset(write), write, "reset completed write");
        TEST_RESULT_PTR(write->stack, stack, "container stack retained");
        TEST_RESULT_STR_Z(jsonWriteResult(jsonWriteStr(write, STRDEF("a"))), "\"a\"", "write scalar after container");

        TEST_RESULT_VOID(jsonWriteKeyZ(jsonWriteObjectBegin(jsonWriteReset(write)), "z"), "write object and key after scalar");
        TEST_RESULT_VOID(jsonWriteObjectBegin(jsonWriteReset(write)), "write object after reset with an object open and a key set");
        TEST_RESULT_VOID(jsonWriteBool(jsonWriteKeyZ(write, "a"), true), "write a key that sorts before the prior key");
        TEST_RESULT_STR_Z(jsonWriteResult(jsonWriteObjectEnd(write)), "{\"a\":true}", "container result");
        TEST_RESULT_VOID(jsonWriteFree(write), "free");

        String *const external = strNew();
        TEST_ASSIGN(write, jsonWriteNewP(.json = external), "writer with caller-owned output");
        TEST_RESULT_VOID(jsonWriteStr(write, STRDEF("long scalar")), "first scalar");
        TEST_RESULT_VOID(jsonWriteNull(jsonWriteReset(write)), "reset a writer that has no stack");
        TEST_RESULT_STR_Z(external, "null", "caller-owned output reused");

        // -------------------------------------------------------------------------------------------------------------------------
        TEST_TITLE("variant");

        TEST_RESULT_STR_Z(jsonFromVar(varNewStr(NULL)), "null", "null str");
        TEST_RESULT_STR_Z(jsonFromVar(varNewVarLst(NULL)), "null", "null var lst");
        TEST_RESULT_STR_Z(jsonFromVar(varNewUInt(47)), "47", "uint");
        TEST_RESULT_STR_Z(jsonFromVar(varNewInt(-99)), "-99", "int");
    }

    FUNCTION_HARNESS_RETURN_VOID();
}
