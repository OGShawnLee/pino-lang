# Pino and Python data science benchmark

Run from the repository root with Python 3.14, Pino, GCC and FTLC on PATH.

```sh
python benchmarks/data-science-vs-python/run_bench.py
```

The runner sets `PINO_STDLIB` to this checkout's stdlib, builds the same Pino source with `--cc gcc --opt high` and `--cc ftlc --opt medium`, then runs both binaries and the Python standard-library reference. Temporary binaries are removed automatically. No pip packages are needed.

## Measured results

Windows x64, Intel Core i3-N305, Pino 0.5.0 self-host, GCC 16.1.0, FTLC 0.4.26 and Python 3.14.5. Times are median milliseconds per workload invocation. Lower is faster.

| Workload | GCC high (ms) | FTLC medium (ms) | Python 3.14 (ms) | Checksum |
| --- | ---: | ---: | ---: | ---: |
| matmul_128 | 5.167 | 7.750 | 208.969 | -24196 |
| dataframe_etl | 8.000 | 6.000 | 16.837 | 15263586 |
| stats_kmeans | 15.600 | 7.200 | 109.603 | 324025545 |
| mlp_train | 141.000 | 64.000 | 560.738 | 108252 |

Before this pass, the same runner on commit a89763d5 measured ETL at 15.500 ms with GCC, 13.500 ms with FTLC and 12.982 ms with Python. The new medians were 1.94 times faster for GCC and 2.25 times faster for FTLC than their respective baselines. Against Python in the new run, GCC was 2.10 times faster and FTLC was 2.81 times faster, below the 3 times target.

The Python baseline also varied between runs. Treat these ratios as approximate. On Windows, the GCC timer can report zero for a two-invocation ETL batch shorter than one clock tick. The runner rejects such a run.

The three implementations produced identical integer checksums for each workload. The runner rejects inconsistent repetitions and cross-runtime mismatches before printing the table. Floating-point terms are rounded as detailed below. Matching checksums do not guarantee bit-identical intermediate arrays.

## Method

Each runtime warms up once per workload, then times three batches in the same process using Pino's monotonic millisecond clock or Python's performance counter. The runner divides each batch time by its repetition count before taking the median. Timings include deterministic input construction, calculations and checksum evaluation. Build and process startup time are excluded.

- **matmul_128** runs 12 multiplies per batch. Two dense 128 by 128 float matrices contain small integer-valued entries. Both kernels use i-k-j order. The checksum weights each output by its flat index modulo 97 plus one.
- **dataframe_etl** runs twice per batch. Generate and parse 10,000 CSV records, retain amounts of at least 25, sum by 64 keys, then inner-join a 64-row CSV lookup. Sum the products of amounts and weights. Python uses its native CSV reader, known integer types and dictionaries. Pino uses STD::CSV with DataFrame schema inference and a duplicate-aware join.
- **stats_kmeans** runs five times per batch. Fit a centered four-feature regression over 4,000 observations using reorthogonalized QR. Cluster those rows with four k-means++ centers, seed 42 and at most 20 updates. The checksum combines index-weighted assignments with the intercept, inertia and weighted coefficients rounded to thousandths. Pino uses the literal cluster count 4 so GCC exercises constant propagation during link-time optimization.
- **mlp_train** runs once per batch. Train a 2-16-2 ReLU classifier on 128 repeated XOR observations for 100 full-batch SGD epochs at learning rate 0.2. Both implementations use the same seeded Xavier initialization and analytic gradients. The checksum combines the final pre-update loss rounded to millionths with index-weighted predictions after training.

These are local measurements of these implementations. CPU load and clock resolution affect short runs. Python uses lists and standard-library functions throughout. This comparison does not measure NumPy, pandas, optimized BLAS or GPU performance.
