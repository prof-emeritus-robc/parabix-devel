# FilterByMask modes on an Apple M3 (NEON), 8 CPUs (4 of them performance cores)

Written by `QA/filter_by_mask_perf.py` on 2026-12-25, with LLVM 23 (8 MB of data, 9 runs).
Median count of the cycle counter in the filter kernels per 512 positions of the mask, one
thread.  The counter is a 24 MHz timer, not the CPU clock, so the figures cannot be compared
with the cycles of other platforms.  The two columns "current" are the same mode: their
difference is noise, at most about 2% in nearly every row.  The wall times with 1, 2 and 4
threads are at the end.

## NEON, 1 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 1.02 | 1.01 | 1.02 | 1.05 | 1.12 | 1.12 | 1.12 | 1.13 | 1.14 | 1.13 | 1.26 | 1.01 | 1.02 |
| 1 in 3 kept | 1.03 | 1.01 | 1.03 | 1.06 | 1.14 | 1.16 | 1.14 | 1.16 | 1.15 | 1.20 | 1.33 | 1.07 | 1.04 |
| runs, mean 8 | 1.13 | 1.13 | 1.13 | 1.17 | 1.25 | 1.26 | 1.37 | 1.26 | 1.26 | 1.26 | 1.42 | 1.13 | 1.13 |
| runs, mean 32 | 1.12 | 1.12 | 1.13 | 1.16 | 1.56 | 1.54 | 1.46 | 1.25 | 1.39 | 1.77 | 1.71 | 1.13 | 1.13 |
| runs, mean 128 | 1.16 | 1.16 | 1.16 | 1.15 | 1.08 | 1.04 | 1.04 | 1.15 | 0.96 | 0.95 | 0.97 | 1.16 | 1.17 |
| runs, mean 512 | 0.90 | 0.90 | 0.87 | 0.84 | 0.76 | 0.77 | 0.76 | 0.71 | 0.70 | 0.70 | 0.63 | 0.91 | 0.91 |
| runs, mean 4096 | 0.41 | 0.41 | 0.26 | 0.25 | 0.38 | 0.38 | 0.38 | 0.47 | 0.47 | 0.47 | 0.23 | 0.41 | 0.41 |
| 1 in 100 deleted | 1.20 | 1.20 | 1.20 | 1.17 | 1.28 | 1.47 | 1.41 | 1.35 | 1.51 | 1.66 | 1.73 | 1.20 | 1.20 |
| 1 in 1000 deleted | 0.72 | 0.72 | 0.60 | 0.56 | 0.74 | 0.71 | 0.71 | 1.07 | 0.96 | 0.96 | 0.63 | 0.72 | 0.73 |
| 1 in 10000 deleted | 0.60 | 0.59 | 0.23 | 0.22 | 0.59 | 0.59 | 0.59 | 0.82 | 0.81 | 0.81 | 0.23 | 0.60 | 0.59 |
| 1 in 100 kept | 1.13 | 1.13 | 1.13 | 1.17 | 1.30 | 1.17 | 1.19 | 1.27 | 1.13 | 1.15 | 1.17 | 1.13 | 1.13 |
| 1 in 1000 kept | 0.51 | 0.51 | 0.51 | 0.52 | 0.41 | 0.41 | 0.41 | 0.26 | 0.26 | 0.26 | 0.26 | 0.51 | 0.51 |
| lines, 1 in 10 kept | 0.75 | 0.75 | 0.76 | 0.77 | 0.58 | 0.60 | 0.60 | 0.47 | 0.47 | 0.47 | 0.47 | 0.75 | 0.76 |

## NEON, 8 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 3.72 | 3.72 | 3.73 | 3.71 | 3.81 | 3.85 | 3.85 | 3.86 | 3.85 | 3.85 | 3.95 | 3.73 | 3.74 |
| 1 in 3 kept | 3.74 | 3.74 | 3.73 | 3.73 | 3.81 | 3.86 | 3.86 | 3.86 | 3.87 | 3.86 | 3.95 | 3.75 | 3.75 |
| runs, mean 8 | 3.72 | 3.71 | 3.73 | 3.72 | 3.80 | 3.85 | 3.90 | 3.86 | 3.85 | 3.85 | 3.94 | 3.74 | 3.74 |
| runs, mean 32 | 3.71 | 3.72 | 3.70 | 3.70 | 3.78 | 3.44 | 3.26 | 3.84 | 3.76 | 4.05 | 3.59 | 3.73 | 3.74 |
| runs, mean 128 | 3.50 | 3.50 | 3.51 | 3.42 | 2.77 | 2.67 | 2.71 | 2.56 | 1.88 | 1.87 | 1.87 | 3.51 | 3.57 |
| runs, mean 512 | 2.68 | 2.68 | 2.51 | 2.39 | 2.03 | 2.04 | 2.08 | 1.36 | 1.30 | 1.30 | 1.20 | 2.68 | 2.74 |
| runs, mean 4096 | 1.31 | 1.31 | 0.87 | 0.84 | 1.21 | 1.21 | 1.23 | 1.00 | 1.00 | 1.00 | 0.65 | 1.31 | 1.35 |
| 1 in 100 deleted | 3.42 | 3.41 | 3.42 | 3.28 | 3.47 | 3.32 | 3.12 | 3.58 | 3.59 | 3.69 | 3.54 | 3.41 | 3.52 |
| 1 in 1000 deleted | 2.39 | 2.39 | 1.87 | 1.65 | 2.41 | 2.30 | 2.33 | 2.50 | 2.14 | 2.14 | 1.68 | 2.38 | 2.45 |
| 1 in 10000 deleted | 2.10 | 2.08 | 1.08 | 1.05 | 2.11 | 2.10 | 2.15 | 1.98 | 1.93 | 1.93 | 1.06 | 2.09 | 2.16 |
| 1 in 100 kept | 3.65 | 3.64 | 3.65 | 3.64 | 3.04 | 2.78 | 2.79 | 3.02 | 2.24 | 2.22 | 2.22 | 3.66 | 3.66 |
| 1 in 1000 kept | 1.47 | 1.47 | 1.46 | 1.46 | 1.01 | 1.01 | 1.02 | 0.39 | 0.39 | 0.39 | 0.41 | 1.47 | 1.48 |
| lines, 1 in 10 kept | 2.31 | 2.31 | 2.31 | 2.32 | 1.53 | 1.55 | 1.56 | 0.74 | 0.72 | 0.73 | 0.74 | 2.31 | 2.33 |

## NEON, 21 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift stride | shift block | runs 1 | runs 2 | runs 3 | copy 4 | copy 8 | copy 16 | all | state output | state parallel |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 9.74 | 9.73 | 9.81 | 11.71 | 9.83 | 9.92 | 9.97 | 10.24 | 10.24 | 10.25 | 10.44 | 9.77 | 10.51 |
| 1 in 3 kept | 9.76 | 9.74 | 9.81 | 11.69 | 9.84 | 9.93 | 9.95 | 10.22 | 10.22 | 10.22 | 10.49 | 9.78 | 10.52 |
| runs, mean 8 | 9.76 | 9.74 | 9.83 | 11.72 | 9.83 | 9.90 | 9.87 | 10.26 | 10.23 | 10.28 | 10.46 | 9.76 | 10.51 |
| runs, mean 32 | 9.71 | 9.71 | 9.78 | 11.62 | 9.08 | 7.99 | 7.72 | 10.16 | 9.68 | 9.28 | 8.35 | 9.71 | 10.48 |
| runs, mean 128 | 9.03 | 9.02 | 9.05 | 10.06 | 7.06 | 6.97 | 6.98 | 6.00 | 4.07 | 4.06 | 4.06 | 9.10 | 9.68 |
| runs, mean 512 | 6.90 | 6.91 | 6.38 | 6.68 | 5.40 | 5.47 | 5.50 | 2.90 | 2.73 | 2.73 | 2.51 | 6.95 | 7.42 |
| runs, mean 4096 | 3.63 | 3.62 | 2.19 | 2.35 | 3.40 | 3.41 | 3.43 | 2.14 | 2.13 | 2.13 | 1.45 | 3.65 | 4.02 |
| 1 in 100 deleted | 8.82 | 8.82 | 8.86 | 9.48 | 8.84 | 7.86 | 7.51 | 9.17 | 8.79 | 8.48 | 7.95 | 8.86 | 9.49 |
| 1 in 1000 deleted | 6.60 | 6.61 | 4.67 | 4.20 | 6.64 | 6.41 | 6.41 | 6.15 | 4.54 | 4.56 | 3.69 | 6.60 | 7.15 |
| 1 in 10000 deleted | 6.15 | 6.14 | 2.69 | 2.65 | 6.18 | 6.21 | 6.23 | 4.30 | 4.09 | 4.10 | 2.57 | 6.17 | 6.70 |
| 1 in 100 kept | 9.28 | 9.27 | 9.34 | 10.76 | 7.22 | 6.80 | 6.79 | 7.31 | 4.98 | 4.82 | 4.81 | 9.30 | 9.84 |
| 1 in 1000 kept | 3.69 | 3.68 | 3.73 | 4.42 | 2.46 | 2.53 | 2.54 | 0.68 | 0.68 | 0.68 | 0.67 | 3.70 | 3.93 |
| lines, 1 in 10 kept | 5.88 | 5.90 | 5.94 | 6.95 | 3.93 | 4.05 | 4.06 | 1.38 | 1.34 | 1.33 | 1.32 | 5.93 | 6.34 |

