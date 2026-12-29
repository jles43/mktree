# MKTREE

MKTREE creates and removes directory trees from templates.
Originally written by Jauhen Leskavetz for FILECAT. See LICENSE for GPL v3.

## Build and run

Run commands from the project root. The default build produces the CLI
and static library. Use the `mktree` or `lib` target to select one.

| Target | Build command | Command-line tool |
| --- | --- | --- |
| DOS, Open Watcom 1.9 | `wmake TARGET=DOS` | `build/dos/MKTREE.EXE` |
| OS/2, Open Watcom 1.9 | `wmake TARGET=OS2` | `build/os2/MKTREE.EXE` |
| Linux, Open Watcom 1.9 | `wmake TARGET=LINUX` | `build/linux/MKTREE.EXE` |
| Linux, GCC | `make` | `build/gcc/mktree` |

The Watcom Linux executable is a 32-bit ELF binary. Its host must support
32-bit execution. Set up the Watcom environment before running `wmake`.

```text
MKTREE [/d] template directory
```

Creation requires a new destination with an existing parent. Use `/d`
or `/D` with the same template and directory to remove the listed entries
and then the empty root. The CLI returns zero on success. Removal works
in a separate process and does not check file contents. Use a dedicated
directory because even modified files with matching names can be deleted.

To create and then remove a sample tree with the GCC build, run these
commands from the project root with an unused destination:

```sh
build/gcc/mktree tests/fixtures/basic.tre demo
build/gcc/mktree /d tests/fixtures/basic.tre demo
```

Linux paths are case-sensitive. Linux ignores DOS hidden and system attributes.

## Static library

Include `src/mktree.h` and link the library matching your program.

- `make lib` builds `build/gcc/libmktree.a` on Linux.
- `wmake TARGET=LINUX lib` builds `build/linux/mktree.lib`.
- `wmake TARGET=OS2 lib` builds `build/os2/mktree.lib` (32-bit flat).
  OS/2 ignores `MODEL`.
- `wmake TARGET=DOS lib` builds `build/dos/mktreec.lib` (compact).
- `wmake TARGET=DOS MODEL=l lib` builds `build/dos/mktreel.lib` (large).
  The suffix is `s` (small), `m` (medium), `c` (compact), `l` (large)
  or `h` (huge). `MODEL=c` is the default.

Only the DOS `lib` target selects a memory model. The DOS command-line
tool and tests always use compact.

See the [integration test and tutorial](example/EXAMPLE.md) for a complete
example using the public API.

## Template input

~~~text
D DATA
F NOTE.TXT "First line\nSecond line"
F BYTES.BIN hex 00 1A FF hidden
F RAND.BIN random 1024@8372
F SAVED.BIN copy "sample.bin" date 20240229 time 123456
D hidden DATA/EMPTY
~~~

Each `D [hidden] path` starts at the destination. Declare parents before
children and use `/` between components on every platform. Each `F` names
one file in the last declared directory. File names cannot contain spaces
or directory separators. Avoid duplicate paths.

- Quoted text supports `\n` (written as CRLF), `\"` and `\\`. Use `""`
  for a zero-byte file.
- `hex` takes pairs of hexadecimal digits separated by whitespace.
- `random count@seed` generates a repeatable sequence of `count` bytes.
- `copy path` reads a file at write time. Quote paths containing spaces.
  Relative sources use the template file's directory. String templates
  use the supplied base directory or the current directory.

File properties follow the content. Use `hidden` and `system` for DOS
and OS/2 attributes. Linux accepts and ignores both. Times use local
`time hhmmss` with optional `date yyyyMMdd`. A date requires a time.
A time alone uses today's date. Copies without a time inherit the source
modification time. Seconds round down to an even value. DOS dates span
1980 through 2107, subject to runtime and filesystem limits.

Each record may contain up to 4095 bytes. CR, LF, CRLF and LFCR delimit
records. A final line ending is optional. A DOS EOF byte is allowed only
at the end. Blank lines are ignored. Use a single `D .` record to describe
an empty destination. An empty template is invalid.

The library uses shared parsing buffers. Serialize library calls in
multithreaded tests, including calls involving separate tree handles.

## Path normalization

Open Watcom 1.9 `_fullpath()` can return `C:\DIR\..` unchanged on DOS
and OS/2. This can hide a template or copy source inside the destination
from a prefix check. MKTREE uses its own `resolve_path()` before checking
for overlap, even for absolute paths.

Both constructors resolve the destination and copy sources to absolute
paths. The file constructor also resolves the template path. They collapse
repeated separators and resolve `.` and `..` without requiring intermediate
directories to exist. Traversal above the filesystem, drive or UNC share
root fails. Only `/` and drive roots retain a trailing
separator. Neither the template file nor a copy source may lie inside
the destination.

Linux compares paths case-sensitively and limits absolute paths to 255
bytes. DOS and OS/2 compare paths without regard to case. On Linux keep
all path components and the entire tree free of symbolic links. A scan
rejects links it encounters, but normalization is lexical and parent links
are not checked. Prevent concurrent changes throughout each operation.

