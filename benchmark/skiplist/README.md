# Benchmarks

The `skiplist` benchmark measures randomized insertion, successful lookup,
unsuccessful lookup, and removal using `skiplist__fact` with fact IDs as keys.
Insertion includes node allocation, and removal includes node deallocation.

After configuring the repository, build and run it from this directory:

```sh
make
make run
```

The optional arguments are the number of entries, number of rounds, maximum
height, and spacing:

```sh
make run ARGS="100000 5 32 2.0"
```

The defaults are shown in the example. The input order is shuffled from a
fixed seed, so runs use the same workload. Build the repository first when
benchmarking a new `libkc3` revision.
