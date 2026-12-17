<!-- Copyright 2026, UNSW
     SPDX-License-Identifier: CC-BY-SA-4.0 -->
# Linux Signal delivery benchmark

Build: `make -C linux-signal-bench` from the repository root.
Run: `./linux-signal-bench/signal-bench RECEIVER_CPU SOURCE_CPU [DURATION_MS] [SAMPLES] [REPEATS]`.

A pinned source thread sends SIGUSR1 to the computing receiver thread using
pthread_kill. The alternate-stack handler drains the sequence journal and
normal signal return resumes computation. The common workload, paired-run
script, timing definitions and limitations are in
[../linux-bench-common/README.md](../linux-bench-common/README.md).
