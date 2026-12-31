import fs from "node:fs";
import path from "node:path";
import { compareTimes } from "./speedups";
import { blob } from "./release";

// Pin this preview to the measured self-hosted build on main.
const file = "2026-12-30-windows-x64.json";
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
}
export const run: Sweep = JSON.parse(fs.readFileSync(path.resolve("../benchmarks/results", file), "utf8"));
export const names = run.benchmarks;
export const compute = names.filter((name) => name !== "hello");
export const machine = `${run.machine.cpu.replace(/\((R|TM)\)/g, "")} · ${run.machine.os} ${run.machine.arch}`;
export const engines = [
  ["pino-gcc", "Pino high"],
  ["pino-medium", "Pino medium"],
  ["pino-ftlc", "Pino FTLC"],
  ["rust", "Rust"],
  ["go", "Go"],
  ["pino-c", "Pino low"],
  ["csharp", "C#"],
  ["bun", "Bun"],
  ["python", "Python"],
] as const;

export const metrics = [
  {
    key: "work_median_ms",
    label: { en: "Compute time", es: "Cómputo" },
    unit: "ms",
    digits: 3,
    note: {
      en: "The timed computation excludes startup and file I/O. The hello program only measures startup.",
      es: "El cómputo excluye el arranque y la lectura y escritura de archivos. El programa hello solo mide el arranque.",
    },
  },
  {
    key: "median_ms",
    label: { en: "Total time", es: "Tiempo total" },
    unit: "ms",
    digits: 3,
    note: {
      en: "From process launch to exit, including startup and I/O. Compilation is timed separately.",
      es: "Desde que se inicia el proceso hasta que termina, incluido el arranque y la entrada y salida de datos. La compilación se mide por separado.",
    },
  },
  {
    key: "peak_rss_mb",
    label: { en: "Memory", es: "Memoria" },
    unit: "MB",
    digits: 2,
    note: {
      en: "Median peak resident memory per process, including the runtime.",
      es: "Mediana del uso máximo de memoria residente por proceso, incluido el entorno de ejecución.",
    },
  },
  {
    key: "binary_kb",
    label: { en: "Binary size", es: "Tamaño binario" },
    unit: "KB",
    digits: 1,
    note: {
      en: "Size on disk for each standalone executable. The harness reports sizes for native Pino, Go and Rust.",
      es: "Tamaño en disco de cada ejecutable independiente. Se muestran los tamaños de los binarios nativos de Pino, Go y Rust.",
    },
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
  if (value === undefined || !Number.isFinite(value) || value <= 0) throw new Error(`Missing work time for ${name}/${engine}`);
  return value;
}

function range(metric: "peak_rss_mb" | "binary_kb", digits: number) {
  const values = names.map((name) => measurement(name, "pino-gcc", metric)!);
  if (!values.every(Number.isFinite)) throw new Error(`Incomplete ${metric} results`);
  return `${Math.min(...values).toFixed(digits)}–${Math.max(...values).toFixed(digits)}`;
}
export const rss = range("peak_rss_mb", 2);
export const size = range("binary_kb", 1);
export const times = (engine: string) => compute.map(name => work(name, engine));
const rust = times("rust");
const high = compareTimes(times("pino-gcc"), rust);
export const winsHigh = high.wins;
export const winsMedium = compareTimes(times("pino-medium"), rust).wins;
export const winsFtlc = compareTimes(times("pino-ftlc"), rust).wins;

// Time ratio is the reciprocal of the speedup.
export function geomeanVsRust(engine: string) {
  return 1 / compareTimes(times(engine), rust).speedup;
}
export const highSpeedup = high.speedup.toFixed(2);
