#include <errno.h>
#include <stdarg.h>
#include <stdint.h>
#include <string.h>

#include "internal.h"

struct MkTreeError {
    struct MkTreeError *next;
    uint16_t code;
    char message[1];
};

/*
 * Append a complete message in one allocation. Preserve the original
 * result code if even the diagnostic cannot be stored.
 */
static int add_error(MkTree *tree, int code, ...)
{
    static const struct {
        int code;
        const char *format;
    } formats[] = {
        { MKTREE_ERR_INVALID_STATE, "%s: invalid tree state" },
        { MKTREE_ERR_NOT_EMPTY, "%s: destination is not empty" },
        { MKTREE_ERR_UNEXPECTED_ENTRY, "%s: unexpected entry" },
        { MKTREE_ERR_INVALID_ARGUMENT, "%s" },
        { MKTREE_ERR_INVALID_PATH, "%.260s: invalid path" },
        { MKTREE_ERR_ALREADY_EXISTS, "%s: already exists" },
        { MKTREE_ERR_NOT_FOUND, "%s: not found" },
        { MKTREE_ERR_ACCESS_DENIED, "%s: access denied" },
        { MKTREE_ERR_NOMEM, "%s: out of memory" },
        { MKTREE_ERR_INVALID_TEMPLATE, "%s:%lu: %s" },
        { MKTREE_ERR_READ, "%s: %s" },
        { MKTREE_ERR_REMOVE, "%s: %s" },
        { MKTREE_ERR_WRITE, "%s:%lu: %s: %s" },
        { MKTREE_ERR_ATTRIBUTES,
            "%s:%lu: cannot set hidden attribute on %s (DOS error %u)" }
    };
    struct MkTreeError *entry;
    const char *format;
    va_list args;
    unsigned i;
    int length;

    for (i = 0; i < sizeof(formats) / sizeof(formats[0]); ++i) {
        if (formats[i].code == code)
            break;
    }
    if (i == sizeof(formats) / sizeof(formats[0]))
        return code;

    format = formats[i].format;
    va_start(args, code);
    length = vsnprintf(NULL, 0, format, args);
    va_end(args);
    if (length < 0)
        return code;

    entry = malloc(sizeof(*entry) + length);
    if (entry == NULL)
        return code;
    va_start(args, code);
    vsnprintf(entry->message, length + 1U, format, args);
    va_end(args);
    entry->code = (uint16_t)code;
    entry->next = NULL;

    if (tree->last != NULL)
        tree->last->next = entry;
    else
        tree->first = entry;
    tree->last = entry;
    return code;
}

/* Reject operations outside the allowed lifecycle states. */
int state_error(MkTree *tree)
{
    return add_error(tree, MKTREE_ERR_INVALID_STATE, tree->template_path);
}

/* Report an unsupported write mode before inspecting any paths. */
int mode_error(MkTree *tree)
{
    return add_error(tree, MKTREE_ERR_INVALID_ARGUMENT, "Invalid write mode");
}

/* Identify the occupied destination without changing it. */
int exists_error(MkTree *tree)
{
    return add_error(tree, MKTREE_ERR_ALREADY_EXISTS, tree->destination);
}

/* Report the first child preventing use or cleanup of a directory. */
int contents_error(MkTree *tree, const char *path, int removing)
{
    if (removing)
        return add_error(tree, MKTREE_ERR_UNEXPECTED_ENTRY, path);
    return add_error(tree, MKTREE_ERR_NOT_EMPTY, path);
}

/* Identify the failed output and the template line that requested it. */
int output_error(MkTree *tree, const struct entry *entry, const char *reason)
{
    return add_error(tree, MKTREE_ERR_WRITE, tree->template_path,
        entry->line, entry->path, reason);
}

/* Explain missing input or an empty path on an allocated handle. */
int argument_error(MkTree *tree)
{
    return add_error(tree, MKTREE_ERR_INVALID_ARGUMENT,
        "Missing template or empty path argument");
}

/* Limit the displayed input to keep diagnostics bounded on DOS. */
int path_error(MkTree *tree, const char *path)
{
    return add_error(tree, MKTREE_ERR_INVALID_PATH, path);
}

/* Report exhaustion of the automatic name candidates. */
int collision_error(MkTree *tree)
{
    return add_error(tree, MKTREE_ERR_ALREADY_EXISTS,
        "Automatic destination");
}

/* Report allocation failure during template preparation. */
int memory_error(MkTree *tree)
{
    return add_error(tree, MKTREE_ERR_NOMEM, tree->template_path);
}

/* Map template open errors to public results and retain the path. */
int open_error(MkTree *tree, int error)
{
    if (error == ENOENT)
        return add_error(tree, MKTREE_ERR_NOT_FOUND, tree->template_path);
    if (error == EACCES)
        return add_error(tree, MKTREE_ERR_ACCESS_DENIED, tree->template_path);
    if (error == ENOMEM)
        return memory_error(tree);
    return source_error(tree, tree->template_path, error);
}

/* Identify the template and line containing an invalid record. */
int record_error(MkTree *tree, unsigned long line, const char *reason)
{
    return add_error(tree, MKTREE_ERR_INVALID_TEMPLATE,
        tree->template_path, line, reason);
}

/* Report an input or destination lookup failure. */
int source_error(MkTree *tree, const char *path, int error)
{
    return add_error(tree, MKTREE_ERR_READ, path, strerror(error));
}

/* Identify an entry left behind during removal. */
int removal_error(MkTree *tree, const char *path, int error)
{
    return add_error(tree, MKTREE_ERR_REMOVE, path, strerror(error));
}

/* Report a failed mkdir with the originating template line. */
int directory_error(MkTree *tree, unsigned long line,
    const char *path, int error)
{
    return add_error(tree, MKTREE_ERR_WRITE,
        tree->template_path, line, path, strerror(error));
}

/* Keep the DOS error number returned by the attribute operation. */
int hidden_error(MkTree *tree, unsigned long line,
    const char *path, unsigned error)
{
    return add_error(tree, MKTREE_ERR_ATTRIBUTES,
        tree->template_path, line, path, error);
}

/* Return nonzero if the handle has accumulated messages. */
int mktree_has_errors(const MkTree *tree)
{
    return tree != NULL && tree->first != NULL;
}

/* Print in insertion order without consuming the list. */
void mktree_print_errors(const MkTree *tree, FILE *stream)
{
    const struct MkTreeError *entry;

    if (tree == NULL || stream == NULL)
        return;
    for (entry = tree->first; entry != NULL; entry = entry->next)
        fprintf(stream, "%s\n", entry->message);
}

/* Release every diagnostic and reset both ends of the list. */
void mktree_reset_errors(MkTree *tree)
{
    struct MkTreeError *entry;

    if (tree == NULL)
        return;
    while (tree->first != NULL) {
        entry = tree->first;
        tree->first = entry->next;
        free(entry);
    }
    tree->last = NULL;
}
