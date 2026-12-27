#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "internal.h"

/* Remove the explicit root only after its contents were removed. */
static int remove_root(const char *destination)
{
    if (rmdir(destination) == 0) {
        printf("%s: destination directory removed\n", destination);
        return 0;
    }
    perror(destination);
    fprintf(stderr, "%s: destination directory was not removed\n",
        destination);
    return 1;
}

/* Create a fresh root only after the template has been closed. */
static int apply_tree(MkTree *tree, int deleting)
{
    const char *destination = tree->destination;
    struct stat info;

    if (deleting)
        return process_tree(tree, 1);
    if (stat(destination, &info) == 0) {
        fprintf(stderr, "%s: destination %s already exists\n", destination,
            S_ISDIR(info.st_mode) ? "directory" : "file");
        return 1;
    }
    if (mkdir(destination) != 0) {
        perror(destination);
        return 1;
    }
    return process_tree(tree, 0);
}

/* Run MKTREE [/d] template directory. Return zero on success. */
int main(int argc, char **argv)
{
    MkTree *tree;
    int status;
    int deleting = argc == 4 && stricmp(argv[1], "/d") == 0;

    if (argc != 3 && !deleting) {
        fputs("Usage: MKTREE [/d] template directory\n", stderr);
        return 1;
    }

    if (deleting)
        ++argv;

    status = mktree_create(&tree, argv[1], argv[2]);
    if (status == MKTREE_ERR_NOMEM && !mktree_has_errors(tree))
        fputs("Out of memory\n", stderr);
    if (!status)
        status = apply_tree(tree, deleting);
    mktree_print_errors(tree, stderr);
    if (deleting && !status)
        status = remove_root(mktree_path(tree));
    mktree_release(tree);
    return status != 0;
}