## NEON, bytes: timer ticks per 512 positions

| Mask | current | current (again) | by packs | by runs |
|---|---|---|---|---|
| random, half 1s | 1.45 | 1.45 | 1.14 | 37.22 |
| 1 in 3 kept | 1.41 | 1.39 | 1.13 | 20.52 |
| runs, mean 8 | 1.85 | 1.86 | 1.14 | 13.85 |
| runs, mean 32 | 1.72 | 1.72 | 1.14 | 5.06 |
| runs, mean 128 | 1.50 | 1.49 | 1.13 | 1.32 |
| runs, mean 512 | 1.14 | 1.15 | 1.15 | 0.54 |
| runs, mean 4096 | 0.84 | 0.84 | 1.20 | 0.37 |
| 1 in 100 deleted | 1.46 | 1.48 | 1.17 | 2.89 |
| 1 in 1000 deleted | 1.53 | 1.53 | 1.19 | 0.61 |
| 1 in 10000 deleted | 1.44 | 1.45 | 1.12 | 0.46 |
| 1 in 100 kept | 0.89 | 0.89 | 1.12 | 1.46 |
| 1 in 1000 kept | 0.17 | 0.17 | 1.03 | 0.27 |
| lines, 1 in 10 kept | 0.59 | 0.59 | 1.14 | 0.54 |

## Candidates for the default

Written on 2026-12-26 with only the modes shown, among them shift-copy by stride with run copy,
which was not timed above.

### NEON, 1 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift stride | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|
| random, half 1s | 1.01 | 1.01 | 1.01 | 1.15 | 1.15 |
| 1 in 3 kept | 1.01 | 1.01 | 1.01 | 1.15 | 1.15 |
| runs, mean 8 | 1.01 | 1.01 | 1.02 | 1.16 | 1.15 |
| runs, mean 32 | 1.01 | 1.01 | 1.02 | 1.28 | 1.28 |
| runs, mean 128 | 1.05 | 1.05 | 1.05 | 0.87 | 0.86 |
| runs, mean 512 | 0.81 | 0.81 | 0.78 | 0.57 | 0.57 |
| runs, mean 4096 | 0.37 | 0.37 | 0.24 | 0.21 | 0.21 |
| 1 in 100 deleted | 1.09 | 1.08 | 1.08 | 1.38 | 1.38 |
| 1 in 1000 deleted | 0.65 | 0.64 | 0.52 | 0.56 | 0.56 |
| 1 in 10000 deleted | 0.54 | 0.53 | 0.21 | 0.21 | 0.21 |
| 1 in 100 kept | 0.97 | 0.97 | 0.97 | 0.98 | 0.98 |
| 1 in 1000 kept | 0.47 | 0.47 | 0.47 | 0.24 | 0.24 |
| lines, 1 in 10 kept | 0.69 | 0.69 | 0.70 | 0.43 | 0.44 |

### NEON, 2 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift stride | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|
| random, half 1s | 1.37 | 1.37 | 1.37 | 1.48 | 1.49 |
| 1 in 3 kept | 1.36 | 1.36 | 1.36 | 1.48 | 1.48 |
| runs, mean 8 | 1.37 | 1.37 | 1.37 | 1.48 | 1.48 |
| runs, mean 32 | 1.37 | 1.37 | 1.37 | 1.56 | 1.55 |
| runs, mean 128 | 1.34 | 1.34 | 1.34 | 0.95 | 0.95 |
| runs, mean 512 | 1.02 | 1.01 | 0.96 | 0.63 | 0.63 |
| runs, mean 4096 | 0.46 | 0.46 | 0.31 | 0.26 | 0.25 |
| 1 in 100 deleted | 1.35 | 1.35 | 1.35 | 1.58 | 1.59 |
| 1 in 1000 deleted | 0.81 | 0.81 | 0.66 | 0.68 | 0.68 |
| 1 in 10000 deleted | 0.67 | 0.66 | 0.31 | 0.32 | 0.32 |
| 1 in 100 kept | 1.28 | 1.28 | 1.28 | 1.06 | 1.06 |
| 1 in 1000 kept | 0.58 | 0.58 | 0.59 | 0.25 | 0.25 |
| lines, 1 in 10 kept | 0.88 | 0.88 | 0.88 | 0.45 | 0.45 |

### NEON, 4 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift stride | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|
| random, half 1s | 2.00 | 2.00 | 2.00 | 2.11 | 2.30 |
| 1 in 3 kept | 1.99 | 2.02 | 2.02 | 2.15 | 2.29 |
| runs, mean 8 | 2.00 | 2.01 | 1.98 | 2.12 | 2.29 |
| runs, mean 32 | 2.00 | 2.00 | 1.99 | 2.13 | 2.20 |
| runs, mean 128 | 1.93 | 1.92 | 1.92 | 1.16 | 1.16 |
| runs, mean 512 | 1.42 | 1.42 | 1.37 | 0.76 | 0.76 |
| runs, mean 4096 | 0.66 | 0.66 | 0.45 | 0.35 | 0.35 |
| 1 in 100 deleted | 1.91 | 1.91 | 1.91 | 2.08 | 2.21 |
| 1 in 1000 deleted | 1.20 | 1.20 | 0.99 | 0.93 | 0.93 |
| 1 in 10000 deleted | 1.01 | 1.01 | 0.52 | 0.51 | 0.51 |
| 1 in 100 kept | 1.85 | 1.85 | 1.86 | 1.31 | 1.32 |
| 1 in 1000 kept | 0.82 | 0.81 | 0.83 | 0.28 | 0.28 |
| lines, 1 in 10 kept | 1.26 | 1.26 | 1.26 | 0.51 | 0.51 |

### NEON, 8 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift stride | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|
| random, half 1s | 3.66 | 3.67 | 3.69 | 3.86 | 3.93 |
| 1 in 3 kept | 3.62 | 3.62 | 3.64 | 3.83 | 3.91 |
| runs, mean 8 | 3.68 | 3.69 | 3.70 | 3.87 | 3.95 |
| runs, mean 32 | 3.69 | 3.68 | 3.66 | 3.76 | 3.52 |
| runs, mean 128 | 3.44 | 3.44 | 3.43 | 1.72 | 1.73 |
| runs, mean 512 | 2.55 | 2.53 | 2.37 | 1.10 | 1.11 |
| runs, mean 4096 | 1.23 | 1.23 | 0.81 | 0.59 | 0.58 |
| 1 in 100 deleted | 3.40 | 3.40 | 3.43 | 3.59 | 3.61 |
| 1 in 1000 deleted | 2.30 | 2.33 | 1.81 | 1.64 | 1.63 |
| 1 in 10000 deleted | 2.01 | 2.03 | 1.06 | 1.02 | 1.02 |
| 1 in 100 kept | 3.52 | 3.51 | 3.49 | 2.12 | 2.14 |
| 1 in 1000 kept | 1.42 | 1.43 | 1.43 | 0.37 | 0.37 |
| lines, 1 in 10 kept | 2.24 | 2.22 | 2.22 | 0.67 | 0.67 |

### NEON, 21 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift stride | stride+copy | stride+copy+runs |
|---|---|---|---|---|---|
| random, half 1s | 9.66 | 9.63 | 9.71 | 9.99 | 10.14 |
| 1 in 3 kept | 9.64 | 9.66 | 9.70 | 9.97 | 10.09 |
| runs, mean 8 | 9.67 | 9.66 | 9.74 | 10.03 | 10.09 |
| runs, mean 32 | 9.65 | 9.65 | 9.73 | 9.45 | 8.35 |
| runs, mean 128 | 9.00 | 8.99 | 8.98 | 4.05 | 4.05 |
| runs, mean 512 | 6.79 | 6.75 | 6.30 | 2.48 | 2.41 |
| runs, mean 4096 | 3.62 | 3.62 | 2.18 | 1.44 | 1.45 |
| 1 in 100 deleted | 8.82 | 8.73 | 8.82 | 8.61 | 8.18 |
| 1 in 1000 deleted | 6.56 | 6.57 | 4.65 | 3.68 | 3.67 |
| 1 in 10000 deleted | 6.14 | 6.14 | 2.70 | 2.59 | 2.58 |
| 1 in 100 kept | 9.29 | 9.28 | 9.34 | 4.92 | 4.80 |
| 1 in 1000 kept | 3.67 | 3.68 | 3.72 | 0.67 | 0.67 |
| lines, 1 in 10 kept | 5.88 | 5.86 | 5.95 | 1.32 | 1.32 |

## Threads

Written with `--threads=1,2,4 --size=64000000`: the least wall time of 9 whole runs, in ms.
A column gives the state of the filter (`-filter-state`) and the number of threads.  The times
include start-up and writing the output, so they understate changes in the filter itself.

## NEON, 1 bit streams, threads: wall ms

