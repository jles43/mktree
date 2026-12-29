#ifndef MKTREE_H_INCLUDED
#define MKTREE_H_INCLUDED

#include <stdio.h>

/*
 * MKTREE is intended for single-threaded use. Thread safety and
 * reentrancy are not guaranteed. Constructors share static buffers
 * and must never overlap, even for different handles. Synchronize
 * library calls in multithreaded tests. Prepared trees may coexist.
 *
 * Linux symbolic links are unsupported. Callers must keep all components
 * of template, copy source and destination paths and the destination tree
 * free of links. Parent components are not checked. A directory scan
 * stops with an error on encountering a link. Do not change the tree
 * concurrently with library operations.
 */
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
 * Records contain at most 4095 bytes excluding CR, LF, CRLF or LFCR.
 * A DOS EOF byte is allowed only at the end. Blank lines are ignored.
 * Use D . alone for an empty tree. Empty templates are invalid.
 *
 * D paths start at the destination and use / on all platforms.
 * Declare parents first. F names belong to the last D. Linux matches
 * paths case-sensitively and limits absolute paths to 255 bytes.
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
 * Prepare a tree from a null-terminated string. Errors use <string>.
 * Resolve relative copy source paths against base_dir, or the current
 * directory if base_dir is NULL. The base need not exist.
 * Neither input string is retained.
 */
int mktree_create_from_string(
    MkTree **tree,
    const char *template_data,
    const char *base_dir,
    const char *destination);

/*
 * Return the normalized absolute path. Only / and drive roots retain a
 * trailing separator. The handle owns the string, which remains valid
 * until release, even after removal.
 * Return NULL for a NULL handle or a failed preparation.
 */
const char *mktree_path(const MkTree *tree);

/*
 * Write the prepared tree, creating the destination if necessary.
 * Automatic destinations always require a successful mkdir, regardless
 * of mode. Never replace an entry occupying an automatic name.
 *
 * Parent directories must exist. Open and close all copy sources before
 * modifying the destination. REPLACE clears even unrelated protected
 * files. On Linux, REPLACE requires a path below /. DOS and OS/2
 * require a path below a drive root and reject UNC paths for REPLACE.
 * All targets reject replacement of the current directory and its
 * ancestors. A failed replacement cleanup may have deleted some old
 * contents and can be retried.
 *
 * Record actual byte counts and CRC-32 checksums during output.
 * After creating the root or any entries, leave partial results for
 * inspection. Call remove successfully before starting another cycle.
 */
int mktree_write(MkTree *tree, MkTreeWriteMode mode);

/*
 * Verify a successfully written tree without changing its state.
 * Accumulate all observed differences and return the first error.
 * Finish each directory before descending into matching directories.
 * Report a missing, extra or mistyped branch once. Never infer missing
 * children from an incomplete search. Skip CRC on size or read errors.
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
 * Missing entries are harmless. Tests must close files and clean up
 * their own additions. A cleanup failure, including extra contents,
 * disables further writes and removals even after resetting errors.
 * The path and diagnostics remain available until release.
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
