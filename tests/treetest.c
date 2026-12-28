#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include "unity.h"
#include "internal.h"

#ifdef MKTREE_LINUX
#include <unistd.h>
#include <utime.h>
#define SEP "/"
#else
#include <direct.h>
#include <io.h>
#include <process.h>
#define SEP "\\"
#endif

#define ROOT "UTTREE"
#define DIR_PATH ROOT SEP "SUB"
#define FILE_PATH DIR_PATH SEP "A.BIN"
#define SOURCE ROOT SEP "SRC.BIN"

#ifndef MKTREE_LINUX
static int fail_attr;

/* Model a file system that refuses attribute changes. */
static unsigned test_setattr(const char *path, unsigned attr)
{
    return fail_attr ? 5 : _dos_setfileattr(path, attr);
}

#endif

enum fault {
    NONE, WRITE_FAIL, CLOCK_FAIL, READ_TIME_FAIL, SET_TIME_FAIL,
    STREAM_FAIL, CLOSE_FAIL, ALLOC_FAIL, BAD_INPUT, BAD_DEST,
    LOOKUP_FAIL, FIRST_BUSY, AVAILABLE, OCCUPIED, VANISH, READ_FAIL,
    SOURCE_CLOSE, ZERO_SEED, WRITE_AND_CLOSE
};
static enum fault fault;

/* Close the actual stream even when simulating a delayed I/O error. */
static int test_close(FILE *fp)
{
    int result = fclose(fp);

    if (fault == VANISH) {
        fault = NONE;
        unlink(SOURCE);
    }
    if (fault == SOURCE_CLOSE) {
        fault = CLOSE_FAIL;
        return result;
    }
    if (fault != CLOSE_FAIL && fault != WRITE_AND_CLOSE)
        return result;
    fault = NONE;
    errno = EIO;
    return EOF;
}

/* Select the input or destination path for a simulated failure. */
static char *test_path(char *out, const char *path)
{
    int input = !strcmp(path, SOURCE);

    if (fault == (input ? BAD_INPUT : BAD_DEST))
        return NULL;
    return resolve_path(out, path);
}

/* Simulate exhausted names or a failed directory lookup. */
static int test_lstat(const char *path, struct stat *info)
{
    if (fault == FIRST_BUSY) {
        fault = AVAILABLE;
        return 0;
    }
    if (fault == AVAILABLE) {
        errno = ENOENT;
        return -1;
    }
    if (fault == OCCUPIED)
        return 0;
    if (fault == LOOKUP_FAIL) {
        errno = EIO;
        return -1;
    }
    return lstat(path, info);
}

/* Model an I/O error at the end of a copy source. */
static int test_error(FILE *fp)
{
    if (fault != READ_FAIL)
        return ferror(fp);
    errno = EIO;
    return 1;
}

/* Force a zero seed without depending on the current second. */
static time_t test_time(void)
{
    if (fault == ZERO_SEED)
        return (time_t)((uint32_t)getpid() * 0x9E3779B9UL);
    return fault == CLOCK_FAIL ? (time_t)-1 : time(NULL);
}

/* Simulate a clock failure before any output is created. */
static int test_today(uint16_t *date)
{
    return fault == CLOCK_FAIL ? 0 : get_dos_date(date);
}

/* Simulate failure to obtain an open source's timestamp. */
static int test_get_time(int fd, uint16_t *filedate, uint16_t *filetime)
{
    if (fault == READ_TIME_FAIL)
        return 0;
    return get_dos_datetime(fd, filedate, filetime);
}

/* Simulate failure to set the time after a successful write. */
static int test_set_time(const char *path, uint16_t filedate, uint16_t filetime)
{
    if (fault == SET_TIME_FAIL)
        return 0;
    return set_dos_datetime(path, filedate, filetime);
}

/* Only the translation unit under test sees these failures. */
#define resolve_path test_path
#define lstat(p,s) test_lstat(p,s)
#define calloc(n,s) (fault == ALLOC_FAIL ? NULL : calloc(n,s))
#define fclose test_close
#define fdopen(d,m) (fault == STREAM_FAIL ? NULL : fdopen(d,m))
#define fwrite(b,s,n,f) \
    (fault == WRITE_FAIL || fault == WRITE_AND_CLOSE ? 0 : fwrite(b,s,n,f))
