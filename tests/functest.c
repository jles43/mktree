#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "compat.h"

#ifdef MKTREE_LINUX
#include <dirent.h>
#include <sys/wait.h>
#define SEP "/"
#ifndef OUT
#define OUT "build/linux/"
#define PROGRAM OUT "MKTREE.EXE"
#else
#define PROGRAM OUT "mktree"
#endif
#else
#include <process.h>
#define SEP "\\"
#ifdef __OS2__
#define OUT "build\\os2\\"
#else
#define OUT "build\\dos\\"
#endif
#define PROGRAM OUT "MKTREE.EXE"
#endif

#define FIXTURES "tests" SEP "fixtures" SEP
#define SAMPLE FIXTURES "sample.bin"
#define BASIC OUT "ftbasic"
#define COPY OUT "ftcopy"
#define TREE BASIC SEP "TREE" SEP
#define ALPHA TREE "ALPHA" SEP
#define DEEP ALPHA "DEEP" SEP
#define COPIES COPY SEP "TREE" SEP

static unsigned failures;

/* Report a failed condition for path and increment the failure count. */
static void check(int ok, const char *path, const char *what)
{
    if (!ok) {
        printf("FAIL %s: %s\n", path, what);
        ++failures;
    }
}

/* Linux ignores DOS attribute bits but must create the requested type. */
static void attributes(const char *path, int directory, unsigned expected)
{
#ifdef MKTREE_LINUX
    struct stat info;

    (void)expected;
    check(lstat(path, &info) == 0 &&
        (directory ? S_ISDIR(info.st_mode) : S_ISREG(info.st_mode)),
        path, "missing or wrong type");
#else
    unsigned attr;
    unsigned mask = _A_SUBDIR | _A_HIDDEN | _A_SYSTEM;

    if (directory)
        expected |= _A_SUBDIR;
    check(_dos_getfileattr(path, &attr) == 0 && (attr & mask) == expected,
          path, "missing or wrong attributes");
#endif
}

/* Check a short file against exactly length bytes of expected data.
 * Count an open error, a read error or any difference as a failure.
 */
static void contents(const char *path, const void *expected, size_t length)
{
    unsigned char data[32];
    FILE *f = fopen(path, "rb");

    check(f && length < sizeof(data) &&
          fread(data, 1, sizeof(data), f) == length && !ferror(f) &&
          memcmp(data, expected, length) == 0, path, "wrong contents or size");
    if (f)
        fclose(f);
}

/* Return the local modification time packed as DOS date and time.
 * Record a failure and return zero if the timestamp cannot be read.
 */
static unsigned long timestamp(const char *path)
{
#ifdef MKTREE_LINUX
    struct stat info;
    struct tm *t;

    /* Compute the expected DOS fields independently of the library. */
    if (stat(path, &info) == 0 && (t = localtime(&info.st_mtime)) != NULL &&
        t->tm_year >= 80 && t->tm_year <= 207)
        return ((unsigned long)(t->tm_year - 80) << 25) |
            ((unsigned long)(t->tm_mon + 1) << 21) |
            ((unsigned long)t->tm_mday << 16) | (t->tm_hour << 11) |
            (t->tm_min << 5) | (t->tm_sec / 2);
    check(0, path, "cannot read timestamp");
    return 0;
#else
    unsigned date, time;
    unsigned long stamp = 0;
    FILE *f = fopen(path, "rb");

    if (f && _dos_getftime(fileno(f), &date, &time) == 0)
        stamp = ((unsigned long)date << 16) | time;
    else
        check(0, path, "cannot read timestamp");
    if (f)
        fclose(f);
    return stamp;
#endif
}

/* Compare path with the sample byte for byte and check its packed
 * timestamp against stamp. Report I/O errors and differences.
 */
static void check_copy(const char *path, unsigned long stamp)
{
    FILE *src = fopen(SAMPLE, "rb");
    FILE *dst = fopen(path, "rb");
    int a, b;

    if (src && dst) {
        do {
            a = fgetc(src);
            b = fgetc(dst);
        } while (a == b && a != EOF);
        check(a == b && !ferror(src) && !ferror(dst), path, "copy differs");
    } else
        check(0, path, "cannot open source or copy");
    if (src)
        fclose(src);
    if (dst)
        fclose(dst);
    check(timestamp(path) == stamp, path, "wrong modification time");
}

/* Check the length and FNV-1a hash of the seeded fixture at path.
 * Record a failure if the file is unreadable or has unexpected bytes.
 */
static void check_random(const char *path)
{
    FILE *f = fopen(path, "rb");
    uint32_t hash = 2166136261UL;
    int ch;
    unsigned i;

    if (!f) {
        check(0, path, "cannot open file");
        return;
    }
    /* FNV-1a of the 1024 bytes for seed 8372. */
    for (i = 0; i < 1024 && (ch = fgetc(f)) != EOF; ++i)
        hash = (hash ^ ch) * 16777619U;
    check(i == 1024 && fgetc(f) == EOF && !ferror(f) &&
          hash == 0x6475b8e1UL, path, "wrong random data or size");
    fclose(f);
}

/* Check that path names a directory containing only optional dot
 * entries. Report lookup, enumeration and close errors.
 */
