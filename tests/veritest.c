#define _XOPEN_SOURCE 700
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "unity.h"
#include "internal.h"

#ifdef MKTREE_LINUX
#include <unistd.h>
#include <utime.h>
#define SEP "/"
#else
#include <direct.h>
#include <io.h>
#define SEP "\\"
#endif

#define ROOT "UTVERIFY"
#define A ROOT SEP "A"
#define X A SEP "X"
#define B ROOT SEP "B"
#define Y B SEP "Y"
#define EXTRA ROOT SEP "EXTRA"
#define NESTED EXTRA SEP "NESTED"

enum fault {
    NONE, STAT_FAIL, OPEN_FAIL, READ_FAIL, CLOSE_FAIL, SEARCH_FAIL
};
static enum fault fault;
static int opened;

/* Report an incomplete scan of A after delivering its real entries. */
static int test_scan(MkTree *tree, const char *path, fs_visitor visit,
    void *context)
{
    const char *name = strrchr(path, PATH_SEP);
    int rc = fs_scan(tree, path, visit, context);

    if (!rc && fault == SEARCH_FAIL && name && !PATH_CMP(name, SEP "A"))
        return source_error(tree, path, EIO);
    return rc;
}

/* Model an inaccessible root without altering the real directory. */
static int test_stat(const char *path, struct stat *info)
{
    if (fault != STAT_FAIL)
        return lstat(path, info);
    errno = EACCES;
    return -1;
}

/* Count checksum reads, injecting an optional denial at open time. */
static FILE *test_open(const char *path, const char *mode)
{
    ++opened;
    if (fault != OPEN_FAIL)
        return fopen(path, mode);
    errno = EACCES;
    return NULL;
}

/* Release the real stream even when reporting a delayed failure. */
static int test_close(FILE *file)
{
    int rc = fclose(file);

    if (fault != CLOSE_FAIL)
        return rc;
    errno = EIO;
    return EOF;
}

/* Override only the verifier's input operations. */
static int test_error(FILE *file)
{
    return fault == READ_FAIL || ferror(file);
}

#undef ferror
#define ferror test_error
#define lstat(p,s) test_stat(p,s)
#define fopen test_open
#define fclose test_close
#define fs_scan test_scan
#include "verify.c"
#undef fs_scan
#undef fclose
#undef fopen
#undef lstat
#undef ferror

static MkTree *tree;
static int owned;
static FILE *messages;

/* Claim a private root before touching any entries. */
void setUp(void)
{
    fault = NONE;
    opened = 0;
    owned = FS_MKDIR(ROOT) == 0;
    TEST_ASSERT_TRUE_MESSAGE(owned, "cannot reserve " ROOT);
}

/* Clean only the directory reserved by this test, even after failures. */
void tearDown(void)
{
    if (messages)
        fclose(messages);
    messages = NULL;
    mktree_release(tree);
    tree = NULL;
    if (!owned)
        return;
    owned = 0;
    fault = NONE;
    if (access(ROOT, 0) != 0)
        return;
    if (!unlink(ROOT))
        return;
    TEST_ASSERT_EQUAL_INT(0,
        mktree_create_from_string(&tree, "D .", NULL, ROOT));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(tree, MKTREE_REPLACE));
    mktree_release(tree);
    tree = NULL;
    TEST_ASSERT_EQUAL_INT(0, rmdir(ROOT));
}

/* Prepare and write a description in the reserved directory. */
static void write_case(const char *data)
{
    TEST_ASSERT_EQUAL_INT(0,
        mktree_create_from_string(&tree, data, NULL, ROOT));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(tree, MKTREE_EMPTY));
}

/* Change the byte image independently of the library writer. */
static void put(const char *path, const char *data)
{
    FILE *file = fopen(path, "wb");
    int ok;

    TEST_ASSERT_NOT_NULL(file);
    ok = fwrite(data, 1, strlen(data), file) == strlen(data);
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
    TEST_ASSERT_TRUE(ok);
}

/* Capture diagnostics in order, preserving the handle's list. */
static void capture(void)
{
    messages = tmpfile();
    TEST_ASSERT_NOT_NULL(messages);
    mktree_print_errors(tree, messages);
    rewind(messages);
}

/* Require one message containing the supplied case-insensitive text. */
static void expect(const char *text)
{
    char line[512];
#ifndef MKTREE_LINUX
    char expected[256];
#endif

    TEST_ASSERT_NOT_NULL(fgets(line, sizeof(line), messages));
#ifdef MKTREE_LINUX
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, text), line);
#else
    strcpy(expected, text);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(strupr(line), strupr(expected)), line);
#endif
}