#define time(p) test_time()
#define get_dos_date test_today
#define get_dos_datetime test_get_time
#define set_dos_datetime test_set_time
#ifndef MKTREE_LINUX
#define _dos_setfileattr test_setattr
#endif
#undef ferror
#define ferror test_error
#include "mktree.c"
#undef ferror
#undef _dos_setfileattr
#undef fclose
#undef fdopen
#undef fwrite
#undef time
#undef get_dos_date
#undef get_dos_datetime
#undef set_dos_datetime
#undef calloc
#undef lstat
#undef resolve_path

static MkTree tree;
static MkTree *handle;
static struct entry dir, file;
static int owned;
static FILE *stream;

/* Reserve a fresh root before making any changes to its contents. */
void setUp(void)
{
    fault = NONE;
#ifndef MKTREE_LINUX
    fail_attr = 0;
#endif
    memset(&tree, 0, sizeof(tree));
    memset(&dir, 0, sizeof(dir));
    memset(&file, 0, sizeof(file));
    strcpy(tree.template_path, "case.tre");
    strcpy(tree.destination, ROOT);
    tree.root.path = tree.destination;
    tree.root.kind = DIRECTORY_ENTRY;
    tree.root.child = &dir;
    dir.kind = DIRECTORY_ENTRY;
    dir.path = DIR_PATH;
    dir.child = &file;
    file.kind = TEXT_FILE;
    file.path = FILE_PATH;
    file.data = "test";
    owned = FS_MKDIR(ROOT) == 0;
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
    fs_delete(FILE_PATH, 0);
    fs_delete(SOURCE, 0);
    fs_delete(DIR_PATH, 1);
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
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree, &tree.root));
    TEST_ASSERT_EQUAL_HEX32(0x4f5500f5UL, file.crc32);
    check_bytes(expected, sizeof(expected));
}

/* Embedded NUL and DOS EOF are payload bytes in a hex file. */
static void hex_content(void)
{
    unsigned char data[] = { 0, 0x1a, 0xff };

    file.kind = HEX_FILE;
    file.data = (char *)data;
    file.count = sizeof(data);
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree, &tree.root));
    TEST_ASSERT_EQUAL_HEX32(0x626ecc44UL, file.crc32);
    check_bytes(data, sizeof(data));
}

/* A second cycle uses the original description and a clean root. */
static void repeated_cycles(void)
{
    int i;

    for (i = 0; i < 2; ++i) {
        TEST_ASSERT_EQUAL_INT(0, write_entries(&tree, &tree.root));
        TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree, &tree.root));
        TEST_ASSERT_EQUAL_INT(-1, access(DIR_PATH, 0));
    }
    TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree, &tree.root));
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
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree, &tree.root));
    TEST_ASSERT_EQUAL_UINT32(2051, file.size);
    TEST_ASSERT_EQUAL_HEX32(0xd2be3149UL, file.crc32);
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
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, write_entries(&tree, &tree.root));
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
    TEST_ASSERT_EQUAL_INT(0, access(DIR_PATH, 0));
    TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree, &tree.root));
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
}

/* Existing entries must survive a failed exclusive create. */
static void existing_entries(void)
{
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree, &tree.root));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, write_entries(&tree, &tree.root));
    file.data = "overwrite";
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, create_file(&tree, &file));
    check_bytes((const unsigned char *)"test", 4);
}

/* Leave an unlisted file in place and report its nonempty parent. */
static void foreign_file(void)
{
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree, &tree.root));
    dir.child = NULL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE, remove_entries(&tree, &tree.root));
    TEST_ASSERT_EQUAL_INT(0, access(FILE_PATH, 0));
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
}

/* A time-only request must leave the description date unspecified. */
static void time_only(void)
{
    file.props.has_time = 1;
    file.props.time = 0x645c;
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree, &tree.root));
    TEST_ASSERT_EQUAL_UINT(0, file.props.date);
    TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree, &tree.root));
    TEST_ASSERT_FALSE(set_dos_datetime(FILE_PATH, 0x585d, file.props.time));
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

