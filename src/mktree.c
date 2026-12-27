#include <direct.h>
#include <dos.h>
#include <errno.h>
#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "internal.h"

/* Pick an unused 8.3 name without reserving it or changing rand() state. */
static int choose_destination(MkTree *tree)
{
    struct dostime_t now;
    struct stat info;
    char name[9];
    unsigned long seed;
    unsigned i;

    _dos_gettime(&now);
    seed = ((now.hour * 60UL + now.minute) * 60 + now.second) * 100
        + now.hsecond;
    for (i = 0; i < 256; ++i) {
        sprintf(name, "MT%06lX", seed + i);
        if (!_fullpath(tree->destination, name, _MAX_PATH))
            return path_error(tree, name);
        if (stat(tree->destination, &info) == 0)
            continue;
        if (errno == ENOENT)
            return MKTREE_OK;
        return source_error(tree, tree->destination, errno);
    }
    return collision_error(tree);
}

/* Parse an absolute template path. Close it even after a parse error. */
static int load_template(MkTree *tree)
{
    FILE *input = fopen(tree->template_path, "rb");
    int rc;

    if (!input)
        return open_error(tree, errno);
    rc = parse_template(tree, input);
    if (fclose(input) != 0 && !rc)
        return source_error(tree, tree->template_path, errno);
    return rc;
}

/* Strip trailing separators before OS/2 resolves an absent directory.
 * Preserve the separator in a drive root or current-drive root.
 */
static int resolve_directory(MkTree *tree, const char *dest, char *out)
{
    char path[_MAX_PATH];
    size_t minimum = dest[1] == ':' ? 3 : 1;
    size_t length = strlen(dest);

    while (length > minimum && strchr("\\/", dest[length - 1]))
        --length;
    if (length >= sizeof(path))
        return path_error(tree, dest);
    memcpy(path, dest, length);
    path[length] = 0;
    if (!_fullpath(out, path, _MAX_PATH))
        return path_error(tree, dest);
    length = strlen(out);
    while (length > 3 && out[length - 1] == '\\')
        out[--length] = 0;
    return MKTREE_OK;
}

/* Allocate the handle first so preparation failures retain diagnostics. */
static int prepare_destination(MkTree **out, const char *dest)
{
    MkTree *tree;

    if (!out)
        return MKTREE_ERR_INVALID_ARGUMENT;
    *out = tree = calloc(1, sizeof(MkTree));
    if (!tree)
        return MKTREE_ERR_NOMEM;
    tree->root.kind = DIRECTORY_ENTRY;
    tree->root.path = tree->destination;
    if (!dest) {
        tree->automatic = 1;
        return choose_destination(tree);
    }
    if (!*dest)
        return argument_error(tree);
    return resolve_directory(tree, dest, tree->destination);
}

/* Return an owned handle even on preparation errors, if allocated. */
int mktree_create(
    MkTree **tree,
    const char *template_path,
    const char *destination)
{
    int rc = prepare_destination(tree, destination);

    if (rc)
        return rc;
    if (!template_path || !*template_path)
        return argument_error(*tree);
    if (!_fullpath((*tree)->template_path, template_path, _MAX_PATH))
        return path_error(*tree, template_path);
    rc = load_template(*tree);
    (*tree)->state = rc ? TREE_INVALID : TREE_PREPARED;
    return rc;
}

/* Borrow the string during parsing. Resolve copy sources against a
 * temporary absolute base and retain the handle even on parse errors.
 */
int mktree_create_from_string(
    MkTree **tree,
    const char *template_data,
    const char *base_dir,
    const char *destination)
{
    char base[_MAX_PATH + 1];
    size_t length;
    int rc = prepare_destination(tree, destination);

    if (rc)
        return rc;
    strcpy((*tree)->template_path, "<string>");
    if (!template_data || (base_dir && !*base_dir))
        return argument_error(*tree);
    rc = resolve_directory(*tree, base_dir ? base_dir : ".", base);
    if (rc)
        return rc;
    length = strlen(base);
    if (base[length - 1] != '\\')
        strcpy(base + length, "\\");
    rc = parse_string(*tree, template_data, base);
    (*tree)->state = rc ? TREE_INVALID : TREE_PREPARED;
    return rc;
}

/* Borrow the absolute destination only after successful preparation. */
const char *mktree_path(const MkTree *tree)
{
    return tree && tree->state != TREE_INVALID ? tree->destination : NULL;
}

/* Free all owned memory, including partial records. NULL is harmless. */
void mktree_release(MkTree *tree)
{
    if (!tree)
        return;
    free_entries(tree);
    mktree_reset_errors(tree);
    free(tree);
}

