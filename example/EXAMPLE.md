# Testing a program with MKTREE

[example.c](example.c) is a standalone integration test. It uses the
[public header](../src/mktree.h) and the static library. You can replace
the call to *edit_note* with your own program and adjust the expected
verification result.

## Build and run

From the project root, run one of these commands with Open Watcom 1.9.

| Command | Library | Executable |
| --- | --- | --- |
| wmake TARGET=DOS example | mktreec.lib | build/dos/EXAMPLE.EXE |
| wmake TARGET=OS2 example | mktree.lib | build/os2/EXAMPLE.EXE |

On DOS and OS/2 the target builds and runs the example. On Linux it
only cross-compiles. Copy the executable to the target system and run
it in a writable directory. It needs no fixtures or Unity installation.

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
