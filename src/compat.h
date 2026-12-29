#ifndef MKTREE_COMPAT_H_INCLUDED
#define MKTREE_COMPAT_H_INCLUDED

#include <fcntl.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#if defined(__LINUX__) || defined(__linux__)
#define MKTREE_LINUX
#include <time.h>
#include <unistd.h>

/* Pack a local modification timestamp into DOS fields. */
int encode_datetime(time_t value, uint16_t *filedate, uint16_t *filetime);

/* Match the Open Watcom Linux buffer size, including the terminator. */
#ifndef _MAX_PATH
#define _MAX_PATH 256
#endif

/* Linux has no text translation. Watcom already defines O_BINARY as 0. */
#ifndef O_BINARY
#define O_BINARY 0
#endif

/* DOS attribute bits used in diagnostics, not POSIX permission bits. */
#define _A_RDONLY 0x01
#define _A_HIDDEN 0x02
#define _A_SYSTEM 0x04

/* Let the caller's umask restrict permissions on new directories. */
#define FS_MKDIR(path) mkdir(path, 0777)
#define FS_ISDIR(item) S_ISDIR((item)->st_mode)

#define PATH_SEP '/'
#define PATH_CMP strcmp
#define PATH_NCMP strncmp
#else
#include <direct.h>
#include <dos.h>
#include <strings.h>
#define FS_MKDIR(path) mkdir(path)
#define FS_ISDIR(item) (((item)->d_attr & _A_SUBDIR) != 0)

#define PATH_SEP '\\'
#define PATH_CMP strcasecmp
#define PATH_NCMP strncasecmp
#endif

/* Reserve space when checking the directory name before opendir().
 * On DOS and OS/2 Watcom appends \*.* and a terminating NUL in its
 * internal buffer. Linux needs only the NUL, so keep the full name range.
 */
#ifdef MKTREE_LINUX
#define FS_SCAN_SUFFIX 1
#else
#define FS_SCAN_SUFFIX sizeof("\\*.*")
#endif

/* DOS reports a normal end of search as ENOENT, native code 18.
 * Clear both values before each read, since visitors may change them.
 */
#ifdef __DOS__
#define FS_RESET_ERROR() (_doserrno = errno = 0)
#define FS_READ_ERROR() (_doserrno == 18 ? 0 : errno)
#else
#define FS_RESET_ERROR() (errno = 0)
#define FS_READ_ERROR() (errno)
#endif

/* Return nonzero and store the current local DOS date on success. */
int get_dos_date(uint16_t *date);

/* Read the local DOS modification timestamp of an open file. */
int get_dos_datetime(int descriptor, uint16_t *filedate, uint16_t *filetime);

/* Return nonzero after setting the local DOS modification timestamp. */
int set_dos_datetime(const char *path, uint16_t filedate, uint16_t filetime);

#endif
