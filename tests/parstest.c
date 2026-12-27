#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "unity.h"
#include "unity_memory.h"

static int fail_fullpath;
static int fail_read;

/* Simulate a stream error when the reader reaches end of input. */
static int test_error(FILE *fp)
{
    if (!fail_read)
        return ferror(fp);
    errno = EIO;
    return 1;
}

#undef ferror
#define ferror test_error

/* Inject a runtime path failure only for the test that requests it. */
static char *test_fullpath(char *buffer, const char *path, size_t size)
{
    return fail_fullpath ? NULL : _fullpath(buffer, path, size);
}

#define _fullpath test_fullpath
/* Exercise private helpers without exporting them from the parser. */
#include "parser.c"
#undef _fullpath
#undef ferror

static MkTree tree;
static FILE *input;

/* Give every test an independent description and allocation counter. */
void setUp(void)
{
    UnityMalloc_StartTest();
    fail_fullpath = fail_read = 0;
    memset(&tree, 0, sizeof(tree));
    strcpy(tree.template_path, "C:\\TESTS\\CASE.TRE");
    strcpy(tree.destination, "C:\\TEST");
}

/* Release partial lists even when an assertion aborts a test. */
void tearDown(void)
{
    if (input)
        fclose(input);
    input = NULL;
    free_entries(&tree);
    mktree_reset_errors(&tree);
    UnityMalloc_EndTest();
}

/* Use a binary stream to preserve NUL, CRLF and DOS EOF markers. */
static void parse_bytes(const char *data, size_t size, int expected)
{
    input = tmpfile();
    TEST_ASSERT_NOT_NULL(input);
    TEST_ASSERT_EQUAL_UINT(size, fwrite(data, 1, size, input));
    rewind(input);
    TEST_ASSERT_EQUAL_INT(expected, parse_template(&tree, input));
    fclose(input);
    input = NULL;
}

/* Parse one complete template, including any final unterminated line. */
static void parse(const char *text, int expected)
{
    parse_bytes(text, strlen(text), expected);
}

/* Check mixed line endings, DOS EOF and links in both directions. */
static void directory_order(void)
{
    parse("\r\nD hidden ROOT\nD ROOT/SUB\r\nD OTHER\x1a", MKTREE_OK);
    TEST_ASSERT_EQUAL_UINT32(2, tree.head->line);
    TEST_ASSERT_EQUAL_UINT(_A_HIDDEN, tree.head->props.attributes);
    TEST_ASSERT_EQUAL_STRING("C:\\TEST\\ROOT\\SUB", tree.head->next->path);
    TEST_ASSERT_EQUAL_STRING("C:\\TEST\\OTHER", tree.tail->path);
    TEST_ASSERT_EQUAL_PTR(tree.head->next, tree.tail->prev);
    TEST_ASSERT_NULL(tree.head->prev);
    TEST_ASSERT_NULL(tree.tail->next);
}

/* Check escapes and payload ownership after reusing the line buffer. */
static void quoted_content(void)
{
    parse("D T\nF A \"a\\n\\\"\\\\\" hidden system  \nF B \"\"", MKTREE_OK);
    TEST_ASSERT_EQUAL_STRING("a\n\"\\", tree.head->next->data);
    TEST_ASSERT_EQUAL_UINT(_A_HIDDEN | _A_SYSTEM,
        tree.head->next->props.attributes);
    TEST_ASSERT_EQUAL_STRING("", tree.tail->data);
}

/* Preserve zero bytes and stop decoding before file properties. */
static void binary_content(void)
{
    static const unsigned char expected[] = { 0, 0xaf, 0xff };

    parse("D T\nF A hex 00 aF FF hidden", MKTREE_OK);
    TEST_ASSERT_EQUAL_INT(HEX_FILE, tree.tail->kind);
    TEST_ASSERT_EQUAL_UINT32(3, tree.tail->count);
    TEST_ASSERT_EQUAL_MEMORY(expected, tree.tail->data, sizeof(expected));
    TEST_ASSERT_EQUAL_UINT(_A_HIDDEN, tree.tail->props.attributes);
}

