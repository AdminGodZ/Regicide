// The release-candidate validation ("mo3"): engine fdd154e with opening book r11f, 2026-11-11.
// Each opponent played the 156 three-move ACF ballots with both colours: 312 games, 0.5 s per move with
// CheckerBoard's time and claim rules, one thread and hash 128 for Regicide, books on, 2-8 piece databases.
// Source: experiments/booklab/tests/mo3-{cake,kingsrow,guinn}/ and experiments/booklab/mo3/decisive.txt on the
// booklab branch at the commit below. Update this file (and the page's wording) when the release's own run is in.

export const VALIDATION_COMMIT = "e0de4a47dec68e41c8fd6142472038c60c4737b9";
export const GAMES_PER_OPPONENT = 312;
export const OPENINGS = 156;

export interface Opponent {
  name: string;
  version: string;
  /** Game numbers (1-based, in the order played) that Regicide won. */
  wins: number[];
  losses: number[];
}

export const OPPONENTS: Opponent[] = [
  { name: "Cake", version: "1.89f", wins: [], losses: [] },
  { name: "KingsRow", version: "1.20", wins: [28], losses: [] },
  {
    name: "GuiNN",
    version: "2.06",
    wins: [8, 10, 16, 28, 49, 58, 62, 78, 82, 86, 116, 126, 132, 154, 162, 180, 199, 205, 240, 254, 262, 274, 275],
    losses: [],
  },
];

/**
 * The hero's game: KingsRow 1.20 (Black) against Regicide (White), game 28 of the KingsRow run,
 * ballot 9-13 23-18 11-16. KingsRow conceded after White's 30th move.
 */
export const KINGSROW_GAME = {
  game: 28,
  opponent: "KingsRow",
  result: "KingsRow resigned",
  moves: [
    "9-13", "23-18", "11-16", "18-14", "10x17", "21x14", "6-9", "22-18", "7-11", "24-20",
    "16-19", "27-24", "11-15", "18x11", "8x15", "14-10", "2-7", "20-16", "7x14", "25-22",
    "14-18", "29-25", "1-6", "16-11", "9-14", "32-27", "6-9", "11-7", "3x10", "24-20",
    "19-23", "26x19", "15x24", "22x15x6", "13-17", "28x19", "17-22", "25x18", "14x23x32", "19-15",
    "9-14", "6-2", "14-18", "15-11", "12-16", "2-7", "32-28", "7-10", "16-19", "10-14",
    "18-23", "20-16", "28-24", "16-12", "24-20", "12-8", "19-24", "14-18", "23-27",
  ],
} as const;
