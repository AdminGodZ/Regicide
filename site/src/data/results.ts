// The release-candidate validation ("mo3"): engine fdd154e with opening book r11f, 2026-11-11.
// Each opponent played the 156 three-move ACF ballots with both colours: 312 games, 0.5 s per move with
// CheckerBoard's time and claim rules, one thread and hash 128 for Regicide, books on, 2-8 piece databases.
// Source: experiments/booklab/tests/mo3-{cake,kingsrow,guinn}/ and experiments/booklab/mo3/decisive.txt on the
// evidence branch at the commit below. Update this file (and the page's wording) when the release's own run is in.

export const VALIDATION_COMMIT = "9c8225f2ee9e7316a4a32a232f9e25b916ccd068";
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
