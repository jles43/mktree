#include <direct.h>
#include <dos.h>
#include <errno.h>
#include <io.h>
#include <string.h>
#include <sys/stat.h>

#include "internal.h"

#define RESTRICTIVE (_A_RDONLY | _A_HIDDEN | _A_SYSTEM)
#define SEARCH_ATTR (RESTRICTIVE | _A_SUBDIR | _A_ARCH)

/* Delete one object of known type. Retry after clearing restrictive
 * attributes and try to restore them if the retry also fails.
 */
int fs_delete(const char *path, int directory)
{
    unsigned attr;
    int error;

    if ((directory ? rmdir(path) : unlink(path)) == 0)
        return 0;
    error = errno;
    if (!_dos_getfileattr(path, &attr) && (attr & RESTRICTIVE) &&
        !_dos_setfileattr(path, attr & ~RESTRICTIVE)) {
        if ((directory ? rmdir(path) : unlink(path)) == 0)
            return 0;
        error = errno;
        _dos_setfileattr(path, attr);
    }
    errno = error;
    return -1;
}

/* Remove a matching record, tolerating absence but never a type change. */
int delete_entry(const struct entry *entry)
{
    struct stat info;
    int directory = entry->kind == DIRECTORY_ENTRY;

    if (stat(entry->path, &info) != 0)
        return errno == ENOENT ? 0 : -1;
    if (directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode))
        return fs_delete(entry->path, directory);
    errno = EINVAL;
    return -1;
}

/* Reject drive roots, share roots, ambiguous components and the current
 * directory or its ancestors before any destructive replacement.
 */
static int safe_destination(const char *path)
{
    char cwd[_MAX_PATH];
    const char *p;
    size_t n = strlen(path);

    if (n <= 3 || path[1] != ':' || path[2] != '\\' ||
        strpbrk(path + 3, ":*?/") || !getcwd(cwd, sizeof(cwd)))
        return 0;
    for (p = path + 3; ; ++p) {
        if ((*p == '\\' || !*p) && (p[-1] == '.' || p[-1] == ' '))
            return 0;
        if (!*p)
            break;
    }
    return strnicmp(path, cwd, n) || (cwd[n] && cwd[n] != '\\');
}

/* Enumerate one level, including protected entries. The visitor borrows
 * the path and metadata until it returns, and returns zero to stop.
 * Close every successful search, including on early termination.
 */
int fs_scan(MkTree *tree, const char *dir, fs_visitor visit, void *context)
{
    struct find_t item;
    char path[_MAX_PATH];
    size_t n = strlen(dir);
    unsigned error;
    unsigned closed;
    int rc = MKTREE_OK;
#ifdef __OS2__
    static const char pattern[] = "\\*";
#else
    static const char pattern[] = "\\*.*";
#endif

    if (n + sizeof(pattern) > sizeof(path))
        return path_error(tree, dir);
    memcpy(path, dir, n);
    strcpy(path + n, pattern);
    error = _dos_findfirst(path, SEARCH_ATTR, &item);
    if (error == 2 || error == 18)
        return MKTREE_OK;
    if (error)
        return source_error(tree, dir, errno);
    do {
        if (!strcmp(item.name, ".") || !strcmp(item.name, ".."))
            continue;
        if (n + 1 + strlen(item.name) >= sizeof(path)) {
            rc = path_error(tree, dir);
            break;
        }
        strcpy(path + n + 1, item.name);
        if (!visit(context, path, &item))
            break;
    } while ((error = _dos_findnext(&item)) == 0);
    closed = _dos_findclose(&item);
    if (!rc && (closed || (error && error != 18)))
        return source_error(tree, dir, EIO);
    return rc;
}

struct child_result {
    char *path;
    int *directory;
};

/* Save the first child and stop the search before any deletion. */
static int take_child(void *context, const char *path,
    const struct find_t *item)
{
    struct child_result *result = context;

    strcpy(result->path, path);
    *result->directory = (item->attrib & _A_SUBDIR) != 0;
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
        *strrchr(path, '\\') = 0;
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
    if (stat(path, &info) == 0) {
        if (mode == MKTREE_NEW || !S_ISDIR(info.st_mode))
            return exists_error(tree);
        if (mode == MKTREE_EMPTY)
            return require_empty(tree, 0);
        return clear_directory(tree);
    }
    if (errno != ENOENT)
        return source_error(tree, path, errno);
    if (mkdir(path))
        return directory_error(tree, 0, path, errno);
    tree->state = TREE_PARTIAL;
    return MKTREE_OK;
}

/* Verify root emptiness after child removal. Only automatic roots go. */
int fs_finish(MkTree *tree)
{
    struct stat info;
    int rc;

    if (stat(tree->destination, &info))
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
