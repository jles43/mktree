#include <stdio.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <string.h>
#include <errno.h>
#include "unity.h"
#include "internal.h"

static MkTree tree;
static char root[64], dest[80], child[96], outside[80], file[128];
static int owned;
static int parent_queries;
static char marker[96];
static enum {
    NONE, READ_FAIL, OPEN_FAIL, CLOSE_FAIL, STAT_FAIL, REMOVE_FAIL,
    CWD_FAIL, NESTED_CWD
} fault;

/* Inject a read error after opening a real directory stream. */
static struct dirent *read_item(DIR *stream)
{
    if (fault != READ_FAIL)
        return readdir(stream);
    errno = EIO;
    return NULL;
}

/* Close the real stream before simulating a failed close. */
static int close_stream(DIR *stream)
{
    int rc = closedir(stream);

    if (fault != CLOSE_FAIL)
        return rc;
    errno = EIO;
    return -1;
}

/* Give the safety predicate a deterministic ancestor and sibling. */
static char *current_dir(char *buf, size_t size)
{
    if (fault == CWD_FAIL)
        return NULL;
    if (fault == NESTED_CWD)
        return strcpy(buf, "/work/test");
    return getcwd(buf, size);
}

/* Simulate an inaccessible directory after a successful metadata query. */
static DIR *open_stream(const char *path)
{
    if (fault != OPEN_FAIL)
        return opendir(path);
    errno = EIO;
    return NULL;
}

/* Fail only the child's metadata query during enumeration. */
static int query_item(const char *path, struct stat *info)
{
    if (!strcmp(path, root))
        ++parent_queries;
    if (fault != STAT_FAIL || strcmp(path, child))
        return lstat(path, info);
    errno = EIO;
    return -1;
}

/* Keep a directory in place when testing removal errors. */
static int remove_dir(const char *path)
{
    if (fault != REMOVE_FAIL)
        return rmdir(path);
    errno = EACCES;
    return -1;
}

#define getcwd current_dir
#define opendir open_stream
#define closedir close_stream
#define lstat query_item
#define rmdir remove_dir
#define readdir read_item
#include "fs.c"
#undef readdir
#undef rmdir
#undef lstat
#undef closedir
#undef opendir
#undef getcwd

/* Reserve a private parent before touching any test files. */
void setUp(void)
{
    memset(&tree, 0, sizeof(tree));
    fault = NONE;
    sprintf(root, "/tmp/mktree-fs-%ld", (long)getpid());
    sprintf(dest, "%s/dest", root);
    sprintf(child, "%s/sub", dest);
    sprintf(outside, "%s/other", root);
    sprintf(marker, "%s/keep", outside);
    sprintf(file, "%s/.read-only", child);
    strcpy(tree.destination, dest);
    owned = mkdir(root, 0700) == 0;
    TEST_ASSERT_TRUE(owned);
}

/* Never follow a test link or clean a directory we failed to reserve. */
void tearDown(void)
{
    mktree_reset_errors(&tree);
    if (!owned)
        return;
    unlink(dest);
    unlink(child);
    unlink(file);
    rmdir(child);
    rmdir(dest);
    unlink(marker);
    rmdir(outside);
    owned = 0;
    TEST_ASSERT_EQUAL_INT(0, rmdir(root));
}

