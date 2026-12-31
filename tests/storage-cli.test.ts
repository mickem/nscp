/**
 * `nscp storage` (service/storage_cli.cpp): the core's store from the command
 * line - list, export, import, delete, rename and prune what modules keep.
 *
 * Every case drives the real binary as one-shot commands against a throwaway
 * data path. The store is seeded, and read back, by a small Lua script run as
 * `nscp client --module LUAScript --boot --query storage_probe ...`: each such
 * run is a full agent start and stop, so what it reads after an `nscp
 * storage` command is what a restarted agent would find.
 *
 * Both stores are covered by the same assertions where they agree. The SQLite
 * store (every build but the legacy XP one) records lifetimes and times and
 * expires transient entries; the file store (nsclient.db) does neither, and
 * the SQLite-only cases check for the database file before asserting on them.
 */
import * as fs from "fs";
import * as os from "os";
import * as path from "path";
import { NscpInstance, onWindows } from "@fixtures/index";

jest.setTimeout(180_000);

const PROBE = `
local function kv(args)
  local out = {}
  for _, a in ipairs(args) do
    local k, v = string.match(a, '^([^=]*)=(.*)$')
    if k then out[k] = v else out[a] = '' end
  end
  return out
end

local function probe(command, args)
  local st = Storage()
  local o = kv(args)
  local ctx = o.context or 'probe'
  if o.set then
    local k, v = string.match(o.set, '^([^:]*):(.*)$')
    local ttl = nil
    if o.ttl then ttl = tonumber(o.ttl) end
    st:set_string(ctx, k, v, false, o.transient == 'true', ttl)
  end
  return 'ok', 'get=' .. st:get_string(ctx, o.get or 'no such key', 'unset'), ''
end

Registry():simple_query('storage_probe', probe, 'Store and read for the storage CLI test')
`;

const EMPTY_EXPORT = JSON.stringify({ format: "nscp-storage-export", version: 1, entries: [] });

interface Entry {
  plugin: string;
  alias: string;
  owner: string;
  context: string;
  key: string;
  size: number;
  private_data: boolean;
  lifetime: string | null;
  last_read: number | null;
  expires: number | null;
  expired?: boolean;
  value?: string | null;
  value_encoding?: string;
}

