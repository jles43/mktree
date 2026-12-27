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
    (*tree)->prepared = rc == MKTREE_OK;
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
    (*tree)->prepared = rc == MKTREE_OK;
    return rc;
}

/* Borrow the absolute destination only after successful preparation. */
const char *mktree_path(const MkTree *tree)
{
    return tree && tree->prepared ? tree->destination : NULL;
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

/* Write a repeatable byte sequence. Return zero on write failure. */
static int write_random(FILE *file, unsigned long count, unsigned long seed)
{
    while (count != 0) {
        /* Use the high byte of a fixed 32-bit LCG state. */
        seed = (1664525UL * seed + 1013904223UL) & 0xFFFFFFFFUL;
        if (fputc((int)(seed >> 24), file) == EOF)
            return 0;
        --count;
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
static int copy_bytes(FILE *source, FILE *destination)
{
    unsigned char buffer[1024];
    size_t count;

    while ((count = fread(buffer, 1, sizeof(buffer), source)) != 0) {
        if (fwrite(buffer, 1, count, destination) != count)
            return 0;
    }
    return !ferror(source);
}

/* Write an already decoded file. Never change its stored properties. */
static const char *create_file(MkTree *tree, const struct entry *entry)
{
    const char *path = entry->path;
    struct file_properties props = entry->props;
    int binary = entry->kind != TEXT_FILE;
    FILE *source = NULL;
    FILE *file;
    int descriptor;
    int ok;

    if (props.has_time && !props.date) {
        struct dosdate_t today;

        _dos_getdate(&today);
        if (today.year < 1980 || today.year > 2107)
            return "current date is outside the DOS timestamp range";
        props.date = ((today.year - 1980U) << 9) |
            (today.month << 5) | today.day;
    }
    if (entry->kind == COPY_FILE) {
        source = fopen(entry->data, "rb");
        if (!source) {
            source_error(tree, entry->data, errno);
            return "cannot open copy source";
        }
        if (!props.has_time) {
            unsigned date, time;

            if (_dos_getftime(fileno(source), &date, &time) != 0) {
                fclose(source);
                return "cannot read copy source modification time";
            }
            props.date = date;
            props.time = time;
            props.has_time = 1;
        }
    }

    descriptor = open(path, O_WRONLY | O_CREAT | O_EXCL |
                      (binary ? O_BINARY : O_TEXT), S_IREAD | S_IWRITE);
    if (descriptor < 0) {
        int error_code = errno;
        if (source != NULL)
            fclose(source);
        return strerror(error_code);
    }
    file = fdopen(descriptor, binary ? "wb" : "wt");
    if (file == NULL) {
        close(descriptor);
        if (source != NULL)
            fclose(source);
        return "cannot open file stream";
    }
    if (source != NULL) {
        ok = copy_bytes(source, file);
        if (fclose(source) != 0)
            ok = 0;
    } else if (entry->kind == RANDOM_FILE)
        ok = write_random(file, entry->count, entry->seed);
    else if (binary)
        ok = fwrite(entry->data, 1, (size_t)entry->count, file) ==
            entry->count;
    else
        ok = fputs(entry->data, file) != EOF;
    if (fclose(file) != 0 || !ok)
        return entry->kind == COPY_FILE ?
             "cannot copy file" : "cannot write file";
    if (props.has_time && !set_modified_time(path, &props))
        return "cannot set file modification time";
    if (props.attributes != 0 &&
        _dos_setfileattr(path, props.attributes | _A_ARCH) != 0)
        return "cannot set file attributes";

    return NULL;
}

/* Retry unlink with restrictive attributes cleared. Restore on failure. */
static int delete_file(const char *path)
{
    unsigned attributes;

    if (unlink(path) == 0)
        return 0;
    if (_dos_getfileattr(path, &attributes) == 0 &&
        (attributes & (_A_RDONLY | _A_HIDDEN | _A_SYSTEM)) != 0 &&
        _dos_setfileattr(path, attributes &
            ~(_A_RDONLY | _A_HIDDEN | _A_SYSTEM)) == 0) {
        int error_code;

        if (unlink(path) == 0)
            return 0;
        error_code = errno;
        _dos_setfileattr(path, attributes);
        errno = error_code;
    }
    return -1;
}

/* Remove a matching entry. Treat a missing entry as already removed. */
static int delete_entry(const struct entry *entry)
{
    struct stat info;

    if (stat(entry->path, &info) != 0)
        return errno == ENOENT ? 0 : -1;
    if (entry->kind == DIRECTORY_ENTRY && S_ISDIR(info.st_mode))
        return rmdir(entry->path);
    if (entry->kind != DIRECTORY_ENTRY && S_ISREG(info.st_mode))
        return delete_file(entry->path);
    errno = EINVAL;
    return -1;
}

/* Create one directory and apply any requested hidden attribute. */
static int create_directory(MkTree *tree, const struct entry *entry)
{
    unsigned error;

    if (mkdir(entry->path) != 0)
        return directory_error(tree, entry->line, entry->path, errno);
    if (entry->props.attributes) {
        error = _dos_setfileattr(entry->path, entry->props.attributes);
        if (error)
            return hidden_error(tree, entry->line, entry->path, error);
    }
    return MKTREE_OK;
}

/* Apply prepared records in template order or remove children first.
 * The CLI owns the destination root and expects a zero or one status.
 */
int process_tree(MkTree *tree, int deleting)
{
    struct entry *entry;
    const char *error;
    int status = 0;

    if (deleting) {
        for (entry = tree->tail; entry; entry = entry->prev) {
            if (delete_entry(entry) != 0) {
                removal_error(tree, entry->path, errno);
                status = 1;
            }
        }
        return status;
    }
    for (entry = tree->head; entry; entry = entry->next) {
        if (entry->kind == DIRECTORY_ENTRY) {
            if (create_directory(tree, entry))
                return 1;
        } else {
            error = create_file(tree, entry);
            if (error) {
                record_error(tree, entry->line, error);
                return 1;
            }
        }
    }
    return 0;
}