/* Detect spurious extra diagnostics, including cascaded missing paths. */
static void end_messages(void)
{
    TEST_ASSERT_EQUAL_INT(EOF, fgetc(messages));
    fclose(messages);
    messages = NULL;
}

/* Validate all file kinds and repeat without reopening a copy source. */
static void clean_tree(void)
{
    put(ROOT SEP "SRC", "sample");
    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&tree,
        "D T\nF F copy SRC\nF EMPTY \"\"\nD T/Sub\n"
        "F Text \"a\\nb\" date 20240229 time 123457\n"
        "F Hex hex 00 1A FF hidden system\nF Rand random 2049@1",
        ROOT, A));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(tree, MKTREE_NEW));
    TEST_ASSERT_EQUAL_INT(0, unlink(ROOT SEP "SRC"));
    TEST_ASSERT_EQUAL_INT(0, mktree_verify(tree));
    TEST_ASSERT_EQUAL_INT(5, opened);
    TEST_ASSERT_EQUAL_INT(0, mktree_verify(tree));
    TEST_ASSERT_FALSE(mktree_has_errors(tree));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(tree));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_STATE, mktree_verify(tree));
}

/* Verify requires a successfully written tree, including for D . */
static void states(void)
{
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_ARGUMENT, mktree_verify(NULL));
    TEST_ASSERT_EQUAL_INT(0,
        mktree_create_from_string(&tree, "D .", NULL, ROOT));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_STATE, mktree_verify(tree));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(tree, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(0, mktree_verify(tree));
    TEST_ASSERT_TRUE(mktree_has_errors(tree));
    TEST_ASSERT_EQUAL_INT(TREE_WRITTEN, tree->state);
}

/* Extra subtrees and missing subtrees each cause exactly one error. */
static void branches(void)
{
    write_case("D A\nD A/X\nF F \"\"");
    TEST_ASSERT_EQUAL_INT(0, mktree_verify(tree));
    TEST_ASSERT_EQUAL_INT(0, unlink(X SEP "F"));
    TEST_ASSERT_EQUAL_INT(0, rmdir(X));
    TEST_ASSERT_EQUAL_INT(0, rmdir(A));
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(EXTRA));
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(NESTED));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_UNEXPECTED_ENTRY, mktree_verify(tree));
    capture();
    expect(EXTRA ": unexpected directory");
    expect(A ": not found");
    end_messages();
    TEST_ASSERT_EQUAL_INT(TREE_WRITTEN, tree->state);
}

/* Compare types only and never descend through a wrong-type entry. */
static void type_changes(void)
{
    write_case("D A\nD A/X\nD B\nF Y \"x\"");
    TEST_ASSERT_EQUAL_INT(0, rmdir(X));
    TEST_ASSERT_EQUAL_INT(0, rmdir(A));
    put(A, "wrong");
    TEST_ASSERT_EQUAL_INT(0, unlink(Y));
    TEST_ASSERT_EQUAL_INT(0, FS_MKDIR(Y));
    put(Y SEP "Z", "wrong");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_TYPE, mktree_verify(tree));
    capture();
    expect(A ": expected directory, found file");
    expect(Y ": expected file, found directory");
    end_messages();
}

/* Check the entire root first, then siblings in declaration order. */
static void level_order(void)
{
    write_case("D B\nF Y \"ab\"\nD A\nF X \"a\"");
    put(X, "abc");
    put(Y, "abcd");
    put(EXTRA, "extra");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_UNEXPECTED_ENTRY, mktree_verify(tree));
    TEST_ASSERT_EQUAL_INT(0, opened);
    capture();
    expect(EXTRA ": unexpected file");
    expect(Y ": size mismatch (expected 2, found 4)");
    expect(X ": size mismatch (expected 1, found 3)");
    end_messages();
}

/* A repaired file passes even if the earlier CRC error remains stored. */
static void changed_crc(void)
{
    write_case("D A\nF X \"abc\"");
    put(X, "123");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_CRC, mktree_verify(tree));
    capture();
    expect(X ": CRC32 mismatch (expected 352441C2, found 884863D2)");
    end_messages();
    put(X, "abc");
    TEST_ASSERT_EQUAL_INT(0, mktree_verify(tree));
    TEST_ASSERT_TRUE(mktree_has_errors(tree));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(tree));
}

/* Use a known timestamp to avoid assumptions about the system clock. */
static void set_stamp(const char *path)
{
    TEST_ASSERT_TRUE(set_dos_datetime(path, 0x5821, 0x0841));
}

