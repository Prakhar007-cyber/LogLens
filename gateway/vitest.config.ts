import { defineConfig } from "vitest/config";

export default defineConfig({
  test: {
    environment: "node",
    include: ["test/**/*.test.ts"],
    testTimeout: 20_000,
    // Each file builds its own in-memory Postgres; run files in parallel.
    pool: "threads",
  },
});