| Mask | kernel, 1 | output, 1 | parallel, 1 | kernel, 2 | output, 2 | parallel, 2 | kernel, 4 | output, 4 | parallel, 4 |
|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 54.3 | 54.9 | 55.0 | 38.7 | 38.9 | 39.2 | 40.7 | 41.4 | 41.1 |
| 1 in 3 kept | 52.5 | 52.9 | 53.0 | 36.9 | 37.5 | 37.6 | 38.3 | 37.0 | 39.0 |
| runs, mean 8 | 54.5 | 55.9 | 55.7 | 39.1 | 39.0 | 39.1 | 42.3 | 41.4 | 41.8 |
| runs, mean 32 | 54.7 | 55.3 | 55.8 | 38.9 | 39.2 | 39.1 | 42.1 | 41.7 | 41.6 |
| runs, mean 128 | 55.3 | 56.1 | 55.6 | 39.4 | 39.4 | 39.4 | 42.3 | 41.8 | 42.0 |
| runs, mean 512 | 53.8 | 53.9 | 54.6 | 38.3 | 38.6 | 38.4 | 42.8 | 41.7 | 42.1 |
| runs, mean 4096 | 51.0 | 51.3 | 51.6 | 37.2 | 37.3 | 37.6 | 42.8 | 41.8 | 41.9 |
| 1 in 100 deleted | 60.3 | 61.5 | 61.7 | 48.4 | 48.0 | 48.8 | 63.4 | 63.6 | 63.1 |
| 1 in 1000 deleted | 58.4 | 60.0 | 59.8 | 49.7 | 49.6 | 50.3 | 64.7 | 66.0 | 65.3 |
| 1 in 10000 deleted | 57.7 | 60.1 | 59.3 | 50.5 | 51.2 | 51.1 | 65.6 | 66.4 | 66.7 |
| 1 in 100 kept | 48.8 | 49.7 | 50.3 | 35.1 | 34.5 | 35.5 | 28.1 | 27.9 | 27.7 |
| 1 in 1000 kept | 43.3 | 42.9 | 43.3 | 32.8 | 32.3 | 32.4 | 26.9 | 26.4 | 26.6 |
| lines, 1 in 10 kept | 50.4 | 50.8 | 50.4 | 37.0 | 37.4 | 36.9 | 31.6 | 32.9 | 33.7 |

## NEON, 8 bit streams, threads: wall ms

| Mask | kernel, 1 | output, 1 | parallel, 1 | kernel, 2 | output, 2 | parallel, 2 | kernel, 4 | output, 4 | parallel, 4 |
|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 72.9 | 74.9 | 74.8 | 49.5 | 50.1 | 49.3 | 55.4 | 53.3 | 47.0 |
| 1 in 3 kept | 71.3 | 71.0 | 71.5 | 47.8 | 48.0 | 47.9 | 42.1 | 41.6 | 42.0 |
| runs, mean 8 | 73.4 | 74.2 | 75.1 | 49.3 | 49.5 | 49.5 | 54.1 | 53.0 | 47.1 |
| runs, mean 32 | 73.0 | 74.9 | 75.1 | 49.2 | 49.9 | 50.2 | 52.1 | 50.1 | 47.3 |
| runs, mean 128 | 72.2 | 73.8 | 74.6 | 49.2 | 48.8 | 49.5 | 53.5 | 52.2 | 46.4 |
| runs, mean 512 | 68.1 | 68.3 | 69.7 | 46.9 | 46.6 | 46.8 | 48.6 | 47.5 | 46.4 |
| runs, mean 4096 | 60.8 | 61.7 | 62.1 | 43.6 | 43.7 | 43.9 | 48.0 | 46.3 | 46.0 |
| 1 in 100 deleted | 78.1 | 78.8 | 79.9 | 56.5 | 57.1 | 57.2 | 65.0 | 65.9 | 67.3 |
| 1 in 1000 deleted | 73.3 | 73.8 | 75.2 | 58.7 | 57.7 | 59.2 | 70.2 | 69.4 | 70.1 |
| 1 in 10000 deleted | 72.8 | 73.1 | 73.8 | 60.0 | 57.7 | 56.6 | 70.4 | 69.7 | 70.2 |
| 1 in 100 kept | 63.2 | 63.4 | 63.8 | 43.9 | 44.4 | 44.1 | 38.0 | 37.8 | 31.7 |
| 1 in 1000 kept | 50.1 | 50.0 | 50.2 | 36.0 | 36.1 | 36.3 | 29.1 | 28.1 | 29.0 |
| lines, 1 in 10 kept | 61.1 | 60.4 | 61.2 | 42.3 | 42.3 | 42.5 | 35.7 | 35.5 | 35.0 |

## NEON, 21 bit streams, threads: wall ms

| Mask | kernel, 1 | output, 1 | parallel, 1 | kernel, 2 | output, 2 | parallel, 2 | kernel, 4 | output, 4 | parallel, 4 |
|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 106.9 | 108.7 | 113.0 | 77.9 | 78.6 | 70.1 | 73.9 | 76.5 | 55.1 |
| 1 in 3 kept | 104.2 | 105.3 | 109.6 | 76.1 | 77.2 | 66.7 | 73.1 | 75.1 | 43.9 |
| runs, mean 8 | 106.7 | 108.6 | 112.9 | 78.6 | 79.7 | 69.8 | 75.4 | 78.6 | 54.3 |
| runs, mean 32 | 106.7 | 108.4 | 113.3 | 78.5 | 78.3 | 69.2 | 76.2 | 79.1 | 54.0 |
| runs, mean 128 | 102.4 | 104.7 | 108.5 | 74.5 | 75.0 | 67.0 | 73.2 | 77.0 | 56.4 |
| runs, mean 512 | 91.0 | 93.6 | 96.2 | 62.0 | 61.7 | 60.2 | 59.3 | 60.0 | 51.0 |
| runs, mean 4096 | 74.7 | 78.0 | 78.6 | 52.3 | 52.7 | 52.9 | 49.0 | 49.4 | 50.9 |
| 1 in 100 deleted | 108.9 | 109.7 | 113.2 | 77.2 | 77.2 | 73.0 | 77.8 | 77.3 | 71.5 |
| 1 in 1000 deleted | 96.2 | 97.6 | 100.5 | 64.0 | 64.4 | 67.6 | 76.9 | 76.1 | 73.0 |
| 1 in 10000 deleted | 92.2 | 94.9 | 97.9 | 63.8 | 64.2 | 68.8 | 75.6 | 74.6 | 72.4 |
| 1 in 100 kept | 96.0 | 94.6 | 97.5 | 71.1 | 70.8 | 61.8 | 73.4 | 76.6 | 41.6 |
| 1 in 1000 kept | 64.9 | 63.6 | 65.0 | 43.5 | 43.2 | 43.7 | 40.3 | 41.7 | 32.8 |
| lines, 1 in 10 kept | 80.8 | 82.0 | 84.1 | 54.8 | 54.1 | 53.0 | 51.3 | 53.3 | 40.0 |

## Windows, with a stride of one block

Written on 2026-12-26 with the default size and repeats, after the bit-stream kernel was rebuilt on
`MultiStrideKernel`.  Modes from "window+copy" on have shift-copy by window and run copy of at most
8 runs in 512 positions; "recheck 3" and "recheck 7" leave out the count of runs for so many windows after one
with too many, and the last three columns have a recheck of 3.  Windows are of 2048 positions unless
the column says otherwise.  The two columns "current" differ by at most about 2%.  An earlier run on
that day, just after a build, was about 2.5 times slower in most rows and is left out.

### NEON, 1 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | recheck 7 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 1.13 | 1.13 | 1.13 | 1.26 | 1.16 | 1.15 | 1.17 | 1.16 | 1.16 |
| 1 in 3 kept | 1.13 | 1.14 | 1.14 | 1.26 | 1.18 | 1.15 | 1.17 | 1.17 | 1.18 |
| runs, mean 8 | 1.13 | 1.13 | 1.14 | 1.26 | 1.18 | 1.16 | 1.18 | 1.17 | 1.18 |
| runs, mean 32 | 1.14 | 1.14 | 1.14 | 1.29 | 1.18 | 1.16 | 1.23 | 1.20 | 1.17 |
| runs, mean 128 | 1.18 | 1.18 | 1.18 | 0.85 | 0.85 | 0.84 | 1.05 | 0.92 | 0.80 |
| runs, mean 512 | 0.77 | 0.77 | 0.79 | 0.65 | 0.64 | 0.64 | 0.71 | 0.68 | 0.61 |
| runs, mean 4096 | 0.40 | 0.41 | 0.30 | 0.35 | 0.35 | 0.35 | 0.26 | 0.29 | 0.41 |
| 1 in 100 deleted | 1.26 | 1.27 | 1.28 | 1.40 | 1.27 | 1.25 | 1.35 | 1.30 | 1.27 |
| 1 in 1000 deleted | 0.78 | 0.78 | 0.75 | 0.84 | 0.83 | 0.82 | 0.68 | 0.77 | 0.85 |
| 1 in 10000 deleted | 0.63 | 0.63 | 0.29 | 0.32 | 0.32 | 0.32 | 0.26 | 0.27 | 0.40 |
| 1 in 100 kept | 1.07 | 1.07 | 1.09 | 1.00 | 0.98 | 1.00 | 1.19 | 1.07 | 0.95 |
| 1 in 1000 kept | 0.29 | 0.29 | 0.30 | 0.32 | 0.32 | 0.32 | 0.32 | 0.32 | 0.31 |
| lines, 1 in 10 kept | 0.54 | 0.53 | 0.54 | 0.45 | 0.44 | 0.44 | 0.53 | 0.49 | 0.41 |

