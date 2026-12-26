import fs from "node:fs";
import path from "node:path";
import { blob } from "./release";

// Pin the published sweep. A later experimental JSON must never silently change release claims.
const file = "2026-12-25-windows-x64.json";
export const raw = `https://raw.githubusercontent.com/OGShawnLee/pino-lang/main/benchmarks/results/${file}`;
export const report = `${blob}/benchmarks/results/${file.replace(".json", ".md")}`;

interface Measurement {
  status: string;
  median_ms: number;
  work_median_ms?: number;
  peak_rss_mb: number;
}
interface Sweep {
  date: string;
  runs: number;
  pino_commit: string;
  tool_versions: { pino: string };
  machine: { cpu: string; os: string; arch: string };
  benchmarks: string[];
  results: Record<string, Record<string, Measurement>>;
  builds: Record<string, { binary_kb?: Record<string, number> }>;
  pino_stats: Record<string, { status: string; allocs: number; frees: number; rc_inc: number }>;
}
export const run: Sweep = JSON.parse(fs.readFileSync(path.resolve("../benchmarks/results", file), "utf8"));
export const names = run.benchmarks;
export const compute = names.filter((name) => name !== "hello");
export const machine = `${run.machine.cpu.replace(/\((R|TM)\)/g, "")} · ${run.machine.os} ${run.machine.arch}`;
export const engines = [
  ["pino-medium", "Pino medium"],
  ["pino-gcc", "Pino high"],
  ["rust", "Rust"],
  ["go", "Go"],
  ["pino-c", "Pino low"],
  ["pino-vm", "Pino VM"],
  ["csharp", "C#"],
  ["bun", "Bun"],
  ["python", "Python"],
] as const;

export const metrics = [
  {
    key: "work_median_ms",
    label: "In-process",
    unit: "ms",
    digits: 3,
    note: "The timed computation excludes startup and file I/O. The hello program only measures startup.",
  },
  {
    key: "median_ms",
    label: "Wall-clock",
    unit: "ms",
    digits: 3,
    note: "From process launch to exit, including startup and I/O. Compilation is timed separately.",
  },
  {
    key: "peak_rss_mb",
    label: "Peak RSS",
    unit: "MB",
    digits: 2,
    note: "Median peak resident memory per process, including the runtime.",
  },
  {
    key: "binary_kb",
    label: "Binary size",
    unit: "KB",
    digits: 1,
    note: "Size on disk for each standalone executable. The harness reports sizes for native Pino, Go and Rust.",
  },
] as const;
type Metric = (typeof metrics)[number]["key"];

export function measurement(name: string, engine: string, metric: Metric) {
  if (metric === "binary_kb") return run.builds[engine]?.binary_kb?.[name];
  const cell = run.results[name][engine];
  if (cell?.status !== "ok") throw new Error(`Missing result for ${name}/${engine}`);
  return cell[metric];
}

export function work(name: string, engine: string) {
  const value = measurement(name, engine, "work_median_ms");
  if (value === undefined) throw new Error(`Missing work time for ${name}/${engine}`);
  return value;
}

function range(metric: "peak_rss_mb" | "binary_kb", digits: number) {
  const values = names.map((name) => measurement(name, "pino-gcc", metric)!);
  if (!values.every(Number.isFinite)) throw new Error(`Incomplete ${metric} results`);
  return `${Math.min(...values).toFixed(digits)}–${Math.max(...values).toFixed(digits)}`;
}
export const rss = range("peak_rss_mb", 2);
export const size = range("binary_kb", 1);
export const wins = compute.filter((name) => work(name, "pino-medium") < work(name, "rust")).length;
export const balanced = names.filter((name) => {
  const s = run.pino_stats[name];
  return s.status === "ok" && Number.isFinite(s.allocs) && s.allocs === s.frees;
}).length;
