#include <direct.h>
#include <dos.h>
#include <errno.h>
#include <io.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "unity.h"
#include "internal.h"

#define ROOT "UTFS"
#define DIR_PATH ROOT "\\SUB"
#define FILE_PATH DIR_PATH "\\A.BIN"
#define SOURCE ROOT "\\SRC.BIN"

enum fault {
    NONE, LOOKUP_FAIL, FIND_FAIL, FIND_CLOSE_FAIL, FIND_NONE,
    FIND_LONG, FIND_NEXT_FAIL, RMDIR_FAIL, NESTED_CWD
};
static enum fault fault;
static int fail_unlink;

/* Fail a chosen number of unlink attempts, then use the real file. */
static int test_unlink(const char *path)
{
    if (!fail_unlink)
        return unlink(path);
    --fail_unlink;
    errno = EACCES;
    return -1;
}

/* Simulate a failed query of the destination during preparation. */
static int test_stat(const char *path, struct stat *info)
{
    if (fault != LOOKUP_FAIL)
        return stat(path, info);
    errno = EIO;
    return -1;
}

/* Return deterministic search errors or a synthetic long child. */
static unsigned test_find(const char *path, unsigned mask, struct find_t *item)
{
    if (fault == FIND_NONE)
        return 18;
    if (fault == FIND_FAIL) {
        errno = EACCES;
        return 5;
    }
    if (fault == FIND_LONG || fault == FIND_CLOSE_FAIL) {
        memset(item, 0, sizeof(*item));
        strcpy(item->name, "LONG.BIN");
        return 0;
    }
    return _dos_findfirst(path, mask, item);
}

/* Synthetic searches own no system handle. */
static unsigned test_findclose(struct find_t *item)
{
    if (fault == FIND_CLOSE_FAIL)
        return 5;
    return fault == FIND_LONG ? 0 : _dos_findclose(item);
}

/* Interrupt a real search after the first non-dot entry. */
static unsigned test_next(struct find_t *item)
{
    if (fault == FIND_NEXT_FAIL && strcmp(item->name, ".") &&
        strcmp(item->name, ".."))
        return 5;
    return _dos_findnext(item);
}

#define stat(p,s) test_stat(p,s)
#define unlink test_unlink
#define _dos_findnext test_next
#define getcwd(p,n) (fault == NESTED_CWD ? \
    strcpy(p, "C:\\WORK\\TEST") : getcwd(p,n))
#define _dos_findfirst test_find
#define _dos_findclose test_findclose
#define rmdir(p) (fault == RMDIR_FAIL ? (errno = EACCES, -1) : rmdir(p))
#include "fs.c"
#undef getcwd
#undef rmdir
#undef _dos_findclose
#undef _dos_findfirst
#undef _dos_findnext
#undef unlink
#undef stat

static MkTree tree;
static MkTree *handle;
static int owned;

/* Reserve a private directory before any test writes files. */
void setUp(void)
{
    fault = NONE;
    fail_unlink = 0;
    memset(&tree, 0, sizeof(tree));
    strcpy(tree.destination, ROOT);
    owned = mkdir(ROOT) == 0;
    TEST_ASSERT_TRUE_MESSAGE(owned, "cannot reserve " ROOT);
}

/* Release diagnostics and clean only known entries in our own root. */
void tearDown(void)
{
    mktree_release(handle);
    handle = NULL;
    mktree_reset_errors(&tree);
    if (!owned)
        return;
    _dos_setfileattr(FILE_PATH, _A_NORMAL);
    unlink(FILE_PATH);
    _dos_setfileattr(SOURCE, _A_NORMAL);
    unlink(SOURCE);
    _dos_setfileattr(DIR_PATH, _A_NORMAL);
    rmdir(DIR_PATH);
    owned = 0;
    TEST_ASSERT_EQUAL_INT(0, rmdir(ROOT));
}

/* Create an empty file for deletion or enumeration checks. */
static void touch_file(const char *path)
{
    FILE *stream = fopen(path, "wb");

    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
}

/* A file record must never remove a directory of the same name. */
static void wrong_type(void)
{
    struct entry file = { 0 };

    file.kind = TEXT_FILE;
    TEST_ASSERT_EQUAL_INT(0, mkdir(DIR_PATH));
    file.path = DIR_PATH;
    TEST_ASSERT_EQUAL_INT(-1, delete_entry(&file));
    TEST_ASSERT_EQUAL_INT(EINVAL, errno);
    TEST_ASSERT_EQUAL_INT(0, access(DIR_PATH, 0));
}

/* Restore hidden status after a retry fails, then allow another try. */
static void unlink_retry(void)
{
    unsigned attr;

    TEST_ASSERT_EQUAL_INT(0, mkdir(DIR_PATH));
    touch_file(FILE_PATH);
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(FILE_PATH, _A_HIDDEN));
    fail_unlink = 2;
    TEST_ASSERT_EQUAL_INT(-1, fs_delete(FILE_PATH, 0));
    TEST_ASSERT_EQUAL_INT(EACCES, errno);
    TEST_ASSERT_EQUAL_UINT(0, _dos_getfileattr(FILE_PATH, &attr));
    TEST_ASSERT_TRUE(attr & _A_HIDDEN);
    fail_unlink = 1;
    TEST_ASSERT_EQUAL_INT(0, fs_delete(FILE_PATH, 0));
}

/* Do not retry deletion when no restrictive attributes can be cleared. */
static void ordinary_unlink_failure(void)
{
    TEST_ASSERT_EQUAL_INT(0, mkdir(DIR_PATH));
    touch_file(FILE_PATH);
    fail_unlink = 1;
    TEST_ASSERT_EQUAL_INT(-1, fs_delete(FILE_PATH, 0));
    TEST_ASSERT_EQUAL_INT(0, access(FILE_PATH, 0));
}

