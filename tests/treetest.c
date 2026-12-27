#include <direct.h>
#include <dos.h>
#include <errno.h>
#include <io.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "unity.h"
#include "internal.h"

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
    STREAM_FAIL, CLOSE_FAIL, ALLOC_FAIL, BAD_INPUT, BAD_DEST,
    LOOKUP_FAIL, OCCUPIED, FINAL_SEPARATOR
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

/* Select the input or destination path for a simulated failure. */
static char *test_path(char *out, const char *path, size_t size)
{
    int input = !strcmp(path, SOURCE);

    /* Model OS/2 rejecting a missing directory with a final separator. */
    if (!strcmp(path, DIR_PATH "\\") || !strcmp(path, DIR_PATH "/"))
        return NULL;
    if (fault == (input ? BAD_INPUT : BAD_DEST))
        return NULL;
    if (!_fullpath(out, path, size))
        return NULL;
    if (!input && fault == FINAL_SEPARATOR && strlen(out) + 1 < size)
        strcat(out, "\\");
    return out;
}

/* Simulate exhausted names or a failed directory lookup. */
static int test_stat(const char *path, struct stat *info)
{
    if (fault == OCCUPIED)
        return 0;
    if (fault == LOOKUP_FAIL) {
        errno = EIO;
        return -1;
    }
    return stat(path, info);
}

/* Only the translation unit under test sees these failures. */
#define _fullpath test_path
#define stat(p,s) test_stat(p,s)
#define calloc(n,s) (fault == ALLOC_FAIL ? NULL : calloc(n,s))
#define fclose test_close
#define fdopen(d,m) (fault == STREAM_FAIL ? NULL : fdopen(d,m))
#define fwrite(b,s,n,f) (fault == WRITE_FAIL ? 0 : fwrite(b,s,n,f))
#define _dos_getdate test_date
#define _dos_getftime(d,a,b) \
    (fault == READ_TIME_FAIL ? 1 : _dos_getftime(d,a,b))
#define _dos_setftime(d,a,b) \
    (fault == SET_TIME_FAIL ? 1 : _dos_setftime(d,a,b))
#define unlink test_unlink
#define _dos_setfileattr test_setattr
#include "fs.c"
#include "crc32.c"
#include "mktree.c"
#undef _dos_setfileattr
#undef fclose
#undef fdopen
#undef fwrite
#undef _dos_getdate
#undef _dos_getftime
#undef _dos_setftime
#undef unlink
#undef calloc
#undef stat
#undef _fullpath

static MkTree tree;
static MkTree *handle;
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
    mktree_release(handle);
    handle = NULL;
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
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree));
    check_bytes(expected, sizeof(expected));
}

/* Embedded NUL and DOS EOF are payload bytes in a hex file. */
static void hex_content(void)
{
    unsigned char data[] = { 0, 0x1a, 0xff };

    file.kind = HEX_FILE;
    file.data = (char *)data;
    file.count = sizeof(data);
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree));
    check_bytes(data, sizeof(data));
}

/* A second cycle uses the original description and a clean root. */
static void repeated_cycles(void)
{
    int i;

    for (i = 0; i < 2; ++i) {
        TEST_ASSERT_EQUAL_INT(0, write_entries(&tree));
        TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree));
        TEST_ASSERT_EQUAL_INT(-1, access(DIR_PATH, 0));
    }
    TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree));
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
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree));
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
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, write_entries(&tree));
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
    TEST_ASSERT_EQUAL_INT(0, access(DIR_PATH, 0));
    TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree));
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
}

/* Existing entries must survive a failed exclusive create. */
static void existing_entries(void)
{
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, write_entries(&tree));
    file.data = "overwrite";
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, create_file(&tree, &file));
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
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree));
    tree.tail = &dir;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE, remove_entries(&tree));
    TEST_ASSERT_EQUAL_INT(0, access(FILE_PATH, 0));
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
}

/* A time-only request must leave the description date unspecified. */
static void time_only(void)
{
    file.props.has_time = 1;
    file.props.time = 0x645c;
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree));
    TEST_ASSERT_EQUAL_UINT(0, file.props.date);
    TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree));
    TEST_ASSERT_FALSE(set_modified_time(FILE_PATH, &file.props));
}