#ifdef MKTREE_LINUX
/* Ignore DOS attributes without changing file or directory names. */
static void ignored_attributes(void)
{
    dir.props.attributes = _A_HIDDEN;
    file.props.attributes = _A_SYSTEM | _A_HIDDEN;
    TEST_ASSERT_EQUAL_INT(0, write_entries(&tree, &tree.root));
    check_bytes((const unsigned char *)"test", 4);
}
#else
/* Check that a hidden directory receives its requested attribute. */
static void hidden_directory(void)
{
    unsigned attr;

    dir.props.attributes = _A_HIDDEN;
    TEST_ASSERT_EQUAL_INT(0, create_directory(&tree, &dir));
    TEST_ASSERT_EQUAL_UINT(0, _dos_getfileattr(DIR_PATH, &attr));
    TEST_ASSERT_TRUE(attr & _A_HIDDEN);
}

/* Report attribute failures on both a directory and a file. */
static void attribute_failure(void)
{
    dir.props.attributes = _A_HIDDEN;
    fail_attr = 1;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ATTRIBUTES,
        write_entries(&tree, &tree.root));
    file.props.attributes = _A_SYSTEM;
    expect_output_error("cannot set file attributes");
}

#endif

/* Prepare a copy record using a real, nonempty source. */
static void prepare_copy(void)
{
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(DIR_PATH));
    stream = fopen(SOURCE, "wb");
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_NOT_EQUAL(EOF, fputc(42, stream));
    fclose(stream);
    stream = NULL;
    file.kind = COPY_FILE;
    file.data = SOURCE;
}

/* Copy local time at DOS resolution and honor a template override. */
static void copy_timestamp(void)
{
    uint16_t filedate, filetime;
#ifdef MKTREE_LINUX
    struct stat info;
    struct utimbuf times;
#endif

    prepare_copy();
    TEST_ASSERT_TRUE(set_dos_datetime(SOURCE, 0x585d, 0x645c));
#ifdef MKTREE_LINUX
    TEST_ASSERT_EQUAL_INT(0, stat(SOURCE, &info));
    times.actime = info.st_atime;
    times.modtime = info.st_mtime + 1;
    TEST_ASSERT_EQUAL_INT(0, utime(SOURCE, &times));
#endif
    TEST_ASSERT_EQUAL_INT(0, create_file(&tree, &file));
    stream = fopen(FILE_PATH, "rb");
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_TRUE(get_dos_datetime(fileno(stream), &filedate, &filetime));
    TEST_ASSERT_EQUAL_HEX16(0x585d, filedate);
    TEST_ASSERT_EQUAL_HEX16(0x645c, filetime);
#ifdef MKTREE_LINUX
    TEST_ASSERT_EQUAL_INT(0, stat(FILE_PATH, &info));
    TEST_ASSERT_TRUE(info.st_mtime == times.modtime - 1);
#endif
    fclose(stream);
    stream = NULL;
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
    fault = READ_TIME_FAIL;
    file.props.has_time = 1;
    file.props.date = 0x5821;
    TEST_ASSERT_EQUAL_INT(0, create_file(&tree, &file));
    stream = fopen(FILE_PATH, "rb");
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_TRUE(get_dos_datetime(fileno(stream), &filedate, &filetime));
    TEST_ASSERT_EQUAL_HEX16(0x5821, filedate);
    TEST_ASSERT_EQUAL_HEX16(0, filetime);
}

/* A missing source timestamp must leave the target uncreated. */
static void copy_time_failure(void)
{
    prepare_copy();
    fault = READ_TIME_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(-1, access(FILE_PATH, 0));
    TEST_ASSERT_EQUAL_INT(0, unlink(SOURCE));
}

/* Release the source when the target already exists. */
static void copy_open_failures(void)
{
    prepare_copy();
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

/* Detect overflow on the CRLF after the last representable byte. */
static void text_overflow(void)
{
    stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    file.size = UINT32_MAX - 1;
    file.data = "X\n";
    TEST_ASSERT_FALSE(write_text(stream, &file));
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, file.size);
    TEST_ASSERT_EQUAL_INT(1, ftell(stream));
}