## Write and remove cycles

On DOS and OS/2, MKTREE sets normal attributes before deleting a file or
directory during replacement or removal. If setting attributes fails,
deletion stops for that entry. If deletion fails, the cleared attributes
are not restored.

Prepare a handle once, then call `mktree_write()`, run the test and call
`mktree_remove()` for each cycle. Check each return code. Diagnostics
accumulate until `mktree_reset_errors()` or `mktree_release()`.
Releasing a handle leaves the filesystem untouched.

- `MKTREE_NEW` requires an absent destination. Automatic names always
  use this mode.
- `MKTREE_EMPTY` accepts an absent or empty destination.
- `MKTREE_REPLACE` **deletes all existing contents**, including unrelated
  and read-only files. Use a dedicated directory below `/` on Linux
  or below a drive root on DOS and OS/2. Replacement rejects UNC paths,
  filesystem roots, the working directory and its ancestors.
  A failed cleanup may have deleted some files. It can be retried.

Parent directories must already exist. Copy sources are checked before
modifying the destination and reopened for the actual copy. Keep them
available throughout the write. Sizes and CRC-32 cover the bytes written,
including CRLF in generated text.

After a partial write, inspect the output and remove it before retrying.
Tests must close files and clean up their own additions. Removal tolerates
missing entries and preserves extra files. Leftover entries or a failed
deletion disable further writes and removals on that handle. Successful
removal by `mktree_remove()` keeps an explicit root and deletes an automatic
root. The CLI also removes the empty explicit root after successful cleanup.

## Verification

Call `mktree_verify()` after a successful write. It returns the first
error of this call and appends all observed differences to the error
list. Verification leaves the handle ready for another check or removal.

Each directory is checked before its children. Missing, unexpected and
mistyped branches produce one report each. An interrupted scan retains
earlier findings and skips the rest of that branch. Sibling directories
are still checked. Verification compares explicit dates and times on
all targets and requested attribute bits on DOS and OS/2. A different file
size skips the CRC check. Verification never reopens the original template
or copy sources.

## Functional tests

On Linux, run `make test` (GCC) or `wmake TARGET=LINUX test` (Open Watcom)
from the project root. Both commands build and run the CLI tests.
Use the `functest` target to build without running them.

From the project root on DOS or OS/2, run `wmake TARGET=DOS test` or
`wmake TARGET=OS2 test` respectively. When cross-compiling on Linux,
the same commands build the tests only. Run `build\dos\FUNCTEST.EXE`
or `build\os2\FUNCTEST.EXE` from the project root on the target system.

The tests use `ftbasic`, `ftcopy` and `ftbad` under the target's build directory.
The invalid template test expects a diagnostic on line 3 and checks that
the destination was never created.
If creation fails, the test leaves that destination untouched for inspection.

## Unit tests and coverage

On Linux, use `make unittest` or `wmake TARGET=LINUX unittest`. Both build
and run the suites. GCC uses `fslinux` for Linux filesystem tests.
Watcom Linux uses the same source for `FSTEST.EXE`. Both add a time
conversion suite (`timetest` or `TIMETEST.EXE`).

| GCC command | What it runs |
| --- | --- |
| `make sanitize` | Unit tests with AddressSanitizer and UndefinedBehaviorSanitizer |
| `make MODE=sanitize test example` | CLI tests and integration example with both sanitizers |
| `make coverage` | Unit tests and gcov line and branch reports for the library in `build/coverage` |

Use `make clean` for the GCC build directories or `wmake TARGET=... clean`
with the selected Watcom target. Keep personal files out of build directories.

Unit tests use Unity 2.6.1 as a Git submodule. The normal build and
functional tests do not require it. Run `wmake TARGET=DOS unity` or
`wmake TARGET=OS2 unity` to build Unity separately. The first unit test build
initializes the submodule if needed. For offline builds, run
`git submodule update --init -- tests/unity` before going offline.

Run `wmake TARGET=DOS unittest` or `wmake TARGET=OS2 unittest` on the
target system. On Linux these commands cross-compile the tests. Run
the following executables from the target build directory.

For a forced native rebuild and test run, use
`wmake -a TARGET=OS2 all unittest test` or substitute `TARGET=DOS`.
Each Unity executable returns its failure count. With the default error
handling, a failed suite stops the build before the next executable.
The `example` target runs separately.

- `PATHTEST.EXE` checks drive, relative and UNC path normalization.
- `PARSTEST.EXE` checks parsing and path validation.
- `ERRTEST.EXE` checks diagnostics and error list management.
- `CRCTEST.EXE` checks empty, single-block and incremental CRC-32 calculations.
- `FSTEST.EXE` checks directory scans, replacement and deletion, including
  error handling. It reserves `UTFS` in the working directory.
- `TREETEST.EXE` checks tree lifecycles and file generation. It needs a writable
  working directory and refuses to reuse an existing `UTTREE` directory.
- `VERITEST.EXE` checks verification, repeated scans and partial search
  failures. It reserves `UTVERIFY` in the working directory.

The parser and diagnostics suites use Unity Memory to detect leaks and
inject allocation failures.