/* A large random file only needs a count and seed. */
static void random_limits(void)
{
    parse("D T\nF A random 4294967295@65536", MKTREE_OK);
    TEST_ASSERT_EQUAL_INT(RANDOM_FILE, tree.tail->kind);
    TEST_ASSERT_EQUAL_UINT32(0xffffffffUL, tree.tail->count);
    TEST_ASSERT_EQUAL_UINT32(65536UL, tree.tail->seed);
    TEST_ASSERT_NULL(tree.tail->data);
}

/* Resolve sources without opening them or confusing TEST with TESTS. */
static void copy_sources(void)
{
    parse("D T\nF A copy \"sub/a b\" hidden\nF B copy C:/B", MKTREE_OK);
    TEST_ASSERT_EQUAL_STRING("C:\\TESTS\\sub\\a b", tree.head->next->data);
    TEST_ASSERT_EQUAL_STRING("C:\\B", tree.tail->data);
}

/* Check leap days, DOS boundaries and the two-second time resolution. */
static void date_and_time(void)
{
    TEST_ASSERT_EQUAL_UINT(0x21, parse_date(19800101UL));
    TEST_ASSERT_EQUAL_UINT(0xff9f, parse_date(21071231UL));
    TEST_ASSERT_NOT_EQUAL(0, parse_date(20000229UL));
    TEST_ASSERT_EQUAL_UINT(0, parse_date(21000229UL));
    TEST_ASSERT_EQUAL_UINT(0, parse_date(19791231UL));
    TEST_ASSERT_EQUAL_UINT(0, parse_date(21080101UL));
    TEST_ASSERT_EQUAL_UINT(0, parse_date(20240431UL));
    parse("D T\nF A \"\" date 20240229 time 123457", MKTREE_OK);
    TEST_ASSERT_EQUAL_UINT(0x585d, tree.tail->props.date);
    TEST_ASSERT_EQUAL_UINT(0x645c, tree.tail->props.time);
}

/* Reject every bad record in isolation, retaining the line context. */
static void reject_records(const char * const *cases)
{
    struct parser parser;
    char line[128];

    for (; *cases; ++cases) {
        memset(&parser, 0, sizeof(parser));
        parser.tree = &tree;
        parser.base_dir = "C:\\TESTS\\";
        parser.base_length = strlen(parser.base_dir);
        parser.number = 1;
        strcpy(line, "D T");
        TEST_ASSERT_EQUAL_INT(0, parse_record(&parser, line));
        parser.number = 2;
        strcpy(line, *cases);
        TEST_ASSERT_EQUAL_INT_MESSAGE(MKTREE_ERR_INVALID_TEMPLATE,
            parse_record(&parser, line), *cases);
        TEST_ASSERT_TRUE(mktree_has_errors(&tree));
        free_entries(&tree);
        mktree_reset_errors(&tree);
    }
}

/* Reject paths outside the tree, duplicates and missing parents. */
static void invalid_paths(void)
{
    static const char * const cases[] = {
        "D ", "D /T", "D T/", "D T//A", "D ..", "D T/..", "D X.",
        "D C:/A", "D T\\B", "D t", "D A/B", "D T/ A", "D A ",
        "F A", "F A/B \"\"", "F .. \"\"", "F X copy C:/test/A", NULL
    };

    reject_records(cases);
}

/* Reject malformed payloads, including overflow and missing seeds. */
static void invalid_content(void)
{
    static const char * const cases[] = {
        "Z X", "F A other", "F A \"open", "F A \"\\x\"",
        "F A hex 0", "F A hex GF", "F A hex ", "F A copy ",
        "F A copy \"\"", "F A copy \"open", "F A random -1@1",
        "F A random 1@", "F A random 4294967296@1", NULL
    };

    reject_records(cases);
}

