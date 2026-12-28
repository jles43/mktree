#include <stdio.h>
#include <time.h>
#include <unistd.h>
#include "unity.h"
#include "compat.h"

/* Exercise the Linux clock conversions outside the host time_t range. */
static struct tm fields;
static struct tm *calendar;
static time_t epoch;
static FILE *stream;
static char path[] = "/tmp/mktree-time-XXXXXX";
static int descriptor = -1;

/* Return a controlled local calendar, including failed conversions. */
static struct tm *test_localtime(const time_t *value)
{
    (void)value;
    return calendar;
}

/* Return a controlled epoch value, including conversion overflow. */
static time_t test_mktime(struct tm *value)
{
    (void)value;
    return epoch;
}

#define time(p) epoch
#define localtime test_localtime
#define mktime test_mktime
#include "compat.c"
#undef mktime
#undef localtime
#undef time

/* Start at local noon on 29 February 2024. */
void setUp(void)
{
    memset(&fields, 0, sizeof(fields));
    fields.tm_year = 124;
    fields.tm_mon = 1;
    fields.tm_mday = 29;
    fields.tm_hour = 12;
    calendar = &fields;
    epoch = 0;
}

/* Release the temporary file even after an assertion failure. */
void tearDown(void)
{
    if (stream)
        fclose(stream);
    stream = NULL;
    if (descriptor >= 0) {
        close(descriptor);
        descriptor = -1;
        TEST_ASSERT_EQUAL_INT(0, unlink(path));
    }
}

/* Accept the first and last DOS dates and reject adjacent years. */
static void calendar_limits(void)
{
    uint16_t date = 0;

    fields.tm_mon = 0;
    fields.tm_mday = 1;
    fields.tm_year = 79;
    TEST_ASSERT_FALSE(get_dos_date(&date));
    fields.tm_year = 80;
    TEST_ASSERT_TRUE(get_dos_date(&date));
    TEST_ASSERT_EQUAL_HEX16(0x0021, date);
    fields.tm_year = 207;
    fields.tm_mon = 11;
    fields.tm_mday = 31;
    TEST_ASSERT_TRUE(get_dos_date(&date));
    TEST_ASSERT_EQUAL_HEX16(0xff9f, date);
    fields.tm_year = 208;
    TEST_ASSERT_FALSE(get_dos_date(&date));
    TEST_ASSERT_EQUAL_HEX16(0xff9f, date);
}

/* Clock and calendar failures must leave the supplied date untouched. */
static void clock_errors(void)
{
    uint16_t date = 123;

    epoch = (time_t)-1;
    TEST_ASSERT_FALSE(get_dos_date(&date));
    epoch = 0;
    calendar = NULL;
    TEST_ASSERT_FALSE(get_dos_date(&date));
    TEST_ASSERT_EQUAL_UINT16(123, date);
}

/* Failed reads must preserve both outputs and the borrowed descriptor. */
static void descriptor_time(void)
{
    uint16_t date = 1, value = 2;
    int fd;

    TEST_ASSERT_FALSE(get_dos_datetime(-1, &date, &value));
    stream = tmpfile();
    TEST_ASSERT_NOT_NULL(stream);
    fd = fileno(stream);
    calendar = NULL;
    TEST_ASSERT_FALSE(get_dos_datetime(fd, &date, &value));
    calendar = &fields;
    fields.tm_year = 79;
    TEST_ASSERT_FALSE(get_dos_datetime(fd, &date, &value));
    TEST_ASSERT_EQUAL_UINT16(1, date);
    TEST_ASSERT_EQUAL_UINT16(2, value);
    fields.tm_year = 124;
    fields.tm_sec = 59;
    TEST_ASSERT_TRUE(get_dos_datetime(fd, &date, &value));
    TEST_ASSERT_EQUAL_HEX16(0x585d, date);
    TEST_ASSERT_EQUAL_HEX16(0x601d, value);
}

/* Reject silent normalization of any local date or time component. */
static void normalized_time(void)
{
    int *parts[] = { &fields.tm_year, &fields.tm_mon, &fields.tm_mday,
        &fields.tm_hour, &fields.tm_min, &fields.tm_sec };
    unsigned i;
    time_t result;

    for (i = 0; i < sizeof(parts) / sizeof(parts[0]); ++i) {
        ++*parts[i];
        TEST_ASSERT_FALSE(decode_datetime(0x585d, 0x6000, &result));
        --*parts[i];
    }
    TEST_ASSERT_TRUE(decode_datetime(0x585d, 0x6000, &result));
    calendar = NULL;
    TEST_ASSERT_FALSE(decode_datetime(0x585d, 0x6000, &result));
}

/* Fail before writing for an unrepresentable time or missing path. */
static void update_errors(void)
{
    epoch = (time_t)-1;
    TEST_ASSERT_FALSE(set_dos_datetime("", 0x585d, 0x6000));
    epoch = 0;
    TEST_ASSERT_FALSE(set_dos_datetime("", 0x585d, 0x6000));
}

/* Verify the actual update changes only the modification time in seconds. */
static void update_file(void)
{
    struct stat info;
    struct utimbuf times = { 1000000000, 1000000001 };

    strcpy(path, "/tmp/mktree-time-XXXXXX");
    descriptor = mkstemp(path);
    TEST_ASSERT_TRUE(descriptor >= 0);
    TEST_ASSERT_EQUAL_INT(0, utime(path, &times));
    epoch = 1709208000;
    TEST_ASSERT_TRUE(set_dos_datetime(path, 0x585d, 0x6000));
    TEST_ASSERT_EQUAL_INT(0, fstat(descriptor, &info));
    TEST_ASSERT_TRUE(info.st_mtime == epoch);
    TEST_ASSERT_TRUE(info.st_atime == times.actime);
}

/* Run the Linux timestamp adapter tests and report failures to the shell. */
int main(void)
{
    UNITY_BEGIN();
    RUN_TEST(calendar_limits);
    RUN_TEST(clock_errors);
    RUN_TEST(descriptor_time);
    RUN_TEST(normalized_time);
    RUN_TEST(update_errors);
    RUN_TEST(update_file);
    return UNITY_END();
}
