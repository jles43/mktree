#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "unity.h"
#include "unity_memory.h"

static int fail_format;

/* Inject a failed length query without changing the production API. */
static int test_format(char *out, size_t size, const char *fmt, va_list args)
{
    if (fail_format && size == 0)
        return -1;
    return vsnprintf(out, size, fmt, args);
}

#define vsnprintf test_format
#include "errors.c"
#undef vsnprintf

static MkTree tree, other;
static FILE *output;

/* Each handle owns its own list, even when both use the same template. */
void setUp(void)
{
    UnityMalloc_StartTest();
    fail_format = 0;
    memset(&tree, 0, sizeof(tree));
    memset(&other, 0, sizeof(other));
    strcpy(tree.template_path, "case.tre");
    strcpy(other.template_path, "case.tre");
}

/* Check for leaks even after an assertion or simulated failure. */
void tearDown(void)
{
    if (output)
        fclose(output);
    output = NULL;
    mktree_reset_errors(&tree);
    mktree_reset_errors(&other);
    UnityMalloc_EndTest();
}

/* Check both the saved code and the complete diagnostic. */
static void check_last(int code, const char *text)
{
    TEST_ASSERT_NOT_NULL(tree.last);
    TEST_ASSERT_EQUAL_INT(code, tree.last->code);
    TEST_ASSERT_EQUAL_STRING(text, tree.last->message);
    TEST_ASSERT_NULL(tree.last->next);
}

/* Check that the formatted message outlives both input strings. */
static void record_owns_text(void)
{
    char reason[] = "bad record";

    TEST_ASSERT_FALSE(mktree_has_errors(&tree));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_TEMPLATE,
        record_error(&tree, 70000UL, reason));
    reason[0] = 0;
    tree.template_path[0] = 0;
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
    check_last(MKTREE_ERR_INVALID_TEMPLATE, "case.tre:70000: bad record");
}

/* Validate messages for invalid arguments and destination selection. */
static void preparation_errors(void)
{
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_ARGUMENT, argument_error(&tree));
    check_last(MKTREE_ERR_INVALID_ARGUMENT,
        "Missing template or empty path argument");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_PATH, path_error(&tree, "bad"));
    check_last(MKTREE_ERR_INVALID_PATH, "bad: invalid path");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ALREADY_EXISTS, collision_error(&tree));
    check_last(MKTREE_ERR_ALREADY_EXISTS,
        "Automatic destination: already exists");
}

/* Check template open failures independently of file system permissions. */
static void open_errors(void)
{
    char text[256];

    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_NOT_FOUND, open_error(&tree, ENOENT));
    check_last(MKTREE_ERR_NOT_FOUND, "case.tre: not found");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ACCESS_DENIED, open_error(&tree, EACCES));
    check_last(MKTREE_ERR_ACCESS_DENIED, "case.tre: access denied");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_NOMEM, open_error(&tree, ENOMEM));
    check_last(MKTREE_ERR_NOMEM, "case.tre: out of memory");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, open_error(&tree, EIO));
    snprintf(text, sizeof(text), "case.tre: %s", strerror(EIO));
    check_last(MKTREE_ERR_READ, text);
}

/* Use runtime descriptions so the test is independent of locale. */
static void system_errors(void)
{
    char text[256];

    snprintf(text, sizeof(text), "input.bin: %s", strerror(ENOENT));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        source_error(&tree, "input.bin", ENOENT));
    check_last(MKTREE_ERR_READ, text);
    snprintf(text, sizeof(text), "old: %s", strerror(EACCES));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE,
        removal_error(&tree, "old", EACCES));
    check_last(MKTREE_ERR_REMOVE, text);
    snprintf(text, sizeof(text), "case.tre:12: sub: %s", strerror(EEXIST));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE,
        directory_error(&tree, 12UL, "sub", EEXIST));
    check_last(MKTREE_ERR_WRITE, text);
}

/* Keep the unsigned DOS error number separate from errno. */
static void attribute_error(void)
{
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ATTRIBUTES,
        hidden_error(&tree, 123456UL, "DIR", 65535U));
    check_last(MKTREE_ERR_ATTRIBUTES,
        "case.tre:123456: cannot set hidden attribute on DIR "
        "(DOS error 65535)");
}

/* Printing twice must preserve order, line endings and the list. */
static void print_in_order(void)
{
    char line[64];
    int i;

    record_error(&tree, 1UL, "first");
    record_error(&tree, 2UL, "second");
    mktree_print_errors(&tree, NULL);
    output = tmpfile();
    TEST_ASSERT_NOT_NULL(output);
    mktree_print_errors(&tree, output);
    mktree_print_errors(&tree, output);
    rewind(output);
    for (i = 0; i < 2; ++i) {
        TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), output));
        TEST_ASSERT_EQUAL_STRING("case.tre:1: first\n", line);
        TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), output));
        TEST_ASSERT_EQUAL_STRING("case.tre:2: second\n", line);
    }
    TEST_ASSERT_EQUAL_INT(EOF, fgetc(output));
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
}

