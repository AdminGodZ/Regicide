import type { APIRoute } from "astro";
import { logoSvg } from "../lib/repo";

// The logo as the tab icon: a black dagger on light browser chrome, a white one on dark.
export const GET: APIRoute = () => {
  const { viewBox, body } = logoSvg();
  const svg =
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="${viewBox}">` +
    `<style>g[fill="currentColor"]{fill:#2b0c16}@media (prefers-color-scheme:dark){g[fill="currentColor"]{fill:#fff}}</style>` +
    `${body}</svg>`;
  return new Response(svg, { headers: { "Content-Type": "image/svg+xml" } });
};