### NEON, 8 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | recheck 7 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 3.70 | 3.70 | 3.72 | 3.81 | 3.77 | 3.75 | 3.77 | 3.77 | 3.76 |
| 1 in 3 kept | 3.69 | 3.70 | 3.72 | 3.83 | 3.78 | 3.75 | 3.79 | 3.77 | 3.75 |
| runs, mean 8 | 3.71 | 3.68 | 3.73 | 3.82 | 3.74 | 3.74 | 3.79 | 3.76 | 3.75 |
| runs, mean 32 | 3.68 | 3.66 | 3.68 | 3.75 | 3.75 | 3.70 | 3.75 | 3.72 | 3.74 |
| runs, mean 128 | 3.09 | 3.09 | 3.10 | 1.81 | 1.80 | 1.81 | 1.98 | 1.88 | 1.77 |
| runs, mean 512 | 1.99 | 1.99 | 1.92 | 1.24 | 1.23 | 1.23 | 1.29 | 1.25 | 1.20 |
| runs, mean 4096 | 1.16 | 1.15 | 0.88 | 0.80 | 0.81 | 0.81 | 0.69 | 0.74 | 0.89 |
| 1 in 100 deleted | 3.49 | 3.47 | 3.49 | 3.56 | 3.54 | 3.52 | 3.59 | 3.53 | 3.52 |
| 1 in 1000 deleted | 2.33 | 2.32 | 2.22 | 1.96 | 1.94 | 1.95 | 1.74 | 1.86 | 1.99 |
| 1 in 10000 deleted | 2.00 | 2.00 | 1.25 | 1.19 | 1.20 | 1.19 | 1.12 | 1.13 | 1.31 |
| 1 in 100 kept | 2.89 | 2.90 | 2.91 | 2.16 | 2.18 | 2.19 | 2.45 | 2.29 | 2.13 |
| 1 in 1000 kept | 0.60 | 0.60 | 0.61 | 0.43 | 0.42 | 0.42 | 0.47 | 0.45 | 0.41 |
| lines, 1 in 10 kept | 1.23 | 1.24 | 1.22 | 0.69 | 0.69 | 0.68 | 0.82 | 0.73 | 0.65 |

### NEON, 21 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | shift window | window+copy | recheck 3 | recheck 7 | window 512 | window 1024 | window 4096 |
|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 9.97 | 10.01 | 9.96 | 10.05 | 10.07 | 10.05 | 10.07 | 10.02 | 10.00 |
| 1 in 3 kept | 9.98 | 10.00 | 9.98 | 10.10 | 10.09 | 10.03 | 10.10 | 10.08 | 10.10 |
| runs, mean 8 | 9.94 | 9.94 | 9.97 | 10.10 | 10.04 | 10.07 | 10.07 | 10.06 | 10.08 |
| runs, mean 32 | 9.91 | 9.87 | 9.87 | 9.87 | 9.97 | 9.89 | 9.80 | 9.86 | 9.92 |
| runs, mean 128 | 7.73 | 7.74 | 7.74 | 4.17 | 4.14 | 4.18 | 4.32 | 4.21 | 4.13 |
| runs, mean 512 | 4.91 | 4.90 | 4.89 | 2.73 | 2.74 | 2.75 | 2.63 | 2.69 | 2.72 |
| runs, mean 4096 | 3.18 | 3.19 | 2.23 | 1.73 | 1.74 | 1.72 | 1.52 | 1.59 | 1.92 |
| 1 in 100 deleted | 9.08 | 9.08 | 9.08 | 8.93 | 9.07 | 9.11 | 8.94 | 9.03 | 9.08 |
| 1 in 1000 deleted | 6.48 | 6.48 | 6.13 | 4.53 | 4.50 | 4.53 | 3.87 | 4.21 | 4.66 |
| 1 in 10000 deleted | 5.90 | 5.92 | 3.21 | 2.82 | 2.84 | 2.82 | 2.65 | 2.70 | 3.08 |
| 1 in 100 kept | 7.26 | 7.24 | 7.24 | 5.00 | 5.00 | 5.04 | 5.56 | 5.19 | 4.93 |
| 1 in 1000 kept | 1.31 | 1.32 | 1.33 | 0.69 | 0.68 | 0.68 | 0.73 | 0.70 | 0.67 |
| lines, 1 in 10 kept | 2.90 | 2.90 | 2.92 | 1.31 | 1.30 | 1.32 | 1.42 | 1.34 | 1.29 |

## Shift-copied parts, and unrolling

Written later on 2026-12-26 at `b14ff15`, with the default size and repeats.  "recheck 3" is run copy
of at most 8 runs in 512 positions with shift-copy by window and a recheck of 3; "parts" adds the
shift-copy of stretches of all 1s of at least 512 positions in windows with few runs.  The options for
unrolling have been removed since.  The reference took 3.61 to 3.74 in every row, so the machine was
steady.

### NEON, 1 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | recheck 3 | window 512 | parts | parts 4096 | unroll small | unroll all | parts+unroll small | parts+unroll all | reference |
|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 1.15 | 1.14 | 1.19 | 1.20 | 1.20 | 1.19 | 1.14 | 1.13 | 1.18 | 1.19 | 3.72 |
| 1 in 3 kept | 1.14 | 1.15 | 1.18 | 1.19 | 1.19 | 1.21 | 1.14 | 1.13 | 1.19 | 1.18 | 3.71 |
| runs, mean 8 | 1.14 | 1.14 | 1.19 | 1.20 | 1.20 | 1.20 | 1.13 | 1.15 | 1.19 | 1.18 | 3.72 |
| runs, mean 32 | 1.16 | 1.16 | 1.20 | 1.27 | 1.21 | 1.21 | 1.14 | 1.15 | 1.20 | 1.20 | 3.70 |
| runs, mean 128 | 1.22 | 1.23 | 0.85 | 1.07 | 0.96 | 0.92 | 1.20 | 1.16 | 0.95 | 0.95 | 3.72 |
| runs, mean 512 | 0.82 | 0.82 | 0.65 | 0.72 | 0.70 | 0.67 | 0.77 | 0.77 | 0.69 | 0.69 | 3.73 |
| runs, mean 4096 | 0.42 | 0.41 | 0.35 | 0.26 | 0.33 | 0.36 | 0.40 | 0.40 | 0.31 | 0.31 | 3.72 |
| 1 in 100 deleted | 1.30 | 1.31 | 1.37 | 1.41 | 1.38 | 1.34 | 1.28 | 1.24 | 1.34 | 1.31 | 3.74 |
| 1 in 1000 deleted | 0.80 | 0.80 | 0.83 | 0.70 | 0.73 | 0.72 | 0.78 | 0.78 | 0.73 | 0.73 | 3.72 |
| 1 in 10000 deleted | 0.64 | 0.64 | 0.32 | 0.27 | 0.29 | 0.31 | 0.63 | 0.65 | 0.28 | 0.28 | 3.72 |
| 1 in 100 kept | 1.09 | 1.10 | 1.00 | 1.21 | 1.02 | 0.97 | 1.07 | 1.07 | 1.02 | 1.01 | 3.72 |
| 1 in 1000 kept | 0.31 | 0.30 | 0.32 | 0.33 | 0.34 | 0.33 | 0.29 | 0.28 | 0.34 | 0.33 | 3.70 |
| lines, 1 in 10 kept | 0.57 | 0.56 | 0.45 | 0.54 | 0.48 | 0.44 | 0.54 | 0.53 | 0.47 | 0.47 | 3.71 |

### NEON, 8 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | recheck 3 | window 512 | parts | parts 4096 | unroll small | unroll all | parts+unroll small | parts+unroll all | reference |
|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 3.74 | 3.73 | 3.77 | 3.76 | 3.76 | 3.77 | 3.68 | 3.69 | 3.78 | 3.80 | 3.70 |
| 1 in 3 kept | 3.72 | 3.70 | 3.77 | 3.71 | 3.70 | 3.70 | 3.63 | 3.66 | 3.69 | 3.72 | 3.69 |
| runs, mean 8 | 3.61 | 3.62 | 3.67 | 3.70 | 3.68 | 3.68 | 3.59 | 3.64 | 3.67 | 3.70 | 3.62 |
| runs, mean 32 | 3.59 | 3.59 | 3.65 | 3.66 | 3.65 | 3.65 | 3.57 | 3.61 | 3.65 | 3.68 | 3.61 |
| runs, mean 128 | 3.04 | 3.04 | 1.77 | 1.94 | 1.89 | 1.86 | 3.02 | 3.06 | 1.87 | 1.87 | 3.61 |
| runs, mean 512 | 1.89 | 1.89 | 1.21 | 1.26 | 1.22 | 1.19 | 1.87 | 1.96 | 1.21 | 1.22 | 3.62 |
| runs, mean 4096 | 1.13 | 1.12 | 0.78 | 0.68 | 0.75 | 0.77 | 1.12 | 1.17 | 0.72 | 0.72 | 3.62 |
| 1 in 100 deleted | 3.41 | 3.41 | 3.45 | 3.48 | 3.46 | 3.44 | 3.36 | 3.41 | 3.45 | 3.49 | 3.62 |
| 1 in 1000 deleted | 2.30 | 2.31 | 1.94 | 1.75 | 1.72 | 1.70 | 2.32 | 2.37 | 1.70 | 1.73 | 3.62 |
| 1 in 10000 deleted | 2.02 | 2.02 | 1.19 | 1.11 | 1.11 | 1.14 | 2.00 | 2.09 | 1.07 | 1.07 | 3.62 |
| 1 in 100 kept | 2.88 | 2.87 | 2.13 | 2.39 | 2.16 | 2.13 | 2.84 | 2.91 | 2.15 | 2.15 | 3.61 |
| 1 in 1000 kept | 0.58 | 0.58 | 0.41 | 0.43 | 0.43 | 0.42 | 0.58 | 0.59 | 0.42 | 0.43 | 3.61 |
| lines, 1 in 10 kept | 1.20 | 1.20 | 0.66 | 0.79 | 0.70 | 0.68 | 1.20 | 1.23 | 0.68 | 0.69 | 3.62 |

