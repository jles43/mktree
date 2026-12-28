#include "internal.h"

#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#ifdef MKTREE_LINUX
#include <dirent.h>
#include <unistd.h>
#else
#include <direct.h>
#include <io.h>
#endif

/* Delete one object of known type. On DOS and OS/2, clear attributes
 * first and leave them cleared if deletion fails. Return 0 or -1 with
 * errno from the failed operation.
 */
int fs_delete(const char *path, int directory)
{
#ifndef MKTREE_LINUX
    if (_dos_setfileattr(path, _A_NORMAL))
        return -1;
#endif
    return directory ? rmdir(path) : unlink(path);
}

/* Remove a matching record, tolerating absence but never a type change. */
static int delete_entry(const struct entry *entry)
{
    struct stat info;
    int directory = entry->kind == DIRECTORY_ENTRY;

    if (lstat(entry->path, &info))
        return errno == ENOENT ? 0 : -1;
    if (directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode))
        return fs_delete(entry->path, directory);
    errno = EINVAL;
    return -1;
}

/* Check each directory before descending, then remove children first.
 * Skip missing branches and continue with siblings after an error.
 */
int remove_entries(MkTree *tree, const struct entry *dir)
{
    struct stat info;
    const struct entry *entry;
    int rc = MKTREE_OK;

    if (lstat(dir->path, &info))
        return errno == ENOENT ? MKTREE_OK :
            removal_error(tree, dir->path, errno);
    if (!S_ISDIR(info.st_mode))
        return removal_error(tree, dir->path, ENOTDIR);
    for (entry = dir->child; entry; entry = entry->next) {
        if (entry->child && remove_entries(tree, entry)) {
            rc = MKTREE_ERR_REMOVE;
            continue;
        }
        if (delete_entry(entry)) {
            removal_error(tree, entry->path, errno);
            rc = MKTREE_ERR_REMOVE;
        }
    }
    return rc;
}

/* Return nonzero if the normalized destination is safe for REPLACE.
 *
 * Linux: require an absolute path below / and compare case-sensitively.
 * The caller must exclude symbolic links from the path.
 *
 * DOS and OS/2: require a drive-qualified path below the drive root.
 * Reject UNC paths, components ending in a dot or space, and any
 * colon, wildcard (* or ?) or forward slash after the drive prefix.
 * Compare paths without regard to case.
 *
 * On all platforms, reject the current directory and its ancestors.
 * A shared prefix counts only at a component boundary. Return zero
 * if the current directory cannot be determined.
 */
static int safe_destination(const char *path)
{
    char cwd[_MAX_PATH];
    size_t n = strlen(path);

#ifdef MKTREE_LINUX
    if (path[0] != '/' || n == 1)
        return 0;
#else
    const char *p;

    if (n <= 3 || path[1] != ':' || path[2] != '\\' ||
        strpbrk(path + 3, ":*?/"))
        return 0;
    for (p = path + 3; ; ++p) {
        if ((*p == '\\' || !*p) && (p[-1] == '.' || p[-1] == ' '))
            return 0;
        if (!*p)
            break;
    }
#endif

    if (!getcwd(cwd, sizeof(cwd)))
        return 0;
    return PATH_NCMP(path, cwd, n) || (cwd[n] && cwd[n] != PATH_SEP);
}

/* Enumerate immediate children, including protected entries. The visitor
 * borrows the path and metadata until it returns, and returns zero to stop.
 * Watcom accepts file names as search patterns, so check the type first.
 */
