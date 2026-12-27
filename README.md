# MKTREE

MKTREE creates and removes directory trees from templates.
Originally written by Jauhen Leskavetz for FILECAT. See LICENSE for GPL v3.

Build with Open Watcom 1.9 using `wmake TARGET=DOS` or `wmake TARGET=OS2`.

## Functional tests

From the project root on DOS or OS/2, run `wmake TARGET=DOS test` or
`wmake TARGET=OS2 test` respectively. When cross-compiling on Linux,
the same commands build the tests only. Run `build\dos\FUNCTEST.EXE`
or `build\os2\FUNCTEST.EXE` from the project root on the target system.

The tests use `ftbasic`, `ftcopy` and `ftbad` under the target's build directory.
The invalid template test expects a diagnostic on line 3 and checks that
the destination was never created.
If creation fails, the test leaves that destination untouched for inspection.