/* A missing directory attribute must not hide a changed child file. */
static void metadata(void)
{
    write_case("D hidden A\nF X \"abc\" hidden system "
        "date 20240229 time 123457");
#ifndef MKTREE_LINUX
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(A, _A_NORMAL));
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(X, _A_NORMAL));
#endif
    put(X, "bad size");
    set_stamp(X);
#ifdef MKTREE_LINUX
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_DATE, mktree_verify(tree));
    capture();
#else
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(X, _A_HIDDEN));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ATTRIBUTES, mktree_verify(tree));
    capture();
    expect(A ": attributes mismatch (expected H, found -)");
    expect(X ": attributes mismatch (expected HS, found H)");
#endif
    expect("date mismatch (expected 2024-02-29, found 2024-01-01)");
    expect("time mismatch (expected 12:34:56, found 01:02:02)");
    expect(X ": size mismatch");
    end_messages();
    TEST_ASSERT_EQUAL_INT(0, opened);
}

/* Ignore extra bits and an unspecified date on a time-only record. */
static void requested_bits(void)
{
    write_case("D A\nF X \"abc\" hidden time 010203");
#ifdef MKTREE_LINUX
    set_stamp(X);
#else
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(X, _A_NORMAL));
    set_stamp(X);
    TEST_ASSERT_EQUAL_UINT(0,
        _dos_setfileattr(X, _A_HIDDEN | _A_SYSTEM | _A_RDONLY));
#endif
    TEST_ASSERT_EQUAL_INT(0, mktree_verify(tree));
    TEST_ASSERT_FALSE(mktree_has_errors(tree));
}

#ifdef MKTREE_LINUX
/* Reject a FIFO before opening it, even when its size matches. */
static void special_file(void)
{
    write_case("D A\nF X \"\"");
    TEST_ASSERT_EQUAL_INT(0, unlink(X));
    TEST_ASSERT_EQUAL_INT(0, mknod(X, S_IFIFO | 0600, 0));
    fault = OPEN_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_PATH, mktree_verify(tree));
    TEST_ASSERT_EQUAL_INT(0, opened);
}

/* An unrepresentable timestamp must not suppress the CRC check. */
static void early_date(void)
{
    struct utimbuf times = {0, 0};

    write_case("D A\nF X \"x\" date 20240229 time 120000");
    TEST_ASSERT_EQUAL_INT(0, utime(X, &times));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, mktree_verify(tree));
    TEST_ASSERT_EQUAL_INT(1, opened);
}
#endif

/* Report inaccessible, absent and mistyped destinations only once. */
static void root_errors(void)
{
    write_case("D A");
    fault = STAT_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, mktree_verify(tree));
    fault = NONE;
    TEST_ASSERT_EQUAL_INT(0, rmdir(A));
    TEST_ASSERT_EQUAL_INT(0, rmdir(ROOT));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_NOT_FOUND, mktree_verify(tree));
    put(ROOT, "file");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_TYPE, mktree_verify(tree));
    capture();
    expect(ROOT ":");
    expect(ROOT ": not found");
    expect(ROOT ": expected directory, found file");
    end_messages();
}

/* Never report a CRC for unreadable data, including delayed I/O errors. */
static void read_errors(void)
{
    write_case("D A\nF X \"abc\"");
    put(X, "123");
    fault = OPEN_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, mktree_verify(tree));
    fault = READ_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, mktree_verify(tree));
    fault = CLOSE_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, mktree_verify(tree));
    capture();
    expect(X ":");
    expect(X ":");
    expect(X ":");
    end_messages();
}

/* Keep observations before a scan error. Do not infer missing entries
 * from partial results. The next sibling must still be checked.
 */
static void interrupted_search(void)
{
    write_case("D A\nF X \"abc\"\nF Z \"\"\nD B\nF Y \"\"");
    put(X, "a");
    TEST_ASSERT_EQUAL_INT(0, unlink(A SEP "Z"));
    TEST_ASSERT_EQUAL_INT(0, unlink(Y));
    fault = SEARCH_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_SIZE, mktree_verify(tree));
    capture();
    expect(X ": size mismatch");
    expect(A ":");
    expect(Y ": not found");
    end_messages();
}

/* Run verification tests and propagate the failure count. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(clean_tree);
    RUN_TEST(states);
    RUN_TEST(branches);
    RUN_TEST(type_changes);
    RUN_TEST(level_order);
    RUN_TEST(changed_crc);
    RUN_TEST(metadata);
    RUN_TEST(requested_bits);
#ifdef MKTREE_LINUX
    RUN_TEST(special_file);
    RUN_TEST(early_date);
#endif
    RUN_TEST(root_errors);
    RUN_TEST(read_errors);
    RUN_TEST(interrupted_search);
    return UNITY_END();
}
