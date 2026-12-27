#include <direct.h>
#include <dos.h>
#include <errno.h>
#include <sys/stat.h>
#include <process.h>
#include <stdio.h>
#include <string.h>

#ifdef __OS2__
#define OUT "build\\os2\\"
#else
#define OUT "build\\dos\\"
#endif

#define PROGRAM OUT "MKTREE.EXE"
#define FIXTURES "tests\\fixtures\\"
#define SAMPLE FIXTURES "sample.bin"
#define BASIC OUT "ftbasic"
#define COPY OUT "ftcopy"
#define TREE BASIC "\\TREE\\"
#define ALPHA TREE "ALPHA\\"
#define DEEP ALPHA "DEEP\\"
#define COPIES COPY "\\TREE\\"

static unsigned failures;

static void check(int ok, const char *path, const char *what)
{
    if (!ok) {
        printf("FAIL %s: %s\n", path, what);
        ++failures;
    }
}

static void attributes(const char *path, unsigned expected)
{
    unsigned attr;
    unsigned mask = _A_SUBDIR | _A_HIDDEN | _A_SYSTEM;

    check(_dos_getfileattr(path, &attr) == 0 && (attr & mask) == expected,
          path, "missing or wrong attributes");
}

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

static unsigned long timestamp(const char *path)
{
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
}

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

static void check_random(const char *path)
{
    FILE *f = fopen(path, "rb");
    unsigned long hash = 2166136261UL;
    int ch;
    unsigned i;

    if (!f) {
        check(0, path, "cannot open file");
        return;
    }
    /* FNV-1a of the 1024 bytes for seed 8372. */
    for (i = 0; i < 1024 && (ch = fgetc(f)) != EOF; ++i)
        hash = (hash ^ ch) * 16777619UL;
    check(i == 1024 && fgetc(f) == EOF && !ferror(f) &&
          hash == 0x6475b8e1UL, path, "wrong random data or size");
    fclose(f);
}

static void empty_directory(const char *path)
{
    DIR *dir = opendir(path);
    struct dirent *entry;

    if (!dir) {
        check(0, path, "cannot open directory");
        return;
    }
    while ((entry = readdir(dir)) != NULL) {
        if (strcmp(entry->d_name, ".") && strcmp(entry->d_name, "..")) {
            check(0, path, "directory is not empty");
            break;
        }
    }
    closedir(dir);
}

static void basic_tree(void)
{
    static const unsigned char bytes[] = { 0, 1, 2, 4, 8, 16, 32, 64, 128 };

    empty_directory(TREE "EMPTY");
    attributes(TREE "HIDDEN", _A_SUBDIR | _A_HIDDEN);
    attributes(TREE "HIDDEN\\CHILD", _A_SUBDIR);
    contents(TREE "NOTE.TXT", "Line1\r\nLine 2", 13);
    check_copy(TREE "sample.bin", timestamp(SAMPLE));
    check_random(ALPHA "DATA.BIN");
    attributes(ALPHA "HIDDEN.BIN", _A_HIDDEN);
    contents(ALPHA "HIDDEN.BIN", bytes, sizeof(bytes));
    attributes(ALPHA "SYSTEM.BIN", _A_SYSTEM);
    contents(ALPHA "SYSTEM.BIN", "System", 6);
    attributes(DEEP "EMPTY.SYS", _A_SYSTEM);
    contents(DEEP "EMPTY.SYS", "", 0);
    contents(DEEP "EMPTY.TXT", "", 0);
    /* DOS date and time for 2024-02-29 12:34:56. */
    check(timestamp(DEEP "EMPTY.TXT") == 0x585d645cUL,
          DEEP "EMPTY.TXT", "wrong modification time");
}

static void copy_tree(void)
{
    check_copy(COPIES "sample.bin", timestamp(SAMPLE));
    /* DOS rounds 2024-02-13 22:04:03 down to 22:04:02. */
    check_copy(COPIES "other.bin", 0x584db081UL);
}

static void run(const char *fixture, const char *dest, void (*verify)(void))
{
    unsigned before = failures;
    struct stat info;
    int status;

    printf("Testing %s\n", fixture);
    fflush(stdout);
    status = spawnl(P_WAIT, PROGRAM, PROGRAM, fixture, dest, (char *)NULL);
    if (status != 0) {
        if (status == -1)
            perror(PROGRAM);
        check(0, dest, "creation failed, skipping deletion");
        return;
    }
    verify();
    fflush(stdout);
    status = spawnl(P_WAIT, PROGRAM, PROGRAM, "/d", fixture, dest, (char *)NULL);
    check(status == 0, dest, "deletion failed");
    check(stat(dest, &info) != 0 && errno == ENOENT,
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
    status = spawnl(P_WAIT, PROGRAM, PROGRAM, fixture, dest, (char *)NULL);
    check(status == 1, fixture, "expected rejection of invalid hex");
    check(stat(dest, &info) != 0 && errno == ENOENT,
        dest, "invalid template left a destination");
    if (before == failures)
        printf("PASS %s\n", fixture);
}

int main(void)
{
    run(FIXTURES "basic.tre", BASIC, basic_tree);
    run(FIXTURES "copy.tre", COPY, copy_tree);
    invalid_template();
    printf("%u failure(s)\n", failures);
    return failures != 0;
}