/* A failed close must not replace the first output error. */
static void combined_errors(void)
{
    prepare_copy();
    fault = WRITE_AND_CLOSE;
    expect_output_error("cannot copy file");
    fault = CLOSE_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, create_file(&tree, &file));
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
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(DIR_PATH));
    file.props.has_time = 1;
    fault = CLOCK_FAIL;
    expect_output_error("cannot obtain current date in DOS format");
    TEST_ASSERT_EQUAL_INT(-1, access(FILE_PATH, 0));
    fault = SET_TIME_FAIL;
    expect_output_error("cannot set file modification time");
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
    rc = mktree_create(&handle, SOURCE, DIR_PATH SEP);
    if (rc)
        mktree_print_errors(handle, stdout);
    TEST_ASSERT_EQUAL_INT(MKTREE_OK, rc);
    TEST_ASSERT_EQUAL_INT(0, unlink(SOURCE));
    TEST_ASSERT_FALSE(handle->automatic);
    TEST_ASSERT_FALSE(mktree_has_errors(handle));
    TEST_ASSERT_NOT_NULL(resolve_path(path, DIR_PATH));
    TEST_ASSERT_EQUAL_STRING(path, mktree_path(handle));
    TEST_ASSERT_NOT_NULL(handle->root.child->child);
    TEST_ASSERT_EQUAL_INT(COPY_FILE, handle->root.child->child->kind);
    TEST_ASSERT_NOT_NULL(resolve_path(path, ROOT SEP "MISS.BIN"));
    TEST_ASSERT_EQUAL_STRING(path, handle->root.child->child->data);
    TEST_ASSERT_TRUE(access(DIR_PATH, 0) != 0);
}

/* Release must preserve existing destinations and their contents. */
static void release_existing(void)
{
    char expected[_MAX_PATH];

    template_file("D DATA\n");
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(DIR_PATH));
    TEST_ASSERT_EQUAL_INT(0, create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(MKTREE_OK,
        mktree_create(&handle, SOURCE, DIR_PATH "/"));
    TEST_ASSERT_NOT_NULL(resolve_path(expected, DIR_PATH));
    TEST_ASSERT_EQUAL_STRING(expected, mktree_path(handle));
    mktree_release(handle);
    handle = NULL;
    check_bytes((const unsigned char *)"test", 4);
}

/* A changed PID must restart the sequence even without a clock. */
static void automatic_seed(void)
{
    uint32_t pid = (uint32_t)getpid();
    uint32_t expected = pid * 0x9E3779B9UL;

    fault = CLOCK_FAIL;
    name_pid = pid + 1;
    name_state = 42;
    init_names();
    TEST_ASSERT_EQUAL_UINT32(pid, name_pid);
    TEST_ASSERT_EQUAL_UINT32(expected ? expected : 1, name_state);
    name_state = 0;
    fault = ZERO_SEED;
    init_names();
    TEST_ASSERT_EQUAL_UINT32(1, name_state);
    name_state = 0;
}

/* Check zero padding, carry and the largest six-digit base-36 value. */
static void automatic_names(void)
{
    char name[9];

    destination_name(name, 0);
    TEST_ASSERT_EQUAL_STRING("MT000000", name);
    destination_name(name, 35);
    TEST_ASSERT_EQUAL_STRING("MT00000Z", name);
    destination_name(name, 36);
    TEST_ASSERT_EQUAL_STRING("MT000010", name);
    destination_name(name, 2176782335UL);
    TEST_ASSERT_EQUAL_STRING("MTZZZZZZ", name);
}

/* Start from a known state. Skip an occupied name and an out-of-range
 * value, then compare two live handles before either writes its tree.
 */