describe("nscp storage", () => {
  let nscp: NscpInstance;
  let sqlite: boolean;

  /** Store and read through the module, as an agent run. */
  async function probe(...args: string[]): Promise<string> {
    const r = await nscp.run(
      ["client", "--module", "LUAScript", "--boot", "--query", "storage_probe", ...args],
      { allowFailure: true },
    );
    return r.all ?? "";
  }
  function storage(args: string[], input?: string) {
    return nscp.run(["storage", ...args], {
      allowFailure: true,
      ...(input === undefined ? {} : { input }),
    });
  }
  /** The agent's own store, as a message names it: the separator before the file name varies on Windows. */
  function storePath(): RegExp {
    const dir = path.basename(nscp.workDir).replace(/[^\w]/g, "\\$&");
    return new RegExp(`${dir}[\\\\/]nsclient\\.(sqlite3|db)`);
  }
  async function entries(args: string[] = []): Promise<Entry[]> {
    const r = await storage(["list", "--entries", "--json", ...args]);
    expect(r.exitCode).toBe(0);
    return JSON.parse(r.stdout) as Entry[];
  }
  /** The stored context for what the script calls `name`: the module prefixes the script's alias. */
  async function contextOf(name: string): Promise<string> {
    const found = (await entries(["--plugin", "LUAScript"]))
      .map((e) => e.context)
      .find((c) => c === name || c.endsWith(`/${name}`));
    if (!found) throw new Error(`no stored context for ${name}`);
    return found;
  }

  beforeAll(async () => {
    const workDir = fs.mkdtempSync(path.join(os.tmpdir(), "nscp-storage-cli-"));
    const scripts = path.join(workDir, "scripts");
    fs.mkdirSync(path.join(scripts, "lua"), { recursive: true });
    fs.writeFileSync(path.join(scripts, "lua", "storage_probe.lua"), PROBE);
    nscp = new NscpInstance({ workDir, pathOverrides: { scripts } });
    await nscp.configure({
      "/modules": { LUAScript: "enabled" },
      "/settings/lua/scripts": { probe: "storage_probe.lua" },
    });
  });

  it("exits with an error that names the file, and creates nothing, before anything is stored", async () => {
    // The import is handed a file, not stdin: the command is gone before it
    // would read any, and writing to a pipe whose reader has exited fails the
    // run itself now and then, with no exit code to look at.
    const document = path.join(nscp.workDir, "empty-export.json");
    fs.writeFileSync(document, EMPTY_EXPORT);
    const verbs = [
      ["list"],
      ["list", "--json"],
      ["export"],
      ["import", "--file", document],
      ["import", "--file", document, "--dry-run"],
      ["delete", "--all"],
      ["rename", "--plugin", "A", "--to-plugin", "B"],
      ["prune"],
    ];
    for (const verb of verbs) {
      const r = await storage(verb);
      expect([verb.join(" "), r.exitCode]).toEqual([verb.join(" "), 5]);
      expect(r.stdout).toBe("");
      expect(r.stderr).toContain("the agent has not stored anything yet, or it is elsewhere");
      expect(r.stderr).toMatch(storePath());
    }
    expect(fs.existsSync(path.join(nscp.workDir, "nsclient.sqlite3"))).toBe(false);
    expect(fs.existsSync(path.join(nscp.workDir, "nsclient.db"))).toBe(false);
  });

  it("works on a database that is named, and starts one only when told to", async () => {
    const copy = path.join(nscp.workDir, "elsewhere", "copy.sqlite3");
    const missing = await storage(["list", "--database", copy]);
    expect(missing.exitCode).toBe(5);
    expect(missing.stderr).toContain(copy);
    const doc = JSON.stringify({
      ...(JSON.parse(EMPTY_EXPORT) as object),
      entries: [{ plugin: "WEBServer", alias: "", context: "c", key: "k", value: "v" }],
    });
    // From a file, for the reason above: this one exits before it reads.
    const docFile = path.join(nscp.workDir, "one-entry.json");
    fs.writeFileSync(docFile, doc);
    const refused = await storage(["import", "--database", copy, "--file", docFile]);
    expect(refused.exitCode).toBe(5);
    expect(refused.stderr).toContain("--create");
    expect(fs.existsSync(copy)).toBe(false);
    const created = await storage(["import", "--database", copy, "--create"], doc);
    expect(created.exitCode).toBe(0);
    if (!onWindows) expect(fs.statSync(copy).mode & 0o777).toBe(0o600);
    const listed = await storage(["list", "--database", copy]);
    expect(listed.exitCode).toBe(0);
    expect(listed.stdout).toContain(`# Store: ${copy}`);
    expect(listed.stdout).toContain("WEBServer");
    // The agent's own is still not there.
    expect((await storage(["list"])).exitCode).toBe(5);
  });

  it("refuses arguments that make no sense, and a delete of everything without --all", async () => {
    expect((await storage([])).exitCode).toBe(2);
    expect((await storage(["frobnicate"])).exitCode).toBe(2);
    expect((await storage(["list", "--no-such-option"])).exitCode).toBe(2);
    const values = await storage(["delete", "--values"]);
    expect(values.exitCode).toBe(2);
    expect(values.stderr).toContain("--values does not apply to delete");
    const all = await storage(["delete"]);
    expect(all.exitCode).toBe(3);
    expect(all.stderr).toContain("--all");
    expect(all.stdout).toBe("");
  });

  it("lists what a module stored, as owners, contexts and entries", async () => {
    expect(await probe("context=a", "set=one:1", "get=one")).toContain("get=1");
    expect(await probe("context=a", "set=two:2", "get=two")).toContain("get=2");
    expect(await probe("context=b", "set=three:3", "get=three")).toContain("get=3");
    sqlite = fs.existsSync(path.join(nscp.workDir, "nsclient.sqlite3"));

    // The human listing starts with the file it is about, which nobody but
    // the account that runs the agent can read.
    const human = await storage(["list"]);
    expect(human.stdout.split("\n")[0]).toMatch(/^# Store: /);
    expect(human.stdout.split("\n")[0]).toMatch(storePath());
    if (!onWindows) {
      const file = path.join(nscp.workDir, sqlite ? "nsclient.sqlite3" : "nsclient.db");
      expect(fs.statSync(file).mode & 0o777).toBe(0o600);
    }

    const owners = await storage(["list", "--json"]);
    expect(owners.exitCode).toBe(0);
    const ownerRows = JSON.parse(owners.stdout) as {
      owner: string;
      contexts: number;
      entries: number;
    }[];
    const lua = ownerRows.find((o) => o.owner === "LUAScript");
    expect(lua).toMatchObject({ contexts: 2, entries: 3 });

    const a = await contextOf("a");
    const listed = await entries(["--plugin", "LUAScript", "--context", a, "--values"]);
    expect(listed.map((e) => `${e.key}=${e.value}`)).toEqual(["one=1", "two=2"]);

    const text = await storage(["list", "--plugin", "LUAScript"]);
    expect(text.stdout).toContain("CONTEXT");
    expect(text.stdout).toContain(a);
  });

  it("exports to an owner-only file and imports it back", async () => {
    const backup = path.join(nscp.workDir, "backup.json");
    const ex = await storage(["export", "--plugin", "LUAScript", "--file", backup]);
    expect(ex.exitCode).toBe(0);
    expect(ex.stderr).toContain("private values");
    if (!onWindows) expect(fs.statSync(backup).mode & 0o777).toBe(0o600);
    const doc = JSON.parse(fs.readFileSync(backup, "utf8")) as {
      format: string;
      version: number;
      entries: unknown[];
    };
    expect(doc.format).toBe("nscp-storage-export");
    expect(doc.version).toBe(1);
    expect(doc.entries).toHaveLength(3);
    // Not overwritten by accident.
    expect((await storage(["export", "--file", backup])).exitCode).toBe(3);

    const a = await contextOf("a");
    const del = await storage(["delete", "--plugin", "LUAScript", "--context", a, "--json"]);
    expect(del.exitCode).toBe(0);
    expect(JSON.parse(del.stdout)).toMatchObject({ deleted: 2 });
    expect(await probe("context=a", "get=one")).toContain("get=unset");

    const imp = await storage(["import", "--file", backup]);
    expect(imp.exitCode).toBe(0);
    expect(imp.stdout).toContain("Imported 2 entries");
    expect(imp.stdout).toContain("1 entry was already stored and kept");
    expect(await probe("context=a", "get=one")).toContain("get=1");

    // From standard input too, with a dry run that changes nothing.
    const dry = await storage(
      ["import", "--overwrite", "--dry-run", "--json"],
      fs.readFileSync(backup, "utf8"),
    );
    expect(dry.exitCode).toBe(0);
    expect(JSON.parse(dry.stdout)).toMatchObject({ dry_run: true, imported: 3, replaced: 3 });
  });

  it("renames an alias, and the module finds its state only under the name it uses", async () => {
    const moved = await storage(["rename", "--plugin", "LUAScript", "--to-alias", "renamed"]);
    expect(moved.exitCode).toBe(0);
    expect(moved.stdout).toContain("Moved 3 entries");
    const owners = JSON.parse((await storage(["list", "--json"])).stdout) as { owner: string }[];
    expect(owners.map((o) => o.owner)).toContain(sqlite ? "LUAScript (alias renamed)" : "renamed");
    // The module is loaded without an alias: its state has moved away.
    expect(await probe("context=a", "get=one")).toContain("get=unset");

    // The module wrote that probe's nothing; moving back onto it is a
    // conflict only where it stored something. Moving back works.
    const back = await storage([
      "rename",
      "--alias",
      "renamed",
      "--to-plugin",
      "LUAScript",
      "--to-alias",
      "",
    ]);
    expect(back.exitCode).toBe(0);
    expect(await probe("context=a", "get=one")).toContain("get=1");

    // Onto entries that are there: refused unless told how to resolve it.
    expect(await probe("context=b", "set=three:mine")).toContain("get=");
    await storage(["export", "--plugin", "LUAScript"]).then(async (ex) => {
      const imported = await storage(["import", "--to-plugin", "Elsewhere"], ex.stdout);
      expect(imported.exitCode).toBe(0);
    });
    const refused = await storage(["rename", "--plugin", "Elsewhere", "--to-plugin", "LUAScript"]);
    expect(refused.exitCode).toBe(3);
    expect(refused.stderr).toContain("already stored");
    const merged = await storage([
      "rename",
      "--plugin",
      "Elsewhere",
      "--to-plugin",
      "LUAScript",
      "--merge",
      "--json",
    ]);
    expect(merged.exitCode).toBe(0);
    expect(JSON.parse(merged.stdout)).toMatchObject({ moved: 0, kept: 3 });
    expect(await probe("context=b", "get=three")).toContain("get=mine");
  });

  it("renames a context and a key", async () => {
    const b = await contextOf("b");
    const renamed = b.replace(/b$/, "c");
    expect(
      (await storage(["rename", "--plugin", "LUAScript", "--context", b, "--to-context", renamed]))
        .exitCode,
    ).toBe(0);
    expect(await probe("context=c", "get=three")).toContain("get=mine");
    expect(
      (
        await storage([
          "rename",
          "--plugin",
          "LUAScript",
          "--context",
          renamed,
          "--key",
          "three",
          "--to-key",
          "four",
        ])
      ).exitCode,
    ).toBe(0);
    expect(await probe("context=c", "get=four")).toContain("get=mine");
    expect(await probe("context=c", "get=three")).toContain("get=unset");
  });

  it("lists transient entries without keeping them alive, and prunes them once expired", async () => {
    if (!sqlite) {
      // The file store keeps everything for good.
      const pruned = await storage(["prune"]);
      expect(pruned.exitCode).toBe(0);
      expect(pruned.stderr).toContain("nothing expires");
      return;
    }
    expect(await probe("context=t", "set=token:x", "transient=true", "ttl=2")).toContain("get=");
    const t = await contextOf("t");
    const before = await entries(["--plugin", "LUAScript", "--context", t]);
    expect(before).toHaveLength(1);
    expect(before[0].lifetime).toBe("transient");
    // Listing is not a read: it records nothing, so the entry is not kept
    // alive by being looked at.
    const again = await entries(["--plugin", "LUAScript", "--context", t]);
    expect(again[0].last_read).toBe(before[0].last_read);
    expect(again[0].expires).toBe(before[0].expires);
    await new Promise((r) => setTimeout(r, 3_000));
    expect(await entries(["--plugin", "LUAScript", "--context", t])).toHaveLength(0);
    const expired = await entries(["--plugin", "LUAScript", "--context", t, "--expired"]);
    expect(expired).toHaveLength(1);
    expect(expired[0].expired).toBe(true);
    const pruned = await storage(["prune", "--json"]);
    expect(pruned.exitCode).toBe(0);
    expect(JSON.parse(pruned.stdout)).toMatchObject({ pruned: 1 });
    expect(await entries(["--plugin", "LUAScript", "--context", t, "--expired"])).toHaveLength(0);
  });

  it("deletes everything only with --all, and removes the owners left empty", async () => {
    const dry = await storage(["delete", "--all", "--dry-run"]);
    expect(dry.exitCode).toBe(0);
    expect(dry.stdout).toContain("Would delete");
    expect((await entries()).length).toBeGreaterThan(0);
    const all = await storage(["delete", "--all", "--json"]);
    expect(all.exitCode).toBe(0);
    expect(JSON.parse(all.stdout).owners_removed).toBeGreaterThan(0);
    expect(await entries()).toEqual([]);
    expect(await probe("context=a", "get=one")).toContain("get=unset");
  });
});
