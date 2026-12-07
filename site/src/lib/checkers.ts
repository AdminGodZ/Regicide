// English checkers on an 8x8 board, just enough to replay a game record on the homepage.
// Squares use PDN numbering: 1 is b8 (top left dark square, Black's side), 32 is g1. Black moves first, down the board.

export type Side = "b" | "w";
export interface Piece {
  /** Stable across the game, so the page can move the same element from square to square. */
  id: number;
  side: Side;
  king: boolean;
}
/** Square number (1..32) to the piece on it. */
export type Position = Record<number, Piece>;
export interface Ply {
  text: string;
  /** Every square the piece lands on, starting square first. */
  path: number[];
  /** Squares of the pieces it captured, in order. */
  captured: number[];
  side: Side;
  crowned: boolean;
}

/** Row (0 = top, Black's back rank) and column (0 = left) of a PDN square. */
export function rowCol(square: number): [number, number] {
  if (!Number.isInteger(square) || square < 1 || square > 32) throw new Error(`no such square: ${square}`);
  const row = Math.floor((square - 1) / 4);
  const i = (square - 1) % 4;
  return [row, row % 2 === 0 ? 2 * i + 1 : 2 * i];
}

/** PDN square at a row and column, or null for a light square or off the board. */
export function squareAt(row: number, col: number): number | null {
  if (row < 0 || row > 7 || col < 0 || col > 7 || (row + col) % 2 === 0) return null;
  return 4 * row + (row % 2 === 0 ? (col - 1) / 2 : col / 2) + 1;
}

export function startPosition(): Position {
  const p: Position = {};
  let id = 0;
  for (let s = 1; s <= 12; s++) p[s] = { id: id++, side: "b", king: false };
  for (let s = 21; s <= 32; s++) p[s] = { id: id++, side: "w", king: false };
  return p;
}

function copy(p: Position): Position {
  return Object.fromEntries(Object.entries(p).map(([s, piece]) => [s, { ...piece }]));
}

/**
 * Plays one move written in PDN ("11-15", "22x15x6") and returns the new position.
 * Checks what a game record can get wrong: the piece's owner, direction, empty landing squares and captured pieces.
 * It does not check that captures were compulsory.
 */
export function play(position: Position, text: string, toMove: Side): { position: Position; ply: Ply } {
  const capture = text.includes("x");
  const path = text.split(/[-x]/).map(Number);
  if (path.length < 2 || (!capture && path.length !== 2)) throw new Error(`bad move: ${text}`);
  const next = copy(position);
  const piece = next[path[0]];
  if (!piece || piece.side !== toMove) throw new Error(`${text}: no ${toMove === "b" ? "black" : "white"} piece on ${path[0]}`);
  delete next[path[0]];
  const captured: number[] = [];
  for (let k = 0; k + 1 < path.length; k++) {
    const [r1, c1] = rowCol(path[k]);
    const [r2, c2] = rowCol(path[k + 1]);
    const dr = r2 - r1;
    if (Math.abs(c2 - c1) !== Math.abs(dr) || Math.abs(dr) !== (capture ? 2 : 1)) throw new Error(`${text}: not a diagonal step`);
    // Men move forward only: Black down the board, White up. A man crowned mid-capture ends the move.
    if (!piece.king && (piece.side === "b" ? dr < 0 : dr > 0)) throw new Error(`${text}: a man cannot move backwards`);
    if (next[path[k + 1]]) throw new Error(`${text}: square ${path[k + 1]} is taken`);
    if (capture) {
      const mid = squareAt((r1 + r2) / 2, (c1 + c2) / 2)!;
      const victim = next[mid];
      if (!victim || victim.side === piece.side) throw new Error(`${text}: nothing to capture on ${mid}`);
      delete next[mid];
      captured.push(mid);
    }
  }
  const to = path[path.length - 1];
  const [row] = rowCol(to);
  const crowned = !piece.king && (piece.side === "b" ? row === 7 : row === 0);
  if (crowned) piece.king = true;
  next[to] = piece;
  return { position: next, ply: { text, path, captured, side: piece.side, crowned } };
}

/** Every position of a game from the start, plus the plies between them (plies[k] leads to positions[k + 1]). */
export function replay(moves: readonly string[]): { positions: Position[]; plies: Ply[] } {
  const positions = [startPosition()];
  const plies: Ply[] = [];
  moves.forEach((text, k) => {
    const { position, ply } = play(positions[k], text, k % 2 === 0 ? "b" : "w");
    positions.push(position);
    plies.push(ply);
  });
  return { positions, plies };
}
