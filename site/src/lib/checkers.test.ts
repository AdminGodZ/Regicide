import { describe, expect, it } from "vitest";
import { OPPONENTS } from "../data/results";
import { WINS } from "../data/wins";
import { play, replay, rowCol, squareAt, startPosition } from "./checkers";

describe("squares", () => {
  it("maps PDN numbers to the dark squares and back", () => {
    expect(rowCol(1)).toEqual([0, 1]); // b8
    expect(rowCol(5)).toEqual([1, 0]); // a7
    expect(rowCol(32)).toEqual([7, 6]); // g1
    for (let s = 1; s <= 32; s++) {
      const [r, c] = rowCol(s);
      expect((r + c) % 2).toBe(1);
      expect(squareAt(r, c)).toBe(s);
    }
    expect(squareAt(0, 0)).toBeNull();
    expect(() => rowCol(33)).toThrow();
  });
});

describe("moves", () => {
  it("captures the piece between the squares of each hop", () => {
    let p = startPosition();
    for (const [mv, side] of [["11-15", "b"], ["22-18", "w"]] as const) p = play(p, mv, side).position;
    const { position, ply } = play(p, "15x22", "b");
    expect(ply.captured).toEqual([18]);
    expect(position[18]).toBeUndefined();
    expect(position[22]?.side).toBe("b");
  });

  it("rejects moves the board does not allow", () => {
    const p = startPosition();
    expect(() => play(p, "22-18", "b")).toThrow(/no black piece/);
    expect(() => play(p, "1-6", "b")).toThrow(/taken/);
    expect(() => play(p, "9-5", "b")).toThrow(/backwards|diagonal|taken/);
    expect(() => play(p, "9-13x", "b")).toThrow();
    expect(() => play(p, "9x18", "b")).toThrow();
  });
});

describe("the homepage game", () => {
  const { positions, plies } = replay(WINS[0].moves.split(" "));
  const final = positions[positions.length - 1];
  const count = (side: "b" | "w") => Object.values(final).filter((p) => p.side === side);

  it("replays every move of the record", () => {
    expect(plies).toHaveLength(59);
    expect(plies[33]).toMatchObject({ text: "22x15x6", captured: [18, 10], side: "w" });
    expect(plies[38]).toMatchObject({ text: "14x23x32", captured: [18, 27], side: "b", crowned: true });
    expect(plies[41]).toMatchObject({ text: "6-2", crowned: true, side: "w" });
  });

  it("ends with five pieces and a king on each side", () => {
    expect(count("w")).toHaveLength(5);
    expect(count("b")).toHaveLength(5);
    expect(count("w").filter((p) => p.king)).toHaveLength(1);
    expect(count("b").filter((p) => p.king)).toHaveLength(1);
  });

  it("keeps piece ids unique", () => {
    for (const p of positions) {
      const ids = Object.values(p).map((x) => x.id);
      expect(new Set(ids).size).toBe(ids.length);
    }
  });
});

describe("the hero board's wins", () => {
  it("are exactly the wins the game strips show", () => {
    const fromStrips = OPPONENTS.flatMap((o) => o.wins.map((game) => `${o.name} ${game}`));
    expect(WINS.map((w) => `${w.opponent} ${w.game}`).sort()).toEqual(fromStrips.sort());
  });

  it.each(WINS.map((w) => [`${w.opponent} game ${w.game}`, w] as const))("%s replays legally", (_, win) => {
    const moves = win.moves.split(" ");
    expect(replay(moves).plies).toHaveLength(moves.length);
  });
});
