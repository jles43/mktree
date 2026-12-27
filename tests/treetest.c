#include <direct.h>
#include <dos.h>
#include <errno.h>
#include <io.h>
#include <stdio.h>
#include <string.h>
#include "unity.h"

#define ROOT "UTTREE"
#define DIR_PATH ROOT "\\SUB"
#define FILE_PATH DIR_PATH "\\A.BIN"
#define SOURCE ROOT "\\SRC.BIN"

static int fail_unlink;
static int fail_attr;

/* Fail a chosen number of unlink attempts, then use the real file. */
static int test_unlink(const char *path)
{
    if (!fail_unlink)
        return unlink(path);
    --fail_unlink;
    errno = EACCES;
    return -1;
}

/* Model a file system that refuses attribute changes. */
static unsigned test_setattr(const char *path, unsigned attr)
{
    return fail_attr ? 5 : _dos_setfileattr(path, attr);
}

enum fault {
    NONE, WRITE_FAIL, CLOCK_FAIL, READ_TIME_FAIL, SET_TIME_FAIL,
    STREAM_FAIL, CLOSE_FAIL
};
static enum fault fault;

/* Close the actual stream even when simulating a delayed I/O error. */
static int test_close(FILE *fp)
{
    int result = fclose(fp);

    if (fault != CLOSE_FAIL)
        return result;
    fault = NONE;
    return EOF;
}

/* Model a clock outside the representable DOS year range. */
static void test_date(struct dosdate_t *date)
{
    if (fault == CLOCK_FAIL)
        date->year = 2108;
    else
        _dos_getdate(date);
}

/* Only the translation unit under test sees these failures. */
#define fclose test_close
#define fdopen(d,m) (fault == STREAM_FAIL ? NULL : fdopen(d,m))
#define fputc(c,f) (fault == WRITE_FAIL ? EOF : fputc(c,f))
#define fwrite(b,s,n,f) (fault == WRITE_FAIL ? 0 : fwrite(b,s,n,f))
#define _dos_getdate test_date
#define _dos_getftime(d,a,b) \
    (fault == READ_TIME_FAIL ? 1 : _dos_getftime(d,a,b))
#define _dos_setftime(d,a,b) \
    (fault == SET_TIME_FAIL ? 1 : _dos_setftime(d,a,b))
#define unlink test_unlink
#define _dos_setfileattr test_setattr
#include "mktree.c"
#undef _dos_setfileattr
#undef fclose
#undef fdopen
#undef fputc
#undef fwrite
#undef _dos_getdate
#undef _dos_getftime
#undef _dos_setftime
#undef unlink

static MkTree tree;
static struct entry dir, file;
static int owned;
static FILE *stream;

/* Reserve a fresh root before making any changes to its contents. */
void setUp(void)
{
    fault = NONE;
    fail_unlink = fail_attr = 0;
    memset(&tree, 0, sizeof(tree));
    memset(&dir, 0, sizeof(dir));
    memset(&file, 0, sizeof(file));
    strcpy(tree.template_path, "case.tre");
    tree.head = &dir;
    tree.tail = &file;
    dir.kind = DIRECTORY_ENTRY;
    dir.path = DIR_PATH;
    dir.next = &file;
    file.prev = &dir;
    file.kind = TEXT_FILE;
    file.path = FILE_PATH;
    file.data = "test";
    owned = mkdir(ROOT) == 0;
    TEST_ASSERT_TRUE_MESSAGE(owned, "cannot reserve " ROOT);
}

/* Never clean up an existing root or follow paths supplied by a test. */
void tearDown(void)
{
    int rc;

    if (stream)
        fclose(stream);
    stream = NULL;
    mktree_reset_errors(&tree);
    if (!owned)
        return;
    _dos_setfileattr(FILE_PATH, _A_NORMAL);
    unlink(FILE_PATH);
    unlink(SOURCE);
    _dos_setfileattr(DIR_PATH, _A_NORMAL);
    rmdir(DIR_PATH);
    rc = rmdir(ROOT);
    owned = 0;
    TEST_ASSERT_EQUAL_INT(0, rc);
}

/* Read a small binary payload and require exact length. */
static void check_bytes(const unsigned char *expected, size_t count)
{
    unsigned char data[16];

    stream = fopen(FILE_PATH, "rb");
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_UINT(count, fread(data, 1, sizeof(data), stream));
    TEST_ASSERT_TRUE(feof(stream));
    TEST_ASSERT_EQUAL_MEMORY(expected, data, count);
}