/* Require the result and diagnostic to identify the same output error. */
static void expect_output_error(const char *reason)
{
    char message[200];

    mktree_reset_errors(&tree);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, create_file(&tree, &file));
    stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    mktree_print_errors(&tree, stream);
    rewind(stream);
    TEST_ASSERT_NOT_NULL(fgets(message, sizeof(message), stream));
    TEST_ASSERT_NOT_NULL(strstr(message, reason));
    fclose(stream);
    stream = NULL;
}

/* Report attribute failures on both a directory and a file. */
static void attribute_failure(void)
{
    dir.props.attributes = _A_HIDDEN;
    fail_attr = 1;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ATTRIBUTES, write_entries(&tree));
    file.props.attributes = _A_SYSTEM;
    expect_output_error("cannot set file attributes");
}

/* Restore hidden status after a retry fails, then allow another try. */
static void unlink_retry(void)
{
    unsigned attr;

    file.props.attributes = _A_HIDDEN;
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree));
    fail_unlink = 2;
    TEST_ASSERT_EQUAL_INT(-1, fs_delete(FILE_PATH, 0));
    TEST_ASSERT_EQUAL_INT(EACCES, errno);
    TEST_ASSERT_EQUAL_UINT(0, _dos_getfileattr(FILE_PATH, &attr));
    TEST_ASSERT_TRUE(attr & _A_HIDDEN);
    fail_unlink = 1;
    TEST_ASSERT_EQUAL_INT(0, fs_delete(FILE_PATH, 0));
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
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, create_file(&tree, &file));
    file.props.has_time = 1;
    file.props.date = 0x585d;
    TEST_ASSERT_EQUAL_INT(0, create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(0, unlink(SOURCE));
}

/* A failed fdopen must release the descriptor and optional source. */
static void stream_failure(void)
{
    prepare_copy();
    fault = STREAM_FAIL;
    expect_output_error("cannot open file stream");
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
    TEST_ASSERT_EQUAL_INT(0, unlink(SOURCE));
    file.kind = TEXT_FILE;
    expect_output_error("cannot open file stream");
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
}

/* Report a short copy, a failed output close and a failed block write. */
static void output_failures(void)
{
    prepare_copy();
    fault = WRITE_FAIL;
    expect_output_error("cannot copy file");
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
    fault = CLOSE_FAIL;
    expect_output_error("cannot close output file");
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
    fault = WRITE_FAIL;
    file.kind = RANDOM_FILE;
    file.count = 1;
    expect_output_error("cannot write file");
}

/* Reject an invalid clock before writing and report a failed timestamp. */
static void timestamp_failures(void)
{
    TEST_ASSERT_EQUAL_INT(0, mkdir(DIR_PATH));
    file.props.has_time = 1;
    fault = CLOCK_FAIL;
    expect_output_error("current date is outside the DOS timestamp range");
    TEST_ASSERT_EQUAL_INT(-1, access(FILE_PATH, 0));
    fault = SET_TIME_FAIL;
    expect_output_error("cannot set file modification time");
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
    TEST_ASSERT_EQUAL_INT(0, create_file(&tree, &file));
    fail_unlink = 1;
    TEST_ASSERT_EQUAL_INT(-1, fs_delete(FILE_PATH, 0));
    TEST_ASSERT_EQUAL_INT(0, access(FILE_PATH, 0));
}

/* Create a private template for constructor tests. */
static void template_file(const char *text)
{
    stream = fopen(SOURCE, "wb");
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_TRUE(fputs(text, stream) >= 0);
    TEST_ASSERT_EQUAL_INT(0, fflush(stream));
    fclose(stream);
    stream = NULL;
}

/* Return a releasable failed handle whose path stays unavailable. */
static void expect_failure(const char *path, const char *dest, int code)
{
    TEST_ASSERT_EQUAL_INT(code, mktree_create(&handle, path, dest));
    TEST_ASSERT_NOT_NULL(handle);
    TEST_ASSERT_TRUE(mktree_has_errors(handle));
    TEST_ASSERT_NULL(mktree_path(handle));
    mktree_reset_errors(handle);
    TEST_ASSERT_NULL(mktree_path(handle));
    mktree_release(handle);
    handle = NULL;
}

