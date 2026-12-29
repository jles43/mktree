# Testing a program with MKTREE

The [DOS and OS/2 example](dosos2/example.c) and the
[Linux example](linux/example.c) run the same integration test. Each
uses only the [public header](../src/mktree.h) and the static library.
Copy the source for your platform and replace the call to *edit_note*
with your own program. Adjust the expected verification result to match.

## Compare the examples

From the project root, run

~~~sh
diff -u example/dosos2/example.c example/linux/example.c
~~~

The differences are confined to file paths. DOS and OS/2 use backslashes
and Open Watcom's `_MAX_PATH`. Linux uses forward slashes and `PATH_MAX`
from `<limits.h>`. The extra byte accommodates the terminating NUL even
when the limit counts only pathname characters. The template uses
`DATA/EMPTY` on all platforms because MKTREE parses template paths itself.

## Build and run

Choose a command from the project root. Use GNU Make with GCC or
`wmake` with Open Watcom 1.9.

| Command | Library | Executable |
| --- | --- | --- |
| `make example` | libmktree.a | build/gcc/example |
| `wmake TARGET=LINUX example` | mktree.lib | build/linux/EXAMPLE.EXE |
| `wmake TARGET=DOS example` | mktreec.lib | build/dos/EXAMPLE.EXE |
| `wmake TARGET=OS2 example` | mktree.lib | build/os2/EXAMPLE.EXE |

Native builds run the example automatically. When cross-compiling for DOS
or OS/2 on Linux, copy the executable to the target system and run it
in a writable directory. No fixtures or Unity installation are needed.

The example links directly to the library. It does not launch the CLI.
Run the executable from a writable directory with enough room in its
absolute path for the generated directory name and `DATA/NOTE.TXT`.
On Linux the library accepts paths up to 255 bytes even when the host
defines a larger `PATH_MAX`. Use a directory free of symbolic links.

## Prepare once

The string passed to *mktree_create_from_string* describes this tree.

~~~
D DATA
F NOTE.TXT "Hello"
D DATA/EMPTY
~~~

Each D path starts at the destination. The F record puts NOTE.TXT in
DATA. The second D adds an empty subdirectory inside DATA.

The first NULL selects the current directory as the base for relative
copy sources. This template has none. The second NULL asks MKTREE to
choose an unused name under the current directory. Preparation fixes
the absolute path without reserving or creating the directory.

The handle owns the string returned by *mktree_path*. The example saves
a copy to check that the destination stays the same between cycles.

## Exercise the same tree twice

1. Call *mktree_write* with MKTREE_NEW. The library records file sizes
   and CRC32 values as it writes. Verify the fresh tree before running
   the program under test.
2. Change Hello to Jello and close the file. The size stays at five
   bytes, so *mktree_verify* should return MKTREE_ERR_CRC. Check the
   return code and print the expected diagnostic.
3. Call *mktree_remove*. An automatic destination disappears along with
   its contents. The diagnostic remains until *mktree_reset_errors*.
   Clear it after successful cleanup.
4. Write, verify and remove the tree again using the same handle. This
   time the program leaves the file alone. Verification must succeed.
5. Call *mktree_release* to free the handle. Release also accepts NULL
   and handles returned after failed preparation.

If a write fails partway through, the example still attempts removal.
MKTREE only removes an automatic root that it created. Close all files
and remove any extra entries your program created before cleanup.

## Expected result

A successful DOS run looks like this. The directory name varies.

~~~
Destination: C:\MT764493
Expected diagnostic after editing NOTE.TXT:
C:\MT764493\DATA\NOTE.TXT: CRC32 mismatch (expected F7D18982, found 8D11DAE2)
Both cycles passed.
~~~

The expected mismatch is part of the test. The executable returns zero
on success and a nonzero exit code on failure.
