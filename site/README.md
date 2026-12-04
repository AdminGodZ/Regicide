# Regicide website

The homepage at [regicide.admingod.ch](https://regicide.admingod.ch), built with [Astro](https://astro.build) as a
static site. Vercel builds it from `master` with the settings in the repository's `vercel.json`, and only when the
site, the logo or the opening book changed.

```sh
cd site
npm ci
npm run dev        # http://localhost:4321
npm run check      # Astro and TypeScript diagnostics
npm test           # unit tests (the board replay)
npm run build      # static files in dist/
npx playwright install chromium
npm run test:e2e   # browser tests against the built site, desktop and phone
```

## Where the content comes from

| What | Where |
|---|---|
| Logo and favicon | `assets/logo/regicide-logo-white.svg`, read at build time (`src/lib/repo.ts`) |
| Number of book positions and avoided moves | The header of `src/weights/book.bin`, read at build time |
| The game strips | `src/data/results.ts`, from the release-candidate validation records on the booklab branch |
| The hero board's games (all 24 wins) | `src/data/wins.ts`, the move records of the same run |
| Search speed | `src/data/speed.ts`, measured on the Windows box (Core Ultra 9 285K): re-measure when the search or the network changes |
| Release state | `RELEASED` and `VERSION` in `src/lib/site.ts`: while `RELEASED` is false the downloads say "coming soon" |

When version 1.0.0 is published, set `RELEASED` to true, and replace the results in `src/data/results.ts` with the
release's own validation run if it differs from the release candidate.