/* Prepare an empty explicit destination and check its ownership. */
static void explicit_root(void)
{
    TEST_ASSERT_EQUAL_INT(0, fs_prepare(&tree, MKTREE_NEW));
    TEST_ASSERT_EQUAL_INT(TREE_PARTIAL, tree.state);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ALREADY_EXISTS,
        fs_prepare(&tree, MKTREE_NEW));
    TEST_ASSERT_EQUAL_INT(0, fs_prepare(&tree, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(0, fs_finish(&tree));
    TEST_ASSERT_EQUAL_INT(0, access(dest, F_OK));
}

/* Automatic roots cannot be reused, even in replacement mode. */
static void automatic_root(void)
{
    tree.automatic = 1;
    TEST_ASSERT_EQUAL_INT(0, fs_prepare(&tree, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ALREADY_EXISTS,
        fs_prepare(&tree, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(0, fs_finish(&tree));
    TEST_ASSERT_EQUAL_INT(-1, access(dest, F_OK));
    TEST_ASSERT_EQUAL_INT(0, fs_finish(&tree));
}

/* Replacement must clear nested dot files without changing permissions. */
static void replace_old(void)
{
    FILE *stream;

    TEST_ASSERT_EQUAL_INT(0, fs_prepare(&tree, MKTREE_NEW));
    TEST_ASSERT_EQUAL_INT(0, mkdir(child, 0700));
    stream = fopen(file, "wb");
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    TEST_ASSERT_EQUAL_INT(0, chmod(file, 0400));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_NOT_EMPTY,
        fs_prepare(&tree, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_UNEXPECTED_ENTRY, fs_finish(&tree));
    parent_queries = 0;
    TEST_ASSERT_EQUAL_INT(0, fs_prepare(&tree, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(0, parent_queries);
    TEST_ASSERT_EQUAL_INT(-1, access(child, F_OK));
    TEST_ASSERT_EQUAL_INT(0, fs_finish(&tree));
}

/* Neither replacement nor template removal may descend into a link. */
static void link_child(void)
{
    FILE *stream;
    struct entry entry = { 0 }, leaf = { 0 };
    char linked[128];

    TEST_ASSERT_EQUAL_INT(0, mkdir(dest, 0700));
    TEST_ASSERT_EQUAL_INT(0, mkdir(outside, 0700));
    stream = fopen(marker, "wb");
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    TEST_ASSERT_EQUAL_INT(0, symlink(outside, child));
    entry.path = child;
    entry.kind = DIRECTORY_ENTRY;
    TEST_ASSERT_EQUAL_INT(-1, delete_entry(&entry));
    TEST_ASSERT_EQUAL_INT(EINVAL, errno);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_PATH,
        fs_prepare(&tree, MKTREE_REPLACE));
    sprintf(linked, "%s/keep", child);
    leaf.path = linked;
    leaf.kind = TEXT_FILE;
    entry.child = &leaf;
    tree.root.path = dest;
    tree.root.child = &entry;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE,
        remove_entries(&tree, &tree.root));
    TEST_ASSERT_EQUAL_INT(0, access(linked, F_OK));
    TEST_ASSERT_EQUAL_INT(0, access(marker, F_OK));
}

/* A link cannot stand in for the destination itself. */
static void link_root(void)
{
    TEST_ASSERT_EQUAL_INT(0, mkdir(outside, 0700));
    TEST_ASSERT_EQUAL_INT(0, symlink(outside, dest));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_ALREADY_EXISTS,
        fs_prepare(&tree, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE, fs_finish(&tree));
}

/* Deleting a record requires the right type but tolerates absence. */
static void remove_entry(void)
{
    struct entry entry = { 0 };

    tree.root.path = dest;
    tree.root.child = &entry;
    TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree, &tree.root));
    entry.path = child;
    entry.kind = TEXT_FILE;
    TEST_ASSERT_EQUAL_INT(0, delete_entry(&entry));
    TEST_ASSERT_EQUAL_INT(0, mkdir(dest, 0700));
    TEST_ASSERT_EQUAL_INT(0, mkdir(child, 0700));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE,
        remove_entries(&tree, &tree.root));
    entry.kind = DIRECTORY_ENTRY;
    TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree, &tree.root));
    TEST_ASSERT_EQUAL_INT(0, delete_entry(&entry));
}

/* A lookup failure must never be treated as an absent entry. */
static void lookup_errors(void)
{
    struct entry entry = { 0 };

    entry.path = child;
    strcpy(tree.destination, child);
    fault = STAT_FAIL;
    TEST_ASSERT_EQUAL_INT(-1, delete_entry(&entry));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE, remove_entries(&tree, &entry));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, fs_prepare(&tree, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE, fs_finish(&tree));
}

/* Traverse a real directory, remove its file, then remove the directory. */
static void remove_branch(void)
{
    struct entry dir = { 0 }, leaf = { 0 };
    FILE *stream;

    TEST_ASSERT_EQUAL_INT(0, mkdir(dest, 0700));
    TEST_ASSERT_EQUAL_INT(0, mkdir(child, 0700));
    stream = fopen(file, "wb");
    TEST_ASSERT_NOT_NULL(stream);
    TEST_ASSERT_EQUAL_INT(0, fclose(stream));
    tree.root.path = dest;
    tree.root.child = &dir;
    dir.path = child;
    dir.kind = DIRECTORY_ENTRY;
    dir.child = &leaf;
    leaf.path = file;
    leaf.kind = TEXT_FILE;
    TEST_ASSERT_EQUAL_INT(0, remove_entries(&tree, &tree.root));
    TEST_ASSERT_EQUAL_INT(0, fs_finish(&tree));
}

