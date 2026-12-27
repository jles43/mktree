#ifndef MKTREE_H_INCLUDED
#define MKTREE_H_INCLUDED

#include <stdio.h>

typedef struct MkTree MkTree;

/*
 * Creation, writing, verification and removal return int. Each call
 * returns MKTREE_OK or its first error, regardless of earlier errors.
 * Error codes have the same meaning across all operations.
 */
typedef enum {
    MKTREE_OK = 0,
    MKTREE_ERR_NOMEM,
    MKTREE_ERR_INVALID_ARGUMENT,
    MKTREE_ERR_INVALID_STATE,
    MKTREE_ERR_INVALID_TEMPLATE,
    MKTREE_ERR_INVALID_PATH,
    MKTREE_ERR_NOT_FOUND,
    MKTREE_ERR_ALREADY_EXISTS,
    MKTREE_ERR_ACCESS_DENIED,
    MKTREE_ERR_NOT_EMPTY,
    MKTREE_ERR_READ,
    MKTREE_ERR_WRITE,
    MKTREE_ERR_REMOVE,
    MKTREE_ERR_UNEXPECTED_ENTRY,
    MKTREE_ERR_TYPE,
    MKTREE_ERR_SIZE,
    MKTREE_ERR_CRC,
    MKTREE_ERR_ATTRIBUTES,
    MKTREE_ERR_DATE,
    MKTREE_ERR_TIME
} MkTreeResult;

typedef enum {
    MKTREE_NEW,     /* Require an absent destination. */
    MKTREE_EMPTY,   /* Accept an absent or empty destination. */
    MKTREE_REPLACE  /* Delete all existing contents, including extra files. */
} MkTreeWriteMode;

/*
 * Both constructors parse the entire template and fix absolute paths
 * without creating or changing the destination. A NULL destination
 * selects an unused 8.3 name under the current directory. The name
 * remains fixed across write/remove cycles and is not reserved.
 *
 * D paths start at the destination. F names belong to the last D.
 * Reject destinations containing the template or a copy source.
 * Store copy source paths only. Source data is read at write time.
 *
 * Pass a valid output pointer. On failure, *tree is NULL if allocation
 * of the handle failed. Otherwise the caller may inspect diagnostics
 * and must release the handle, even if preparation failed.
 */

/*
 * Prepare a tree from a template file. Resolve relative copy source
 * paths against the directory containing the template. The file is
 * no longer needed after this call.
 */
int mktree_create(
    MkTree **tree,
    const char *template_path,
    const char *destination);

/*
 * Prepare a tree from a null-terminated string with LF or CRLF lines.
 * Resolve relative copy source paths against base_dir, or the current
 * directory if base_dir is NULL. The input string is not retained.
 */
int mktree_create_from_string(
    MkTree **tree,
    const char *template_data,
    const char *base_dir,
    const char *destination);

/*
 * Return the prepared absolute destination path. The handle owns the
 * string, which remains valid until release, even after removal.
 * Return NULL for a NULL handle or a failed preparation.
 */
const char *mktree_path(const MkTree *tree);

/*
 * Write the prepared tree, creating the destination if necessary.
 * Automatic destinations always require a successful mkdir, regardless
 * of mode. Never replace an entry occupying an automatic name.
 *
 * Record file sizes and CRC-32 checksums while writing. On failure,
 * leave partial results for inspection. If the file system changed,
 * removal must succeed before retrying. Otherwise retry immediately.
 */
int mktree_write(MkTree *tree, MkTreeWriteMode mode);

/*
 * Verify a tree written successfully by this handle. Stop at the first
 * missing, unexpected or mismatched entry, including root-level entries.
 * Check types, file sizes and CRC-32 without reopening copy sources.
 * Check only requested attribute bits and explicit date and time fields.
 * Ignore hidden and system attributes on Linux. Use DOS time resolution
 * (truncate seconds to an even value) on all platforms.
 */
int mktree_verify(MkTree *tree);

/*
 * Remove described entries in child-first order. Preserve extra entries.
 * An explicit destination remains in place and may be cleaned without
 * a preceding write. Copy sources are not required.
 *
 * Remove an automatic destination itself only if this handle created
 * it, including during a partial write. Otherwise reject removal.
 */
int mktree_remove(MkTree *tree);

/*
 * Return nonzero if any diagnostics have accumulated since preparation
 * or the last reset. Return zero for NULL. An allocation failure may
 * prevent a diagnostic from being recorded, so check return codes too.
 */
int mktree_has_errors(const MkTree *tree);

/*
 * Print accumulated messages in order, one per line, to stream.
 * Keep the messages. Do nothing if tree is NULL.
 */
void mktree_print_errors(const MkTree *tree, FILE *stream);

/*
 * Discard all diagnostics without changing the tree or its state.
 * No operation implicitly resets diagnostics. NULL is allowed.
 */
void mktree_reset_errors(MkTree *tree);

/*
 * Free the description and diagnostics without touching the file system.
 * Accept a handle in any state or NULL.
 */
void mktree_release(MkTree *tree);

#endif
