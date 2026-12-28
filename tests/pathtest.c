#include <direct.h>
#include <string.h>

#include "unity.h"
#include "internal.h"

static char result[_MAX_PATH];

/* Mark the buffer as used so a stale suffix cannot pass silently. */
void setUp(void)
{
    memset(result, '?', sizeof(result));
}

/* The path module owns no resources and never changes directories. */
void tearDown(void)
{
}

/* Compare the entire normalized result, including case and separators. */
static void expect(const char *input, const char *wanted)
{
    TEST_ASSERT_EQUAL_PTR(result, resolve_path(result, input));
    TEST_ASSERT_EQUAL_STRING(wanted, result);
}

/* Absolute paths must work without querying the specified drive. */
static void drive_paths(void)
{
    expect("H:////", "H:\\");
    expect("H:/DIR////", "H:\\DIR");
    expect("H:\\DIR\\SUB\\..\\", "H:\\DIR");
    expect("H:\\.", "H:\\");
    expect("H:\\DIR\\..", "H:\\");
    expect("H:\\DIR\\..\\", "H:\\");
    expect("H:\\DIR\\.\\SUB\\..\\FILE", "H:\\DIR\\FILE");
    expect("h:/DIR//SUB/../FILE", "H:\\DIR\\FILE");
    expect("H:\\DIR\\\\SUB\\..\\FILE", "H:\\DIR\\FILE");
    expect("H:/A.B/C..D", "H:\\A.B\\C..D");
    expect("H:/A B/MiXeD.Txt", "H:\\A B\\MiXeD.Txt");
}

/* Check paths based at the current drive root independently of its cwd. */
static void rooted_paths(void)
{
    char root[] = "A:\\FILE";

    root[0] += _getdrive() - 1;
    expect("\\DIR\\..\\FILE", root);
    expect("/FILE", root);
    root[3] = 0;
    expect("\\", root);
}

/* Resolve missing components and drive-relative paths without chdir. */
static void relative_paths(void)
{
    char cwd[_MAX_PATH], after[_MAX_PATH];
    char drive[] = "A:DIR\\..";

    TEST_ASSERT_NOT_NULL(getcwd(cwd, sizeof(cwd)));
    expect(".", cwd);
    expect("./", cwd);
    expect("DIR\\..", cwd);
    expect("DIR/../", cwd);
    expect("NOEXIST\\SUB\\..\\..", cwd);
    drive[0] = cwd[0];
    expect(drive, cwd);
    drive[2] = 0;
    expect(drive, cwd);
    TEST_ASSERT_NOT_NULL(getcwd(after, sizeof(after)));
    TEST_ASSERT_EQUAL_STRING(cwd, after);
}

/* A UNC share has its own root and never uses the current drive. */
static void network_paths(void)
{
    expect("\\\\HOST\\Share\\DIR\\..", "\\\\HOST\\Share");
    expect("//HOST/share/", "\\\\HOST\\share");
    expect("//HOST/share//./file", "\\\\HOST\\share\\file");
    TEST_ASSERT_NULL(resolve_path(result, "//HOST"));
    TEST_ASSERT_NULL(resolve_path(result, "//HOST/.."));
    TEST_ASSERT_NULL(resolve_path(result, "//HOST/share/../file"));
}

/* Reject ambiguous drives and parent traversal above a drive root. */
static void invalid_paths(void)
{
    TEST_ASSERT_NULL(resolve_path(result, ""));
    TEST_ASSERT_NULL(resolve_path(result, "1:\\DIR"));
    TEST_ASSERT_NULL(resolve_path(result, "H:\\..\\FILE"));
    TEST_ASSERT_NULL(resolve_path(result, "H:\\DIR\\..\\..\\FILE"));
}

/* A full buffer includes the terminator. Check expansion against cwd. */
static void limits(void)
{
    char path[_MAX_PATH + 1];

    memset(path, 'A', sizeof(path));
    memcpy(path, "C:\\", 3);
    path[_MAX_PATH - 1] = 0;
    expect(path, path);
    path[_MAX_PATH - 1] = 'A';
    path[_MAX_PATH] = 0;
    TEST_ASSERT_NULL(resolve_path(result, path));
    TEST_ASSERT_NULL(resolve_path(result, path + 3));
}

/* Run the path checks and propagate the failure count. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(drive_paths);
    RUN_TEST(rooted_paths);
    RUN_TEST(relative_paths);
    RUN_TEST(network_paths);
    RUN_TEST(invalid_paths);
    RUN_TEST(limits);
    return UNITY_END();
}
