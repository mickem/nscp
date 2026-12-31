const path = require("path");

/** @type {import('jest').Config} */
module.exports = {
  testEnvironment: "<rootDir>/src/test-env.ts",
  rootDir: __dirname,
  testMatch: ["<rootDir>/*.test.ts"],
  testPathIgnorePatterns: ["/node_modules/"],
  transform: {
    "^.+\\.tsx?$": [
      require.resolve("ts-jest"),
      { tsconfig: path.resolve(__dirname, "tsconfig.json") },
    ],
  },
  moduleNameMapper: {
    "^@fixtures/(.*)$": "<rootDir>/src/$1",
    // The stress harness's helpers (an NRPE client, the all-engines agent),
    // for the regular suites that pin what a stress scenario found.
    "^@stress/(.*)$": "<rootDir>/stress/lib/$1",
  },
  modulePaths: ["<rootDir>/node_modules"],
  // One at a time: nscp claims fixed ports.
  maxWorkers: 1,
  // Run the files in a worker process, and start a fresh one when its heap has
  // grown past this. On Node 18, which Ubuntu 24.04 ships, every test file
  // leaves about 11 MB behind, and the whole suite in one process reached
  // Node's 2 GB limit and aborted. --runInBand turns this off, so it is only
  // for running a few files.
  workerIdleMemoryLimit: "1GB",
  testTimeout: 600000,
  bail: false,
  verbose: true,
  globalSetup: "<rootDir>/src/global-setup.ts",
};