/* Account only for bytes accepted by the binary output stream. */
static int write_bytes(FILE *out, struct entry *entry,
    const void *data, size_t length)
{
    if (length > UINT32_MAX - entry->size ||
        fwrite(data, 1, length, out) != length)
        return 0;
    entry->crc32 = crc32_update(entry->crc32, data, length);
    entry->size += length;
    return 1;
}

/* Expand decoded newlines before hashing and writing DOS text. */
static int write_text(FILE *out, struct entry *entry)
{
    const char *start = entry->data;
    const char *lf;

    while ((lf = strchr(start, '\n')) != NULL) {
        if (!write_bytes(out, entry, start, lf - start) ||
            !write_bytes(out, entry, "\r\n", 2))
            return 0;
        start = lf + 1;
    }
    return write_bytes(out, entry, start, strlen(start));
}

/* Generate repeatable bytes in bounded blocks without changing the seed. */
static int write_random(FILE *out, struct entry *entry)
{
    unsigned char buffer[1024];
    uint32_t seed = entry->seed;
    unsigned long left = entry->count;
    size_t i;
    size_t n;

    while (left) {
        n = left > sizeof(buffer) ? sizeof(buffer) : (size_t)left;
        for (i = 0; i < n; ++i) {
            seed = 1664525UL * seed + 1013904223UL;
            buffer[i] = (unsigned char)(seed >> 24);
        }
        if (!write_bytes(out, entry, buffer, n))
            return 0;
        left -= n;
    }
    return 1;
}

/* Apply the DOS timestamp. Return zero on failure. */
static int set_modified_time(const char *path,
    const struct file_properties *props)
{
    int descriptor = open(path, O_RDWR | O_BINARY);
    unsigned error;

    if (descriptor < 0)
        return 0;
    error = _dos_setftime(descriptor, props->date, props->time);
    return close(descriptor) == 0 && error == 0;
}

/* Copy the entire stream in bounded blocks. Return zero on I/O error. */
static int copy_bytes(FILE *source, FILE *destination, struct entry *entry)
{
    unsigned char buffer[1024];
    size_t count;

    while ((count = fread(buffer, 1, sizeof(buffer), source)) != 0) {
        if (!write_bytes(destination, entry, buffer, count))
            return 0;
    }
    return !ferror(source);
}

/* Write one decoded payload. Report input failures against the source
 * and output failures against the destination. Both streams are borrowed.
 */
static int write_payload(MkTree *tree, struct entry *entry,
    FILE *source, FILE *file)
{
    int ok;

    if (source) {
        ok = copy_bytes(source, file, entry);
        if (!ok && ferror(source))
            return source_error(tree, entry->data, errno);
    } else if (entry->kind == RANDOM_FILE)
        ok = write_random(file, entry);
    else if (entry->kind == HEX_FILE)
        ok = write_bytes(file, entry, entry->data, (size_t)entry->count);
    else
        ok = write_text(file, entry);
    if (!ok)
        return output_error(tree, entry,
            source ? "cannot copy file" : "cannot write file");
    return MKTREE_OK;
}

/* Create exclusively. Close the output even after a short write.
 * Mark the tree partial as soon as the path belongs to this cycle.
 */
static int write_file(MkTree *tree, struct entry *entry, FILE *source)
{
    FILE *file;
    int rc;
    int descriptor = open(entry->path, O_WRONLY | O_CREAT | O_EXCL |
        O_BINARY, S_IREAD | S_IWRITE);

    if (descriptor < 0)
        return output_error(tree, entry, strerror(errno));
    tree->state = TREE_PARTIAL;
    entry->size = entry->crc32 = 0;
    file = fdopen(descriptor, "wb");
    if (!file) {
        close(descriptor);
        return output_error(tree, entry, "cannot open file stream");
    }
    rc = write_payload(tree, entry, source, file);
    if (fclose(file) != 0 && !rc)
        return output_error(tree, entry, "cannot close output file");
    return rc;
}

/* Resolve a time-only request for this cycle, preserving the template. */
static int resolve_date(struct file_properties *props)
{
    struct dosdate_t today;

    if (props->has_time && !props->date) {
        _dos_getdate(&today);
        if (today.year < 1980 || today.year > 2107)
            return 0;
        props->date = ((today.year - 1980U) << 9) |
            (today.month << 5) | today.day;
    }
    return 1;
}

/* Reopen a checked source for copying. Inherit its modification time
 * unless specified, and always close the source before returning.
 */
static int write_copy(MkTree *tree, struct entry *entry,
    struct file_properties *props)
{
    FILE *source = fopen(entry->data, "rb");
    unsigned date, time;
    int rc;