static void empty_directory(const char *path)
{
    struct stat info;
    DIR *dir;
    struct dirent *entry;

    if (lstat(path, &info) || !S_ISDIR(info.st_mode)) {
        check(0, path, "missing directory");
        return;
    }
    dir = opendir(path);

    if (!dir) {
        check(0, path, "cannot open directory");
        return;
    }
    for (;;) {
        FS_RESET_ERROR();
        entry = readdir(dir);
        if (!entry) {
            check(!FS_READ_ERROR(), path, "cannot read directory");
            break;
        }
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) {
            check(0, path, "directory is not empty");
            break;
        }
    }
    check(closedir(dir) == 0, path, "cannot close directory");
}

/* Check the basic fixture in BASIC and count all observed differences. */
static void basic_tree(void)
{
    static const unsigned char bytes[] = { 0, 1, 2, 4, 8, 16, 32, 64, 128 };

    empty_directory(TREE "EMPTY");
    attributes(TREE "HIDDEN", 1, _A_HIDDEN);
    attributes(TREE "HIDDEN" SEP "CHILD", 1, 0);
    contents(TREE "NOTE.TXT", "Line1\r\nLine 2", 13);
    check_copy(TREE "sample.bin", timestamp(SAMPLE));
    check_random(ALPHA "DATA.BIN");
    attributes(ALPHA "HIDDEN.BIN", 0, _A_HIDDEN);
    contents(ALPHA "HIDDEN.BIN", bytes, sizeof(bytes));
    attributes(ALPHA "SYSTEM.BIN", 0, _A_SYSTEM);
    contents(ALPHA "SYSTEM.BIN", "System", 6);
    attributes(DEEP "EMPTY.SYS", 0, _A_SYSTEM);
    contents(DEEP "EMPTY.SYS", "", 0);
    contents(DEEP "EMPTY.TXT", "", 0);
    /* DOS date and time for 2024-02-29 12:34:56. */
    check(timestamp(DEEP "EMPTY.TXT") == 0x585d645cUL,
          DEEP "EMPTY.TXT", "wrong modification time");
}

/* Check both copies in COPY, including inherited and explicit times. */
static void copy_tree(void)
{
    check_copy(COPIES "sample.bin", timestamp(SAMPLE));
    /* DOS rounds 2024-02-13 22:04:03 down to 22:04:02. */
    check_copy(COPIES "other.bin", 0x584db081UL);
}

/* Run the CLI synchronously without a shell. Return its exit code,
 * reserving 127 for exec failure and -1 for launch or wait errors.
 */
static int invoke(const char *fixture, const char *dest, int deleting)
{
#ifdef MKTREE_LINUX
    int status;
    pid_t child = fork();

    if (child < 0)
        return -1;
    if (!child) {
        if (deleting)
            execl(PROGRAM, PROGRAM, "/d", fixture, dest, (char *)NULL);
        else
            execl(PROGRAM, PROGRAM, fixture, dest, (char *)NULL);
        perror(PROGRAM);
        _exit(127);
    }
    while (waitpid(child, &status, 0) < 0) {
        if (errno != EINTR)
            return -1;
    }
    if (!WIFEXITED(status)) {
        errno = EIO;
        return -1;
    }
    return WEXITSTATUS(status);
#else
    if (deleting)
        return spawnl(P_WAIT, PROGRAM, PROGRAM, "/d", fixture, dest,
            (char *)NULL);
    return spawnl(P_WAIT, PROGRAM, PROGRAM, fixture, dest, (char *)NULL);
#endif
}

/* Create dest from fixture, call verify and request CLI removal.
 * Count failures and skip removal if creation failed.
 */
static void run(const char *fixture, const char *dest, void (*verify)(void))
{
    unsigned before = failures;
    struct stat info;
    int status;

    printf("Testing %s\n", fixture);
    fflush(stdout);
    status = invoke(fixture, dest, 0);
    if (status != 0) {
        if (status == -1)
            perror(PROGRAM);
        check(0, dest, "creation failed, skipping deletion");
        return;
    }
    verify();
    fflush(stdout);
    status = invoke(fixture, dest, 1);
    check(status == 0, dest, "deletion failed");
    check(lstat(dest, &info) != 0 && errno == ENOENT,
          dest, "cannot confirm directory removal");
    if (before == failures)
        printf("PASS %s\n", fixture);
}

/* A syntax error in the last record must leave no destination behind. */
static void invalid_template(void)
{
    const char *fixture = FIXTURES "invalid.tre";
    const char *dest = OUT "ftbad";
    struct stat info;
    unsigned before = failures;
    int status;

    printf("Testing %s (expect a syntax error on line 3)\n", fixture);
    fflush(stdout);
    if (stat(fixture, &info) != 0) {
        check(0, fixture, "missing test template");
        return;
    }
    status = invoke(fixture, dest, 0);
    check(status == 1, fixture, "expected rejection of invalid hex");
    check(lstat(dest, &info) != 0 && errno == ENOENT,
        dest, "invalid template left a destination");
    if (before == failures)
        printf("PASS %s\n", fixture);
}

/* Run the CLI fixtures from the project root. Return zero only if
 * every check passes. Failed cases may leave files for inspection.
 */
int main(void)
{
    run(FIXTURES "basic.tre", BASIC, basic_tree);
    run(FIXTURES "copy.tre", COPY, copy_tree);
    invalid_template();
    printf("%u failure(s)\n", failures);
    return failures != 0;
}