/* Reject duplicate, malformed and incomplete property combinations. */
static void invalid_properties(void)
{
    static const char * const cases[] = {
        "F A \"\"hidden", "F A \"\" hidden hidden", "F A \"\" mystery",
        "F A \"\" date 20230229", "F A \"\" date 20240229",
        "F A \"\" time 12345", "F A \"\" time 240000",
        "F A \"\" time 000000 time 010101", NULL
    };

    reject_records(cases);
}

/* A file must follow a directory, even when the file name is valid. */
static void missing_directory(void)
{
    parse("F A \"\"", MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_NULL(tree.head);
}

/* Embedded NUL and nonterminal DOS EOF must not hide trailing input. */
static void embedded_terminators(void)
{
    parse_bytes("D A\0X", 5, MKTREE_ERR_INVALID_TEMPLATE);
    parse_bytes("D A\x1aX", 5, MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_NULL(tree.head);
}

/* Reject a record longer than the available scratch space. */
static void record_limit(void)
{
    char line[BUFFER_SIZE];

    memset(line, 'A', sizeof(line));
    parse_bytes(line, sizeof(line), MKTREE_ERR_INVALID_TEMPLATE);
}

/* The destination must not contain the input template. */
static void protected_template(void)
{
    strcpy(tree.destination, "C:\\TESTS");
    parse("D A", MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_NULL(tree.head);
}

/* Reject output and source paths that exceed the platform limit. */
static void path_limits(void)
{
    struct parser parser = { 0 };
    char source[_MAX_PATH + 1];
    char path[5] = "A";
    char record[] = "ABC \"\"";
    char *content;

    TEST_ASSERT_NOT_NULL(file_destination(record, path, sizeof(path),
        &content));
    memset(source, 'a', sizeof(source) - 1);
    source[sizeof(source) - 1] = 0;
    parser.tree = &tree;
    parser.base_dir = "C:\\TESTS\\";
    parser.base_length = strlen(parser.base_dir);
    TEST_ASSERT_NOT_NULL(resolve_source(&parser, source, strlen(source),
        tree.destination));
    TEST_ASSERT_FALSE(normalize_path(source));
    source[_MAX_PATH - 1] = 0;
    strcpy(tree.destination, source);
    parse("D X", MKTREE_ERR_INVALID_TEMPLATE);
}

/* Reject an unprepared handle before reading a template. */
static void missing_destination(void)
{
    tree.destination[0] = 0;
    parse("D T", MKTREE_ERR_INVALID_PATH);
    TEST_ASSERT_NULL(tree.head);
}

/* A failed source resolution must not append a file. */
static void unresolved_source(void)
{
    fail_fullpath = 1;
    parse("D T\nF A copy FILE.BIN", MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_NOT_NULL(tree.head);
    TEST_ASSERT_NULL(tree.head->next);
}

/* Keep the first entry available for cleanup if the second fails. */
static void allocation_failure(void)
{
    UnityMalloc_MakeMallocFailAfterCount(1);
    parse("D T\nF A \"\"", MKTREE_ERR_NOMEM);
    TEST_ASSERT_EQUAL_PTR(tree.head, tree.tail);
    TEST_ASSERT_NOT_NULL(tree.head);
    TEST_ASSERT_NULL(tree.head->next);
}

/* A stream error is distinct from malformed template data. */
static void read_failure(void)
{
    fail_read = 1;
    parse("", MKTREE_ERR_READ);
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
}

/* Run the parser suite and propagate failures to the shell. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(read_failure);
    RUN_TEST(directory_order);
    RUN_TEST(quoted_content);
    RUN_TEST(binary_content);
    RUN_TEST(random_limits);
    RUN_TEST(copy_sources);
    RUN_TEST(date_and_time);
    RUN_TEST(invalid_paths);
    RUN_TEST(invalid_content);
    RUN_TEST(invalid_properties);
    RUN_TEST(missing_directory);
    RUN_TEST(embedded_terminators);
    RUN_TEST(record_limit);
    RUN_TEST(protected_template);
    RUN_TEST(path_limits);
    RUN_TEST(missing_destination);
    RUN_TEST(unresolved_source);
    RUN_TEST(allocation_failure);
    return UNITY_END();
}
