import { defineConfig } from "astro/config";

export default defineConfig({
  site: "https://regicide.admingod.ch",
  output: "static",
  devToolbar: { enabled: false },
  // The stylesheet goes into the page: no request holds up the first paint.
  build: { inlineStylesheets: "always" },
  vite: {
    // The logo (assets/logo) and the opening book (src/weights/book.bin) are read from the repository.
    server: { fs: { allow: [".."] } },
  },
});
