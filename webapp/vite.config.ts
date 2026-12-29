import react from "@vitejs/plugin-react";
import { defineConfig } from "vite";
import { VitePWA } from "vite-plugin-pwa";
import { version } from "./package.json";

export default defineConfig({
  base: "./", // Works in any folder of GitHub Pages
  define: { __APP_VERSION__: JSON.stringify(version) },
  build: { target: "es2023" },
  worker: { format: "es" },
  plugins: [
    react(),
    VitePWA({
      // A new version must never reload the page during a download.
      registerType: "prompt",
      workbox: {
        // With the HTML, so one visit is enough for offline use.
        globPatterns: ["**/*.{html,js,css,svg,png,webmanifest}"],
        // Other apps on the same github.io address have their own caches.
        cacheId: "joulemeter",
      },
      manifest: {
        name: "Joulemeter",
        short_name: "Joulemeter",
        description: "Logs, live data and settings of the SZEnergy joulemeter panel",
        display: "standalone",
        start_url: "./",
        scope: "./",
        background_color: "#11151a",
        theme_color: "#11151a",
        icons: [{ src: "icon.svg", sizes: "any", type: "image/svg+xml" }],
      },
    }),
  ],
});