int fs_scan(MkTree *tree, const char *dir, fs_visitor visit, void *context)
{
    char path[_MAX_PATH];
    struct stat info;
    struct dirent *item;
    const fs_item *metadata;
    DIR *stream;
    size_t n = strlen(dir);
    int rc = MKTREE_OK;
    int error;

    if (n + FS_SCAN_SUFFIX > sizeof(path))
        return path_error(tree, dir);
    if (lstat(dir, &info))
        return source_error(tree, dir, errno);
    if (!S_ISDIR(info.st_mode))
        return source_error(tree, dir, ENOTDIR);
    stream = opendir(dir);
    if (!stream)
        return source_error(tree, dir, errno);
    memcpy(path, dir, n);
    if (path[n - 1] != PATH_SEP)
        path[n++] = PATH_SEP;
    for (;;) {
        FS_RESET_ERROR();
        item = readdir(stream);
        if (!item) {
            error = FS_READ_ERROR();
            if (error)
                rc = source_error(tree, dir, error);
            break;
        }
        if (!strcmp(item->d_name, ".") || !strcmp(item->d_name, ".."))
            continue;
        if (n + strlen(item->d_name) >= sizeof(path)) {
            rc = path_error(tree, dir);
            break;
        }
        strcpy(path + n, item->d_name);
#ifdef MKTREE_LINUX
        if (lstat(path, &info)) {
            rc = source_error(tree, path, errno);
            break;
        }
        if (S_ISLNK(info.st_mode)) {
            rc = path_error(tree, path);
            break;
        }
        metadata = &info;
#else
        metadata = item;
#endif
        if (!visit(context, path, metadata))
            break;
    }
    if (closedir(stream) && !rc)
        return source_error(tree, dir, errno);
    return rc;
}

struct child_result {
    char *path;
    int *directory;
};

/* Save the first child and stop the search before any deletion. */
static int take_child(void *context, const char *path,
    const fs_item *item)
{
    struct child_result *result = context;

    strcpy(result->path, path);
    *result->directory = FS_ISDIR(item);
    return 0;
}

/* Append one child to path. An unchanged path means an empty directory. */
static int first_child(MkTree *tree, char *path, int *directory)
{
    struct child_result result;

    result.path = path;
    result.directory = directory;
    return fs_scan(tree, path, take_child, &result);
}

/* Leave the first unlisted child intact and include it in diagnostics. */
static int require_empty(MkTree *tree, int removing)
{
    char path[_MAX_PATH];
    int directory;
    int rc;

    strcpy(path, tree->destination);
    rc = first_child(tree, path, &directory);
    if (rc)
        return rc;
    if (strcmp(path, tree->destination))
        return contents_error(tree, path, removing);
    return MKTREE_OK;
}

/* Walk down to files and empty directories, then back up in one path
 * buffer. Never remove the destination itself. Stop on the first error.
 */
static int clear_directory(MkTree *tree)
{
    char path[_MAX_PATH];
    size_t root = strlen(tree->destination);
    size_t n;
    int directory;
    int rc;

    strcpy(path, tree->destination);
    for (;;) {
        n = strlen(path);
        rc = first_child(tree, path, &directory);
        if (rc)
            return rc;
        if (!path[n]) {
            if (n == root)
                return MKTREE_OK;
            directory = 1;
        } else if (directory)
            continue;
        if (fs_delete(path, directory))
            return removal_error(tree, path, errno);
        *strrchr(path, PATH_SEP) = 0;
    }
}

/* Acquire a fresh root or validate/clear an explicit existing directory.
 * Only successful creation transfers ownership of an automatic root.
 */
int fs_prepare(MkTree *tree, MkTreeWriteMode mode)
{
    const char *path = tree->destination;
    struct stat info;

    if (tree->automatic)
        mode = MKTREE_NEW;
    if (mode == MKTREE_REPLACE && !safe_destination(path))
        return path_error(tree, path);
    if (lstat(path, &info) == 0) {
        if (mode == MKTREE_NEW || !S_ISDIR(info.st_mode))
            return exists_error(tree);
        if (mode == MKTREE_EMPTY)
            return require_empty(tree, 0);
        return clear_directory(tree);
    }
    if (errno != ENOENT)
        return source_error(tree, path, errno);
    if (FS_MKDIR(path))
        return directory_error(tree, 0, path, errno);
    tree->state = TREE_PARTIAL;
    return MKTREE_OK;
}

/* Verify root emptiness after child removal. Only automatic roots go. */
int fs_finish(MkTree *tree)
{
    struct stat info;
    int rc;

    if (lstat(tree->destination, &info))
        return errno == ENOENT ? MKTREE_OK :
            removal_error(tree, tree->destination, errno);
    if (!S_ISDIR(info.st_mode))
        return removal_error(tree, tree->destination, EINVAL);
    rc = require_empty(tree, 1);
    if (rc || !tree->automatic)
        return rc;
    if (fs_delete(tree->destination, 1))
        return removal_error(tree, tree->destination, errno);
    return MKTREE_OK;
}
