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
    FILE *input;
    MkTree tree = { 0 };
    char *destination = tree.destination;
    char *template_path = tree.template_path;
    int status = 1;
    int deleting = argc == 4 && stricmp(argv[1], "/d") == 0;

    if (argc != 3 && !deleting) {
        fputs("Usage: MKTREE [/d] template directory\n", stderr);
        return 1;
    }

    if (deleting)
        ++argv;

    if (_fullpath(template_path, argv[1], sizeof(tree.template_path)) == NULL) {
        perror(argv[1]);
        return 1;
    }
    input = fopen(template_path, "rb");
    if (input == NULL) {
        perror(argv[1]);
        return 1;
    }
    if (!_fullpath(destination, argv[2], sizeof(tree.destination))) {
        perror(argv[2]);
    } else {
        status = parse_template(&tree, input);
    }
    if (fclose(input) != 0) {
        perror(argv[1]);
        status = 1;
    }
    if (status == 0) {
        status = apply_tree(&tree, deleting);
    }
    mktree_print_errors(&tree, stderr);
    if (deleting && !status)
        status = remove_root(destination);
    free_entries(&tree);
    mktree_reset_errors(&tree);
    return status != 0;
}
