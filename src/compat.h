#ifndef MKTREE_COMPAT_H_INCLUDED
#define MKTREE_COMPAT_H_INCLUDED

#include <stdlib.h>

#if defined(__LINUX__) || defined(__linux__)
#define MKTREE_LINUX

/* Match the Open Watcom Linux buffer size, including the terminator. */
#ifndef _MAX_PATH
#define _MAX_PATH 256
#endif

/* DOS attribute bits used in diagnostics, not POSIX permission bits. */
#define _A_RDONLY 0x01
#define _A_HIDDEN 0x02
#define _A_SYSTEM 0x04
#else
#include <dos.h>
#endif

#endif