    if (!source)
        return source_error(tree, entry->data, errno);
    if (!props->has_time) {
        if (_dos_getftime(fileno(source), &date, &time)) {
            fclose(source);
            return source_error(tree, entry->data, EIO);
        }
        props->date = date;
        props->time = time;
        props->has_time = 1;
    }
    rc = write_file(tree, entry, source);
    if (fclose(source) && !rc)
        return source_error(tree, entry->data, errno);
    return rc;
}

/* Write a file and apply its metadata only after successful output. */
static int create_file(MkTree *tree, struct entry *entry)
{
    struct file_properties props = entry->props;
    int rc;

    if (!resolve_date(&props))
        return output_error(tree, entry,
            "current date is outside the DOS timestamp range");
    if (entry->kind == COPY_FILE)
        rc = write_copy(tree, entry, &props);
    else
        rc = write_file(tree, entry, NULL);
    if (rc)
        return rc;
    if (props.has_time && !set_modified_time(entry->path, &props))
        return output_error(tree, entry, "cannot set file modification time");
    if (props.attributes &&
        _dos_setfileattr(entry->path, props.attributes | _A_ARCH))
        return output_error(tree, entry, "cannot set file attributes");
    return MKTREE_OK;
}

/* Create one directory and apply any requested hidden attribute. */
static int create_directory(MkTree *tree, const struct entry *entry)
{
    unsigned error;

    if (mkdir(entry->path) != 0)
        return directory_error(tree, entry->line, entry->path, errno);
    tree->state = TREE_PARTIAL;
    if (entry->props.attributes) {
        error = _dos_setfileattr(entry->path, entry->props.attributes);
        if (error)
            return hidden_error(tree, entry->line, entry->path, error);
    }
    return MKTREE_OK;
}

/* Check every copy source before creating or clearing the destination.
 * Close each stream immediately to bound DOS descriptor usage.
 */
static int check_sources(MkTree *tree, const struct entry *dir)
{
    const struct entry *entry;
    FILE *source;
    int rc;

    for (entry = dir->child; entry; entry = entry->next) {
        if (entry->kind == DIRECTORY_ENTRY) {
            rc = check_sources(tree, entry);
            if (rc)
                return rc;
        } else if (entry->kind == COPY_FILE) {
            source = fopen(entry->data, "rb");
            if (!source || fclose(source))
                return source_error(tree, entry->data, errno);
        }
    }
    return MKTREE_OK;
}

/* Create parents before descendants, stopping at the first error. */
static int write_entries(MkTree *tree, struct entry *dir)
{
    struct entry *entry;
    int rc;

    for (entry = dir->child; entry; entry = entry->next) {
        if (entry->kind == DIRECTORY_ENTRY) {
            rc = create_directory(tree, entry);
            if (!rc)
                rc = write_entries(tree, entry);
        } else
            rc = create_file(tree, entry);
        if (rc)
            return rc;
    }
    return MKTREE_OK;
}

/* Start one write cycle. A failed preflight or replacement cleanup
 * leaves the description reusable. No rollback is attempted.
 */
int mktree_write(MkTree *tree, MkTreeWriteMode mode)
{
    int rc;

    if (!tree)
        return MKTREE_ERR_INVALID_ARGUMENT;
    if (tree->state != TREE_PREPARED)
        return state_error(tree);
    if (mode != MKTREE_NEW && mode != MKTREE_EMPTY && mode != MKTREE_REPLACE)
        return mode_error(tree);
    rc = check_sources(tree, &tree->root);
    if (!rc)
        rc = fs_prepare(tree, mode);
    if (!rc)
        rc = write_entries(tree, &tree->root);
    if (!rc)
        tree->state = TREE_WRITTEN;
    return rc;
}

/* Try every described entry child-first, preserving the first result. */
static int remove_entries(MkTree *tree, const struct entry *dir)
{
    const struct entry *entry;
    int rc = MKTREE_OK;

    for (entry = dir->child; entry; entry = entry->next) {
        if (entry->child && remove_entries(tree, entry))
            rc = MKTREE_ERR_REMOVE;
        if (delete_entry(entry)) {
            removal_error(tree, entry->path, errno);
            rc = MKTREE_ERR_REMOVE;
        }
    }
    return rc;
}

/* Remove a written or partial tree, or clean an explicit root directly.
 * A failed cleanup disables further mutations but retains diagnostics.
 */
int mktree_remove(MkTree *tree)
{
    int rc;

    if (!tree)
        return MKTREE_ERR_INVALID_ARGUMENT;
    if (tree->state == TREE_INVALID || tree->state == TREE_FAILED ||
        (tree->state == TREE_PREPARED && tree->automatic))
        return state_error(tree);
    rc = remove_entries(tree, &tree->root);
    if (!rc)
        rc = fs_finish(tree);
    tree->state = rc ? TREE_FAILED : TREE_PREPARED;
    return rc;
}
