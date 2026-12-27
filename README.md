# MKTREE

MKTREE creates and removes directory trees from templates.
Originally written by Jauhen Leskavetz for FILECAT. See LICENSE for GPL v3.

Build with Open Watcom 1.9 using `wmake TARGET=DOS` or `wmake TARGET=OS2`.

## Template input

Each record may contain up to 4095 bytes. CR, LF, CRLF and LFCR delimit
records. A final line ending is optional. A DOS EOF byte is allowed only
at the end. Blank lines are ignored. Use a single `D .` record to describe
an empty destination. An empty template is invalid.

The library uses shared parsing buffers. Serialize library calls in
multithreaded tests, including calls involving separate tree handles.

## Functional tests

From the project root on DOS or OS/2, run `wmake TARGET=DOS test` or
`wmake TARGET=OS2 test` respectively. When cross-compiling on Linux,
the same commands build the tests only. Run `build\dos\FUNCTEST.EXE`
or `build\os2\FUNCTEST.EXE` from the project root on the target system.

The tests use `ftbasic`, `ftcopy` and `ftbad` under the target's build directory.
The invalid template test expects a diagnostic on line 3 and checks that
the destination was never created.
If creation fails, the test leaves that destination untouched for inspection.

## Unity

Unit tests use Unity 2.6.1 as a Git submodule. The normal build and
functional tests do not require it. Run `wmake TARGET=DOS unity` or
`wmake TARGET=OS2 unity` to build Unity separately. The first build
initializes the submodule if needed. For offline builds, run
`git submodule update --init -- tests/unity` before going offline.

Run `wmake TARGET=DOS unittest` or `wmake TARGET=OS2 unittest` on the
target system. On Linux these commands cross-compile the tests. Run
the following executables from the target build directory.

- `PARSTEST.EXE` checks parsing and path validation.
- `ERRTEST.EXE` checks diagnostics and error list management.
- `TREETEST.EXE` checks file operations and cleanup. It needs a writable
  working directory and refuses to reuse an existing `UTTREE` directory.

The parser and diagnostics suites use Unity Memory to detect leaks and
inject allocation failures.
