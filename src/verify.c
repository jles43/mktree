#include <errno.h>
#include <string.h>
#include <sys/stat.h>

#include "internal.h"

#ifndef MKTREE_LINUX
#include <direct.h>
#endif

enum match_status {
    UNSEEN, MATCHED, WRONG_TYPE
};

struct verification {
    MkTree *tree;
    struct entry *dir;
    int first;
};

/* Keep the first result of this invocation, even if storing its message
 * failed or the handle still contains diagnostics from a previous call.
 */
static void remember(struct verification *check, int rc)
{
    if (!check->first)
        check->first = rc;
}

/* Read only the destination, using the same binary CRC as the writer.
 * Never compare a partial checksum after a failed read or close.
 */
static int check_crc(MkTree *tree, const struct entry *entry)
{
    unsigned char buffer[1024];
    uint32_t crc = 0;
    size_t count;
    int error;
    FILE *file = fopen(entry->path, "rb");

    if (!file)
        return source_error(tree, entry->path, errno);
    while ((count = fread(buffer, 1, sizeof(buffer), file)) != 0)
        crc = crc32_update(crc, buffer, count);
    error = ferror(file) ? EIO : 0;
    if (fclose(file) || error)
        return source_error(tree, entry->path, error ? error : errno);
    if (crc != entry->crc32)
        return crc_error(tree, entry, crc);
    return MKTREE_OK;
}

/* Compare only requested fields. A conversion failure does not prevent
 * the caller from checking the file contents.
 */
static void check_timestamp(struct verification *check,
    const struct entry *entry, const fs_item *item)
{
    MkTree *tree = check->tree;
    const struct file_properties *props = &entry->props;
#ifdef MKTREE_LINUX
    uint16_t date, time;

    if (!encode_datetime(item->st_mtime, &date, &time)) {
        remember(check, source_error(tree, entry->path, ERANGE));
        return;
    }
#else
    uint16_t date = item->d_date, time = item->d_time;
#endif

    if (props->date && props->date != date)
        remember(check, date_error(tree, entry, date));
    if (props->time != time)
        remember(check, time_error(tree, entry, time));
}

/* Check timestamps independently. Skip CRC reads for unequal lengths. */
static void check_file(struct verification *check, const struct entry *entry,
    const fs_item *item)
{
    MkTree *tree = check->tree;
#ifdef MKTREE_LINUX
    unsigned long size = (unsigned long)item->st_size;
#else
    unsigned long size = item->d_size;
#endif

    /* The parser requires a time whenever a date is specified. */
    if (entry->props.has_time)
        check_timestamp(check, entry, item);
    if (entry->size != size)
        remember(check, size_error(tree, entry, size));
    else
        remember(check, check_crc(tree, entry));
}

/* Match only immediate children. Extra or mistyped branches produce one
 * report. Attribute differences still allow checking the contents.
 */
static int check_child(void *context, const char *path,
    const fs_item *item)
{
    struct verification *check = context;
    struct entry *entry;
    int directory = FS_ISDIR(item);
#ifndef MKTREE_LINUX
    unsigned required;
#endif

    for (entry = check->dir->child; entry; entry = entry->next) {
        if (!PATH_CMP(entry->path, path))
            break;
    }
    if (!entry) {
        remember(check, extra_error(check->tree, path, directory));
        return 1;
    }
    if (directory != (entry->kind == DIRECTORY_ENTRY)) {
        entry->found = WRONG_TYPE;
        remember(check, type_error(check->tree, entry));
        return 1;
    }
    entry->found = MATCHED;
#ifdef MKTREE_LINUX
    if (!directory && !S_ISREG(item->st_mode)) {
        remember(check, path_error(check->tree, path));
        return 1;
    }
#else
    required = entry->props.attributes;
    if ((item->d_attr & required) != required)
        remember(check, attributes_error(check->tree, entry, item->d_attr));
#endif
    if (!directory)
        check_file(check, entry, item);
    return 1;
}

/* Finish scanning and close the search before descending in template
 * order. A failed scan makes the rest of this branch indeterminate.
 */
static void check_directory(struct verification *check, struct entry *dir)
{
    struct entry *entry;
    int rc;

    for (entry = dir->child; entry; entry = entry->next)
        entry->found = UNSEEN;
    check->dir = dir;
    rc = fs_scan(check->tree, dir->path, check_child, check);
    if (rc) {
        remember(check, rc);
        return;
    }
    for (entry = dir->child; entry; entry = entry->next) {
        if (entry->found == UNSEEN)
            remember(check, missing_error(check->tree, entry->path));
    }
    for (entry = dir->child; entry; entry = entry->next) {
        if (entry->found == MATCHED && entry->kind == DIRECTORY_ENTRY)
            check_directory(check, entry);
    }
}

/* Verify a written tree without changing its lifecycle state. A missing
 * or mistyped root accounts for the entire tree. Return the first error.
 */
int mktree_verify(MkTree *tree)
{
    struct verification check;
    struct stat info;

    if (!tree)
        return MKTREE_ERR_INVALID_ARGUMENT;
    if (tree->state != TREE_WRITTEN)
        return state_error(tree);
    if (lstat(tree->destination, &info)) {
        if (errno == ENOENT)
            return missing_error(tree, tree->destination);
        return source_error(tree, tree->destination, errno);
    }
    if (!S_ISDIR(info.st_mode))
        return type_error(tree, &tree->root);
    check.tree = tree;
    check.first = MKTREE_OK;
    check_directory(&check, &tree->root);
    return check.first;
}
