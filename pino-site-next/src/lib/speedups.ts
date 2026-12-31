// Shared by static rendering and the browser. Each row compares the same
// workload, measured in milliseconds without startup or file I/O.
export function compareTimes(pino: number[], baseline: number[]) {
  const ratios = pino.map((ms, i) => baseline[i] / ms);
  const meanLog = ratios.reduce((sum, ratio) => sum + Math.log(ratio), 0) / ratios.length;
  return {
    speedup: Math.exp(meanLog),
    wins: ratios.filter(ratio => ratio > 1).length,
    ratios,
  };
}

export function winningMargin(ratio: number, opponent: string, tie: string, scale: number) {
  // Plot the winner's advantage. One tick always means a doubling,
  // so even the smallest and largest margins can share a single axis.
  const factor = Math.max(ratio, 1 / ratio);
  return {
    winner: ratio === 1 ? tie : ratio > 1 ? "Pino" : opponent,
    factor: `${factor.toFixed(2)}x`,
    width: `${100 * Math.log2(factor) / scale}%`,
    standout: ratio >= 5,
    lost: ratio < 1,
  };
}