/* Reset only the requested list and allow later diagnostics. */
static void reset_and_reuse(void)
{
    record_error(&tree, 1UL, "one");
    record_error(&other, 2UL, "two");
    mktree_reset_errors(&tree);
    mktree_reset_errors(&tree);
    TEST_ASSERT_FALSE(mktree_has_errors(&tree));
    TEST_ASSERT_NULL(tree.last);
    TEST_ASSERT_TRUE(mktree_has_errors(&other));
    record_error(&tree, 3UL, "three");
    TEST_ASSERT_EQUAL_PTR(tree.first, tree.last);
    check_last(MKTREE_ERR_INVALID_TEMPLATE, "case.tre:3: three");
}

/* No handle may be available after initial allocation failure. */
static void null_handle(void)
{
    TEST_ASSERT_FALSE(mktree_has_errors(NULL));
    mktree_print_errors(NULL, stdout);
    mktree_reset_errors(NULL);
}

/* A missing format must not index beyond the format table. */
static void unknown_code(void)
{
    TEST_ASSERT_EQUAL_INT(999, add_error(&tree, 999));
    TEST_ASSERT_FALSE(mktree_has_errors(&tree));
}

/* Preserve the caller's error code when formatting fails. */
static void formatting_failure(void)
{
    fail_format = 1;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, source_error(&tree, "A", EIO));
    TEST_ASSERT_FALSE(mktree_has_errors(&tree));
}

/* Allocation failure must leave earlier diagnostics intact. */
static void allocation_failure(void)
{
    record_error(&tree, 1UL, "first");
    UnityMalloc_MakeMallocFailAfterCount(0);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE,
        removal_error(&tree, "B", EACCES));
    check_last(MKTREE_ERR_INVALID_TEMPLATE, "case.tre:1: first");
}

/* Verify public lifecycle diagnostics including the first extra path. */
static void lifecycle_errors(void)
{
    struct entry item = { 0 };

    item.path = "out";
    item.line = 17;
    strcpy(tree.destination, "root");
    state_error(&tree);
    check_last(MKTREE_ERR_INVALID_STATE, "case.tre: invalid tree state");
    mode_error(&tree);
    check_last(MKTREE_ERR_INVALID_ARGUMENT, "Invalid write mode");
    exists_error(&tree);
    check_last(MKTREE_ERR_ALREADY_EXISTS, "root: already exists");
    contents_error(&tree, "root/x", 0);
    check_last(MKTREE_ERR_NOT_EMPTY, "root/x: destination is not empty");
    contents_error(&tree, "root/x", 1);
    check_last(MKTREE_ERR_UNEXPECTED_ENTRY, "root/x: unexpected entry");
    output_error(&tree, &item, "failed");
    check_last(MKTREE_ERR_WRITE, "case.tre:17: out: failed");
}

/* Verify code, width and signedness for all comparison diagnostics. */
static void verification_errors(void)
{
    struct entry item = { 0 };

    item.path = "X";
    item.kind = TEXT_FILE;
    item.size = 0xffffffffUL;
    item.crc32 = 0xabcdef01UL;
    item.props.attributes = _A_HIDDEN | _A_SYSTEM;
    item.props.date = 0x585d;
    item.props.time = 0x645c;
    missing_error(&tree, item.path);
    check_last(MKTREE_ERR_NOT_FOUND, "X: not found");
    extra_error(&tree, item.path, 0);
    check_last(MKTREE_ERR_UNEXPECTED_ENTRY, "X: unexpected file");
    extra_error(&tree, item.path, 1);
    check_last(MKTREE_ERR_UNEXPECTED_ENTRY, "X: unexpected directory");
    type_error(&tree, &item);
    check_last(MKTREE_ERR_TYPE, "X: expected file, found directory");
    item.kind = DIRECTORY_ENTRY;
    type_error(&tree, &item);
    check_last(MKTREE_ERR_TYPE, "X: expected directory, found file");
    item.kind = TEXT_FILE;
    size_error(&tree, &item, 2147483648UL);
    check_last(MKTREE_ERR_SIZE,
        "X: size mismatch (expected 4294967295, found 2147483648)");
    crc_error(&tree, &item, 1);
    check_last(MKTREE_ERR_CRC,
        "X: CRC32 mismatch (expected ABCDEF01, found 00000001)");
    attributes_error(&tree, &item, 0);
    check_last(MKTREE_ERR_ATTRIBUTES,
        "X: attributes mismatch (expected HS, found -)");
    attributes_error(&tree, &item, _A_RDONLY);
    check_last(MKTREE_ERR_ATTRIBUTES,
        "X: attributes mismatch (expected HS, found R)");
    date_error(&tree, &item, 0x21);
    check_last(MKTREE_ERR_DATE,
        "X: date mismatch (expected 2024-02-29, found 1980-01-01)");
    time_error(&tree, &item, 0);
    check_last(MKTREE_ERR_TIME,
        "X: time mismatch (expected 12:34:56, found 00:00:00)");
}

/* Run the diagnostic suite and propagate failures to the shell. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(verification_errors);
    RUN_TEST(lifecycle_errors);
    RUN_TEST(preparation_errors);
    RUN_TEST(open_errors);
    RUN_TEST(record_owns_text);
    RUN_TEST(system_errors);
    RUN_TEST(attribute_error);
    RUN_TEST(print_in_order);
    RUN_TEST(reset_and_reuse);
    RUN_TEST(null_handle);
    RUN_TEST(unknown_code);
    RUN_TEST(formatting_failure);
    RUN_TEST(allocation_failure);
    return UNITY_END();
}