/* Prepared records outlive the template and defer copy source I/O. */
static void prepare_file(void)
{
    char path[_MAX_PATH];
    int rc;

    template_file("D DATA\nF A copy MISS.BIN\n");
    rc = mktree_create(&handle, SOURCE, DIR_PATH "\\");
    if (rc)
        mktree_print_errors(handle, stdout);
    TEST_ASSERT_EQUAL_INT(MKTREE_OK, rc);
    TEST_ASSERT_EQUAL_INT(0, unlink(SOURCE));
    TEST_ASSERT_FALSE(handle->automatic);
    TEST_ASSERT_FALSE(mktree_has_errors(handle));
    TEST_ASSERT_NOT_NULL(_fullpath(path, DIR_PATH, sizeof(path)));
    TEST_ASSERT_EQUAL_STRING(path, mktree_path(handle));
    TEST_ASSERT_NOT_NULL(handle->tail);
    TEST_ASSERT_EQUAL_INT(COPY_FILE, handle->tail->kind);
    TEST_ASSERT_NOT_NULL(_fullpath(path, ROOT "\\MISS.BIN", sizeof(path)));
    TEST_ASSERT_EQUAL_STRING(path, handle->tail->data);
    TEST_ASSERT_TRUE(access(DIR_PATH, 0) != 0);
}

/* Release must preserve existing destinations and their contents. */
static void release_existing(void)
{
    char expected[_MAX_PATH];

    template_file("D DATA\n");
    TEST_ASSERT_EQUAL_INT(0, mkdir(DIR_PATH));
    TEST_ASSERT_EQUAL_INT(0, create_file(&tree, &file));
    fault = FINAL_SEPARATOR;
    TEST_ASSERT_EQUAL_INT(MKTREE_OK,
        mktree_create(&handle, SOURCE, DIR_PATH "/"));
    TEST_ASSERT_NOT_NULL(_fullpath(expected, DIR_PATH, sizeof(expected)));
    TEST_ASSERT_EQUAL_STRING(expected, mktree_path(handle));
    mktree_release(handle);
    handle = NULL;
    check_bytes((const unsigned char *)"test", 4);
}

/* Check an automatic name without relying on a particular clock tick. */
static void automatic_path(void)
{
    const char *path;
    char expected[_MAX_PATH];
    const char *name;

    template_file("D DATA");
    TEST_ASSERT_EQUAL_INT(MKTREE_OK, mktree_create(&handle, SOURCE, NULL));
    TEST_ASSERT_TRUE(handle->automatic);
    path = mktree_path(handle);
    TEST_ASSERT_NOT_NULL(path);
    name = strrchr(path, '\\');
    TEST_ASSERT_NOT_NULL(name);
    ++name;
    TEST_ASSERT_EQUAL_UINT(8, strlen(name));
    TEST_ASSERT_NOT_NULL(_fullpath(expected, name, sizeof(expected)));
    TEST_ASSERT_EQUAL_STRING(expected, path);
    TEST_ASSERT_TRUE(access(path, 0) != 0);
    TEST_ASSERT_EQUAL_PTR(path, mktree_path(handle));
}

/* Distinguish invalid arguments from failure to allocate the handle. */
static void constructor_arguments(void)
{
    TEST_ASSERT_NULL(mktree_path(NULL));
    mktree_release(NULL);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_ARGUMENT,
        mktree_create(NULL, SOURCE, DIR_PATH));
    expect_failure(NULL, DIR_PATH, MKTREE_ERR_INVALID_ARGUMENT);
    expect_failure("", DIR_PATH, MKTREE_ERR_INVALID_ARGUMENT);
    expect_failure(SOURCE, "", MKTREE_ERR_INVALID_ARGUMENT);
    fault = ALLOC_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_NOMEM,
        mktree_create(&handle, SOURCE, DIR_PATH));
    TEST_ASSERT_NULL(handle);
}