static void automatic_sequence(void)
{
    MkTree *other = NULL;
    int different;

    name_pid = (uint32_t)getpid();
    name_state = 1;
    fault = FIRST_BUSY;
    TEST_ASSERT_EQUAL_INT(MKTREE_OK,
        mktree_create_from_string(&handle, "D .", NULL, NULL));
    TEST_ASSERT_EQUAL_UINT32(67634689UL, name_state);
    TEST_ASSERT_EQUAL_INT(MKTREE_OK,
        mktree_create_from_string(&other, "D .", NULL, NULL));
    different = strcmp(mktree_path(handle), mktree_path(other));
    mktree_release(other);
    TEST_ASSERT_TRUE(different);
    TEST_ASSERT_EQUAL_UINT32(307599695UL, name_state);
    name_state = 0;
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
    name = strrchr(path, PATH_SEP);
    TEST_ASSERT_NOT_NULL(name);
    ++name;
    TEST_ASSERT_EQUAL_UINT(8, strlen(name));
    TEST_ASSERT_NOT_NULL(resolve_path(expected, name));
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
    template_file("D DATA\nF A copy SUB/A.BIN");
    expect_failure(SOURCE, DIR_PATH, MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_TRUE(access(DIR_PATH, 0) != 0);
}

/* Normalize both sides of the containment check before any write. */
static void normalized_overlap(void)
{
    template_file("D DATA");
    expect_failure(ROOT "/missing/../SRC.BIN", ROOT,
        MKTREE_ERR_INVALID_TEMPLATE);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_TEMPLATE,
        mktree_create_from_string(&handle,
            "D T\nF A copy ../SUB/file.bin", ROOT "/base",
            ROOT "/other/../SUB"));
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
        mktree_create_from_string(&handle, data, ROOT SEP "BASE" SEP, DIR_PATH));
    memset(data, 0, sizeof(data));
    TEST_ASSERT_EQUAL_STRING("text", handle->root.child->child->data);
    TEST_ASSERT_NOT_NULL(resolve_path(expected,
        ROOT SEP "BASE" SEP "MISS.BIN"));
    TEST_ASSERT_EQUAL_STRING(expected, handle->root.child->child->next->data);
    TEST_ASSERT_TRUE(access(ROOT SEP "BASE", 0) != 0);
    TEST_ASSERT_TRUE(access(DIR_PATH, 0) != 0);
}

/* Default the base to the current directory and stop at ASCIIZ NUL. */
static void string_defaults(void)
{
    char expected[_MAX_PATH];

    TEST_ASSERT_EQUAL_INT(MKTREE_OK, mktree_create_from_string(&handle,
        "D A\nF B copy SRC.BIN\0X", NULL, NULL));
    TEST_ASSERT_TRUE(handle->automatic);
    TEST_ASSERT_NOT_NULL(resolve_path(expected, "SRC.BIN"));
    TEST_ASSERT_EQUAL_STRING(expected, handle->root.child->child->data);
}

/* A root base already includes its separator. D . creates no entries. */
static void string_empty_tree(void)
{
    TEST_ASSERT_EQUAL_INT(MKTREE_OK,
        mktree_create_from_string(&handle, "D .", SEP, DIR_PATH));
    TEST_ASSERT_EQUAL_PTR(handle->destination, handle->root.path);
    TEST_ASSERT_EQUAL_INT(DIRECTORY_ENTRY, handle->root.kind);
    TEST_ASSERT_EQUAL_UINT32(0, handle->root.line);
    TEST_ASSERT_NULL(handle->root.next);
    TEST_ASSERT_NULL(handle->root.child);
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

/* Check physical CRLF bytes and recompute metadata on the second cycle. */
static void lifecycle(void)
{
    int i;

    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&handle,
        "D SUB\nF A.BIN \"a\\nb\\n\"", NULL, ROOT));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ALREADY_EXISTS,
        mktree_write(handle, MKTREE_NEW));
    for (i = 0; i < 2; ++i) {
        TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_EMPTY));
        TEST_ASSERT_EQUAL_INT(TREE_WRITTEN, handle->state);
        TEST_ASSERT_EQUAL_UINT32(6, handle->root.child->child->size);
        TEST_ASSERT_EQUAL_HEX32(0xfb6fd194UL, handle->root.child->child->crc32);
        TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_STATE,
            mktree_write(handle, MKTREE_REPLACE));
        TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
        TEST_ASSERT_EQUAL_INT(TREE_PREPARED, handle->state);
        TEST_ASSERT_EQUAL_INT(0, access(ROOT, 0));
        TEST_ASSERT_TRUE(mktree_has_errors(handle));
        mktree_reset_errors(handle);
    }
}