/* Compare a known seed with an independent sequence. */
static void random_sequence(void)
{
    static const unsigned char expected[] = {60,94,129,180,12,94,198,142};

    file.kind = RANDOM_FILE;
    file.seed = 1;
    file.count = sizeof(expected);
    TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 0));
    check_bytes(expected, sizeof(expected));
}

/* Embedded NUL and DOS EOF are payload bytes in a hex file. */
static void hex_content(void)
{
    unsigned char data[] = { 0, 0x1a, 0xff };

    file.kind = HEX_FILE;
    file.data = (char *)data;
    file.count = sizeof(data);
    TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 0));
    check_bytes(data, sizeof(data));
}

/* A second cycle uses the original description and a clean root. */
static void repeated_cycles(void)
{
    int i;

    for (i = 0; i < 2; ++i) {
        TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 0));
        TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 1));
        TEST_ASSERT_EQUAL_INT(-1, access(DIR_PATH, 0));
    }
    TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 1));
    TEST_ASSERT_FALSE(mktree_has_errors(&tree));
}

/* Check a short final block after two full copy buffers. */
static void copy_blocks(void)
{
    int i;

    stream = fopen(SOURCE, "wb");
    TEST_ASSERT_NOT_NULL(stream);
    for (i = 0; i < 2051; ++i)
        TEST_ASSERT_NOT_EQUAL(EOF, fputc(i & 255, stream));
    fclose(stream);
    stream = NULL;
    file.kind = COPY_FILE;
    file.data = SOURCE;
    TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 0));
    TEST_ASSERT_FALSE(file.props.has_time);
    stream = fopen(FILE_PATH, "rb");
    TEST_ASSERT_NOT_NULL(stream);
    for (i = 0; i < 2051; ++i)
        TEST_ASSERT_EQUAL_INT(i & 255, fgetc(stream));
    TEST_ASSERT_EQUAL_INT(EOF, fgetc(stream));
}

/* Missing sources leave the new directory available for inspection. */
static void missing_source(void)
{
    file.kind = COPY_FILE;
    file.data = SOURCE;
    TEST_ASSERT_EQUAL_INT(1, process_tree(&tree, 0));
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
    TEST_ASSERT_EQUAL_INT(0, access(DIR_PATH, 0));
    TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 1));
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
}

/* Existing entries must survive a failed exclusive create. */
static void existing_entries(void)
{
    TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 0));
    TEST_ASSERT_EQUAL_INT(1, process_tree(&tree, 0));
    file.data = "overwrite";
    TEST_ASSERT_NOT_NULL(create_file(&tree, &file));
    check_bytes((const unsigned char *)"test", 4);
}

/* A file record must never remove a directory of the same name. */
static void wrong_type(void)
{
    TEST_ASSERT_EQUAL_INT(0, mkdir(DIR_PATH));
    file.path = DIR_PATH;
    TEST_ASSERT_EQUAL_INT(-1, delete_entry(&file));
    TEST_ASSERT_EQUAL_INT(EINVAL, errno);
    TEST_ASSERT_EQUAL_INT(0, access(DIR_PATH, 0));
}

/* Leave an unlisted file in place and report its nonempty parent. */
static void foreign_file(void)
{
    TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 0));
    tree.tail = &dir;
    TEST_ASSERT_EQUAL_INT(1, process_tree(&tree, 1));
    TEST_ASSERT_EQUAL_INT(0, access(FILE_PATH, 0));
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
}

/* A time-only request must leave the description date unspecified. */
static void time_only(void)
{
    file.props.has_time = 1;
    file.props.time = 0x645c;
    TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 0));
    TEST_ASSERT_EQUAL_UINT(0, file.props.date);
    TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 1));
    TEST_ASSERT_FALSE(set_modified_time(FILE_PATH, &file.props));
}

/* Report attribute failures on both a directory and a file. */
static void attribute_failure(void)
{
    dir.props.attributes = _A_HIDDEN;
    fail_attr = 1;
    TEST_ASSERT_EQUAL_INT(1, process_tree(&tree, 0));
    file.props.attributes = _A_SYSTEM;
    TEST_ASSERT_EQUAL_STRING("cannot set file attributes",
        create_file(&tree, &file));
}