/* Test dangerous paths with the predicate only. */
static void protected_roots(void)
{
    char cwd[_MAX_PATH];

    TEST_ASSERT_NOT_NULL(getcwd(cwd, sizeof(cwd)));
    TEST_ASSERT_FALSE(safe_destination(cwd));
    TEST_ASSERT_FALSE(safe_destination("/"));
    fault = CWD_FAIL;
    TEST_ASSERT_FALSE(safe_destination(dest));
    fault = NESTED_CWD;
    TEST_ASSERT_FALSE(safe_destination("/work"));
    TEST_ASSERT_TRUE(safe_destination("/wor"));
    TEST_ASSERT_TRUE(safe_destination("/Work"));
    strcpy(tree.destination, "relative");
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_PATH,
        fs_prepare(&tree, MKTREE_REPLACE));
}

/* Neither a failed read nor a missing parent counts as an empty root. */
static void search_errors(void)
{
    strcpy(tree.destination, child);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_WRITE, fs_prepare(&tree, MKTREE_NEW));
    strcpy(tree.destination, dest);
    TEST_ASSERT_EQUAL_INT(0, mkdir(dest, 0700));
    fault = READ_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, fs_prepare(&tree, MKTREE_EMPTY));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, fs_prepare(&tree, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ, fs_finish(&tree));
}

/* Count only the current level and continue to the end of the stream. */
static int count_child(void *context, const char *path, const fs_item *item)
{
    int *count = context;

    (void)path;
    (void)item;
    ++*count;
    return 1;
}

/* Verify scan failure reporting and continuation after a real entry. */
static void scan_level(void)
{
    int count = 0;
    char dir[96];

    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        fs_scan(&tree, dest, count_child, &count));
    TEST_ASSERT_EQUAL_INT(0, mkdir(dest, 0700));
    TEST_ASSERT_EQUAL_INT(0, mkdir(child, 0700));
    TEST_ASSERT_EQUAL_INT(0, symlink("missing", file));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        fs_scan(&tree, file, count_child, &count));
    fault = STAT_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        fs_scan(&tree, dest, count_child, &count));
    fault = OPEN_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        fs_scan(&tree, dest, count_child, &count));
    fault = CLOSE_FAIL;
    sprintf(dir, "%s/", dest);
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_READ,
        fs_scan(&tree, dir, count_child, &count));
    TEST_ASSERT_EQUAL_INT(1, count);
}

/* Scan the longest valid directory name and reject one extra byte. */
static void scan_limit(void)
{
    char path[_MAX_PATH + 1];
    int count = 0;
    int rc;

    sprintf(path, "%s/", root);
    memset(path + strlen(path), 'a', _MAX_PATH - strlen(path));
    path[_MAX_PATH] = 0;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_PATH,
        fs_scan(&tree, path, count_child, &count));
    path[_MAX_PATH - 1] = 0;
    TEST_ASSERT_EQUAL_INT(0, mkdir(path, 0700));
    rc = fs_scan(&tree, path, count_child, &count);
    TEST_ASSERT_EQUAL_INT(0, rmdir(path));
    TEST_ASSERT_EQUAL_INT(MKTREE_OK, rc);
}

/* Never truncate a name that will not fit the absolute path buffer. */
static void long_child(void)
{
    char path[_MAX_PATH + 1];
    int rc;

    TEST_ASSERT_EQUAL_INT(0, mkdir(dest, 0700));
    sprintf(path, "%s/", dest);
    memset(path + strlen(path), 'a', _MAX_PATH - strlen(path));
    path[_MAX_PATH] = 0;
    TEST_ASSERT_EQUAL_INT(0, symlink("missing", path));
    fault = CLOSE_FAIL;
    rc = fs_prepare(&tree, MKTREE_EMPTY);
    TEST_ASSERT_EQUAL_INT(0, unlink(path));
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_INVALID_PATH, rc);
}

/* Propagate failed removals both during replacement and after a test. */
static void failed_removal(void)
{
    TEST_ASSERT_EQUAL_INT(0, mkdir(dest, 0700));
    TEST_ASSERT_EQUAL_INT(0, mkdir(child, 0700));
    fault = REMOVE_FAIL;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE,
        fs_prepare(&tree, MKTREE_REPLACE));
    TEST_ASSERT_EQUAL_INT(0, rmdir(child));
    tree.automatic = 1;
    TEST_ASSERT_EQUAL_INT(MKTREE_ERR_REMOVE, fs_finish(&tree));
}

/* Run Linux filesystem tests independently of the public writer. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(explicit_root);
    RUN_TEST(automatic_root);
    RUN_TEST(replace_old);
    RUN_TEST(link_child);
    RUN_TEST(link_root);
    RUN_TEST(remove_entry);
    RUN_TEST(lookup_errors);
    RUN_TEST(remove_branch);
    RUN_TEST(protected_roots);
    RUN_TEST(search_errors);
    RUN_TEST(scan_level);
    RUN_TEST(scan_limit);
    RUN_TEST(long_child);
    RUN_TEST(failed_removal);
    return UNITY_END();
}