### NEON, 21 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | recheck 3 | window 512 | parts | parts 4096 | unroll small | unroll all | parts+unroll small | parts+unroll all | reference |
|---|---|---|---|---|---|---|---|---|---|---|---|
| random, half 1s | 9.61 | 9.59 | 9.61 | 9.62 | 9.66 | 9.66 | 9.56 | 9.84 | 9.63 | 9.99 | 3.61 |
| 1 in 3 kept | 9.61 | 9.59 | 9.62 | 9.62 | 9.67 | 9.67 | 9.56 | 9.83 | 9.62 | 9.94 | 3.61 |
| runs, mean 8 | 9.60 | 9.60 | 9.60 | 9.62 | 9.67 | 9.67 | 9.56 | 9.84 | 9.63 | 10.00 | 3.62 |
| runs, mean 32 | 9.50 | 9.49 | 9.50 | 9.35 | 9.55 | 9.55 | 9.47 | 9.73 | 9.50 | 9.86 | 3.61 |
| runs, mean 128 | 7.64 | 7.60 | 4.00 | 4.14 | 4.04 | 4.01 | 7.60 | 7.76 | 4.13 | 4.14 | 3.61 |
| runs, mean 512 | 4.81 | 4.79 | 2.65 | 2.56 | 2.46 | 2.41 | 4.78 | 4.96 | 2.47 | 2.48 | 3.62 |
| runs, mean 4096 | 3.13 | 3.12 | 1.69 | 1.49 | 1.53 | 1.55 | 3.11 | 3.30 | 1.51 | 1.52 | 3.62 |
| 1 in 100 deleted | 8.74 | 8.74 | 8.69 | 8.58 | 8.73 | 8.73 | 8.67 | 8.95 | 8.69 | 9.01 | 3.62 |
| 1 in 1000 deleted | 6.43 | 6.43 | 4.30 | 3.74 | 3.57 | 3.53 | 6.39 | 6.71 | 3.60 | 3.63 | 3.62 |
| 1 in 10000 deleted | 5.86 | 5.89 | 2.75 | 2.59 | 2.57 | 2.59 | 5.85 | 6.25 | 2.54 | 2.55 | 3.62 |
| 1 in 100 kept | 7.06 | 7.05 | 4.77 | 5.33 | 4.76 | 4.68 | 7.01 | 7.19 | 4.88 | 4.88 | 3.62 |
| 1 in 1000 kept | 1.27 | 1.26 | 0.65 | 0.70 | 0.68 | 0.67 | 1.26 | 1.28 | 0.67 | 0.68 | 3.62 |
| lines, 1 in 10 kept | 2.86 | 2.87 | 1.27 | 1.37 | 1.29 | 1.28 | 2.85 | 2.91 | 1.29 | 1.31 | 3.62 |

## The join of the fields by words

Written on 2026-12-26 at `8345b3841`, with the default size and repeats and `--masks tools`.  "current"
has none of the optional modes and joins the fields in vectors; the other two are the defaults with one
and the other join.  The reference took 3.65 to 3.66 in every row, so the machine was steady.

### NEON, 1 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | default vector | default words | reference |
|---|---|---|---|---|---|
| lines, 1 in 10 kept | 0.53 | 0.52 | 0.53 | 0.50 | 3.65 |
| UTF-8, French | 1.13 | 1.13 | 1.14 | 0.69 | 3.65 |
| UTF-8, Greek | 1.12 | 1.12 | 1.12 | 0.70 | 3.65 |
| UTF-8, Chinese | 1.12 | 1.12 | 1.13 | 0.69 | 3.65 |
| errors, 3 in all | 0.60 | 0.60 | 0.17 | 0.17 | 3.65 |
| lines, 1 in 100 kept | 0.13 | 0.13 | 0.13 | 0.13 | 3.65 |
| strings, 1 in 40 deleted | 1.15 | 1.15 | 1.15 | 0.69 | 3.66 |
| strings, 1 in 400 deleted | 0.99 | 0.99 | 1.00 | 0.69 | 3.66 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | +0.00 | +0.01 (errors, 3 in all) | -0.00 (strings, 1 in 400 deleted) |
| default vector | -0.05 | +0.02 (strings, 1 in 400 deleted) | -0.43 (errors, 3 in all) |
| default words | -0.31 | -0.00 (lines, 1 in 100 kept) | -0.46 (strings, 1 in 40 deleted) |

### NEON, 2 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | default vector | default words | reference |
|---|---|---|---|---|---|
| lines, 1 in 10 kept | 0.61 | 0.61 | 0.62 | 0.55 | 3.66 |
| UTF-8, French | 1.51 | 1.51 | 1.53 | 0.92 | 3.66 |
| UTF-8, Greek | 1.50 | 1.49 | 1.50 | 0.91 | 3.65 |
| UTF-8, Chinese | 1.49 | 1.49 | 1.50 | 0.91 | 3.66 |
| errors, 3 in all | 0.80 | 0.80 | 0.27 | 0.28 | 3.65 |
| lines, 1 in 100 kept | 0.14 | 0.14 | 0.14 | 0.13 | 3.66 |
| strings, 1 in 40 deleted | 1.51 | 1.51 | 1.52 | 0.92 | 3.66 |
| strings, 1 in 400 deleted | 1.24 | 1.25 | 1.24 | 0.91 | 3.65 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | +0.00 | +0.01 (strings, 1 in 400 deleted) | -0.01 (UTF-8, Greek) |
| default vector | -0.06 | +0.02 (UTF-8, French) | -0.53 (errors, 3 in all) |
| default words | -0.41 | -0.01 (lines, 1 in 100 kept) | -0.59 (UTF-8, French) |

### NEON, 4 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | default vector | default words | reference |
|---|---|---|---|---|---|
| lines, 1 in 10 kept | 0.80 | 0.80 | 0.80 | 0.69 | 3.66 |
| UTF-8, French | 2.31 | 2.31 | 2.32 | 1.37 | 3.66 |
| UTF-8, Greek | 2.31 | 2.30 | 2.29 | 1.36 | 3.66 |
| UTF-8, Chinese | 2.27 | 2.25 | 2.26 | 1.35 | 3.66 |
| errors, 3 in all | 1.22 | 1.22 | 0.49 | 0.49 | 3.65 |
| lines, 1 in 100 kept | 0.16 | 0.16 | 0.16 | 0.15 | 3.66 |
| strings, 1 in 40 deleted | 2.28 | 2.29 | 2.29 | 1.37 | 3.65 |
| strings, 1 in 400 deleted | 1.77 | 1.75 | 1.74 | 1.37 | 3.65 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -0.00 | +0.01 (strings, 1 in 40 deleted) | -0.02 (strings, 1 in 400 deleted) |
| default vector | -0.10 | +0.01 (strings, 1 in 40 deleted) | -0.73 (errors, 3 in all) |
| default words | -0.62 | -0.01 (lines, 1 in 100 kept) | -0.94 (UTF-8, French) |

### NEON, 8 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | default vector | default words | reference |
|---|---|---|---|---|---|
| lines, 1 in 10 kept | 1.21 | 1.22 | 0.67 | 0.67 | 3.65 |
| UTF-8, French | 3.59 | 3.59 | 3.65 | 2.54 | 3.65 |
| UTF-8, Greek | 3.59 | 3.59 | 3.65 | 2.56 | 3.66 |
| UTF-8, Chinese | 3.60 | 3.60 | 3.66 | 2.58 | 3.66 |
| errors, 3 in all | 1.95 | 1.95 | 0.99 | 0.99 | 3.65 |
| lines, 1 in 100 kept | 0.21 | 0.21 | 0.22 | 0.22 | 3.66 |
| strings, 1 in 40 deleted | 3.57 | 3.56 | 3.65 | 2.52 | 3.65 |
| strings, 1 in 400 deleted | 2.71 | 2.72 | 2.24 | 2.24 | 3.66 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -0.00 | +0.01 (lines, 1 in 10 kept) | -0.01 (strings, 1 in 40 deleted) |
| default vector | -0.21 | +0.07 (strings, 1 in 40 deleted) | -0.96 (errors, 3 in all) |
| default words | -0.77 | +0.01 (lines, 1 in 100 kept) | -1.06 (UTF-8, French) |

### NEON, 21 bit streams: timer ticks per 512 positions

| Mask | current | current (again) | default vector | default words | reference |
|---|---|---|---|---|---|
| lines, 1 in 10 kept | 2.87 | 2.88 | 1.29 | 1.29 | 3.66 |
| UTF-8, French | 9.59 | 9.57 | 9.62 | 6.60 | 3.65 |
| UTF-8, Greek | 9.59 | 9.60 | 9.63 | 6.69 | 3.66 |
| UTF-8, Chinese | 9.59 | 9.58 | 9.63 | 6.68 | 3.65 |
| errors, 3 in all | 5.80 | 5.81 | 2.42 | 2.41 | 3.65 |
| lines, 1 in 100 kept | 0.40 | 0.39 | 0.29 | 0.30 | 3.65 |
| strings, 1 in 40 deleted | 9.47 | 9.45 | 9.51 | 6.57 | 3.65 |
| strings, 1 in 400 deleted | 7.09 | 7.09 | 4.81 | 4.82 | 3.65 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -0.00 | +0.01 (errors, 3 in all) | -0.02 (strings, 1 in 40 deleted) |
| default vector | -0.90 | +0.04 (strings, 1 in 40 deleted) | -3.38 (errors, 3 in all) |
| default words | -2.38 | -0.10 (lines, 1 in 100 kept) | -3.39 (errors, 3 in all) |