/* Close the template on failure and preserve the first error. */
static void constructor_errors(void)
{
    expect_failure(SOURCE, DIR_PATH, MKTREE_ERR_NOT_FOUND);
    template_file("D DATA\nF BAD hex GG");
    fault = CLOSE_FAIL;
    expect_failure(SOURCE, DIR_PATH, MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_EQUAL_INT(0, unlink(SOURCE));
    template_file("D DATA");
    fault = CLOSE_FAIL;
    expect_failure(SOURCE, DIR_PATH, MKTREE_ERR_READ);
    expect_failure(SOURCE, ROOT, MKTREE_ERR_INVALID_TEMPLATE);
    template_file("D DATA\nF A copy SUB\\A.BIN");
    expect_failure(SOURCE, DIR_PATH, MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_TRUE(access(DIR_PATH, 0) != 0);
}

/* A failed lookup must never be treated as an unused name. */
static void destination_errors(void)
{
    char long_path[_MAX_PATH + 1];

    memset(long_path, 'A', sizeof(long_path) - 1);
    long_path[sizeof(long_path) - 1] = 0;
    expect_failure(SOURCE, long_path, MKTREE_ERR_INVALID_PATH);
    fault = BAD_INPUT;
    expect_failure(SOURCE, DIR_PATH, MKTREE_ERR_INVALID_PATH);
    fault = BAD_DEST;
    expect_failure(SOURCE, DIR_PATH, MKTREE_ERR_INVALID_PATH);
    expect_failure(SOURCE, NULL, MKTREE_ERR_INVALID_PATH);
    fault = LOOKUP_FAIL;
    expect_failure(SOURCE, NULL, MKTREE_ERR_READ);
    fault = OCCUPIED;
    expect_failure(SOURCE, NULL, MKTREE_ERR_ALREADY_EXISTS);
}

/* Retain a private payload and resolve copy sources under a missing base. */
static void string_source(void)
{
    char data[] = "D T\nF A \"text\"\nF B copy MISS.BIN";
    char expected[_MAX_PATH];

    TEST_ASSERT_EQUAL_INT(MKTREE_OK,
        mktree_create_from_string(&handle, data, ROOT "\\BASE\\", DIR_PATH));
    memset(data, 0, sizeof(data));
    TEST_ASSERT_EQUAL_STRING("text", handle->head->next->data);
    TEST_ASSERT_NOT_NULL(_fullpath(expected, ROOT "\\BASE\\MISS.BIN",
        sizeof(expected)));
    TEST_ASSERT_EQUAL_STRING(expected, handle->tail->data);
    TEST_ASSERT_TRUE(access(ROOT "\\BASE", 0) != 0);
    TEST_ASSERT_TRUE(access(DIR_PATH, 0) != 0);
}

/* Default the base to the current directory and stop at ASCIIZ NUL. */
static void string_defaults(void)
{
    char expected[_MAX_PATH];

    TEST_ASSERT_EQUAL_INT(MKTREE_OK, mktree_create_from_string(&handle,
        "D A\nF B copy SRC.BIN\0X", NULL, NULL));
    TEST_ASSERT_TRUE(handle->automatic);
    TEST_ASSERT_NOT_NULL(_fullpath(expected, "SRC.BIN", sizeof(expected)));
    TEST_ASSERT_EQUAL_STRING(expected, handle->tail->data);
}

/* A root base already includes its separator. D . creates no entries. */
static void string_empty_tree(void)
{
    TEST_ASSERT_EQUAL_INT(MKTREE_OK,
        mktree_create_from_string(&handle, "D .", "\\", DIR_PATH));
    TEST_ASSERT_NULL(handle->head);
    TEST_ASSERT_NOT_NULL(mktree_path(handle));
    TEST_ASSERT_FALSE(mktree_has_errors(handle));
}

/* Check ownership of diagnostics on constructor failure. */
static void string_errors(void)
{
    char message[128];

    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_ARGUMENT,
        mktree_create_from_string(NULL, "D .", NULL, NULL));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_ARGUMENT,
        mktree_create_from_string(&handle, NULL, NULL, DIR_PATH));
    mktree_release(handle);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_ARGUMENT,
        mktree_create_from_string(&handle, "D .", "", DIR_PATH));
    mktree_release(handle);
    fault = BAD_INPUT;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_PATH,
        mktree_create_from_string(&handle, "D .", SOURCE, DIR_PATH));
    mktree_release(handle);
    fault = NONE;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_TEMPLATE,
        mktree_create_from_string(&handle, "D T\n\rF A copy A", DIR_PATH,
            DIR_PATH));
    TEST_ASSERT_NULL(mktree_path(handle));
    stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    mktree_print_errors(handle, stream);
    rewind(stream);
    TEST_ASSERT_NOT_NULL(fgets(message, sizeof(message), stream));
    TEST_ASSERT_NOT_NULL(strstr(message, "<string>:2: copy source inside"));
}

/* Run file-system tests and propagate failures to the shell. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(string_source);
    RUN_TEST(string_defaults);
    RUN_TEST(string_empty_tree);
    RUN_TEST(string_errors);
    RUN_TEST(prepare_file);
    RUN_TEST(release_existing);
    RUN_TEST(automatic_path);
    RUN_TEST(constructor_arguments);
    RUN_TEST(constructor_errors);
    RUN_TEST(destination_errors);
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
