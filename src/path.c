#include <string.h>

#include "internal.h"

#if defined(__LINUX__) || defined(__linux__)
#include <unistd.h>

#define SEPARATORS "/"

/* Start at / or the current directory. No other component must exist.
 * Return the input for scanning, or NULL if getcwd fails.
 */
static const char *start_path(char *out, const char *path, size_t *root)
{
    *root = 1;
    if (*path == '/')
        strcpy(out, "/");
    else if (!getcwd(out, _MAX_PATH))
        return NULL;
    return path;
}

#else
#include <direct.h>

#define SEPARATORS "\\/"

/* Identify either separator accepted in external DOS and OS/2 paths. */
static int separator(char ch)
{
    return ch == '\\' || ch == '/';
}

/* Copy the server and share into out. Return the unconsumed suffix,
 * or NULL for a missing or ambiguous UNC root. Keep both leading slashes.
 */
static const char *unc_root(char *out, const char *path)
{
    size_t n;
    int i;

    strcpy(out, "\\");
    path += 2;
    for (i = 0; i < 2; ++i) {
        n = strcspn(path, "\\/");
        if (!n || path[n - 1] == '.' || path[n - 1] == ' ')
            return NULL;
        strcat(out, "\\");
        strncat(out, path, n);
        path += n;
        while (separator(*path))
            ++path;
    }
    return path;
}

/* Start with a drive root, a current directory or a UNC share. Return
 * the remaining input, or NULL for a bad drive or failed directory query.
 */
static const char *start_path(char *out, const char *path, size_t *root)
{
    size_t n;
    int drive = 0;
    char letter;

    if (separator(path[0]) && separator(path[1])) {
        path = unc_root(out, path);
        if (path)
            *root = strlen(out);
        return path;
    }
    *root = 3;
    if (path[1] == ':') {
        letter = path[0];
        if (letter >= 'a' && letter <= 'z')
            letter -= 'a' - 'A';
        if (letter < 'A' || letter > 'Z')
            return NULL;
        drive = letter - 'A' + 1;
        path += 2;
    }
    if (separator(*path)) {
        if (!drive)
            drive = _getdrive();
        strcpy(out, "A:\\");
        out[0] += drive - 1;
    } else if (drive) {
        if (!_getdcwd(drive, out, _MAX_PATH))
            return NULL;
    } else if (!getcwd(out, _MAX_PATH))
        return NULL;
    n = strlen(out);
    while (n > *root && out[n - 1] == '\\')
        out[--n] = 0;
    return path;
}
#endif

/* Append one component or undo the last one. Never cross the root.
 * Return zero if the component would escape or overflow the buffer.
 */
static int append_part(char *out, size_t root, const char *part, size_t n)
{
    size_t used = strlen(out);
    char *slash;

    if (n == 1 && part[0] == '.')
        return 1;
    if (n == 2 && !strncmp(part, "..", 2)) {
        if (used <= root)
            return 0;
        slash = strrchr(out, SEPARATORS[0]);
        if (slash < out + root)
            slash = out + root;
        *slash = 0;
        return 1;
    }
    if (out[used - 1] != SEPARATORS[0]) {
        if (used + 1 >= _MAX_PATH)
            return 0;
        out[used++] = SEPARATORS[0];
    }
    if (n >= _MAX_PATH - used)
        return 0;
    memcpy(out + used, part, n);
    out[used + n] = 0;
    return 1;
}

/* Open Watcom 1.9 _fullpath() can leave C:\DIR\.. unchanged on both
 * DOS and OS/2. Such aliases defeat prefix checks for a template or
 * copy source inside the destination. Resolve components ourselves
 * before comparing paths, even when the input is already absolute.
 *
 * Resolve a nonempty external path without looking up its components.
 * Only / or a drive root retains a trailing separator. This is lexical
 * normalization only. It does not resolve or check symbolic links.
 * The caller supplies a separate _MAX_PATH buffer. Return out on success
 * or NULL on invalid input, overflow or failure to obtain the base.
 */
char *resolve_path(char *out, const char *path)
{
    size_t root, n;

    if (!*path || strlen(path) >= _MAX_PATH)
        return NULL;
    path = start_path(out, path, &root);
    if (!path)
        return NULL;
    for (;;) {
        path += strspn(path, SEPARATORS);
        if (!*path)
            return out;
        n = strcspn(path, SEPARATORS);
        if (!append_part(out, root, path, n))
            return NULL;
        path += n;
    }
}
