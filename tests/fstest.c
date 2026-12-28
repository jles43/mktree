#include <direct.h>
#include <dos.h>
#include <errno.h>
#include <io.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include "unity.h"
#include "internal.h"

#define RESTRICTIVE (_A_RDONLY | _A_HIDDEN | _A_SYSTEM)
#define ROOT "UTFS"
#define DIR_PATH ROOT "\\SUB"
#define FILE_PATH DIR_PATH "\\A.BIN"
#define SOURCE ROOT "\\SRC.BIN"

enum fault {
    NONE, ATTR_FAIL, LOOKUP_FAIL, FIND_FAIL, FIND_CLOSE_FAIL,
    FIND_LONG, FIND_NEXT_FAIL, RMDIR_FAIL, NESTED_CWD
};
static enum fault fault;
static int fail_unlink;
static int visited;

/* Simulate a failure before deletion without changing the attributes. */
static unsigned test_setattr(const char *path, unsigned attr)
{
    if (fault != ATTR_FAIL)
        return _dos_setfileattr(path, attr);
    errno = EACCES;
    return 5;
}

/* Fail one unlink so an unintended retry would succeed. */
static int test_unlink(const char *path)
{
    if (!fail_unlink)
        return unlink(path);
    fail_unlink = 0;
    errno = EACCES;
    return -1;
}

/* Simulate a failed query of the destination during preparation. */
static int test_lstat(const char *path, struct stat *info)
{
    if (fault == FIND_LONG)
        return lstat(ROOT, info);
    if (fault != LOOKUP_FAIL)
        return lstat(path, info);
    errno = EIO;
    return -1;
}

/* Use a real stream even when testing a synthetic long path. */
static DIR *test_open(const char *path)
{
    if (fault != FIND_FAIL)
        return opendir(fault == FIND_LONG ? ROOT : path);
    errno = EACCES;
    return NULL;
}

/* Release the real handle before reporting a failed close. */
static int test_close(DIR *stream)
{
    int rc = closedir(stream);

    if (fault != FIND_CLOSE_FAIL)
        return rc;
    errno = EIO;
    return -1;
}

/* Simulate an oversized child or interrupt a search after one visit. */
static struct dirent *test_read(DIR *stream)
{
    static struct dirent item;

    if (fault == FIND_LONG) {
        strcpy(item.d_name, "LONG.BIN");
        return &item;
    }
    if (fault == FIND_NEXT_FAIL && visited) {
        errno = EIO;
        return NULL;
    }
    return readdir(stream);
}

#define _dos_setfileattr test_setattr
#define lstat test_lstat
#define unlink test_unlink
#define readdir test_read
#define getcwd(p,n) (fault == NESTED_CWD ? \
    strcpy(p, "C:\\WORK\\TEST") : getcwd(p,n))
#define opendir test_open
#define closedir test_close
#define rmdir(p) (fault == RMDIR_FAIL ? (errno = EACCES, -1) : rmdir(p))
#include "fs.c"
#undef getcwd
#undef rmdir
#undef closedir
#undef opendir
#undef readdir
#undef unlink
#undef lstat
#undef _dos_setfileattr

static MkTree tree;
static MkTree *handle;
static int owned;

/* Reserve a private directory before any test writes files. */
void setUp(void)
{
    fault = NONE;
    fail_unlink = 0;
    visited = 0;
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

/* Stop before unlink when setting normal attributes fails. */
static void attribute_failure(void)
{
    touch_file(SOURCE);
    fault = ATTR_FAIL;
    TEST_ASSERT_EQUAL_INT(-1, fs_delete(SOURCE, 0));
    TEST_ASSERT_EQUAL_INT(EACCES, errno);
    TEST_ASSERT_EQUAL_INT(0, access(SOURCE, 0));
}

/* A failed unlink leaves the file with restrictive bits cleared. */
static void protected_unlink_failure(void)
{
    unsigned attr;

    touch_file(SOURCE);
    TEST_ASSERT_EQUAL_UINT(0, _dos_setfileattr(SOURCE, RESTRICTIVE));
    fail_unlink = 1;
    TEST_ASSERT_EQUAL_INT(-1, fs_delete(SOURCE, 0));
    TEST_ASSERT_EQUAL_INT(EACCES, errno);
    TEST_ASSERT_EQUAL_UINT(0, _dos_getfileattr(SOURCE, &attr));
    TEST_ASSERT_EQUAL_UINT(0, attr & RESTRICTIVE);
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
    fail_unlink = 1;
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
    fault = NONE;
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
    const fs_item *item)
{
    unsigned *count = context;

    (void)path;
    (void)item;
    visited = 1;
    errno = EIO;
    _doserrno = 18;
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
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        fs_scan(&tree, SOURCE, count_child, &count));
    TEST_ASSERT_EQUAL_UINT(0, count);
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
    RUN_TEST(attribute_failure);
    RUN_TEST(protected_unlink_failure);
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
