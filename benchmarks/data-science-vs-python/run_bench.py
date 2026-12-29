"""Build, measure and cross-check the local Pino modules and Python reference."""

import math
import os
from pathlib import Path
import statistics
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
WORKLOADS = ("matmul_128", "dataframe_etl", "stats_kmeans", "mlp_train")
ENV = dict(os.environ, PINO_STDLIB=str(ROOT / "stdlib"))


def run(command):
    return subprocess.run(command, cwd=ROOT, env=ENV, stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE, text=True, check=True).stdout


def collect(command, checks):
    samples = {name: [] for name in WORKLOADS}
    for line in run(command).splitlines():
        name, elapsed, result = line.split()
        ms = float(elapsed)
        if not math.isfinite(ms) or ms <= 0:
            raise ValueError(f"Invalid time for {name}: {elapsed}")
        if checks.setdefault(name, int(result)) != int(result):
            raise ValueError(f"{name} checksum mismatch: {result} vs {checks[name]}")
        samples[name].append(ms)
    if any(len(times) != 3 for times in samples.values()):
        raise ValueError("Expected three samples per workload")
    return {key: statistics.median(times) for key, times in samples.items()}


def main():
    if sys.version_info[:2] != (3, 14):
        raise SystemExit("Run with Python 3.14")
    checks = {}
    results = []
    with tempfile.TemporaryDirectory(dir=HERE) as tmp:
        for cc, opt in (("gcc", "high"), ("ftlc", "medium")):
            exe = Path(tmp) / (cc + (".exe" if os.name == "nt" else ""))
            run(["pino", "build", HERE / "bench.pino", "--cc", cc, "--opt", opt,
                 "-o", exe])
            results.append(collect([exe, "4"], checks))
        results.append(collect([sys.executable, HERE / "bench.py"], checks))

    print("| Workload | GCC high (ms) | FTLC medium (ms) | Python 3.14 (ms) | Checksum |")
    print("| --- | ---: | ---: | ---: | ---: |")
    for name in WORKLOADS:
        cells = " | ".join(f"{sample[name]:.3f}" for sample in results)
        print(f"| {name} | {cells} | {checks[name]} |")


if __name__ == "__main__":
    main()