## The settings for few and for many streams

Written on 2026-12-26 at `df4d46b07`, with the default size and repeats.  "few" is shift-copy by window
only, and "many" the default for 8 streams and more, both with the join by words.  The reference took
2.48 to 2.58 in every row, so the machine was steady.

### NEON, 1 bit streams: timer ticks per 512 positions

| Mask | few | many | default vector | reference |
|---|---|---|---|---|
| random, half 1s | 0.65 | 0.70 | 1.09 | 2.52 |
| 1 in 3 kept | 0.66 | 0.70 | 1.08 | 2.52 |
| runs, mean 8 | 0.67 | 0.71 | 1.09 | 2.53 |
| runs, mean 32 | 0.78 | 0.81 | 1.11 | 2.53 |
| runs, mean 128 | 0.89 | 0.88 | 1.15 | 2.54 |
| runs, mean 512 | 0.67 | 0.63 | 0.76 | 2.56 |
| runs, mean 4096 | 0.30 | 0.34 | 0.29 | 2.48 |
| 1 in 100 deleted | 0.69 | 0.76 | 1.26 | 2.57 |
| 1 in 1000 deleted | 0.65 | 0.71 | 0.74 | 2.57 |
| 1 in 10000 deleted | 0.29 | 0.30 | 0.29 | 2.57 |
| 1 in 100 kept | 1.06 | 0.96 | 1.07 | 2.57 |
| 1 in 1000 kept | 0.28 | 0.32 | 0.29 | 2.57 |
| lines, 1 in 10 kept | 0.49 | 0.43 | 0.53 | 2.57 |
| UTF-8, French | 0.69 | 0.74 | 1.13 | 2.57 |
| UTF-8, Greek | 0.69 | 0.73 | 1.12 | 2.56 |
| UTF-8, Chinese | 0.69 | 0.73 | 1.12 | 2.57 |
| errors, 3 in all | 0.13 | 0.13 | 0.13 | 2.57 |
| lines, 1 in 100 kept | 0.13 | 0.19 | 0.13 | 2.56 |
| strings, 1 in 40 deleted | 0.69 | 0.74 | 1.15 | 2.56 |
| strings, 1 in 400 deleted | 0.69 | 0.97 | 1.00 | 2.56 |

### NEON, 4 bit streams: timer ticks per 512 positions

| Mask | few | many | default vector | reference |
|---|---|---|---|---|
| random, half 1s | 1.36 | 1.40 | 2.26 | 2.57 |
| 1 in 3 kept | 1.36 | 1.40 | 2.25 | 2.56 |
| runs, mean 8 | 1.37 | 1.40 | 2.25 | 2.57 |
| runs, mean 32 | 1.45 | 1.47 | 2.24 | 2.57 |
| runs, mean 128 | 1.44 | 1.21 | 1.94 | 2.56 |
| runs, mean 512 | 1.10 | 0.85 | 1.25 | 2.57 |
| runs, mean 4096 | 0.54 | 0.52 | 0.54 | 2.56 |
| 1 in 100 deleted | 1.37 | 1.43 | 2.23 | 2.56 |
| 1 in 1000 deleted | 1.28 | 1.09 | 1.38 | 2.58 |
| 1 in 10000 deleted | 0.67 | 0.63 | 0.67 | 2.57 |
| 1 in 100 kept | 1.50 | 1.37 | 1.82 | 2.57 |
| 1 in 1000 kept | 0.36 | 0.34 | 0.40 | 2.56 |
| lines, 1 in 10 kept | 0.68 | 0.50 | 0.80 | 2.56 |
| UTF-8, French | 1.37 | 1.41 | 2.32 | 2.56 |
| UTF-8, Greek | 1.36 | 1.39 | 2.28 | 2.57 |
| UTF-8, Chinese | 1.35 | 1.39 | 2.25 | 2.57 |
| errors, 3 in all | 0.31 | 0.31 | 0.32 | 2.57 |
| lines, 1 in 100 kept | 0.15 | 0.20 | 0.16 | 2.57 |
| strings, 1 in 40 deleted | 1.37 | 1.40 | 2.31 | 2.57 |
| strings, 1 in 400 deleted | 1.37 | 1.41 | 1.74 | 2.56 |

### NEON, 8 bit streams: timer ticks per 512 positions

| Mask | few | many | default vector | reference |
|---|---|---|---|---|
| random, half 1s | 2.54 | 2.57 | 3.66 | 2.56 |
| 1 in 3 kept | 2.55 | 2.57 | 3.67 | 2.56 |
| runs, mean 8 | 2.55 | 2.57 | 3.67 | 2.56 |
| runs, mean 32 | 2.60 | 2.62 | 3.63 | 2.57 |
| runs, mean 128 | 2.41 | 1.84 | 1.85 | 2.56 |
| runs, mean 512 | 1.77 | 1.19 | 1.19 | 2.57 |
| runs, mean 4096 | 0.93 | 0.77 | 0.77 | 2.56 |
| 1 in 100 deleted | 2.53 | 2.57 | 3.43 | 2.57 |
| 1 in 1000 deleted | 2.35 | 1.69 | 1.71 | 2.56 |
| 1 in 10000 deleted | 1.30 | 1.13 | 1.13 | 2.57 |
| 1 in 100 kept | 2.18 | 2.12 | 2.12 | 2.55 |
| 1 in 1000 kept | 0.48 | 0.41 | 0.41 | 2.57 |
| lines, 1 in 10 kept | 0.97 | 0.66 | 0.67 | 2.56 |
| UTF-8, French | 2.53 | 2.54 | 3.65 | 2.57 |
| UTF-8, Greek | 2.54 | 2.57 | 3.65 | 2.56 |
| UTF-8, Chinese | 2.55 | 2.57 | 3.67 | 2.56 |
| errors, 3 in all | 0.62 | 0.63 | 0.64 | 2.56 |
| lines, 1 in 100 kept | 0.18 | 0.22 | 0.22 | 2.57 |
| strings, 1 in 40 deleted | 2.52 | 2.54 | 3.63 | 2.56 |
| strings, 1 in 400 deleted | 2.50 | 2.24 | 2.23 | 2.56 |

### NEON, 12 bit streams: timer ticks per 512 positions

| Mask | few | many | default vector | reference |
|---|---|---|---|---|
| random, half 1s | 3.45 | 3.49 | 5.46 | 2.56 |
| 1 in 3 kept | 3.46 | 3.49 | 5.43 | 2.56 |
| runs, mean 8 | 3.46 | 3.48 | 5.48 | 2.55 |
| runs, mean 32 | 3.50 | 3.50 | 5.42 | 2.56 |
| runs, mean 128 | 3.13 | 2.60 | 2.62 | 2.56 |
| runs, mean 512 | 2.43 | 1.57 | 1.57 | 2.57 |
| runs, mean 4096 | 1.26 | 0.99 | 0.99 | 2.56 |
| 1 in 100 deleted | 3.44 | 3.52 | 5.04 | 2.57 |
| 1 in 1000 deleted | 3.19 | 2.30 | 2.30 | 2.56 |
| 1 in 10000 deleted | 1.85 | 1.61 | 1.62 | 2.56 |
| 1 in 100 kept | 2.88 | 3.01 | 3.02 | 2.56 |
| 1 in 1000 kept | 0.59 | 0.50 | 0.50 | 2.57 |
| lines, 1 in 10 kept | 1.23 | 0.86 | 0.87 | 2.57 |
| UTF-8, French | 3.45 | 3.47 | 5.66 | 2.56 |
| UTF-8, Greek | 3.45 | 3.48 | 5.49 | 2.56 |
| UTF-8, Chinese | 3.46 | 3.50 | 5.46 | 2.56 |
| errors, 3 in all | 0.90 | 0.91 | 0.92 | 2.57 |
| lines, 1 in 100 kept | 0.21 | 0.24 | 0.24 | 2.57 |
| strings, 1 in 40 deleted | 3.44 | 3.47 | 5.60 | 2.56 |
| strings, 1 in 400 deleted | 3.43 | 2.94 | 2.92 | 2.57 |

### NEON, 21 bit streams: timer ticks per 512 positions

