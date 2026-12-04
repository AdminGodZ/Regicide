// Search speed of master b09115c, measured 2026-12-04 on an Intel Core Ultra 9 285K (8 P-cores, 16 E-cores) in WSL:
// clang 22.1.8, Release, -march=native (NNUE on AVX2 with AVX-VNNI). `regicide bench` (signature 7,833,556 nodes),
// median of 5 runs: 3,109,788 positions a second. Start position, 10 s, book off, median of 3:
// 1 thread depth 26 at 2,952,611 per second; 24 threads depth 29 at 49,106,836 per second.
// Re-measure when the search or the network changes.

export const SPEED = {
  cpu: "Intel Core Ultra 9 285K",
  singleThread: 3_109_788,
  allThreads: 49_106_836,
  threads: 24,
} as const;

/** "3 million", "49 million": rounded down, so the page never overstates. */
export const millions = (n: number) => `${Math.floor(n / 1_000_000)} million`;
