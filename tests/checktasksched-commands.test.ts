/**
 * Exercises CheckTaskSched's check_tasksched end-to-end: Task Scheduler on
 * Windows, systemd timers on Linux (the second half of this file). Focus: the `uri` (task path) and
 * `hidden` keywords, and the interplay with the `hidden=true` enumeration
 * option (hidden tasks are excluded unless it is passed).
 *
 * A per-user hidden task is registered as a deterministic fixture (schtasks,
 * no elevation needed) so `hidden=1` and `uri` can be asserted on real data,
 * then removed in afterAll.
 */
import { execFileSync, execSync } from "node:child_process";
import { existsSync, mkdtempSync, rmSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";

import {
  NscpInstance,
  OK,
  WARNING,
  executeQuery,
  messageOf,
  perfValue,
  setupQueryNscp,
  CRITICAL,
  UNKNOWN,
  describeOnLinux,
  describeOnWindows,
  describeIf,
  itIf,
} from "@fixtures/index";

jest.setTimeout(300_000);

const TASK = "nscp_parity_hidden_test";

// A minimal per-user task with the Hidden flag set. InteractiveToken + Author
// context means it registers without elevation.
const HIDDEN_TASK_XML = `<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo><Description>nscp integration test - hidden</Description></RegistrationInfo>
  <Triggers />
  <Principals><Principal id="Author"><LogonType>InteractiveToken</LogonType></Principal></Principals>
  <Settings><Hidden>true</Hidden><Enabled>true</Enabled><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy></Settings>
  <Actions Context="Author"><Exec><Command>cmd.exe</Command><Arguments>/c exit</Arguments></Exec></Actions>
</Task>`;

describeOnWindows("CheckTaskSched check_tasksched", () => {
  let nscp: NscpInstance;
  let key: string;

  beforeAll(async () => {
    nscp = new NscpInstance();
    key = await setupQueryNscp(nscp, "CheckTaskSched");

    // Register the hidden fixture task. Task Scheduler stores XML as UTF-16.
    const dir = mkdtempSync(join(tmpdir(), "nscp-task-"));
    try {
      const xmlPath = join(dir, "hidden.xml");
      writeFileSync(xmlPath, `﻿${HIDDEN_TASK_XML}`, "utf16le");
      execSync(`schtasks /create /tn "${TASK}" /xml "${xmlPath}" /f`, {
        stdio: "ignore",
      });
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  afterAll(async () => {
    try {
      execSync(`schtasks /delete /tn "${TASK}" /f`, { stdio: "ignore" });
    } catch {
      /* best-effort cleanup */
    }
    await nscp?.stop();
  });

  it("hidden=true enumerates the hidden task and reports uri + hidden=1", async () => {
    const q = await executeQuery(key, "check_tasksched", {
      hidden: "true", // valued boolean over REST (must be accepted, not bool_switch)
      filter: `title = '${TASK}'`,
      warning: "none",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${title} uri=${uri} hidden=${hidden}",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    // uri is the task's full path; the fixture lives in the root folder.
    expect(msg).toContain(`uri=\\${TASK}`);
    expect(msg).toContain("hidden=1");
  });

  it("excludes hidden tasks from enumeration without hidden=true", async () => {
    const q = await executeQuery(key, "check_tasksched", {
      filter: `title = '${TASK}'`,
      warning: "none",
      critical: "none",
      "top-syntax": "count=${count}",
      "detail-syntax": "${title}",
    });
    // The default enumeration omits hidden tasks, so the fixture never matches —
    // the check falls through to its empty-state "No tasks found" message rather
    // than listing the task.
    const msg = messageOf(q);
    expect(msg).toMatch(/No tasks found/i);
    expect(msg).not.toContain(TASK);
  });

  it("a filter that matches nothing takes the empty state (WARNING by default)", async () => {
    // The #1499 shape: the default warn/crit on exit_code are re-evaluated
    // with no task bound once nothing matched. check_tasksched defaults to
    // empty-state=warning (a task list that comes back empty deserves a look);
    // the option still relaxes it.
    const args = { filter: "title = 'nosuchtask-1499'" };
    const q = await executeQuery(key, "check_tasksched", args);
    expect(q.result).toBe(WARNING);
    expect(messageOf(q)).toMatch(/No tasks found/i);
    const relaxed = await executeQuery(key, "check_tasksched", { ...args, "empty-state": "ok" });
    expect(relaxed.result).toBe(OK);
  });

  /**
   * Tasks that have really run, ported from the legacy
   * scripts/python/test_w32_schetask.py: four per-user tasks whose action
   * exits 0, 1 and 2, plus one that prints a long output before exiting 0.
   * Each is run once through schtasks, and exit_code must then read back
   * exactly what the action returned.
   */
  describe("exit_code of tasks that ran", () => {
    const suffix = `${Date.now()}_${process.pid}`;
    const expected: Record<string, number> = { OK: 0, WARN: 1, CRIT: 2, LONG: 0 };
    const taskName = (state: string) => `nscp_exit_${state}_${suffix}`;
    let dir: string;

    function schtasks(args: string[]): void {
      execFileSync("schtasks.exe", args, { stdio: "ignore" });
    }

    /** exit_code = `code` as the warning, so WARNING means it matched. */
    function exitCodeIs(state: string, code: number) {
      return executeQuery(key, "check_tasksched", {
        filter: `title = '${taskName(state)}'`,
        warning: `exit_code = ${code}`,
      });
    }

    beforeAll(async () => {
      dir = mkdtempSync(join(tmpdir(), "nscp-task-exit-"));
      for (const state of Object.keys(expected)) {
        const lines = state === "LONG" ? Array(11).fill(`echo ${"0123456789".repeat(10)}`) : [];
        const bat = join(dir, `${state.toLowerCase()}.bat`);
        writeFileSync(bat, ["@echo off", ...lines, `exit /b ${expected[state]}`, ""].join("\r\n"));
        schtasks([
          "/Create",
          "/SC",
          "DAILY",
          "/TN",
          taskName(state),
          "/TR",
          bat,
          "/ST",
          "00:00",
          "/F",
        ]);
        schtasks(["/Run", "/TN", taskName(state)]);
      }
      // A task that has never run reads 267011 (SCHED_S_TASK_HAS_NOT_RUN), so
      // this waits for the run to finish even for the tasks that exit 0.
      for (const state of Object.keys(expected)) {
        const deadline = Date.now() + 120_000;
        while ((await exitCodeIs(state, expected[state])).result !== WARNING) {
          if (Date.now() > deadline)
            throw new Error(`task ${taskName(state)} never reported exit code ${expected[state]}`);
          await new Promise((r) => setTimeout(r, 2_000));
        }
      }
    });

    afterAll(() => {
      for (const state of Object.keys(expected)) {
        try {
          schtasks(["/Delete", "/TN", taskName(state), "/F"]);
        } catch {
          /* best-effort cleanup */
        }
      }
      if (dir) rmSync(dir, { recursive: true, force: true });
    });

    it.each(Object.entries(expected))(
      "the %s task reads exit_code %i and nothing else",
      async (state, code) => {
        for (const probe of [0, 1, 2, 3, 4]) {
          const q = await exitCodeIs(state, probe);
          expect({ probe, result: q.result, message: messageOf(q) }).toEqual({
            probe,
            result: probe === code ? WARNING : OK,
            message: expect.any(String),
          });
        }
      },
    );
  });

  /**
   * Every keyword read back from tasks in known states. One task folder holds
   * six per-user tasks (no elevation needed), each built so that its record is
   * fully predictable:
   *
   * | task     | state                                      |
   * |----------|--------------------------------------------|
   * | idle     | enabled, never run, trigger in January     |
   * | summer   | as idle, but the trigger is in July        |
   * | disabled | disabled                                   |
   * | ran_ok   | ran once, exited 0                         |
   * | ran_fail | ran once, exited 3                         |
   * | busy     | running (a 10-minute ping), then ended     |
   *
   * The triggers are pinned in UTC so next_run_time has one right answer on
   * any host; the July/January pair catches a conversion that applies
   * today's daylight-saving offset to a date on the other side of a change.
   */
  describe("task states read back from tasks in known states", () => {
    const folder = `\\nscp_it_states_${Date.now()}_${process.pid}`;
    const SEP = ";;";
    const FIELDS = [
      "title",
      "folder",
      "uri",
      "task_status",
      "enabled",
      "exit_code",
      "has_run",
      "last_run_age",
      "most_recent_run_time",
      "next_run_time",
      "number_of_missed_runs",
      "comment",
      "creator",
      "priority",
      "max_run_time",
      "hidden",
    ] as const;
    type Row = Record<(typeof FIELDS)[number], string>;

    // HRESULTs Task Scheduler reports as LastTaskResult.
    const HAS_NOT_RUN = 267011; // SCHED_S_TASK_HAS_NOT_RUN
    const RUNNING = 267009; // SCHED_S_TASK_RUNNING
    const TERMINATED = 267014; // SCHED_S_TASK_TERMINATED

    const JANUARY = "2099-01-15T13:45:00Z";
    const JULY = "2099-07-15T13:45:00Z";

    interface Spec {
      enabled: boolean;
      trigger: string;
      command?: string; // cmd.exe unless given
      args: string;
      limit: string;
    }
    const TASKS: Record<string, Spec> = {
      idle: { enabled: true, trigger: JANUARY, args: "/c exit 0", limit: "PT2H30M" },
      summer: { enabled: true, trigger: JULY, args: "/c exit 0", limit: "PT2H30M" },
      disabled: { enabled: false, trigger: JANUARY, args: "/c exit 0", limit: "PT2H30M" },
      ran_ok: { enabled: true, trigger: JANUARY, args: "/c exit 0", limit: "PT2H30M" },
      ran_fail: { enabled: true, trigger: JANUARY, args: "/c exit 3", limit: "PT2H30M" },
      // ping is the task's own process, not a child of cmd.exe: /End kills
      // only the process the task started, and a surviving child would keep
      // its console window open on the desktop until it finished.
      busy: {
        enabled: true,
        trigger: JANUARY,
        command: "ping.exe",
        args: "-n 600 127.0.0.1",
        limit: "PT10M",
      },
    };
    const path = (name: string) => `${folder}\\${name}`;
    let startedAt = 0;

    /** Text escaped for an XML element body (every &, < and >). */
    function xmlText(text: string): string {
      return text.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;");
    }

    function taskXml(name: string, t: Spec): string {
      return `<?xml version="1.0" encoding="UTF-16"?>
<Task version="1.2" xmlns="http://schemas.microsoft.com/windows/2004/02/mit/task">
  <RegistrationInfo><Description>nscp integration test - ${name}</Description><Author>nscp-it-author</Author></RegistrationInfo>
  <Triggers><TimeTrigger><StartBoundary>${t.trigger}</StartBoundary><Enabled>true</Enabled></TimeTrigger></Triggers>
  <Principals><Principal id="Author"><LogonType>InteractiveToken</LogonType></Principal></Principals>
  <Settings>
    <Enabled>${t.enabled}</Enabled>
    <Priority>4</Priority>
    <ExecutionTimeLimit>${t.limit}</ExecutionTimeLimit>
    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>
    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>
    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>
  </Settings>
  <Actions Context="Author"><Exec><Command>${xmlText(t.command ?? "cmd.exe")}</Command><Arguments>${xmlText(t.args)}</Arguments></Exec></Actions>
</Task>`;
    }

    function schtasks(args: string[]): void {
      execFileSync("schtasks.exe", args, { stdio: "ignore" });
    }

    /** The fixture's tasks, one record per title, through check_tasksched. */
    async function readTasks(
      filter = "enabled = 1 or enabled = 0",
      extra: Record<string, string> = {},
    ): Promise<Record<string, Row>> {
      const q = await executeQuery(key, "check_tasksched", {
        ...extra,
        filter: `folder = '${folder}' and (${filter})`,
        warning: "none",
        critical: "none",
        "empty-state": "ok",
        "empty-syntax": "-", // REST would pass an empty value as a bare flag
        "list-separator": SEP,
        "top-syntax": "${list}",
        "detail-syntax": FIELDS.map((f) => `\${${f}}`).join("|"),
      });
      if (q.result !== OK)
        throw new Error(`check_tasksched filter=${filter}: ${q.result}: ${messageOf(q)}`);
      const rows: Record<string, Row> = {};
      const message = messageOf(q);
      if (message === "-") return rows;
      for (const record of message.split(SEP)) {
        const values = record.split("|");
        expect(values).toHaveLength(FIELDS.length);
        const row = Object.fromEntries(FIELDS.map((f, i) => [f, values[i]])) as Row;
        rows[row.title] = row;
      }
      return rows;
    }

    async function waitFor(
      name: string,
      until: (r: Row | undefined) => boolean,
      what: string,
    ): Promise<Row> {
      const deadline = Date.now() + 120_000;
      for (;;) {
        const row = (await readTasks())[name];
        if (until(row)) return row as Row;
        if (Date.now() > deadline) throw new Error(`${name} never ${what}: ${JSON.stringify(row)}`);
        await new Promise((r) => setTimeout(r, 1_000));
      }
    }

    /** "2026-12-06 05:12:47" as rendered (UTC) to epoch seconds. */
    const epoch = (rendered: string) => Date.parse(`${rendered.replace(" ", "T")}Z`) / 1000;

    beforeAll(async () => {
      const dir = mkdtempSync(join(tmpdir(), "nscp-task-states-"));
      try {
        for (const [name, spec] of Object.entries(TASKS)) {
          const xmlPath = join(dir, `${name}.xml`);
          writeFileSync(xmlPath, `\ufeff${taskXml(name, spec)}`, "utf16le");
          schtasks(["/Create", "/TN", path(name), "/XML", xmlPath, "/F"]);
        }
      } finally {
        rmSync(dir, { recursive: true, force: true });
      }
      startedAt = Math.floor(Date.now() / 1000);
      for (const name of ["ran_ok", "ran_fail", "busy"]) schtasks(["/Run", "/TN", path(name)]);
      await waitFor("ran_ok", (r) => r?.exit_code === "0", "exited 0");
      await waitFor("ran_fail", (r) => r?.exit_code === "3", "exited 3");
      await waitFor("busy", (r) => r?.task_status === "running", "started running");
    });

    afterAll(() => {
      for (const name of Object.keys(TASKS)) {
        try {
          if (name === "busy") schtasks(["/End", "/TN", path(name)]);
        } catch {
          /* not running */
        }
        try {
          schtasks(["/Delete", "/TN", path(name), "/F"]);
        } catch {
          /* best-effort cleanup */
        }
      }
      try {
        // schtasks cannot remove a folder; the COM API can, unelevated.
        execFileSync(
          "powershell.exe",
          [
            "-NoProfile",
            "-Command",
            `$s = New-Object -ComObject Schedule.Service; $s.Connect(); $s.GetFolder('\\').DeleteFolder('${folder.slice(1)}', 0)`,
          ],
          { stdio: "ignore" },
        );
      } catch {
        /* best-effort cleanup */
      }
    });

    /** What every fixture task shares. */
    function common(name: string) {
      return {
        title: name,
        folder,
        uri: path(name),
        number_of_missed_runs: "0",
        comment: `nscp integration test - ${name}`,
        creator: "nscp-it-author",
        priority: "4",
        max_run_time: TASKS[name].limit === "PT10M" ? "600" : "9000",
        hidden: "0",
      };
    }

    it("lists exactly the six fixture tasks", async () => {
      expect(Object.keys(await readTasks()).sort()).toEqual(Object.keys(TASKS).sort());
    });

    it("a task that has never run: ready, no run time, next run on its trigger", async () => {
      const row = (await readTasks()).idle;
      expect(row).toEqual({
        ...common("idle"),
        task_status: "ready",
        enabled: "1",
        exit_code: String(HAS_NOT_RUN),
        has_run: "0",
        last_run_age: "-1",
        most_recent_run_time: expect.any(String),
        next_run_time: "2099-01-15 13:45:00",
      });
    });

    it("next_run_time is right on the far side of a daylight-saving change", async () => {
      // Same UTC wall time as idle, six months apart: a conversion that uses
      // today's offset instead of July's renders this an hour off on any host
      // that observes DST.
      expect((await readTasks()).summer.next_run_time).toBe("2099-07-15 13:45:00");
    });

    it("a disabled task: enabled=0, task_status disabled, no next run", async () => {
      const row = (await readTasks()).disabled;
      expect(row).toEqual({
        ...common("disabled"),
        task_status: "disabled",
        enabled: "0",
        exit_code: String(HAS_NOT_RUN),
        has_run: "0",
        last_run_age: "-1",
        most_recent_run_time: expect.any(String),
        next_run_time: "none",
      });
    });

    it.each([
      ["ran_ok", "0"],
      ["ran_fail", "3"],
    ])("%s ran once: has_run, a recent run time, exit_code %s", async (name, code) => {
      const now = Math.floor(Date.now() / 1000);
      const row = (await readTasks())[name];
      expect(row).toEqual({
        ...common(name),
        task_status: "ready",
        enabled: "1",
        exit_code: code,
        has_run: "1",
        last_run_age: expect.stringMatching(/^\d+$/),
        most_recent_run_time: expect.stringMatching(/^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d$/),
        next_run_time: "2099-01-15 13:45:00",
      });
      // The run began after the test scheduled it and before this read, and
      // last_run_age is the distance from that instant to now.
      const ran = epoch(row.most_recent_run_time);
      expect(ran).toBeGreaterThanOrEqual(startedAt - 5);
      expect(ran).toBeLessThanOrEqual(now + 5);
      expect(Math.abs(now - ran - Number(row.last_run_age))).toBeLessThanOrEqual(5);
    });

    it("a running task: task_status running, exit_code SCHED_S_TASK_RUNNING", async () => {
      const row = (await readTasks()).busy;
      expect(row).toEqual({
        ...common("busy"),
        task_status: "running",
        enabled: "1",
        exit_code: String(RUNNING),
        has_run: "1",
        last_run_age: expect.stringMatching(/^\d+$/),
        most_recent_run_time: expect.any(String),
        next_run_time: "2099-01-15 13:45:00",
      });
      expect(epoch(row.most_recent_run_time)).toBeGreaterThanOrEqual(startedAt - 5);
    });

    it("filters on task_status, has_run, last_run_age and max_run_time select the right tasks", async () => {
      const titles = async (filter: string) => Object.keys(await readTasks(filter)).sort();
      expect(await titles("task_status = 'disabled'")).toEqual(["disabled"]);
      expect(await titles("task_status = 'running'")).toEqual(["busy"]);
      expect(await titles("task_status = 'ready'")).toEqual([
        "idle",
        "ran_fail",
        "ran_ok",
        "summer",
      ]);
      expect(await titles("has_run = 1")).toEqual(["busy", "ran_fail", "ran_ok"]);
      expect(await titles("has_run = 1 and last_run_age < 1h")).toEqual([
        "busy",
        "ran_fail",
        "ran_ok",
      ]);
      expect(await titles("last_run_age > 1h")).toEqual([]);
      expect(await titles("max_run_time < 1h")).toEqual(["busy"]);
      expect(await titles("max_run_time = 150m")).toEqual([
        "disabled",
        "idle",
        "ran_fail",
        "ran_ok",
        "summer",
      ]);
    });

    it("default thresholds: the failed task is the warning, the clean run is not", async () => {
      const q = await executeQuery(key, "check_tasksched", {
        filter: `folder = '${folder}' and enabled = 1 and has_run = 1 and task_status = 'ready'`,
      });
      expect(q.result).toBe(WARNING);
      expect(messageOf(q)).toBe(`WARNING: ${folder}/ran_fail: 3 != 0`);
      // task_status rides the default perfdata: 3 is TASK_STATE_READY.
      expect(perfValue(q, "ran_ok_task_status")).toBe(3);
      expect(perfValue(q, "ran_fail_task_status")).toBe(3);
      expect(perfValue(q, "ran_fail_number_of_missed_runs")).toBe(0);
    });

    it("default thresholds: a task that has never run warns with SCHED_S_TASK_HAS_NOT_RUN", async () => {
      const q = await executeQuery(key, "check_tasksched", { filter: `uri = '${path("idle")}'` });
      expect(q.result).toBe(WARNING);
      expect(messageOf(q)).toBe(`WARNING: ${folder}/idle: ${HAS_NOT_RUN} != 0`);
    });

    it("the folder option limits enumeration, and recursive=false stays out of subfolders", async () => {
      // Rooted at the fixture folder, enumeration finds exactly its tasks.
      expect(Object.keys(await readTasks(undefined, { folder })).sort()).toEqual(
        Object.keys(TASKS).sort(),
      );
      const rootOnly = await executeQuery(key, "check_tasksched", {
        folder: "\\",
        recursive: "false",
        filter: `folder = '${folder}'`,
        warning: "none",
        critical: "none",
        "empty-state": "ok",
      });
      expect(rootOnly.result).toBe(OK);
      expect(messageOf(rootOnly)).toMatch(/No tasks found/);
    });

    it("ending the running task: back to ready, exit_code SCHED_S_TASK_TERMINATED", async () => {
      schtasks(["/End", "/TN", path("busy")]);
      const row = await waitFor("busy", (r) => r?.task_status === "ready", "went back to ready");
      expect(row).toMatchObject({
        task_status: "ready",
        exit_code: String(TERMINATED),
        has_run: "1",
      });
    });
  });
});

/**
 * check_tasksched on Linux reads the system manager's timers. Every record is
 * checked against what systemctl itself says about the same unit, so the test
 * validates content on whatever timers the host has, without privileges.
 * With root it also creates timers in known states (systemd-run, cleaned up
 * afterwards).
 */
describeOnLinux("CheckTaskSched check_tasksched (systemd timers)", () => {
  let nscp: NscpInstance;
  let key: string;
  const SEP = ";;";
  const FIELDS = [
    "title",
    "folder",
    "uri",
    "task_status",
    "enabled",
    "exit_code",
    "result",
    "has_run",
    "most_recent_run_time",
    "next_run_time",
    "application",
    "parameters",
    "comment",
    "hidden",
  ] as const;
  type Row = Record<(typeof FIELDS)[number], string>;
  const systemdRunning = existsSync("/run/systemd/system");
  const isRoot = typeof process.getuid === "function" && process.getuid() === 0;

  beforeAll(async () => {
    nscp = new NscpInstance();
    key = await setupQueryNscp(nscp, "CheckTaskSched");
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  async function readTasks(
    filter: string,
    extra: Record<string, string> = {},
  ): Promise<Record<string, Row>> {
    const q = await executeQuery(key, "check_tasksched", {
      ...extra,
      filter,
      warning: "none",
      critical: "none",
      "empty-state": "ok",
      "empty-syntax": "-",
      "list-separator": SEP,
      "top-syntax": "${list}",
      "detail-syntax": FIELDS.map((f) => `\${${f}}`).join("|"),
    });
    if (q.result !== OK)
      throw new Error(`check_tasksched filter=${filter}: ${q.result}: ${messageOf(q)}`);
    const rows: Record<string, Row> = {};
    const message = messageOf(q);
    if (message === "-") return rows;
    for (const record of message.split(SEP)) {
      const values = record.split("|");
      // parameters may itself hold a "|" (sh -c 'a | b'): fold the surplus back.
      const extraParts = values.length - FIELDS.length;
      const at = FIELDS.indexOf("parameters");
      if (extraParts > 0)
        values.splice(at, extraParts + 1, values.slice(at, at + extraParts + 1).join("|"));
      const row = Object.fromEntries(FIELDS.map((f, i) => [f, values[i]])) as Row;
      rows[row.title] = row;
    }
    return rows;
  }

  // ---- systemctl's own answer ---------------------------------------------

  function systemctl(args: string[]): string {
    return execFileSync("systemctl", ["--no-pager", ...args], {
      encoding: "utf8",
      env: { ...process.env, TZ: "UTC", LC_ALL: "C" },
    });
  }

  function parseShow(output: string): Record<string, string>[] {
    return output
      .split(/\n\s*\n/)
      .map((block) => {
        const props: Record<string, string> = {};
        for (const line of block.split("\n")) {
          const eq = line.indexOf("=");
          if (eq > 0) props[line.slice(0, eq)] = line.slice(eq + 1);
        }
        return props;
      })
      .filter((p) => p.Id);
  }

  /** "Sun 2026-12-06 05:12:47 UTC" as check_tasksched renders it. */
  function rendered(stamp: string): string {
    const m = /(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d) UTC$/.exec(stamp);
    return m ? m[1] : "1970-01-01 00:00:00";
  }

  const ENABLED_STATES = new Set([
    "enabled",
    "enabled-runtime",
    "static",
    "transient",
    "generated",
    "alias",
  ]);
  const RUNNING_STATES = new Set([
    "activating",
    "active",
    "deactivating",
    "reloading",
    "refreshing",
  ]);

  /** What check_tasksched must say about every timer, from systemctl. */
  function expectedRows(includeTransient = false): Record<string, Partial<Row>> {
    const names = new Set<string>();
    for (const args of [
      ["list-units", "--type=timer", "--all", "--no-legend", "--plain"],
      ["list-unit-files", "--type=timer", "--no-legend"],
    ]) {
      for (const line of systemctl(args).split("\n")) {
        const name = line.trim().split(/\s+/)[0];
        if (name && name.endsWith(".timer") && !name.includes("@.")) names.add(name);
      }
    }
    if (names.size === 0) return {};
    const timers = parseShow(
      systemctl([
        "show",
        "--property=Id,Description,LoadState,ActiveState,UnitFileState,Transient,Unit,LastTriggerUSec,NextElapseUSecRealtime,NextElapseUSecMonotonic",
        "--",
        ...names,
      ]),
    ).filter((t) => t.LoadState !== "not-found" && (includeTransient || t.Transient !== "yes"));
    const units = timers.map((t) => t.Unit).filter((u) => u);
    const services = new Map(
      parseShow(
        units.length === 0
          ? ""
          : systemctl([
              "show",
              "--property=Id,LoadState,ActiveState,Result,ExecStart,ExecMainCode,ExecMainStatus",
              "--",
              ...units,
            ]),
      ).map((s) => [s.Id, s]),
    );
    const out: Record<string, Partial<Row>> = {};
    for (const t of timers) {
      const title = t.Id.replace(/\.timer$/, "");
      const svc = services.get(t.Unit);
      const loaded = svc !== undefined && svc.LoadState !== "not-found";
      const code = Number(loaded ? svc.ExecMainCode || 0 : 0);
      const status = Number(loaded ? svc.ExecMainStatus || 0 : 0);
      const active = t.ActiveState === "active";
      const monotonicOnly = !t.NextElapseUSecRealtime && t.NextElapseUSecMonotonic !== "infinity";
      const serviceState = loaded ? svc.ActiveState : "";
      const row: Partial<Row> = {
        title,
        folder: "system",
        uri: t.Id,
        enabled: ENABLED_STATES.has(t.UnitFileState) ? "1" : "0",
        task_status: RUNNING_STATES.has(serviceState)
          ? "running"
          : !active
            ? "disabled"
            : serviceState === "failed"
              ? "failed"
              : "ready",
        exit_code: String(code === 2 || code === 3 ? -status : status),
        result: loaded ? svc.Result : "",
        has_run: t.LastTriggerUSec ? "1" : "0",
        most_recent_run_time: rendered(t.LastTriggerUSec),
        application: loaded ? (/path=(\S+)/.exec(svc.ExecStart)?.[1] ?? "") : "",
        comment: t.Description,
        hidden: t.Transient === "yes" ? "1" : "0",
      };
      // A realtime-only trigger has one exact answer; a monotonic one is
      // placed on the wall clock by the agent, so only "some date" is pinned.
      if (!active) row.next_run_time = "none";
      else if (!monotonicOnly && t.NextElapseUSecMonotonic === "0")
        row.next_run_time = rendered(t.NextElapseUSecRealtime);
      out[title] = row;
    }
    return out;
  }

  /** Expected rows of the timers that did not change while the check ran. */
  async function compare(
    filter: string,
    extra: Record<string, string> = {},
    includeTransient = false,
  ) {
    const before = expectedRows(includeTransient);
    const actual = await readTasks(filter, extra);
    const after = expectedRows(includeTransient);
    const stable = Object.keys(after).filter(
      (k) => JSON.stringify(after[k]) === JSON.stringify(before[k]),
    );
    return { before, after, actual, stable };
  }

  const itWithSystemd = itIf(systemdRunning);
  const itWithoutSystemd = itIf(!systemdRunning);

  itWithSystemd("lists every timer systemctl knows, enabled or not, and nothing else", async () => {
    const { before, after, actual } = await compare("enabled = 1 or enabled = 0");
    // A timer may appear or vanish mid-test; the stable set must match exactly.
    const settled = Object.keys(after).filter((k) => k in before);
    expect(
      Object.keys(actual)
        .filter((k) => settled.includes(k) || !(k in after))
        .sort(),
    ).toEqual(settled.sort());
    expect(Object.keys(actual).length).toBeGreaterThan(0);
  });

  itWithSystemd(
    "every record matches systemctl's view of the same timer and its service",
    async () => {
      const { after, actual, stable } = await compare("enabled = 1 or enabled = 0");
      expect(stable.length).toBeGreaterThan(0);
      for (const title of stable) {
        expect(actual[title]).toEqual({ ...actual[title], ...after[title] });
        if (actual[title].next_run_time !== "none") {
          expect(actual[title].next_run_time).toMatch(/^\d{4}-\d\d-\d\d \d\d:\d\d:\d\d$/);
        }
      }
    },
  );

  itWithSystemd(
    "the default filter keeps the enabled timers, and the default thresholds follow their exit codes and failed state",
    async () => {
      const before = expectedRows();
      const q = await executeQuery(key, "check_tasksched", {});
      const after = expectedRows();
      const enabled = Object.values(after).filter((r) => r.enabled === "1");
      const failing = enabled.filter(
        (r) => Number(r.exit_code) !== 0 || r.task_status === "failed",
      );
      if (failing.length === 0) {
        expect({ result: q.result, message: messageOf(q) }).toEqual({
          result: OK,
          message: "OK: All tasks are ok",
        });
      } else {
        expect(q.result).toBe(failing.some((r) => Number(r.exit_code) < 0) ? CRITICAL : WARNING);
        for (const r of failing)
          expect(messageOf(q)).toContain(
            `system/${r.title}: ${r.task_status} (${r.result}, exit_code ${r.exit_code})`,
          );
      }
      // task_status rides the default perfdata, one series per enabled timer:
      // 1 disabled, 3 ready, 4 running, 5 failed.
      const codes: Record<string, number> = { disabled: 1, ready: 3, running: 4, failed: 5 };
      for (const r of enabled) {
        const title = r.title as string;
        if (JSON.stringify(before[title]) !== JSON.stringify(r)) continue;
        expect({ title, perf: perfValue(q, `${title}_task_status`) }).toEqual({
          title,
          perf: codes[r.task_status as string],
        });
      }
    },
  );

  itWithSystemd(
    "task_status and has_run filters select the timers systemctl says they should",
    async () => {
      const { after, stable } = await compare("enabled = 1 or enabled = 0");
      for (const status of ["ready", "disabled", "running", "failed"]) {
        const got = Object.keys(await readTasks(`task_status = '${status}'`)).filter((k) =>
          stable.includes(k),
        );
        const want = stable.filter((k) => after[k].task_status === status);
        expect({ status, titles: got.sort() }).toEqual({ status, titles: want.sort() });
      }
      const ran = Object.keys(await readTasks("has_run = 1")).filter((k) => stable.includes(k));
      expect(ran.sort()).toEqual(stable.filter((k) => after[k].has_run === "1").sort());
    },
  );

  it("a keyword systemd has no value for is an error, not a silent zero", async () => {
    for (const keyword of ["number_of_missed_runs", "creator", "priority", "max_run_time"]) {
      const q = await executeQuery(key, "check_tasksched", {
        filter: "enabled = 1 or enabled = 0",
        warning: `${keyword} = 1`,
        critical: "none",
        "empty-state": "ok",
      });
      if (!systemdRunning || messageOf(q).match(/No tasks found/)) continue;
      expect({ keyword, result: q.result }).toEqual({ keyword, result: UNKNOWN });
      expect(messageOf(q)).toContain(`${keyword} is not available on Linux`);
    }
  });

  it("folder is 'system' or nothing: another folder is refused", async () => {
    const ok = await executeQuery(key, "check_tasksched", {
      folder: "system",
      warning: "none",
      critical: "none",
      "empty-state": "ok",
    });
    expect(ok.result).toBe(OK);
    const q = await executeQuery(key, "check_tasksched", { folder: "\\Microsoft" });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toContain(
      "only the system manager's timers (folder=system) are read on Linux",
    );
  });

  itWithoutSystemd("without systemd there are no timers: the documented empty state", async () => {
    const q = await executeQuery(key, "check_tasksched", {});
    expect(q.result).toBe(WARNING);
    expect(messageOf(q)).toMatch(/No tasks found/);
    const relaxed = await executeQuery(key, "check_tasksched", { "empty-state": "ok" });
    expect(relaxed.result).toBe(OK);
  });

  /**
   * Timers in known states, created with systemd-run (needs root and a
   * running systemd; cleaned up in afterAll). Transient timers are hidden
   * unless hidden=true, which these tests also pin.
   */
  describeIf(systemdRunning && isRoot)("timers in known states (root)", () => {
    const tag = `nscp-it-${process.pid}`;
    const unit = (name: string) => `${tag}-${name}`;
    const created: string[] = [];

    function run(name: string, args: string[]): void {
      execFileSync(
        "systemd-run",
        ["--quiet", `--unit=${unit(name)}`, "--timer-property=AccuracySec=1s", ...args],
        {
          stdio: "ignore",
        },
      );
      created.push(unit(name));
    }

    async function waitFor(
      name: string,
      until: (r: Row | undefined) => boolean,
      what: string,
    ): Promise<Row> {
      const deadline = Date.now() + 60_000;
      for (;;) {
        const row = (await readTasks(`title = '${unit(name)}'`, { hidden: "true" }))[unit(name)];
        if (until(row)) return row as Row;
        if (Date.now() > deadline)
          throw new Error(`${unit(name)} never ${what}: ${JSON.stringify(row)}`);
        await new Promise((r) => setTimeout(r, 500));
      }
    }

    beforeAll(async () => {
      // OnCalendar in UTC far ahead: a pinned next_run_time and no run.
      run("future", ["--on-calendar=2099-07-15 13:45:00 UTC", "/bin/true"]);
      // Monotonic triggers that fire at once, then wait an hour to re-fire.
      run("ok", ["--on-active=1s", "--on-unit-active=1h", "/bin/true"]);
      run("fail", ["--on-active=1s", "--on-unit-active=1h", "/bin/sh", "-c", "exit 3"]);
      // systemd expands $$ in ExecStart to "$": $$$$ reaches the shell as $$.
      run("killed", ["--on-active=1s", "--on-unit-active=1h", "/bin/sh", "-c", "kill -KILL $$$$"]);
      // Fails before its main process runs, so its exit status stays 0.
      run("prefail", [
        "--on-active=1s",
        "--on-unit-active=1h",
        "--property=ExecStartPre=/bin/false",
        "/bin/true",
      ]);
      run("busy", ["--on-active=1s", "--on-unit-active=1h", "/bin/sleep", "600"]);
      await waitFor("ok", (r) => r?.has_run === "1" && r.result === "success", "ran");
      await waitFor("fail", (r) => r?.exit_code === "3", "exited 3");
      await waitFor("killed", (r) => r?.result === "signal", "was killed");
      await waitFor("prefail", (r) => r?.task_status === "failed", "failed");
      await waitFor("busy", (r) => r?.task_status === "running", "started running");
    });

    afterAll(() => {
      for (const u of created) {
        try {
          execFileSync("systemctl", ["stop", `${u}.timer`, `${u}.service`], { stdio: "ignore" });
        } catch {
          /* already gone */
        }
        try {
          execFileSync("systemctl", ["reset-failed", `${u}.timer`, `${u}.service`], {
            stdio: "ignore",
          });
        } catch {
          /* not failed */
        }
      }
    });

    it("transient timers are hidden unless hidden=true", async () => {
      expect(Object.keys(await readTasks(`title = '${unit("future")}'`))).toEqual([]);
      expect(
        Object.keys(await readTasks(`title = '${unit("future")}'`, { hidden: "true" })),
      ).toEqual([unit("future")]);
    });

    it("a calendar timer that has not fired: ready, never run, next run on its calendar", async () => {
      const row = (await readTasks(`title = '${unit("future")}'`, { hidden: "true" }))[
        unit("future")
      ];
      expect(row).toEqual({
        title: unit("future"),
        folder: "system",
        uri: `${unit("future")}.timer`,
        task_status: "ready",
        enabled: "1",
        exit_code: "0",
        result: "success",
        has_run: "0",
        most_recent_run_time: "1970-01-01 00:00:00",
        next_run_time: "2099-07-15 13:45:00",
        application: "/bin/true",
        parameters: "",
        comment: expect.any(String),
        hidden: "1",
      });
    });

    it.each([
      ["ok", "0", "success", "ready"],
      ["fail", "3", "exit-code", "failed"],
      ["killed", "-9", "signal", "failed"],
      ["prefail", "0", "exit-code", "failed"],
    ])(
      "the %s timer ran: exit_code %s, result %s, task_status %s",
      async (name, code, result, status) => {
        const row = (await readTasks(`title = '${unit(name)}'`, { hidden: "true" }))[unit(name)];
        expect(row).toMatchObject({ has_run: "1", exit_code: code, result, task_status: status });
        // Fired within the last minute, and re-fires in about an hour.
        const last = Date.parse(`${row.most_recent_run_time.replace(" ", "T")}Z`);
        expect(Math.abs(Date.now() - last)).toBeLessThan(120_000);
        const next = Date.parse(`${row.next_run_time.replace(" ", "T")}Z`);
        expect(next - last).toBeGreaterThan(55 * 60_000);
        expect(next - last).toBeLessThan(65 * 60_000);
      },
    );

    it("default thresholds: the failed runs warn, the killed one is critical", async () => {
      const q = await executeQuery(key, "check_tasksched", {
        hidden: "true",
        filter: `title like '${tag}'`,
      });
      expect(q.result).toBe(CRITICAL);
      expect(messageOf(q)).toContain(`system/${unit("fail")}: failed (exit-code, exit_code 3)`);
      expect(messageOf(q)).toContain(`system/${unit("killed")}: failed (signal, exit_code -9)`);
      // exit_code 0, but the service failed: warned on all the same.
      expect(messageOf(q)).toContain(`system/${unit("prefail")}: failed (exit-code, exit_code 0)`);
      expect(messageOf(q)).not.toContain(unit("ok"));
    });

    it("a running job: task_status running, and stopping it ends the run", async () => {
      const row = (await readTasks(`title = '${unit("busy")}'`, { hidden: "true" }))[unit("busy")];
      expect(row).toMatchObject({
        task_status: "running",
        has_run: "1",
        application: "/bin/sleep",
        parameters: "600",
      });
      execFileSync("systemctl", ["stop", `${unit("busy")}.service`], { stdio: "ignore" });
      await waitFor("busy", (r) => r?.task_status !== "running", "stopped");
    });
  });
});
