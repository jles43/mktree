#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "unity.h"
#include "unity_memory.h"
#include "internal.h"

#ifdef MKTREE_LINUX
#define ROOT "/"
#define SEP "/"
#define ABS_SOURCE "/B"
#define INSIDE "/TEST/A"
#else
#define ROOT "C:\\"
#define SEP "\\"
#define ABS_SOURCE "C:/B"
#define INSIDE "C:/test/A"
#endif
#define DEST ROOT "TEST"
#define BASE ROOT "TESTS"

static int fail_path;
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

/* Inject failure only in the parser's call to the path module. */
#define resolve_path(out,p) (fail_path ? NULL : resolve_path(out,p))
/* Exercise private helpers without exporting them from the parser. */
#include "parser.c"
#undef resolve_path
#undef ferror

static MkTree tree;
static FILE *input;

/* Give every test an independent description and allocation counter. */
void setUp(void)
{
    UnityMalloc_StartTest();
    fail_path = fail_read = 0;
    memset(&tree, 0, sizeof(tree));
    tree.root.path = tree.destination;
    tree.root.kind = DIRECTORY_ENTRY;
    strcpy(tree.template_path, BASE SEP "CASE.TRE");
    strcpy(tree.destination, DEST);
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
    TEST_ASSERT_EQUAL_STRING(DEST SEP "OTHER", root->next->path);
    TEST_ASSERT_NULL(root->next->next);
    TEST_ASSERT_NULL(root->next->child);
    sub = root->child;
    TEST_ASSERT_NOT_NULL(sub);
    TEST_ASSERT_EQUAL_STRING(DEST SEP "ROOT" SEP "SUB", sub->path);
    TEST_ASSERT_EQUAL_STRING(DEST SEP "ROOT" SEP "LAST", sub->next->path);
    TEST_ASSERT_NULL(sub->next->next);
    TEST_ASSERT_EQUAL_UINT32(5, sub->child->line);
    TEST_ASSERT_EQUAL_STRING(DEST SEP "ROOT" SEP "SUB" SEP "DEEP" SEP "X",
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

    parse("D T\nF A copy \"sub/a b\" hidden\nF B copy " ABS_SOURCE, MKTREE_OK);
    file = tree.root.child->child;
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_STRING(BASE SEP "sub" SEP "a b", file->data);
    TEST_ASSERT_EQUAL_STRING(ROOT "B", file->next->data);
}

/* Check lookup of parents and duplicate names with different case. */
static void name_case(void)
{
#ifdef MKTREE_LINUX
    parse("D T\nF A \"\"\nF a \"\"\nD t\nD t/B", MKTREE_OK);
    TEST_ASSERT_EQUAL_STRING(DEST "/t/B", tree.root.child->next->child->path);
    free_entries(&tree);
    parse("D T\nD t/B", MKTREE_ERR_INVALID_TEMPLATE);
#else
    parse("D T\nD t/B", MKTREE_OK);
    free_entries(&tree);
    parse("D T\nD t", MKTREE_ERR_INVALID_TEMPLATE);
#endif
}

/* Resolve copies against a string template's base without a separator. */
static void string_copies(void)
{
    TEST_ASSERT_EQUAL_INT(MKTREE_OK,
        parse_string(&tree, "D T\nF X copy sub/A", BASE));
    TEST_ASSERT_EQUAL_STRING(BASE SEP "sub" SEP "A",
        tree.root.child->child->data);
    free_entries(&tree);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_TEMPLATE,
        parse_string(&tree, "D T\nF X copy ../TEST/A", BASE));
}

/* Root destinations need just one separator for their first child. */
static void root_destination(void)
{
    strcpy(tree.destination, ROOT);
    TEST_ASSERT_EQUAL_INT(MKTREE_OK, parse_string(&tree, "D X", ROOT));
    TEST_ASSERT_EQUAL_STRING(ROOT "X", tree.root.child->path);
    free_entries(&tree);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_TEMPLATE,
        parse_string(&tree, "D X\nF A copy B", ROOT));
}

#ifdef MKTREE_LINUX
/* Preserve Linux source spelling and long file names under both compilers. */
static void linux_paths(void)
{
    const struct entry *file;

    parse("D T\nF A copy /test/A\nF B copy C:/B\nF C copy \\file\n"
        "F ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz \"\"",
        MKTREE_OK);
    file = tree.root.child->child;
    TEST_ASSERT_EQUAL_STRING("/test/A", file->data);
    TEST_ASSERT_EQUAL_STRING(BASE "/C:/B", file->next->data);
    TEST_ASSERT_EQUAL_STRING(BASE "/\\file", file->next->next->data);
}
#endif

