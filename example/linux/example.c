#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mktree.h"

/* Each D starts at the destination. F belongs to the preceding D. */
static const char template_data[] =
    "D DATA\n"
    "F NOTE.TXT \"Hello\"\n"
    "D DATA/EMPTY\n";

/*
 * Simulate the program under test. Change one byte under root without
 * changing the file size. Close the file before verification or cleanup.
 * Return zero on success and report local I/O errors separately.
 */
static int edit_note(const char *root)
{
    static const char suffix[] = "/DATA/NOTE.TXT";
    char path[PATH_MAX + 1];
    FILE *file;
    int result;

    if (strlen(root) + sizeof(suffix) > sizeof(path)) {
        fputs("Note path too long\n", stderr);
        return 1;
    }
    strcpy(path, root);
    strcat(path, suffix);
    file = fopen(path, "r+b");
    if (file == NULL) {
        perror(path);
        return 1;
    }
    result = fputc('J', file);
    if (fclose(file) != 0 || result == EOF) {
        fprintf(stderr, "Cannot update %s\n", path);
        return 1;
    }
    return 0;
}

/*
 * Check that verification detects the edit by CRC alone. Return zero
 * for the expected mismatch and leave its diagnostic on the handle.
 */
static int test_edit(MkTree *tree)
{
    int rc;

    if (edit_note(mktree_path(tree)) != 0)
        return 1;

    rc = mktree_verify(tree);
    if (rc != MKTREE_ERR_CRC || !mktree_has_errors(tree)) {
        fprintf(stderr, "Expected a CRC diagnostic, got code %d\n", rc);
        return 1;
    }
    puts("Expected diagnostic after editing NOTE.TXT:");
    mktree_print_errors(tree, stdout);
    return 0;
}

/*
 * Write and verify a fresh tree. Optionally edit it and verify again.
 * Attempt cleanup even after a partial write. Return zero only if the
 * checks and removal succeeded. Keep diagnostics for the caller.
 */
static int run_cycle(MkTree *tree, int edit)
{
    int rc;

    rc = mktree_write(tree, MKTREE_NEW);
    if (rc == MKTREE_OK)
        rc = mktree_verify(tree);
    if (rc == MKTREE_OK && edit)
        rc = test_edit(tree);

    /* An automatic root can only be removed if this handle created it. */
    if (mktree_remove(tree) != MKTREE_OK)
        return 1;
    return rc != MKTREE_OK;
}

/*
 * Run two cycles on one handle. Return EXIT_SUCCESS only if both pass.
 * The current directory must be writable. No template file is needed.
 */
int main(void)
{
    MkTree *tree;
    char root[PATH_MAX + 1];
    int status = EXIT_FAILURE;

    /* NULL base uses the current directory for relative copy sources.
     * NULL destination selects a name now. Only write creates it. */
    if (mktree_create_from_string(&tree, template_data, NULL, NULL)
        != MKTREE_OK)
        goto done;

    /* The handle owns the path. Save its value for comparison later. */
    if (strlen(mktree_path(tree)) >= sizeof(root))
        goto done;
    strcpy(root, mktree_path(tree));
    printf("Destination: %s\n", root);
    if (run_cycle(tree, 1) != 0)
        goto done;

    /* Removal keeps the expected diagnostic. Clear it between tests. */
    mktree_reset_errors(tree);
    if (mktree_has_errors(tree) || strcmp(root, mktree_path(tree)) != 0)
        goto done;

    if (run_cycle(tree, 0) != 0 || mktree_has_errors(tree))
        goto done;
    puts("Both cycles passed.");
    status = EXIT_SUCCESS;

done:
    if (status != EXIT_SUCCESS) {
        fputs("Example failed\n", stderr);
        mktree_print_errors(tree, stderr);
    }
    /* Even a failed constructor may return a handle with diagnostics. */
    mktree_release(tree);
    return status;
}
