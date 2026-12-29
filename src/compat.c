#include "compat.h"
#include <time.h>

#ifdef MKTREE_LINUX
#include <sys/stat.h>
#include <utime.h>
#else
#include <io.h>
#endif

/* Pack a valid calendar date, leaving the output intact on year overflow. */
static int encode_date(unsigned year, unsigned month, unsigned day,
    uint16_t *date)
{
    if (year < 1980 || year > 2107)
        return 0;
    *date = ((year - 1980U) << 9) | (month << 5) | day;
    return 1;
}

/* Store today's local date in DOS format. Return zero without changing
 * *date if the clock fails or the year cannot be represented.
 */
int get_dos_date(uint16_t *date)
{
#ifdef MKTREE_LINUX
    time_t now = time(NULL);
    struct tm *today;

    if (now == (time_t)-1)
        return 0;
    today = localtime(&now);
    if (!today)
        return 0;
    return encode_date(today->tm_year + 1900, today->tm_mon + 1,
        today->tm_mday, date);
#else
    struct dosdate_t today;

    _dos_getdate(&today);
    return encode_date(today.year, today.month, today.day, date);
#endif
}

#ifdef MKTREE_LINUX
/* Pack local time to DOS precision. Leave both outputs unchanged if
 * conversion fails or the year is outside the DOS range.
 */
int encode_datetime(time_t value, uint16_t *filedate, uint16_t *filetime)
{
    struct tm *stamp = localtime(&value);

    if (!stamp || !encode_date(stamp->tm_year + 1900, stamp->tm_mon + 1,
        stamp->tm_mday, filedate))
        return 0;
    *filetime = (stamp->tm_hour << 11) | (stamp->tm_min << 5) |
        (stamp->tm_sec / 2);
    return 1;
}
#endif

/* Read the modification time without moving or closing the descriptor.
 * Round seconds down to DOS resolution. On failure return zero and
 * leave both output fields unchanged.
 */
int get_dos_datetime(int descriptor, uint16_t *filedate, uint16_t *filetime)
{
#ifdef MKTREE_LINUX
    struct stat info;

    if (fstat(descriptor, &info))
        return 0;
    return encode_datetime(info.st_mtime, filedate, filetime);
#else
    unsigned date, value;

    if (_dos_getftime(descriptor, &date, &value))
        return 0;
    *filedate = date;
    *filetime = value;
    return 1;
#endif
}

#ifdef MKTREE_LINUX
/* Convert a local DOS timestamp to time_t. Reject normalized dates,
 * skipped local times and overflow, including silent year wraparound.
 */
static int decode_datetime(uint16_t filedate, uint16_t filetime, time_t *out)
{
    struct tm requested = {0};
    struct tm work;
    struct tm *actual;

    requested.tm_year = (filedate >> 9) + 80;
    requested.tm_mon = ((filedate >> 5) & 15) - 1;
    requested.tm_mday = filedate & 31;
    requested.tm_hour = filetime >> 11;
    requested.tm_min = (filetime >> 5) & 63;
    requested.tm_sec = (filetime & 31) * 2;
    requested.tm_isdst = -1;
    work = requested;
    *out = mktime(&work);
    if (*out == (time_t)-1)
        return 0;
    actual = localtime(out);
    return actual && actual->tm_year == requested.tm_year &&
        actual->tm_mon == requested.tm_mon &&
        actual->tm_mday == requested.tm_mday &&
        actual->tm_hour == requested.tm_hour &&
        actual->tm_min == requested.tm_min &&
        actual->tm_sec == requested.tm_sec;
}
#endif

/* Set the modification time of an existing file from packed DOS fields.
 * Linux preserves access time to whole seconds. Return zero on conversion,
 * file access, timestamp update or close failure.
 */
int set_dos_datetime(const char *path, uint16_t filedate, uint16_t filetime)
{
#ifdef MKTREE_LINUX
    struct stat info;
    struct utimbuf times;

    if (!decode_datetime(filedate, filetime, &times.modtime))
        return 0;
    if (stat(path, &info))
        return 0;
    times.actime = info.st_atime;
    return utime(path, &times) == 0;
#else
    int descriptor = open(path, O_RDWR | O_BINARY);
    unsigned error;

    if (descriptor < 0)
        return 0;
    error = _dos_setftime(descriptor, filedate, filetime);
    return close(descriptor) == 0 && error == 0;
#endif
}
