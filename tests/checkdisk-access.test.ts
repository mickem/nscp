/**
 * Exercises the `file access` gate on the disk checks which take a
 * caller-supplied path: check_files, check_single_file and check_disk_write.
 *
 * These never return file contents, but check_files walks whole directory
 * trees and reports every name, size and timestamp, and the checksum keywords
 * turn any readable file into a hash oracle. Where the caller chooses the
 * argument - NRPE with `allow arguments`, or REST - that reach is wide enough
 * to be worth narrowing, and this is the setting that does it.
 *
 * Each case runs a one-shot client query - `nscp client --module CheckDisk
 * --boot --query <cmd> ...` - which re-reads the settings file every time, so
 * the mode can be rewritten between cases with no server to restart. That path
 * also passes `k=v` as single tokens, the same way REST does.
 */
import * as fs from "fs";
import * as os from "os";
import * as path from "path";

import { NscpInstance, itOnUnix, itOnWindows, describeWithModules } from "@fixtures/index";

jest.setTimeout(180_000);

const UNKNOWN = 3;

// Skipped where the build has no CheckDisk (macOS, until it is ported).
describeWithModules("CheckDisk")("CheckDisk file access modes", () => {
  let nscp: NscpInstance;
  let scratch: string;
  let allowedDir: string;
  let secretDir: string;
  let allowedLog: string;
  let secretFile: string;

  async function query(command: string, args: string[]): Promise<{ out: string; code: number }> {
    const r = await nscp.run(["client", "--module", "CheckDisk", "--boot", "--query", command, ...args], {
      allowFailure: true,
    });
    return { out: r.all ?? `${r.stdout}\n${r.stderr}`, code: r.exitCode };
  }

  /** Point [/settings/disk] at one mode, always writing both keys. */
  async function setAccess(mode: string, allowed = "-"): Promise<void> {
    await nscp.configure({
      "/settings/disk": { "file access": mode, "allowed files": allowed },
    });
  }

  beforeAll(async () => {
    nscp = new NscpInstance();
    scratch = fs.mkdtempSync(path.join(os.tmpdir(), "checkdisk-access-it-"));
    allowedDir = path.join(scratch, "logs");
    secretDir = path.join(scratch, "secret");
    fs.mkdirSync(path.join(allowedDir, "sub"), { recursive: true });
    fs.mkdirSync(secretDir, { recursive: true });

    allowedLog = path.join(allowedDir, "app.log");
    secretFile = path.join(secretDir, "credentials");
    fs.writeFileSync(allowedLog, "one\ntwo\n");
    fs.writeFileSync(path.join(allowedDir, "sub", "deep.log"), "deep\n");
    fs.writeFileSync(secretFile, "hunter2\n");

    await nscp.configure({ "/modules": { CheckDisk: "enabled" } });
  });

  afterAll(() => {
    fs.rmSync(scratch, { recursive: true, force: true });
  });

  // --- any: the default, and what every earlier release did ------------------

  describe("any (default)", () => {
    beforeAll(() => setAccess("any"));

    it("check_files scans any root the caller names", async () => {
      const { out, code } = await query("check_files", [`path=${secretDir}`, "pattern=*", "detail-syntax=%(filename)", "top-syntax=${list}"]);
      expect(code).not.toBe(UNKNOWN);
      expect(out).toMatch(/credentials/);
    });

    it("check_files scans every root when path=, file= and paths= are mixed", async () => {
      // Each used to replace what the others had named.
      const { out, code } = await query("check_files", [
        `file=${secretDir}`,
        `path=${allowedDir}`,
        `paths=${path.join(allowedDir, "sub")}`,
        "pattern=*",
        "max-depth=0", // no recursion, or path= alone would reach sub/deep.log
        "detail-syntax=%(filename)",
        "top-syntax=${list}",
        "ok-syntax=${list}",
      ]);
      expect(code).not.toBe(UNKNOWN);
      expect(out).toMatch(/credentials/);
      expect(out).toMatch(/app\.log/);
      expect(out).toMatch(/deep\.log/);
    });

    it("check_single_file stats any file the caller names", async () => {
      const { out, code } = await query("check_single_file", [`file=${secretFile}`]);
      expect(code).not.toBe(UNKNOWN);
      expect(out).toMatch(/credentials/);
    });
  });

  // --- allowed: only what matches the list ----------------------------------

  describe("allowed", () => {
    beforeAll(() => setAccess("allowed", allowedDir));

    it("check_files scans a root inside the allowed directory", async () => {
      const { out, code } = await query("check_files", [`path=${allowedDir}`, "pattern=*", "detail-syntax=%(filename)", "top-syntax=${list}"]);
      expect(code).not.toBe(UNKNOWN);
      expect(out).toMatch(/app\.log/);
    });

    it("check_files refuses a root outside the allowed directory", async () => {
      const { out, code } = await query("check_files", [`path=${secretDir}`, "pattern=*", "detail-syntax=%(filename)", "top-syntax=${list}"]);
      expect(code).toBe(UNKNOWN);
      expect(out).toMatch(/Refusing file/);
      expect(out).not.toMatch(/credentials/);
    });

    it("check_files refuses a .. traversal out of the allowed directory", async () => {
      const escape = path.join(allowedDir, "..", "secret");
      const { out, code } = await query("check_files", [`path=${escape}`, "pattern=*", "detail-syntax=%(filename)", "top-syntax=${list}"]);
      expect(code).toBe(UNKNOWN);
      expect(out).toMatch(/Refusing file/);
      expect(out).not.toMatch(/credentials/);
    });

    it("check_files gates a file= root named next to an allowed path=", async () => {
      for (const args of [
        [`file=${secretDir}`, `path=${allowedDir}`],
        [`path=${allowedDir}`, `file=${secretDir}`],
        [`path=${secretDir}`, `paths=${allowedDir}`],
      ]) {
        const { out, code } = await query("check_files", [...args, "pattern=*", "detail-syntax=%(filename)", "top-syntax=${list}"]);
        expect(code).toBe(UNKNOWN);
        expect(out).toMatch(/Refusing file/);
        expect(out).not.toMatch(/credentials/);
      }
    });

    it("a wildcard entry lets a directory in, but not a scan of it", async () => {
      // `<logs>/*` matches the directory `sub` and nothing inside it: `*` does
      // not cross a separator. Holding only the scan root against the list
      // would list what is inside anyway.
      await setAccess("allowed", `${allowedDir}/*`);
      try {
        const sub = path.join(allowedDir, "sub");
        for (const args of [
          ["check_files", `path=${sub}`, "pattern=*", "max-depth=0"],
          ["check_files", `path=${sub}`, "pattern=*"],
          ["check_largest_files", `path=${sub}`, "method=walk"],
        ]) {
          const { out, code } = await query(args[0], args.slice(1));
          expect(code).toBe(UNKNOWN);
          expect(out).toMatch(/Refusing to look inside/);
          expect(out).not.toMatch(/deep\.log/);
        }
        // A name outside ASCII is refused like any other: on Windows the
        // gate has to convert it the way the scan does (#598).
        const wideDir = path.join(allowedDir, "日本語");
        fs.mkdirSync(wideDir, { recursive: true });
        fs.writeFileSync(path.join(wideDir, "inner.log"), "x");
        const wide = await query("check_files", [`path=${wideDir}`, "pattern=*"]);
        expect(wide.code).toBe(UNKNOWN);
        expect(wide.out).toMatch(/Refusing to look inside/);
        expect(wide.out).not.toMatch(/inner\.log/);
        fs.rmSync(wideDir, { recursive: true, force: true });
        // A file the same entry matches is still one file.
        const file = await query("check_single_file", [`file=${allowedLog}`]);
        expect(file.code).not.toBe(UNKNOWN);

        // `**` is how a wildcard entry says "and everything beneath".
        await setAccess("allowed", `${allowedDir}/**`);
        const covered = await query("check_files", [`path=${sub}`, "pattern=*", "detail-syntax=%(filename)", "top-syntax=${list}", "ok-syntax=${list}"]);
        expect(covered.code).not.toBe(UNKNOWN);
        expect(covered.out).toMatch(/deep\.log/);
      } finally {
        await setAccess("allowed", allowedDir);
      }
    });

    it("check_files gates the paths= alias too", async () => {
      const { out, code } = await query("check_files", [`paths=${allowedDir},${secretDir}`, "pattern=*"]);
      expect(code).toBe(UNKNOWN);
      expect(out).toMatch(/Refusing file/);
    });

    // Only the scan root is held against the allow list, so `pattern` has to
    // stay a file mask: the Windows scanner concatenates it onto the directory
    // it is walking, and a pattern carrying separators walked straight out of
    // the root which had just passed the gate.
    it("check_files refuses a pattern which climbs out of the scan root", async () => {
      for (const pattern of ["../secret/*", "..\\secret\\*", "../../*", "sub/../../secret/*"]) {
        const { out, code } = await query("check_files", [
          `path=${allowedDir}`,
          `pattern=${pattern}`,
          "detail-syntax=%(filename)",
          "top-syntax=${list}",
        ]);
        expect(code).toBe(UNKNOWN);
        expect(out).toMatch(/Refusing pattern/);
        expect(out).not.toMatch(/credentials/);
      }
    });

    it("check_files refuses a pattern naming a subdirectory while restricted", async () => {
      const { out, code } = await query("check_files", [`path=${allowedDir}`, "pattern=sub/*.log"]);
      expect(code).toBe(UNKNOWN);
      expect(out).toMatch(/Refusing pattern/);
    });

    it("check_files still accepts an ordinary file mask", async () => {
      const { out, code } = await query("check_files", [
        `path=${allowedDir}`,
        "pattern=*.log",
        "detail-syntax=%(filename)",
        "top-syntax=${list}",
      ]);
      expect(code).not.toBe(UNKNOWN);
      expect(out).toMatch(/app\.log/);
    });

    // A traversal written with the other separator. On Windows it is a
    // separator and must be flattened before the match; on Linux it is an
    // ordinary character and must not become one afterwards. Either way the
    // secret directory must not be enumerated.
    it("check_files does not enumerate through a backslash traversal", async () => {
      const escape = `${allowedDir}/..\\..\\secret`;
      const { out } = await query("check_files", [`path=${escape}`, "pattern=*", "detail-syntax=%(filename)", "top-syntax=${list}"]);
      expect(out).not.toMatch(/credentials/);
    });

    // The checksum keywords are the reason this matters even though no content
    // keyword exists: a hash of an arbitrary file is a content oracle.
    it("check_files cannot hash a file outside the allowed directory", async () => {
      const { out, code } = await query("check_files", [
        `path=${secretDir}`,
        "pattern=*",
        "detail-syntax=%(filename)=%(sha256_checksum)",
        "top-syntax=${list}",
      ]);
      expect(code).toBe(UNKNOWN);
      expect(out).toMatch(/Refusing file/);
      expect(out).not.toMatch(/[0-9a-f]{64}/);
    });

    it("check_single_file refuses a file outside the allowed directory", async () => {
      const { out, code } = await query("check_single_file", [`file=${secretFile}`]);
      expect(code).toBe(UNKNOWN);
      expect(out).toMatch(/Refusing file/);
    });

    it("check_disk_write refuses a path outside the allowed directory", async () => {
      const target = path.join(secretDir, "probe.tmp");
      const { out, code } = await query("check_disk_write", [`file=${target}`, "size=1k"]);
      expect(code).toBe(UNKNOWN);
      expect(out).toMatch(/Refusing file/);
      expect(fs.existsSync(target)).toBe(false);
    });

    it("check_disk_write still works inside the allowed directory", async () => {
      const { code } = await query("check_disk_write", [`file=${path.join(allowedDir, "probe.tmp")}`, "size=1k"]);
      expect(code).not.toBe(UNKNOWN);
    });

    // A symlink is the other way a string comparison would be fooled.
    itOnUnix("refuses a symlink leading out of the allowed directory", async () => {
      const link = path.join(allowedDir, "escape.log");
      fs.rmSync(link, { force: true });
      fs.symlinkSync(secretFile, link);
      const { out, code } = await query("check_single_file", [`file=${link}`]);
      fs.rmSync(link, { force: true });
      expect(code).toBe(UNKNOWN);
      expect(out).toMatch(/Refusing file/);
    });

    // A `..` cancelling a name which is not there used to leave a link after
    // it unresolved, so the path read as inside the allowed directory and the
    // check followed the link out of it.
    itOnUnix("refuses a symlink reached past an element the resolver skipped", async () => {
      const link = path.join(allowedDir, "escape.log");
      fs.rmSync(link, { force: true });
      fs.symlinkSync(secretFile, link);
      try {
        const spelling = path.join(allowedDir, "nonexist", "..", "escape.log");
        const single = await query("check_single_file", [`file=${spelling}`]);
        expect(single.code).toBe(UNKNOWN);
        expect(single.out).toMatch(/Refusing file/);
        const files = await query("check_files", [`path=${spelling}`, "empty-state=ok"]);
        expect(files.code).toBe(UNKNOWN);
        expect(files.out).toMatch(/Refusing file/);
      } finally {
        fs.rmSync(link, { force: true });
      }
    });

    it("does not disclose the allow list in the refusal", async () => {
      const { out } = await query("check_single_file", [`file=${secretFile}`]);
      expect(out).not.toContain(allowedDir);
    });
  });

  // --- predefined: only names the operator configured ------------------------

  describe("predefined", () => {
    beforeAll(async () => {
      await nscp.configure({ "/settings/disk/files": { logs: allowedDir, app: allowedLog } });
      await setAccess("predefined");
    });

    it("check_files scans a configured name", async () => {
      const { out, code } = await query("check_files", ["path=logs", "pattern=*", "detail-syntax=%(filename)", "top-syntax=${list}"]);
      expect(code).not.toBe(UNKNOWN);
      expect(out).toMatch(/app\.log/);
    });

    it("check_single_file stats a configured name", async () => {
      const { code } = await query("check_single_file", ["file=app"]);
      expect(code).not.toBe(UNKNOWN);
    });

    it("refuses a raw path", async () => {
      const { out, code } = await query("check_single_file", [`file=${allowedLog}`]);
      expect(code).toBe(UNKNOWN);
      expect(out).toMatch(/set to predefined/);
    });

    it("resolves a configured name in any mode too", async () => {
      await setAccess("any");
      const { code } = await query("check_single_file", ["file=app"]);
      expect(code).not.toBe(UNKNOWN);
      await setAccess("predefined");
    });
  });

  // --- a typo in the mode must not read as "no restriction" ------------------

  describe("an invalid mode", () => {
    it("fails closed and names the valid values", async () => {
      await setAccess("allwed", allowedDir);
      const { out, code } = await query("check_files", [`path=${allowedDir}`, "pattern=*"]);
      expect(code).toBe(UNKNOWN);
      expect(out).toMatch(/expected any, allowed or predefined/);
      await setAccess("any");
    });
  });

  // --- the pattern cannot carry the scan to another server or a device --------
  //
  // The Windows scanner appends `pattern` to the folder it walks. In `any`
  // mode a pattern may carry separators, so the joined search string - not
  // only the root - has to stay on the root that was checked: `\` joined with
  // `\server\share\*` is a share on a server nothing was held against.
  describe("pattern joined to the root", () => {
    afterAll(() => setAccess("any"));

    itOnWindows("refuses a pattern which turns the root into another server or a pipe", async () => {
      await setAccess("any");
      for (const pattern of ["\\nscp-it-evil\\share\\*", "/nscp-it-evil/share/*", "\\.\\pipe\\*", "\\localhost\\IPC$\\x"]) {
        const { out, code } = await query("check_files", ["path=\\", `pattern=${pattern}`]);
        expect(code).toBe(UNKNOWN);
        expect(out).toMatch(/Refusing pattern/);
      }
    });

    itOnWindows("still scans a sub-folder named in the pattern", async () => {
      await setAccess("any");
      const { out } = await query("check_files", [`path=${allowedDir}`, "pattern=sub\\*.*", "empty-state=ok"]);
      expect(out).not.toMatch(/Refusing pattern/);
    });
  });

  // --- a device or a pipe is refused, not reported as an empty folder --------
  describe("device and pipe names", () => {
    itOnWindows("check_files, check_single_file and check_disk_write refuse one by name", async () => {
      await setAccess("any");
      for (const name of ["\\\\.\\pipe\\nscp-it-pipe", "\\\\localhost\\IPC$\\nscp-it-pipe"]) {
        // ignore-missing and empty-state=ok must not turn the refusal into OK.
        const files = await query("check_files", [`path=${name}`, "ignore-missing=true", "empty-state=ok"]);
        expect(files.code).toBe(UNKNOWN);
        expect(files.out).toMatch(/Refusing .*names a device or a pipe/);

        const single = await query("check_single_file", [`file=${name}`, "ignore-missing=true"]);
        expect(single.code).toBe(UNKNOWN);
        expect(single.out).toMatch(/Refusing .*names a device or a pipe/);

        const write = await query("check_disk_write", [`file=${name}`]);
        expect(write.code).toBe(UNKNOWN);
        expect(write.out).toMatch(/Refusing .*names a device or a pipe/);
      }
    });

    itOnWindows("check_disk_write still writes, reads back and removes an ordinary file", async () => {
      await setAccess("any");
      const target = path.join(scratch, "write-test-\u00e5\u00e4\u00f6.tmp");
      const { out } = await query("check_disk_write", [`file=${target}`, "size=4k"]);
      expect(out).not.toMatch(/failed to|Refusing/);
      expect(fs.existsSync(target)).toBe(false);
    });
  });
});
