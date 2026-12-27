#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "unity.h"
#include "unity_memory.h"

static int fail_fullpath;
static int fail_read;

/* Simulate a stream error on the selected block read. */
static int test_error(FILE *fp)
{
    if (!fail_read || --fail_read)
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
    tree.root.path = tree.destination;
    tree.root.kind = DIRECTORY_ENTRY;
    strcpy(tree.template_path, "C:\\TESTS\\CASE.TRE");
    strcpy(tree.destination, "C:\\TEST");
}

/* Release partial trees even when an assertion aborts a test. */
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

/* Revisit a previous branch and preserve sibling order and line numbers. */
static void directory_order(void)
{
    struct entry *root;
    struct entry *sub;

    parse("\r\nD hidden ROOT\nD ROOT/SUB\r\nD OTHER\r"
        "D ROOT/SUB/DEEP\nF X \"data\"\nD ROOT/LAST\x1a", MKTREE_OK);
    root = tree.root.child;
    TEST_ASSERT_NOT_NULL(root);
    TEST_ASSERT_EQUAL_UINT32(2, root->line);
    TEST_ASSERT_EQUAL_UINT(_A_HIDDEN, root->props.attributes);
    TEST_ASSERT_EQUAL_STRING("C:\\TEST\\OTHER", root->next->path);
    TEST_ASSERT_NULL(root->next->next);
    TEST_ASSERT_NULL(root->next->child);
    sub = root->child;
    TEST_ASSERT_NOT_NULL(sub);
    TEST_ASSERT_EQUAL_STRING("C:\\TEST\\ROOT\\SUB", sub->path);
    TEST_ASSERT_EQUAL_STRING("C:\\TEST\\ROOT\\LAST", sub->next->path);
    TEST_ASSERT_NULL(sub->next->next);
    TEST_ASSERT_EQUAL_UINT32(5, sub->child->line);
    TEST_ASSERT_EQUAL_STRING("C:\\TEST\\ROOT\\SUB\\DEEP\\X",
        sub->child->child->path);
    TEST_ASSERT_EQUAL_UINT32(6, sub->child->child->line);
}

/* Check escapes and payload ownership after reusing the line buffer. */
static void quoted_content(void)
{
    const struct entry *file;

    parse("D T\nF A \"a\\n\\\"\\\\\" hidden system  \nF B \"\"", MKTREE_OK);
    file = tree.root.child->child;
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_STRING("a\n\"\\", file->data);
    TEST_ASSERT_EQUAL_UINT(_A_HIDDEN | _A_SYSTEM,
        file->props.attributes);
    TEST_ASSERT_EQUAL_STRING("", file->next->data);
}

/* Preserve zero bytes and stop decoding before file properties. */
static void binary_content(void)
{
    const struct entry *file;
    static const unsigned char expected[] = { 0, 0xaf, 0xff };

    parse("D T\nF A hex 00 aF FF hidden", MKTREE_OK);
    file = tree.root.child->child;
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_INT(HEX_FILE, file->kind);
    TEST_ASSERT_EQUAL_UINT32(3, file->count);
    TEST_ASSERT_EQUAL_MEMORY(expected, file->data, sizeof(expected));
    TEST_ASSERT_EQUAL_UINT(_A_HIDDEN, file->props.attributes);
}

/* A large random file only needs a count and seed. */
static void random_limits(void)
{
    const struct entry *file;

    parse("D T\nF A random 4294967295@65536", MKTREE_OK);
    file = tree.root.child->child;
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_INT(RANDOM_FILE, file->kind);
    TEST_ASSERT_EQUAL_UINT32(0xffffffffUL, file->count);
    TEST_ASSERT_EQUAL_UINT32(65536UL, file->seed);
    TEST_ASSERT_NULL(file->data);
}

