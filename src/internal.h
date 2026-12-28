#ifndef MKTREE_INTERNAL_H_INCLUDED
#define MKTREE_INTERNAL_H_INCLUDED

#include <stdlib.h>
#include <stdint.h>
#include "mktree.h"

/* Match the Open Watcom Linux buffer size, including the terminator. */
#if defined(__linux__) && !defined(_MAX_PATH)
#define _MAX_PATH 256
#endif

enum entry_kind {
    DIRECTORY_ENTRY, TEXT_FILE, HEX_FILE, RANDOM_FILE, COPY_FILE
};

struct file_properties {
    uint16_t attributes;
    uint16_t date;
    uint16_t time;
    int has_time;
};

/* Payload is decoded text, raw bytes or an absolute copy source path. */
struct entry {
    struct entry *child;    /* First immediate child, directories only. */
    struct entry *next;     /* Next sibling in declaration order. */
    char *path;
    char *data;
    enum entry_kind kind;
    struct file_properties props;
    unsigned long line;
    unsigned long count;
    unsigned long seed;
    uint32_t size;
    uint32_t crc32;
    uint8_t found;          /* Per-scan match status used by verify. */
};

enum tree_state {
    TREE_INVALID, TREE_PREPARED, TREE_PARTIAL, TREE_WRITTEN, TREE_FAILED
};

struct MkTree {
    enum tree_state state;
    int automatic;
    struct entry root;      /* Embedded, path aliases destination. */
    char template_path[_MAX_PATH];
    char destination[_MAX_PATH];
    struct MkTreeError *first;
    struct MkTreeError *last;
};

/* Resolve into a separate _MAX_PATH buffer, returning NULL on failure.
 * Only / on Linux and drive roots on DOS and OS/2 retain a separator.
 */
char *resolve_path(char *out, const char *path);

/* The handle owns all descendants, including partially parsed ones. */
int parse_template(MkTree *tree, FILE *input);
int parse_string(MkTree *tree, const char *data, const char *base_dir);
void free_entries(MkTree *tree);

/* Update a finalized CRC, starting with zero for an empty stream. */
uint32_t crc32_update(uint32_t crc, const void *data, size_t length);

/* Search callbacks return nonzero to continue the current level. */
struct find_t;
typedef int (*fs_visitor)(void *context, const char *path,
    const struct find_t *item);
int fs_scan(MkTree *tree, const char *dir, fs_visitor visit, void *context);

/* Destination operations, shared by writing and removal. */
int fs_prepare(MkTree *tree, MkTreeWriteMode mode);
int fs_finish(MkTree *tree);
int delete_entry(const struct entry *entry);
int fs_delete(const char *path, int directory);

/* Record diagnostics with arguments appropriate to each error code. */
int missing_error(MkTree *tree, const char *path);
int extra_error(MkTree *tree, const char *path, int directory);
int type_error(MkTree *tree, const struct entry *entry);
int size_error(MkTree *tree, const struct entry *entry, unsigned long actual);
int crc_error(MkTree *tree, const struct entry *entry, uint32_t actual);
int attributes_error(MkTree *tree, const struct entry *entry, unsigned actual);
int date_error(MkTree *tree, const struct entry *entry, uint16_t actual);
int time_error(MkTree *tree, const struct entry *entry, uint16_t actual);
int state_error(MkTree *tree);
int mode_error(MkTree *tree);
int exists_error(MkTree *tree);
int contents_error(MkTree *tree, const char *path, int removing);
int output_error(MkTree *tree, const struct entry *entry, const char *reason);
int argument_error(MkTree *tree);
int path_error(MkTree *tree, const char *path);
int collision_error(MkTree *tree);
int memory_error(MkTree *tree);
int open_error(MkTree *tree, int error);
int record_error(MkTree *tree, unsigned long line, const char *reason);
int source_error(MkTree *tree, const char *path, int error);
int removal_error(MkTree *tree, const char *path, int error);
int directory_error(MkTree *tree, unsigned long line,
    const char *path, int error);
int hidden_error(MkTree *tree, unsigned long line,
    const char *path, unsigned error);

#endif
