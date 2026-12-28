#include <direct.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>

#include "mktree.h"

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

/* Run MKTREE [/d] template directory. Return zero on success. */
int main(int argc, char **argv)
{
    MkTree *tree;
    int status;
    int deleting = argc == 4 && strcasecmp(argv[1], "/d") == 0;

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
        status = deleting ? mktree_remove(tree) :
            mktree_write(tree, MKTREE_NEW);
    mktree_print_errors(tree, stderr);
    if (deleting && !status)
        status = remove_root(mktree_path(tree));
    mktree_release(tree);
    return status != 0;
}