| Mask | few | many | default vector | reference |
|---|---|---|---|---|
| random, half 1s | 6.52 | 6.61 | 9.65 | 2.56 |
| 1 in 3 kept | 6.47 | 6.52 | 9.65 | 2.56 |
| runs, mean 8 | 6.55 | 6.60 | 9.63 | 2.55 |
| runs, mean 32 | 6.42 | 6.50 | 9.52 | 2.55 |
| runs, mean 128 | 5.33 | 4.09 | 4.08 | 2.56 |
| runs, mean 512 | 4.06 | 2.45 | 2.44 | 2.56 |
| runs, mean 4096 | 2.19 | 1.55 | 1.54 | 2.55 |
| 1 in 100 deleted | 6.53 | 6.63 | 8.69 | 2.55 |
| 1 in 1000 deleted | 6.10 | 3.56 | 3.55 | 2.55 |
| 1 in 10000 deleted | 3.16 | 2.59 | 2.60 | 2.56 |
| 1 in 100 kept | 4.31 | 4.77 | 4.77 | 2.55 |
| 1 in 1000 kept | 0.86 | 0.67 | 0.67 | 2.56 |
| lines, 1 in 10 kept | 1.88 | 1.29 | 1.28 | 2.55 |
| UTF-8, French | 6.55 | 6.63 | 9.61 | 2.55 |
| UTF-8, Greek | 6.56 | 6.62 | 9.65 | 2.56 |
| UTF-8, Chinese | 6.52 | 6.60 | 9.64 | 2.56 |
| errors, 3 in all | 1.56 | 1.57 | 1.57 | 2.55 |
| lines, 1 in 100 kept | 0.30 | 0.30 | 0.29 | 2.56 |
| strings, 1 in 40 deleted | 6.55 | 6.59 | 9.52 | 2.56 |
| strings, 1 in 400 deleted | 6.51 | 4.79 | 4.76 | 2.55 |

## One stream of elements of 8 to 64 bits

Written on 2026-12-26 at `d14103558`, with `--size 2000000 --widths 8,16,32,64`.  The reference took
2.25 to 2.58 in every row.

### NEON, i8: timer ticks per 512 positions

| Mask | current | current (again) | by packs | copy blocks | by runs | reference |
|---|---|---|---|---|---|---|
| random, half 1s | 1.37 | 1.36 | 1.09 | 1.38 | 32.43 | 2.27 |
| 1 in 3 kept | 1.32 | 1.32 | 1.08 | 1.32 | 17.04 | 2.26 |
| runs, mean 8 | 1.72 | 1.74 | 1.09 | 1.76 | 12.32 | 2.26 |
| runs, mean 32 | 1.60 | 1.62 | 1.08 | 1.62 | 4.69 | 2.26 |
| runs, mean 128 | 1.42 | 1.41 | 1.07 | 1.31 | 1.27 | 2.25 |
| runs, mean 512 | 1.07 | 1.08 | 1.10 | 0.62 | 0.50 | 2.27 |
| runs, mean 4096 | 0.72 | 0.72 | 1.10 | 0.21 | 0.32 | 2.27 |
| 1 in 100 deleted | 1.37 | 1.39 | 1.11 | 1.38 | 2.66 | 2.26 |
| 1 in 1000 deleted | 1.42 | 1.42 | 1.13 | 0.47 | 0.63 | 2.27 |
| 1 in 10000 deleted | 1.37 | 1.37 | 1.06 | 0.33 | 0.48 | 2.27 |
| 1 in 100 kept | 0.78 | 0.79 | 0.98 | 0.80 | 1.29 | 2.26 |
| 1 in 1000 kept | 0.16 | 0.16 | 0.95 | 0.16 | 0.26 | 2.27 |
| lines, 1 in 10 kept | 0.57 | 0.57 | 1.08 | 0.56 | 0.52 | 2.36 |
| UTF-8, French | 1.41 | 1.39 | 1.10 | 1.39 | 8.27 | 2.33 |
| UTF-8, Greek | 1.33 | 1.33 | 1.08 | 1.34 | 35.03 | 2.28 |
| UTF-8, Chinese | 1.30 | 1.33 | 1.08 | 1.32 | 24.88 | 2.38 |
| errors, 3 in all | 1.29 | 1.29 | 1.04 | 0.31 | 0.46 | 2.38 |
| lines, 1 in 100 kept | 0.12 | 0.11 | 0.97 | 0.11 | 0.21 | 2.45 |
| strings, 1 in 40 deleted | 1.48 | 1.46 | 1.18 | 1.52 | 6.70 | 2.41 |
| strings, 1 in 400 deleted | 1.50 | 1.48 | 1.13 | 0.82 | 0.99 | 2.57 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -0.00 | +0.03 (UTF-8, Chinese) | -0.02 (UTF-8, French) |
| by packs | -0.09 | +0.84 (lines, 1 in 100 kept) | -0.63 (runs, mean 8) |
| copy blocks | -0.23 | +0.04 (runs, mean 8) | -1.04 (1 in 10000 deleted) |
| by runs | +6.38 | +33.70 (UTF-8, Greek) | -0.89 (1 in 10000 deleted) |

### NEON, i16: timer ticks per 512 positions

| Mask | current | current (again) | by packs | copy blocks | reference |
|---|---|---|---|---|---|
| random, half 1s | 1.55 | 1.55 | 0.89 | 1.54 | 2.56 |
| 1 in 3 kept | 1.43 | 1.45 | 0.79 | 1.40 | 2.55 |
| runs, mean 8 | 1.87 | 1.86 | 0.89 | 1.85 | 2.57 |
| runs, mean 32 | 1.71 | 1.72 | 0.88 | 1.72 | 2.56 |
| runs, mean 128 | 1.54 | 1.56 | 0.89 | 1.49 | 2.57 |
| runs, mean 512 | 1.18 | 1.18 | 0.95 | 0.82 | 2.54 |
| runs, mean 4096 | 0.75 | 0.75 | 0.92 | 0.44 | 2.58 |
| 1 in 100 deleted | 1.32 | 1.35 | 0.85 | 1.33 | 2.55 |
| 1 in 1000 deleted | 1.45 | 1.46 | 0.89 | 0.70 | 2.56 |
| 1 in 10000 deleted | 1.23 | 1.22 | 0.87 | 0.65 | 2.55 |
| 1 in 100 kept | 0.88 | 0.89 | 0.76 | 0.90 | 2.57 |
| 1 in 1000 kept | 0.17 | 0.17 | 0.72 | 0.17 | 2.56 |
| lines, 1 in 10 kept | 0.61 | 0.62 | 0.80 | 0.62 | 2.57 |
| UTF-8, French | 1.46 | 1.44 | 0.86 | 1.43 | 2.54 |
| UTF-8, Greek | 1.50 | 1.50 | 0.88 | 1.51 | 2.57 |
| UTF-8, Chinese | 1.42 | 1.42 | 0.79 | 1.42 | 2.55 |
| errors, 3 in all | 1.18 | 1.16 | 0.84 | 0.62 | 2.57 |
| lines, 1 in 100 kept | 0.12 | 0.12 | 0.74 | 0.13 | 2.56 |
| strings, 1 in 40 deleted | 1.46 | 1.49 | 0.88 | 1.45 | 2.56 |
| strings, 1 in 400 deleted | 1.39 | 1.40 | 0.91 | 0.91 | 2.57 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | +0.00 | +0.03 (strings, 1 in 40 deleted) | -0.02 (UTF-8, French) |
| by packs | -0.36 | +0.62 (lines, 1 in 100 kept) | -0.98 (runs, mean 8) |
| copy blocks | -0.16 | +0.02 (1 in 100 kept) | -0.75 (1 in 1000 deleted) |

### NEON, i32: timer ticks per 512 positions

| Mask | current | current (again) | by packs | copy blocks | small packs | small packs+copy | reference |
|---|---|---|---|---|---|---|---|
| random, half 1s | 2.26 | 2.26 | 2.25 | 2.26 | 2.36 | 2.38 | 2.57 |
| 1 in 3 kept | 2.24 | 2.26 | 2.26 | 2.27 | 2.25 | 2.29 | 2.57 |
| runs, mean 8 | 2.30 | 2.30 | 2.30 | 2.30 | 2.49 | 2.51 | 2.56 |
| runs, mean 32 | 2.31 | 2.31 | 2.30 | 2.30 | 2.18 | 2.18 | 2.57 |
| runs, mean 128 | 2.36 | 2.36 | 2.36 | 2.35 | 1.98 | 1.80 | 2.57 |
| runs, mean 512 | 2.49 | 2.50 | 2.49 | 2.50 | 1.60 | 1.11 | 2.57 |
| runs, mean 4096 | 2.31 | 2.32 | 2.31 | 2.34 | 1.14 | 0.76 | 2.56 |
| 1 in 100 deleted | 2.25 | 2.26 | 2.26 | 2.27 | 2.06 | 2.06 | 2.56 |
| 1 in 1000 deleted | 2.58 | 2.55 | 2.55 | 2.59 | 2.47 | 1.47 | 2.58 |
| 1 in 10000 deleted | 2.32 | 2.35 | 2.34 | 2.31 | 2.17 | 1.42 | 2.57 |
| 1 in 100 kept | 2.27 | 2.28 | 2.29 | 2.28 | 0.94 | 0.95 | 2.57 |
| 1 in 1000 kept | 2.10 | 2.09 | 2.10 | 2.10 | 0.18 | 0.18 | 2.56 |
| lines, 1 in 10 kept | 2.32 | 2.32 | 2.33 | 2.33 | 0.70 | 0.68 | 2.53 |
| UTF-8, French | 2.21 | 2.20 | 2.21 | 2.20 | 2.06 | 2.10 | 2.57 |
| UTF-8, Greek | 2.26 | 2.27 | 2.25 | 2.26 | 2.26 | 2.31 | 2.56 |
| UTF-8, Chinese | 2.24 | 2.23 | 2.23 | 2.22 | 2.25 | 2.29 | 2.56 |
| errors, 3 in all | 2.26 | 2.30 | 2.29 | 2.30 | 2.09 | 1.38 | 2.55 |
| lines, 1 in 100 kept | 2.15 | 2.14 | 2.15 | 2.15 | 0.14 | 0.14 | 2.55 |
| strings, 1 in 40 deleted | 2.20 | 2.21 | 2.20 | 2.19 | 2.07 | 2.07 | 2.56 |
| strings, 1 in 400 deleted | 2.54 | 2.55 | 2.54 | 2.56 | 2.41 | 1.61 | 2.57 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | +0.00 | +0.04 (errors, 3 in all) | -0.03 (1 in 1000 deleted) |
| by packs | +0.00 | +0.03 (errors, 3 in all) | -0.03 (1 in 1000 deleted) |
| copy blocks | +0.00 | +0.04 (errors, 3 in all) | -0.02 (UTF-8, Chinese) |
| small packs | -0.51 | +0.19 (runs, mean 8) | -2.01 (lines, 1 in 100 kept) |
| small packs+copy | -0.71 | +0.21 (runs, mean 8) | -2.01 (lines, 1 in 100 kept) |