/* Check leap days, DOS boundaries and the two-second time resolution. */
static void date_and_time(void)
{
    TEST_ASSERT_EQUAL_UINT(0x21, parse_date(19800101UL));
    TEST_ASSERT_EQUAL_UINT(0xff9f, parse_date(21071231UL));
    TEST_ASSERT_NOT_EQUAL(0, parse_date(20000229UL));
    TEST_ASSERT_EQUAL_UINT(0, parse_date(21000229UL));
    TEST_ASSERT_EQUAL_UINT(0, parse_date(19791231UL));
    TEST_ASSERT_EQUAL_UINT(0, parse_date(21080101UL));
    TEST_ASSERT_EQUAL_UINT(0, parse_date(20240001UL));
    TEST_ASSERT_EQUAL_UINT(0, parse_date(20241301UL));
    TEST_ASSERT_EQUAL_UINT(0, parse_date(20240400UL));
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
        parser.base_dir = BASE SEP;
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
        "D T/\tA", "D C:/A", "D T\\B", "D T", "D A/B", "D T/ A", "D A ",
        "F A", "F A   ", "F A/B \"\"", "F .. \"\"", "F X copy " INSIDE,
        "F X copy ../TEST", "F X copy " ROOT "../X", NULL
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
        "F A hex", "F A hex 0/", "F A hex :0", "F A copy",
        "F A random", "F A random 123",
        "F A hex 0", "F A hex GF", "F A hex ", "F A copy ",
        "F A copy \"\"", "F A copy \"open", "F A random -1@1",
        "F A random 1@", "F A random 4294967296@1",
        "F A random 1@4294967296", "F A random 1@18446744073709551616",
        NULL
    };

    reject_records(cases);
}

/* Accept tabs at token boundaries and the largest 32-bit seed. */
static void tab_separators(void)
{
    const struct entry *file;

    parse("D T\nF A hex\t00\thidden\nF B copy\tSRC\n"
        "F C random\t0@4294967295\ttime\t000000", MKTREE_OK);
    file = tree.root.child->child;
    TEST_ASSERT_EQUAL_UINT(_A_HIDDEN, file->props.attributes);
    TEST_ASSERT_EQUAL_STRING(BASE SEP "SRC", file->next->data);
    TEST_ASSERT_EQUAL_UINT32(0xffffffffUL, file->next->next->seed);
    TEST_ASSERT_TRUE(file->next->next->props.has_time);
}

/* Reject duplicate, malformed and incomplete property combinations. */
static void invalid_properties(void)
{
    static const char * const cases[] = {
        "F A \"\"hidden", "F A \"\" hidden hidden", "F A \"\" mystery",
        "F A \"\" secret", "F A \"\" year", "F A \"\" date 2024",
        "F A \"\" date unknown", "F A \"\" time unknown",
        "F A \"\" date 20240401 date 20240401 time 000000",
        "F A \"\" time 006000", "F A \"\" time 000060",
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
    strcpy(tree.destination, BASE);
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
    parser.base_dir = BASE SEP;
    parser.base_length = strlen(parser.base_dir);
    TEST_ASSERT_NOT_NULL(resolve_source(&parser, source, strlen(source),
        tree.destination));
    parser.base_dir = source;
    parser.base_length = strlen(source);
    TEST_ASSERT_NOT_NULL(resolve_source(&parser, "X", 1, tree.destination));
    TEST_ASSERT_FALSE(normalize_path(source));
    source[_MAX_PATH - 1] = 0;
    strcpy(tree.destination, source);
    parse("D X", MKTREE_ERR_INVALID_TEMPLATE);
}

/* Reject an unprepared handle before reading a template. */
static void missing_destination(void)
{
    strcpy(tree.template_path, "CASE.TRE");
    parse("D T", MKTREE_ERR_INVALID_PATH);
    tree.destination[0] = 0;
    parse("D T", MKTREE_ERR_INVALID_PATH);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_TEMPLATE,
        parse_string(&tree, "D T", ROOT));
    TEST_ASSERT_NULL(tree.root.child);
}

/* A failed source resolution must not append a file. */
static void unresolved_source(void)
{
    fail_path = 1;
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
        TEST_ASSERT_EQUAL_INT(MKTREE_OK, parse_string(&tree, data, ROOT));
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
    TEST_ASSERT_EQUAL_STRING(DEST SEP "T" SEP "B" SEP "B", file->path);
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
    TEST_ASSERT_EQUAL_STRING(DEST SEP "B", tree.root.child->next->path);
    TEST_ASSERT_EQUAL_STRING(DEST SEP "C", tree.root.child->next->next->path);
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
    RUN_TEST(name_case);
    RUN_TEST(string_copies);
    RUN_TEST(root_destination);
#ifdef MKTREE_LINUX
    RUN_TEST(linux_paths);
#endif
    RUN_TEST(date_and_time);
    RUN_TEST(invalid_paths);
    RUN_TEST(invalid_content);
    RUN_TEST(tab_separators);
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