/* Restore hidden status after a retry fails, then allow another try. */
static void unlink_retry(void)
{
    unsigned attr;

    file.props.attributes = _A_HIDDEN;
    TEST_ASSERT_EQUAL_INT(0, process_tree(&tree, 0));
    fail_unlink = 2;
    TEST_ASSERT_EQUAL_INT(-1, delete_file(FILE_PATH));
    TEST_ASSERT_EQUAL_INT(EACCES, errno);
    TEST_ASSERT_EQUAL_UINT(0, _dos_getfileattr(FILE_PATH, &attr));
    TEST_ASSERT_TRUE(attr & _A_HIDDEN);
    fail_unlink = 1;
    TEST_ASSERT_EQUAL_INT(0, delete_file(FILE_PATH));
}

/* Prepare a copy record using a real, nonempty source. */
static void prepare_copy(void)
{
    TEST_ASSERT_EQUAL_INT(0, mkdir(DIR_PATH));
    stream = fopen(SOURCE, "wb");
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_NOT_EQUAL(EOF, fputc(42, stream));
    fclose(stream);
    stream = NULL;
    file.kind = COPY_FILE;
    file.data = SOURCE;
}

/* Release the source on failure to obtain its time or open the target. */
static void copy_open_failures(void)
{
    prepare_copy();
    fault = READ_TIME_FAIL;
    TEST_ASSERT_EQUAL_STRING("cannot read copy source modification time",
        create_file(&tree, &file));
    file.props.has_time = 1;
    file.props.date = 0x585d;
    TEST_ASSERT_NULL(create_file(&tree, &file));
    TEST_ASSERT_NOT_NULL(create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(0, unlink(SOURCE));
}

/* A failed fdopen must release the descriptor and optional source. */
static void stream_failure(void)
{
    prepare_copy();
    fault = STREAM_FAIL;
    TEST_ASSERT_EQUAL_STRING("cannot open file stream",
        create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
    TEST_ASSERT_EQUAL_INT(0, unlink(SOURCE));
    file.kind = TEXT_FILE;
    TEST_ASSERT_EQUAL_STRING("cannot open file stream",
        create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
}

/* Report a short copy, a failed source close and a failed byte write. */
static void output_failures(void)
{
    prepare_copy();
    fault = WRITE_FAIL;
    TEST_ASSERT_EQUAL_STRING("cannot copy file", create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
    fault = CLOSE_FAIL;
    TEST_ASSERT_EQUAL_STRING("cannot copy file", create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
    fault = WRITE_FAIL;
    file.kind = RANDOM_FILE;
    file.count = 1;
    TEST_ASSERT_EQUAL_STRING("cannot write file", create_file(&tree, &file));
}

/* Reject an invalid clock before writing and report a failed timestamp. */
static void timestamp_failures(void)
{
    TEST_ASSERT_EQUAL_INT(0, mkdir(DIR_PATH));
    file.props.has_time = 1;
    fault = CLOCK_FAIL;
    TEST_ASSERT_EQUAL_STRING(
        "current date is outside the DOS timestamp range",
        create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(-1, access(FILE_PATH, 0));
    fault = SET_TIME_FAIL;
    TEST_ASSERT_EQUAL_STRING("cannot set file modification time",
        create_file(&tree, &file));
}

/* Do not retry deletion when no restrictive attributes can be cleared. */
static void ordinary_unlink_failure(void)
{
    unsigned attr;

    dir.props.attributes = _A_HIDDEN;
    TEST_ASSERT_EQUAL_INT(0, create_directory(&tree, &dir));
    TEST_ASSERT_EQUAL_UINT(0, _dos_getfileattr(DIR_PATH, &attr));
    TEST_ASSERT_TRUE(attr & _A_HIDDEN);
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(DIR_PATH, _A_NORMAL));
    TEST_ASSERT_NULL(create_file(&tree, &file));
    fail_unlink = 1;
    TEST_ASSERT_EQUAL_INT(-1, delete_file(FILE_PATH));
    TEST_ASSERT_EQUAL_INT(0, access(FILE_PATH, 0));
}

/* Run file-system tests and propagate failures to the shell. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(random_sequence);
    RUN_TEST(hex_content);
    RUN_TEST(repeated_cycles);
    RUN_TEST(copy_blocks);
    RUN_TEST(missing_source);
    RUN_TEST(existing_entries);
    RUN_TEST(wrong_type);
    RUN_TEST(foreign_file);
    RUN_TEST(time_only);
    RUN_TEST(attribute_failure);
    RUN_TEST(unlink_retry);
    RUN_TEST(copy_open_failures);
    RUN_TEST(stream_failure);
    RUN_TEST(output_failures);
    RUN_TEST(timestamp_failures);
    RUN_TEST(ordinary_unlink_failure);
    return UNITY_END();
}