/* Full replacement ignores the old layout and removes protected files. */
static void replace_old(void)
{
    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&handle,
        "D .", NULL, ROOT));
    TEST_ASSERT_EQUAL_INT(0, mkdir(DIR_PATH));
    touch_file(FILE_PATH);
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(FILE_PATH, RESTRICTIVE));
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(DIR_PATH, _A_HIDDEN));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_NOT_EMPTY,
        mktree_write(handle, MKTREE_EMPTY));
    fail_unlink = 2;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE,
        mktree_write(handle, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(TREE_PREPARED, handle->state);
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(-1, access(DIR_PATH, 0));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
}

/* Failure to remove a described file is fatal, even if temporary. */
static void locked_file(void)
{
    TEST_ASSERT_EQUAL_INT(0, mktree_create_from_string(&handle,
        "D SUB\nF A.BIN \"x\"", NULL, ROOT));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_EMPTY));
    fail_unlink = 1;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(TREE_FAILED, handle->state);
    TEST_ASSERT_EQUAL_INT(0, access(FILE_PATH, 0));
}

/* Check dangerous paths with the predicate only, never deleting them. */
static void protected_roots(void)
{
    char path[_MAX_PATH];

    TEST_ASSERT_FALSE(safe_destination("C:\\"));
    TEST_ASSERT_FALSE(safe_destination("C:\\TEST.\\TMP"));
    TEST_ASSERT_FALSE(safe_destination("C:\\*"));
    TEST_ASSERT_NOT_NULL(getcwd(path, sizeof(path)));
    TEST_ASSERT_FALSE(safe_destination(path));
    fault = NESTED_CWD;
    TEST_ASSERT_FALSE(safe_destination("C:\\work"));
    TEST_ASSERT_FALSE(safe_destination("C:\\WORK\\TEST"));
    TEST_ASSERT_TRUE(safe_destination("C:\\WOR"));
    TEST_ASSERT_TRUE(safe_destination("C:\\WORK\\TEST\\SUB"));
}

/* Failed searches must never pass for an empty, writable root. */
static void search_errors(void)
{
    char path[_MAX_PATH];
    int directory;

    TEST_ASSERT_EQUAL_INT(0,
        mktree_create_from_string(&handle, "D .", NULL, ROOT));
    fault = LOOKUP_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, mktree_write(handle, MKTREE_EMPTY));
    fault = FIND_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, mktree_write(handle, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        mktree_write(handle, MKTREE_REPLACE));
    fault = FIND_CLOSE_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, mktree_write(handle, MKTREE_EMPTY));
    fault = FIND_NONE;
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_EMPTY));
    memset(path, 'X', sizeof(path));
    path[sizeof(path) - 1] = 0;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_PATH,
        first_child(handle, path, &directory));
    path[sizeof(path) - 6] = 0;
    fault = FIND_LONG;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_PATH,
        first_child(handle, path, &directory));
}

/* Reject ambiguous replacement paths inside the private test root. */
static void unsafe_replace(void)
{
    strcpy(tree.destination, ROOT);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_PATH,
        fs_prepare(&tree, MKTREE_REPLACE));
}

/* Treat missing automatic roots as removed and failed rmdir as fatal. */
static void automatic_cleanup(void)
{
    const char *path;

    TEST_ASSERT_EQUAL_INT(0,
        mktree_create_from_string(&handle, "D .", NULL, NULL));
    path = mktree_path(handle);
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_NEW));
    TEST_ASSERT_EQUAL_INT(0, rmdir(path));
    TEST_ASSERT_EQUAL_INT(0, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(0, mktree_write(handle, MKTREE_NEW));
    fault = RMDIR_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE, mktree_remove(handle));
    TEST_ASSERT_EQUAL_INT(TREE_FAILED, handle->state);
    TEST_ASSERT_EQUAL_INT(0, rmdir(path));
}

/* Count every immediate child, allowing enumeration to continue. */
static int count_child(void *context, const char *path,
    const struct find_t *item)
{
    unsigned *count = context;

    (void)path;
    (void)item;
    ++*count;
    return 1;
}

/* Return hidden and system entries but skip dots and descendants. */
static void scan_level(void)
{
    unsigned count = 0;

    touch_file(SOURCE);
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(SOURCE, _A_SYSTEM));
    TEST_ASSERT_EQUAL_INT(0, mkdir(DIR_PATH));
    touch_file(FILE_PATH);
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(DIR_PATH, _A_HIDDEN));
    TEST_ASSERT_EQUAL_INT(0, fs_scan(&tree, ROOT, count_child, &count));
    TEST_ASSERT_EQUAL_UINT(2, count);
}

/* A failed continuation must report a read error after visiting a child. */
static void interrupted_search(void)
{
    unsigned count = 0;

    touch_file(SOURCE);
    fault = FIND_NEXT_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        fs_scan(&tree, ROOT, count_child, &count));
    TEST_ASSERT_EQUAL_UINT(1, count);
    TEST_ASSERT_TRUE(mktree_has_errors(&tree));
}

/* Run file-system tests and propagate failures to the shell. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(wrong_type);
    RUN_TEST(unlink_retry);
    RUN_TEST(ordinary_unlink_failure);
    RUN_TEST(replace_old);
    RUN_TEST(locked_file);
    RUN_TEST(protected_roots);
    RUN_TEST(search_errors);
    RUN_TEST(unsafe_replace);
    RUN_TEST(automatic_cleanup);
    RUN_TEST(scan_level);
    RUN_TEST(interrupted_search);
    return UNITY_END();
}
