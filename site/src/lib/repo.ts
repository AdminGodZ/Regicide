// Facts read from the engine's repository at build time, so the page cannot drift from what the engine embeds.
// Paths are relative to the site folder (npm scripts run there, locally and on Vercel).
import { readFileSync } from "node:fs";
import { resolve } from "node:path";

const fromRepo = (path: string) => resolve(process.cwd(), "..", path);

/** Header of the embedded opening book (src/book.hpp): "RGBK", u32 version, u32 count, [u32 avoid_count]. */
export function bookStats(path = fromRepo("src/weights/book.bin")): { entries: number; avoid: number } {
  const buf = readFileSync(path);
  if (buf.length < 12 || buf.toString("latin1", 0, 4) !== "RGBK") throw new Error(`${path} is not an RGBK book`);
  const version = buf.readUInt32LE(4);
  const entries = buf.readUInt32LE(8);
  if (version === 1) return { entries, avoid: 0 };
  if (version === 2 && buf.length >= 16) return { entries, avoid: buf.readUInt32LE(12) };
  throw new Error(`${path}: unknown book version ${version}`);
}

/**
 * The logo's SVG (assets/logo), with the dagger drawn in currentColor so it follows the text colour.
 * The crown keeps its red. `crown` returns only the crown, cropped to it, for the board's kings.
 */
export function logoSvg(): { viewBox: string; body: string; crown: string } {
  const svg = readFileSync(fromRepo("assets/logo/regicide-logo-white.svg"), "utf8");
  const viewBox = svg.match(/viewBox="([^"]+)"/)?.[1];
  const groups = [...svg.matchAll(/<g [^>]*>[\s\S]*?<\/g>/g)].map((m) => m[0]);
  const dagger = groups.find((g) => g.includes('fill="#fff"'));
  const crown = groups.find((g) => g.includes('fill="#f2364a"'));
  if (!viewBox || !dagger || !crown) throw new Error("assets/logo/regicide-logo-white.svg: unexpected layout");
  return { viewBox, body: dagger.replace('fill="#fff"', 'fill="currentColor"') + crown, crown };
}