/* Resolve sources without opening them or confusing TEST with TESTS. */
static void copy_sources(void)
{
    const struct entry *file;

    parse("D T\nF A copy \"sub/a b\" hidden\nF B copy C:/B", MKTREE_OK);
    file = tree.root.child->child;
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_STRING("C:\\TESTS\\sub\\a b", file->data);
    TEST_ASSERT_EQUAL_STRING("C:\\B", file->next->data);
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
    TEST_ASSERT_EQUAL_UINT(0x585d, tree.root.child->child->props.date);
    TEST_ASSERT_EQUAL_UINT(0x645c, tree.root.child->child->props.time);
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
    parse("D A\nF X \"\"\nD A/X/B", MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_NULL(tree.root.child->child->child);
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
    TEST_ASSERT_NULL(tree.root.child);
}

/* Embedded NUL and nonterminal DOS EOF must not hide trailing input. */
static void embedded_terminators(void)
{
    parse_bytes("D A\0X", 5, MKTREE_ERR_INVALID_TEMPLATE);
    parse_bytes("D A\x1aX", 5, MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_NULL(tree.root.child);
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
    TEST_ASSERT_NULL(tree.root.child);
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
    TEST_ASSERT_NULL(tree.root.child);
}

/* A failed source resolution must not append a file. */
static void unresolved_source(void)
{
    fail_fullpath = 1;
    parse("D T\nF A copy FILE.BIN", MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_NOT_NULL(tree.root.child);
    TEST_ASSERT_NULL(tree.root.child->child);
}

/* Keep the first entry available for cleanup if the second fails. */
static void allocation_failure(void)
{
    UnityMalloc_MakeMallocFailAfterCount(1);
    parse("D T\nF A \"\"", MKTREE_ERR_NOMEM);
    TEST_ASSERT_NOT_NULL(tree.root.child);
    TEST_ASSERT_NULL(tree.root.child->child);
    TEST_ASSERT_NULL(tree.root.child->next);
}

/* A stream error is distinct from malformed template data. */
static void read_failure(void)
{
    fail_read = 1;
    parse("", MKTREE_ERR_READ);
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
}

/* Each distinct pair counts once, with no overlapping pairs. */
static void endings(void)
{
    static const char * const cases[] = {
        "\r", "\n", "\r\n", "\n\r", "\r\r", "\n\n",
        "\n\n\r", "\n\r\n", "\r\n\r", "\r\n\r\n", "\n\r\n\r", NULL
    };
    unsigned i;
    char data[16];

    for (i = 0; cases[i]; ++i) {
        strcpy(data, cases[i]);
        strcat(data, "D A");
        TEST_ASSERT_EQUAL_INT(MKTREE_OK, parse_string(&tree, data, "C:\\"));
        TEST_ASSERT_EQUAL_UINT32(i < 4 ? 2 : 3, tree.root.child->line);
        free_entries(&tree);
    }
}

/* Split records, paired endings and DOS EOF at arbitrary boundaries. */
static void feed_chunks(size_t step)
{
    static const char data[] =
        "D T\r\nF A \"a long line spanning many input blocks\"\n\r"
        "D T/B\n\n\rF B hex 01 02\x1a";
    struct parser parser = { 0 };
    const struct entry *file;
    size_t left = sizeof(data) - 1;
    const char *p = data;
    size_t n;

    parser.tree = &tree;
    while (left) {
        n = left < step ? left : step;
        TEST_ASSERT_EQUAL_INT(0, parser_feed(&parser, p, n, 0));
        TEST_ASSERT_EQUAL_INT(0, parser_feed(&parser, NULL, 0, 0));
        TEST_ASSERT_EQUAL_INT(0, parser_feed(&parser, NULL, 0, 0));
        p += n;
        left -= n;
    }
    TEST_ASSERT_EQUAL_INT(0, parser_feed(&parser, NULL, 0, 1));
    TEST_ASSERT_EQUAL_STRING("a long line spanning many input blocks",
        tree.root.child->child->data);
    file = tree.root.child->child->next->child;
    TEST_ASSERT_EQUAL_UINT32(5, file->line);
    TEST_ASSERT_EQUAL_STRING("C:\\TEST\\T\\B\\B", file->path);
    TEST_ASSERT_EQUAL_UINT32(2, file->count);
    free_entries(&tree);
}

/* Include one-byte input and a block larger than most records. */
static void block_sizes(void)
{
    size_t step;

    for (step = 1; step <= 64; ++step)
        feed_chunks(step);
}

/* A DOS EOF at a block boundary still prohibits later bytes. */
static void split_eof(void)
{
    struct parser parser = { 0 };

    parser.tree = &tree;
    TEST_ASSERT_EQUAL_INT(0, parser_feed(&parser, "D A\x1a", 4, 0));
    TEST_ASSERT_EQUAL_INT(0, parser_feed(&parser, NULL, 0, 0));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_TEMPLATE,
        parser_feed(&parser, "\n", 1, 1));
    TEST_ASSERT_NULL(tree.root.child);
}

/* Reject missing descriptions and combinations with the root marker. */
static void empty_tree(void)
{
    static const char * const invalid[] = {
        "", "\r\n\n", "\x1a", "D hidden .", "D .\nD .", "D .\nD A\n",
        "D .\nF A \"\"", "D A\nD .", NULL
    };
    unsigned i;

    for (i = 0; invalid[i]; ++i) {
        parse(invalid[i], MKTREE_ERR_INVALID_TEMPLATE);
        free_entries(&tree);
        mktree_reset_errors(&tree);
    }
    parse("\nD .\r\n\x1a", MKTREE_OK);
    TEST_ASSERT_NULL(tree.root.child);
    TEST_ASSERT_NULL(tree.root.next);
}

/* Exercise final empty reads and a record starting at the last byte. */
static void exact_blocks(void)
{
    char data[2 * BUFFER_SIZE];

    memset(data, '\n', sizeof(data));
    memcpy(data, "D A", 3);
    parse_bytes(data, BUFFER_SIZE, MKTREE_OK);
    TEST_ASSERT_EQUAL_UINT32(1, tree.root.child->line);
    free_entries(&tree);
    memcpy(data + BUFFER_SIZE - 1, "D B", 3);
    memcpy(data + sizeof(data) - 3, "D C", 3);
    parse_bytes(data, sizeof(data), MKTREE_OK);
    TEST_ASSERT_EQUAL_STRING("C:\\TEST\\B", tree.root.child->next->path);
    TEST_ASSERT_EQUAL_STRING("C:\\TEST\\C", tree.root.child->next->next->path);
}

/* Count payload bytes only, even when the file buffer splits a record. */
static void maximum_record(void)
{
    char data[BUFFER_SIZE + 8];

    memset(data, 'a', sizeof(data));
    memcpy(data, "D X\nF A \"", 9);
    memcpy(data + 4 + 4094, "\"\r\n", 3);
    parse_bytes(data, 4 + 4095 + 2, MKTREE_OK);
    TEST_ASSERT_EQUAL_UINT(4089, strlen(tree.root.child->child->data));
    free_entries(&tree);
    memcpy(data + 4 + 4094, "a\"\n", 3);
    parse_bytes(data, 4 + 4096 + 1, MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_NULL(tree.root.child->child);
}

/* Do not parse a partial record when the next block read fails. */
static void partial_read_failure(void)
{
    char data[BUFFER_SIZE + 1];

    memset(data, '\n', sizeof(data));
    memcpy(data + BUFFER_SIZE - 3, "D X\n", 4);
    fail_read = 2;
    parse_bytes(data, sizeof(data), MKTREE_ERR_READ);
    TEST_ASSERT_NULL(tree.root.child);
}

/* Run the parser suite and propagate failures to the shell. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(endings);
    RUN_TEST(block_sizes);
    RUN_TEST(split_eof);
    RUN_TEST(empty_tree);
    RUN_TEST(exact_blocks);
    RUN_TEST(maximum_record);
    RUN_TEST(read_failure);
    RUN_TEST(partial_read_failure);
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