/* The automatic path is never cleared unless this handle acquired it. */
static void automatic_cycles(void)
{
    const char *path;

    TEST_ASSERT_EQUAL_INT(0,
        mktree_create_from_string(&handle, "D .", NULL, NULL));
    path = mktree_path(handle);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_STATE, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(path));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ALREADY_EXISTS,
        mktree_write(handle, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(0, rmdir(path));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
    TEST_ASSERT_EQUAL_PTR(path, mktree_path(handle));
    TEST_ASSERT_EQUAL_INT(-1, access(path, 0));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_NEW));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
}

/* Preflight must find even the last missing source before replacement. */
static void preflight(void)
{
    template_file("preserve");
    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&handle,
        "D DATA\nF A copy SRC.BIN\nF B copy MISS.BIN", ROOT, DIR_PATH));
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(DIR_PATH));
    TEST_ASSERT_EQUAL_INT(0, create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        mktree_write(handle, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(TREE_PREPARED, handle->state);
    fault = CLOSE_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        mktree_write(handle, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(NONE, fault);
    check_bytes((const unsigned char *)"test", 4);
}

/* The caller can inspect partial output, then remove and retry. */
static void partial_cycle(void)
{
    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&handle,
        "D SUB\nF A.BIN \"a\\nb\"", NULL, ROOT));
    fault = WRITE_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, mktree_write(handle, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(TREE_PARTIAL, handle->state);
    TEST_ASSERT_EQUAL_INT(0, access(FILE_PATH, 0));
    fault = NONE;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_STATE,
        mktree_write(handle, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_EMPTY));
#ifdef MKTREE_LINUX
    TEST_ASSERT_EQUAL_INT(0, chmod(FILE_PATH, 0400));
#else
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(FILE_PATH,
        _A_RDONLY | _A_HIDDEN | _A_SYSTEM));
#endif
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
}

/* A program may remove described entries but must leave no extra files. */
static void extra_root_file(void)
{
    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&handle,
        "D SUB\nF A.BIN \"x\"", NULL, ROOT));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
    TEST_ASSERT_EQUAL_INT(0, rmdir(DIR_PATH));
    template_file("extra");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_UNEXPECTED_ENTRY, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(TREE_FAILED, handle->state);
    TEST_ASSERT_EQUAL_INT(0, access(SOURCE, 0));
    mktree_reset_errors(handle);
    TEST_ASSERT_NOT_NULL(mktree_path(handle));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_STATE, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_STATE,
        mktree_write(handle, MKTREE_REPLACE));
}

/* Explicit cleanup needs neither a preceding write nor copy sources. */
static void standalone_remove(void)
{
    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&handle,
        "D SUB\nF A.BIN copy MISS.BIN", NULL, ROOT));
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(DIR_PATH));
    TEST_ASSERT_EQUAL_INT(0, create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(0, access(ROOT, 0));
}

/* Existing files and missing parents are never replaced or created. */
static void root_limits(void)
{
    TEST_ASSERT_EQUAL_INT(0,
        mktree_create_from_string(&handle, "D .", NULL, FILE_PATH));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, mktree_write(handle, MKTREE_NEW));
    TEST_ASSERT_EQUAL_INT(-1, access(DIR_PATH, 0));
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(DIR_PATH));
    TEST_ASSERT_EQUAL_INT(0, create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ALREADY_EXISTS,
        mktree_write(handle, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE, mktree_remove(handle));
    check_bytes((const unsigned char *)"test", 4);
}

/* Null, invalid and unsupported arguments must not mutate the target. */
static void invalid_operations(void)
{
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_ARGUMENT, mktree_remove(NULL));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_ARGUMENT,
        mktree_write(NULL, MKTREE_NEW));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_STATE, mktree_remove(&tree));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_STATE,
        mktree_write(&tree, MKTREE_NEW));
    tree.state = TREE_PREPARED;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_ARGUMENT,
        mktree_write(&tree, (MkTreeWriteMode)99));
}

/* Verify partial automatic root ownership after an output failure. */
static void automatic_partial(void)
{
    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&handle,
        "D T\nF F hex 01", NULL, NULL));
    fault = WRITE_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, mktree_write(handle, MKTREE_NEW));
    fault = NONE;
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(-1, access(mktree_path(handle), 0));
}

