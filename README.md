# Process Lifecycle Lab

This project is a  Linux process controller written in C. It accepts a child count from 0 through 20, forks children, and calls `./proclab-worker` with exit codes `10 + index`. The parent stores each PID, attempts zombie observation, then collects exit statuses with `waitpid`.

## Build and run

Requires Linux with `/proc`, a C11/POSIX compiler, Make, and the original starter's `Makefile` and `proclab-worker.c`. Save the controller as `proclab.c`. Run from the project root; the worker path is relative to the current directory.

```sh
make
./proclab 0
./proclab 2
```

The zero-child case prints:

```text
DONE spawned=0 reaped=0
```
This is an example of the what to enter + what the expected output should be:

```sh
$ ./proclab 2
SPAWN index=0 pid=1234 exit=10
SPAWN index=1 pid=1235 exit=11
ZOMBIE index=0 pid=1234 name=proclab-worker state=Z
ZOMBIE index=1 pid=1235 name=proclab-worker state=Z
REAP index=0 pid=1234 exit=10
REAP index=1 pid=1235 exit=11
DONE spawned=2 reaped=2
```

Optional checks:
```sh
./proclab abc
./proclab 21
valgrind --leak-check=full --errors-for-leak-kinds=definite ./proclab 5
```

The two invalid inputs return nonzero. Valgrind must be installed separately; the command is a check to run, not a claim of a clean result.

## Architecture

- A `Child` array stores PIDs and expected exit codes in creation order.
- Separate loops spawn children, attempt observation, and reap them. Child execution failures terminate with `_exit(127)`.
- `observe_zombie` uses a monotonic deadline of 2 seconds per child and 5 ms polling intervals. Sleep and wait operations retry on `EINTR`.
- `waitpid` results are decoded with `WIFEXITED` and `WEXITSTATUS`. Event output uses `SPAWN`, `ZOMBIE`, `REAP`, and `DONE` records.

## My implementation vs. starter scaffold

| My implementation | Provided starter |
| --- | --- |
| Child records, fork/exec control flow, process-state reader, polling, reaping, and event sequencing in `proclab.c`. | `proclab-worker.c`, the Makefile, and the argument-handling code identified as provided in the source. |

## Known issues in this revision

- The reader opens `/proc/<pid>/status` but parses the parenthesized-name layout of `/proc/<pid>/stat`.
- The observation caller reverses the success condition, allowing failed observations to produce `ZOMBIE` lines.
- A failed `fork` still falls through into PID recording and the spawned count.
- An exit-code mismatch prints a diagnostic but does not prevent `DONE` and exit status 0.
- The failure label reaps remaining children but does not free the record array or explicitly return nonzero.

Consequently, printed zombie records and a successful return do not establish that the required lifecycle was observed. These issues describe the supplied code; no fixes are implied.