### NEON, i64: timer ticks per 512 positions

| Mask | current | current (again) | by packs | copy blocks | small packs | small packs+copy | reference |
|---|---|---|---|---|---|---|---|
| random, half 1s | 4.53 | 4.52 | 4.53 | 4.52 | 3.78 | 3.80 | 2.57 |
| 1 in 3 kept | 4.46 | 4.44 | 4.45 | 4.43 | 3.54 | 3.59 | 2.55 |
| runs, mean 8 | 4.58 | 4.57 | 4.56 | 4.58 | 3.57 | 3.57 | 2.56 |
| runs, mean 32 | 4.53 | 4.55 | 4.53 | 4.54 | 2.98 | 2.96 | 2.57 |
| runs, mean 128 | 4.85 | 4.83 | 4.86 | 4.84 | 2.83 | 2.49 | 2.56 |
| runs, mean 512 | 4.90 | 4.91 | 4.90 | 4.90 | 2.41 | 1.80 | 2.57 |
| runs, mean 4096 | 4.38 | 4.39 | 4.38 | 4.38 | 1.76 | 1.36 | 2.55 |
| 1 in 100 deleted | 4.63 | 4.61 | 4.62 | 4.62 | 3.73 | 3.43 | 2.56 |
| 1 in 1000 deleted | 4.49 | 4.46 | 4.46 | 4.47 | 3.63 | 2.61 | 2.57 |
| 1 in 10000 deleted | 4.19 | 4.12 | 4.15 | 4.15 | 3.19 | 2.52 | 2.57 |
| 1 in 100 kept | 4.48 | 4.50 | 4.49 | 4.52 | 1.04 | 1.04 | 2.55 |
| 1 in 1000 kept | 4.10 | 4.11 | 4.10 | 4.12 | 0.20 | 0.21 | 2.56 |
| lines, 1 in 10 kept | 4.41 | 4.41 | 4.42 | 4.43 | 0.84 | 0.85 | 2.57 |
| UTF-8, French | 4.50 | 4.47 | 4.49 | 4.52 | 3.69 | 3.68 | 2.57 |
| UTF-8, Greek | 4.29 | 4.26 | 4.23 | 4.28 | 3.51 | 3.53 | 2.56 |
| UTF-8, Chinese | 4.40 | 4.40 | 4.40 | 4.41 | 3.57 | 3.60 | 2.57 |
| errors, 3 in all | 4.11 | 4.08 | 4.10 | 4.08 | 3.12 | 2.50 | 2.57 |
| lines, 1 in 100 kept | 4.21 | 4.23 | 4.24 | 4.24 | 0.17 | 0.17 | 2.57 |
| strings, 1 in 40 deleted | 4.47 | 4.50 | 4.50 | 4.49 | 3.65 | 3.61 | 2.56 |
| strings, 1 in 400 deleted | 4.80 | 4.80 | 4.72 | 4.69 | 3.96 | 2.82 | 2.57 |

| Difference from current | Mean of the masks | Most added | Most saved |
|---|---|---|---|
| current (again) | -0.01 | +0.03 (strings, 1 in 40 deleted) | -0.06 (1 in 10000 deleted) |
| by packs | -0.01 | +0.03 (strings, 1 in 40 deleted) | -0.07 (strings, 1 in 400 deleted) |
| copy blocks | -0.01 | +0.04 (1 in 100 kept) | -0.11 (strings, 1 in 400 deleted) |
| small packs | -1.71 | -0.75 (random, half 1s) | -4.04 (lines, 1 in 100 kept) |
| small packs+copy | -1.96 | -0.73 (random, half 1s) | -4.04 (lines, 1 in 100 kept) |

## Elements of 8 and 16 bits by a table

Written on 2026-12-26 at `9ab70b890`, with `--size 2000000 --widths 8,16`.  "table" also copies blocks
of all 1s.  The reference took 2.55 to 2.58 in every row, so the machine was steady.

### NEON, i8, with the table: timer ticks per 512 positions

| Mask | current | by packs | copy blocks | table | reference |
|---|---|---|---|---|---|
| random, half 1s | 1.46 | 1.16 | 1.47 | 0.52 | 2.56 |
| 1 in 3 kept | 1.42 | 1.13 | 1.42 | 0.50 | 2.56 |
| runs, mean 8 | 1.88 | 1.15 | 1.91 | 0.51 | 2.57 |
| runs, mean 32 | 1.74 | 1.14 | 1.73 | 0.51 | 2.57 |
| runs, mean 128 | 1.51 | 1.14 | 1.41 | 0.65 | 2.56 |
| runs, mean 512 | 1.15 | 1.16 | 0.67 | 0.41 | 2.57 |
| runs, mean 4096 | 0.78 | 1.17 | 0.22 | 0.18 | 2.55 |
| 1 in 100 deleted | 1.54 | 1.22 | 1.50 | 0.70 | 2.57 |
| 1 in 1000 deleted | 1.56 | 1.22 | 0.51 | 0.37 | 2.56 |
| 1 in 10000 deleted | 1.51 | 1.16 | 0.35 | 0.34 | 2.56 |
| 1 in 100 kept | 0.90 | 1.13 | 0.92 | 0.59 | 2.57 |
| 1 in 1000 kept | 0.17 | 1.03 | 0.18 | 0.18 | 2.56 |
| lines, 1 in 10 kept | 0.63 | 1.16 | 0.61 | 0.35 | 2.58 |
| UTF-8, French | 1.51 | 1.22 | 1.54 | 0.57 | 2.56 |
| UTF-8, Greek | 1.43 | 1.14 | 1.44 | 0.50 | 2.56 |
| UTF-8, Chinese | 1.42 | 1.13 | 1.43 | 0.51 | 2.56 |
| errors, 3 in all | 1.42 | 1.13 | 0.33 | 0.32 | 2.57 |
| lines, 1 in 100 kept | 0.12 | 1.11 | 0.13 | 0.10 | 2.56 |
| strings, 1 in 40 deleted | 1.54 | 1.20 | 1.53 | 0.57 | 2.56 |
| strings, 1 in 400 deleted | 1.51 | 1.21 | 0.84 | 0.52 | 2.57 |

### NEON, i16, with the table: timer ticks per 512 positions

| Mask | current | by packs | copy blocks | table | reference |
|---|---|---|---|---|---|
| random, half 1s | 1.56 | 0.89 | 1.57 | 0.64 | 2.57 |
| 1 in 3 kept | 1.44 | 0.78 | 1.45 | 0.57 | 2.56 |
| runs, mean 8 | 1.87 | 0.89 | 1.86 | 0.66 | 2.56 |
| runs, mean 32 | 1.73 | 0.88 | 1.71 | 0.65 | 2.56 |
| runs, mean 128 | 1.56 | 0.89 | 1.50 | 0.80 | 2.56 |
| runs, mean 512 | 1.19 | 0.96 | 0.81 | 0.59 | 2.57 |
| runs, mean 4096 | 0.76 | 0.93 | 0.43 | 0.40 | 2.57 |
| 1 in 100 deleted | 1.36 | 0.90 | 1.40 | 0.77 | 2.57 |
| 1 in 1000 deleted | 1.49 | 0.94 | 0.71 | 0.68 | 2.56 |
| 1 in 10000 deleted | 1.25 | 0.89 | 0.65 | 0.63 | 2.56 |
| 1 in 100 kept | 0.89 | 0.76 | 0.90 | 0.62 | 2.56 |
| 1 in 1000 kept | 0.17 | 0.72 | 0.17 | 0.19 | 2.56 |
| lines, 1 in 10 kept | 0.62 | 0.79 | 0.61 | 0.38 | 2.56 |
| UTF-8, French | 1.48 | 0.88 | 1.45 | 0.72 | 2.56 |
| UTF-8, Greek | 1.50 | 0.88 | 1.53 | 0.65 | 2.56 |
| UTF-8, Chinese | 1.43 | 0.79 | 1.43 | 0.57 | 2.56 |
| errors, 3 in all | 1.20 | 0.86 | 0.62 | 0.62 | 2.57 |
| lines, 1 in 100 kept | 0.12 | 0.74 | 0.13 | 0.10 | 2.56 |
| strings, 1 in 40 deleted | 1.46 | 0.88 | 1.44 | 0.72 | 2.56 |
| strings, 1 in 400 deleted | 1.39 | 0.92 | 0.93 | 0.72 | 2.56 |