/* An explicit root created by write survives removal, even when empty. */
static void explicit_root(void)
{
    TEST_ASSERT_EQUAL_INT(0,
        mktree_create_from_string(&handle, "D .", NULL, DIR_PATH));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_NEW));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(0, access(DIR_PATH, 0));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
}

/* Disappearance after preflight must return the original read error. */
static void disappearing_source(void)
{
    template_file("data");
    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&handle,
        "D T\nF F copy SRC.BIN", ROOT, DIR_PATH));
    fault = VANISH;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, mktree_write(handle, MKTREE_NEW));
    TEST_ASSERT_EQUAL_INT(TREE_PARTIAL, handle->state);
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
}

/* Cover delayed input errors separately from output failures. */
static void copy_read_errors(void)
{
    prepare_copy();
    fault = READ_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, create_file(&tree, &file));
    TEST_ASSERT_EQUAL_INT(0, unlink(FILE_PATH));
    fault = SOURCE_CLOSE;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, create_file(&tree, &file));
}

/* Preflight and copy again from the same path on every write cycle. */
static void replace_with_copy(void)
{
#ifndef MKTREE_LINUX
    unsigned attr;
#endif

    template_file("abc");
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(DIR_PATH));
    TEST_ASSERT_EQUAL_INT(0, create_file(&tree, &file));
#ifndef MKTREE_LINUX
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(DIR_PATH, _A_HIDDEN));
#endif
    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&handle,
        "D T\nF F copy SRC.BIN", ROOT, DIR_PATH));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_REPLACE));
#ifndef MKTREE_LINUX
    TEST_ASSERT_EQUAL_UINT(0, _dos_getfileattr(DIR_PATH, &attr));
    TEST_ASSERT_TRUE(attr & _A_HIDDEN);
#endif
    TEST_ASSERT_EQUAL_INT(-1, access(FILE_PATH, 0));
    TEST_ASSERT_EQUAL_HEX32(0x352441c2UL, handle->root.child->child->crc32);
    TEST_ASSERT_EQUAL_UINT32(3, handle->root.child->child->size);
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
    template_file("");
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_HEX32(0, handle->root.child->child->crc32);
    TEST_ASSERT_EQUAL_UINT32(0, handle->root.child->child->size);
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
}

/* Run tree lifecycle and file generation tests and propagate failures to the shell. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(replace_with_copy);
    RUN_TEST(disappearing_source);
    RUN_TEST(copy_read_errors);
    RUN_TEST(automatic_partial);
    RUN_TEST(explicit_root);
#ifdef MKTREE_LINUX
    RUN_TEST(ignored_attributes);
#else
    RUN_TEST(hidden_directory);
    RUN_TEST(attribute_failure);
#endif
    RUN_TEST(lifecycle);
    RUN_TEST(automatic_cycles);
    RUN_TEST(preflight);
    RUN_TEST(partial_cycle);
    RUN_TEST(extra_root_file);
    RUN_TEST(standalone_remove);
    RUN_TEST(root_limits);
    RUN_TEST(invalid_operations);
    RUN_TEST(string_source);
    RUN_TEST(string_defaults);
    RUN_TEST(string_empty_tree);
    RUN_TEST(string_errors);
    RUN_TEST(prepare_file);
    RUN_TEST(release_existing);
    RUN_TEST(automatic_seed);
    RUN_TEST(automatic_names);
    RUN_TEST(automatic_sequence);
    RUN_TEST(automatic_path);
    RUN_TEST(constructor_arguments);
    RUN_TEST(constructor_errors);
    RUN_TEST(normalized_overlap);
    RUN_TEST(destination_errors);
    RUN_TEST(random_sequence);
    RUN_TEST(hex_content);
    RUN_TEST(repeated_cycles);
    RUN_TEST(copy_blocks);
    RUN_TEST(missing_source);
    RUN_TEST(existing_entries);
    RUN_TEST(foreign_file);
    RUN_TEST(time_only);
    RUN_TEST(copy_timestamp);
    RUN_TEST(copy_time_failure);
    RUN_TEST(copy_open_failures);
    RUN_TEST(text_overflow);
    RUN_TEST(combined_errors);
    RUN_TEST(stream_failure);
    RUN_TEST(output_failures);
    RUN_TEST(timestamp_failures);
    return UNITY_END();
}
