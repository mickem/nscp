/**
 * Exercises the CheckSystem module's check commands end-to-end on every
 * platform (modules/CheckSystem on Windows, modules/CheckSystemUnix — which
 * also registers as "CheckSystem" — on Linux and macOS). The point is command
 * parity: the same query with the same arguments must work on any OS.
 *
 * Queries run over the REST API against a long-lived `nscp test` process
 * because several checks (cpu, memory, network, process history) read from a
 * 1 Hz background collector and would return empty/zero data in one-shot
 * `nscp client --boot` mode.
 *
 * Hardware-dependent checks (battery, temperature, sensors, cpu frequency) assert the
 * documented no-hardware contract (OK "no battery" / UNKNOWN "no sensors")
 * when the machine lacks the hardware, and real values when it has it.
 */
import {
  CRITICAL,
  NscpInstance,
  OK,
  UNKNOWN,
  WARNING,
  executeQuery,
  messageOf,
  perfOf,
  perfValue,
  pollQuery,
  setupQueryNscp,
  onWindows,
  onLinux,
  onDarwin,
  describeOnWindows,
  describeWithModules,
  itOnElevatedWindows,
} from "@fixtures/index";
import * as fs from "fs";
import * as os from "os";

jest.setTimeout(300_000);

/** Our own long-lived process — the one thing guaranteed to be running. */
const SELF_EXE = onWindows ? "nscp.exe" : "nscp";
const SELF_RE = /nscp(\.exe)?/i;
const SYSTEM_PATH = onWindows ? "/settings/system/windows" : "/settings/system/unix";

describeWithModules("CheckSystem")("CheckSystem commands", () => {
  let nscp: NscpInstance;
  let key: string;

  beforeAll(async () => {
    nscp = new NscpInstance();
    key = await setupQueryNscp(nscp, "CheckSystem", {
      // Both platforms gate check_process_history behind this collector flag.
      [SYSTEM_PATH]: { "process history": true },
    });
    // Warm the collector: memory totals come from its 1 Hz buffer on Linux.
    await pollQuery(key, "check_memory", {}, (q) => (perfValue(q, "physical") ?? 0) > 0);
    // ...and warm CPU separately, which the line above does not cover. Since
    // check_cpu answers UNKNOWN until the collector has pushed its first
    // sample, the gate has to be the CPU ring itself: on Windows check_memory
    // reads the OS directly (GlobalMemoryStatusEx) and says nothing about that
    // ring, so it returns while check_cpu is still initializing. On Linux both
    // rings are filled in the same loop iteration, so this returns at once.
    const cpuWarm = await pollQuery(
      key,
      "check_cpu",
      { warning: "usage > 101", critical: "usage > 101" },
      (q) => q.result === OK,
    );
    if (cpuWarm.result !== OK) {
      throw new Error(
        `CPU collector produced no sample within the warm-up window: ${messageOf(cpuWarm)}`,
      );
    }
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  // --- check_uptime / check_os_version --------------------------------------

  it("check_uptime reports a positive uptime", async () => {
    // Explicit thresholds: the defaults (warn < 2d) would trip on a
    // freshly-booted CI VM.
    const q = await executeQuery(key, "check_uptime", {
      warning: "uptime < 1s",
      critical: "uptime < 1s",
    });
    expect(q.result).toBe(OK);
    expect(perfValue(q, "uptime")).toBeGreaterThan(0);
  });

  it("check_os_version identifies the platform", async () => {
    const q = await executeQuery(key, "check_os_version", {});
    expect(q.result).toBe(OK);
    // Default detail-syntax is "${os} (kernel ${kernel_release})" on Linux —
    // the distro pretty name plus the kernel release; on Windows it names the OS.
    expect(messageOf(q)).toMatch(onWindows ? /windows/i : /kernel/i);
  });

  // --- check_cpu / check_memory / check_pagefile -----------------------------

  it("check_cpu reports collector-backed load per time window", async () => {
    // `usage` is the renamed keyword (was `total`, which clashed with the
    // generic summary keyword); its perf keeps the historical _total suffix.
    const q = await executeQuery(key, "check_cpu", {
      warning: "usage > 101",
      critical: "usage > 101",
    });
    expect(q.result).toBe(OK);
    const load = perfValue(q, "total 5m_total");
    expect(load).toBeGreaterThanOrEqual(0);
    expect(load).toBeLessThanOrEqual(100);
  });

  // REST has no "-w 80": the short thresholds arrive as the tokens w=80 and
  // c=90, which is also what the dashed form is rewritten into.
  it("check_cpu takes the short thresholds w= and c=", async () => {
    const ok = await executeQuery(key, "check_cpu", { w: "101", c: "101" });
    expect(ok.result).toBe(OK);
    // "@0:100" is "inside 0..100", which every sample is; a trailing % is fine.
    const warn = await executeQuery(key, "check_cpu", { w: "@0:100%", c: "101" });
    expect(warn.result).toBe(WARNING);
    const crit = await executeQuery(key, "check_cpu", { w: "101", c: "~:-1" });
    expect(crit.result).toBe(CRITICAL);
  });

  it("check_cpu refuses a short threshold with a unit a percentage cannot have", async () => {
    const q = await executeQuery(key, "check_cpu", { w: "80m" });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/Invalid unit for load: 80m/);
  });

  it("check_memory short thresholds bound free memory as a percentage", async () => {
    const ok = await executeQuery(key, "check_memory", { w: "0", c: "0" });
    expect(ok.result).toBe(OK);
    const crit = await executeQuery(key, "check_memory", { w: "0", c: "101" });
    expect(crit.result).toBe(CRITICAL);
  });

  it("check_uptime short thresholds bound the uptime from below", async () => {
    // Up for more than a second, less than ten years.
    const ok = await executeQuery(key, "check_uptime", { w: "1", c: "1" });
    expect(ok.result).toBe(OK);
    const crit = await executeQuery(key, "check_uptime", { w: "1", c: "3650d" });
    expect(crit.result).toBe(CRITICAL);
  });

  it("check_process short thresholds bound the number of matches", async () => {
    // Our own process is running: at least one, never a thousand.
    const ok = await executeQuery(key, "check_process", { process: SELF_EXE, w: "1:", c: "1:" });
    expect(ok.result).toBe(OK);
    const crit = await executeQuery(key, "check_process", { process: SELF_EXE, w: "1:", c: "1000:" });
    expect(crit.result).toBe(CRITICAL);
  });

  it("check_cpu evaluates thresholds against the record it rendered", async () => {
    // The Windows record used to hold a reference to the loop variable, so the
    // warn/crit evaluation in match_post() read a dead stack slot: a threshold
    // that can never hold on a real sample could still fire. An always-true
    // warning and a never-true critical pin both directions.
    const q = await executeQuery(key, "check_cpu", {
      warning: "usage >= 0",
      critical: "usage > 100",
    });
    expect(q.result).toBe(WARNING);
  });

  it("check_cpu still accepts the deprecated total alias", async () => {
    const q = await executeQuery(key, "check_cpu", {
      warning: "total > 101",
      critical: "total > 101",
    });
    expect(q.result).toBe(OK);
    const load = perfValue(q, "total 5m_total");
    expect(load).toBeGreaterThanOrEqual(0);
    expect(load).toBeLessThanOrEqual(100);
  });

  it("check_memory reports a real physical total", async () => {
    const q = await executeQuery(key, "check_memory", {
      warning: "used > 100%",
      critical: "used > 100%",
    });
    expect(q.result).toBe(OK);
    expect(perfValue(q, "physical")).toBeGreaterThan(0);
  });

  it("check_pagefile executes and emits perf data", async () => {
    // No thresholds pinned: machines without swap legitimately report 0.
    const q = await executeQuery(key, "check_pagefile", {});
    expect(q.result).toBeLessThanOrEqual(CRITICAL);
    expect(Object.keys(perfOf(q)).length).toBeGreaterThan(0);
  });

  // --- warmup-state -----------------------------------------------------------
  // The warm-up window itself is over by the time the suite runs (beforeAll
  // waited it out), so these pin the parts that hold deterministically: the
  // option parses as a REST `k=v` token, it leaves a sampled result alone,
  // and a typo is rejected up front instead of surfacing at the next restart.

  /** Collector-backed checks that carry warmup-state on this platform. */
  const WARMUP_CHECKS = onWindows
    ? ["check_cpu", "check_load"]
    : ["check_cpu", "check_memory", "check_pagefile", "check_network"];

  it.each(WARMUP_CHECKS)(
    "%s ignores warmup-state once the collector has sampled",
    async (command) => {
      // beforeAll only gates the CPU ring; poll in case this one lags behind it.
      const q = await pollQuery(
        key,
        command,
        { "warmup-state": "critical", warning: "none", critical: "none", "empty-state": "ok" },
        (r) => !/initializing/i.test(messageOf(r)),
      );
      expect(messageOf(q)).not.toMatch(/initializing/i);
      expect(q.result).toBe(OK);
    },
  );

  it.each(WARMUP_CHECKS)("%s rejects an unknown warmup-state", async (command) => {
    const q = await executeQuery(key, command, { "warmup-state": "okay" });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/Invalid warmup-state: okay/);
  });

  it.each(WARMUP_CHECKS)("%s takes the short status spellings for warmup-state", async (command) => {
    const q = await executeQuery(key, command, { "warmup-state": "warn" });
    expect(messageOf(q)).not.toMatch(/Invalid warmup-state/);
  });

  it("check_cpu accepts a valued cores=true over REST", async () => {
    // REST sends the flag as one `cores=true` token, which a bool_switch
    // rejects with "does not take any arguments".
    const q = await executeQuery(key, "check_cpu", {
      cores: "true",
      warning: "none",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${core}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/core/);
  });

  it("check_cpu rejects a zero time window", async () => {
    const q = await executeQuery(key, "check_cpu", { time: "0s" });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/Invalid time '0s': the window must be at least one second/);
  });

  it("check_cpu reports an invalid time= whatever warmup-state says", async () => {
    // Option errors are answered before the collector is consulted, so this
    // holds in and after the warm-up alike.
    const q = await executeQuery(key, "check_cpu", { time: "5x", "warmup-state": "ok" });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/Invalid time '5x'/);
  });

  // --- check_process ---------------------------------------------------------

  it("check_process finds our own process running", async () => {
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax": "${exe}: ${state}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(new RegExp(`${SELF_RE.source}: started`, "i"));
  });

  it("check_process exposes page_fault, peak sizes and creation time", async () => {
    // macOS keeps no per-process peaks; the case below covers it there.
    if (onDarwin) return;
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax":
        "pf=${page_fault} peak_ws=${peak_working_set} peak_virt=${peak_virtual} created=${creation}",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    expect(msg).toMatch(/pf=\d+/);
    // A running process has touched memory: peaks must be strictly positive.
    expect(msg).toMatch(/peak_ws=[1-9]\d*/);
    expect(msg).toMatch(/peak_virt=[1-9]\d*/);
    expect(msg).toMatch(/created=\S+/);
    expect(msg).not.toMatch(/created=0(\s|$)/);
  });

  it("check_process reports unknown peaks and real counters for its own process (macOS)", async () => {
    if (!onDarwin) return;
    // Our own process's task info is always readable, so the counters are
    // values; the peaks, which macOS does not keep, are unknown rather than 0
    // and never trip a threshold.
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax":
        "own=${working_set} peak_ws=${peak_working_set} peak_virt=${peak_virtual} created=${creation}",
      critical: "peak_working_set > 1k or peak_virtual > 1k",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    expect(msg).toMatch(/peak_ws=unknown peak_virt=unknown/);
    expect(msg).not.toMatch(/own=unknown/);
    expect(msg).not.toMatch(/created=0(\s|$)/);
  });

  it("check_process reports cumulative CPU seconds without delta (time == kernel + user)", async () => {
    // Without delta the kernel/user/time keywords are cumulative CPU seconds and
    // need no collector. `time` must equal kernel + user — it used to always read
    // 0 because total_time was only ever populated by the delta path.
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax": "user=${user} kernel=${kernel} time=${time}",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    const m = /user=(\d+) kernel=(\d+) time=(\d+)/.exec(msg);
    expect(m).not.toBeNull();
    const [, user, kernel, time] = m!.map(Number);
    expect(time).toBe(user + kernel);
  });

  it("check_process peak_pagefile is never below pagefile (Windows)", async () => {
    if (!onWindows) return;
    // pagefile is the current commit charge and peak_pagefile its high-water
    // mark; the two used to read each other's counter. The never-true warning
    // only exists to emit both perf values, forced to bytes so they compare.
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      warning: "pagefile < 0 or peak_pagefile < 0",
      "perf-config": "*(unit:B)",
    });
    expect(q.result).toBe(OK);
    const perf = Object.entries(perfOf(q));
    const current = perf.find(([label]) => label.endsWith(" pf_use"))?.[1].value;
    const peak = perf.find(([label]) => label.endsWith(" ppf_use"))?.[1].value;
    expect(typeof current).toBe("number");
    expect(typeof peak).toBe("number");
    expect(current as number).toBeGreaterThan(0);
    expect(peak as number).toBeGreaterThanOrEqual(current as number);
  });

  it("check_process rss is an alias for working_set", async () => {
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax": "rss=${rss} ws=${working_set}",
    });
    expect(q.result).toBe(OK);
    // Both render the same human-readable size (e.g. "20.309MB"); rss is a
    // straight alias for working_set, so the two must be identical.
    const m = /rss=(\S+) ws=(\S+)/.exec(messageOf(q));
    expect(m).not.toBeNull();
    expect(m![1]).toBe(m![2]);
  });

  it("check_process memory_pct is rss over the installed memory", async () => {
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      warning: "memory_pct > 100",
      critical: "memory_pct < 0",
      "byte-unit": "B",
      decimals: "0",
      "top-syntax": "${list}",
      "detail-syntax": "mem=${memory_pct} rss=${rss} cpu=[${cpu_pct}]",
    });
    expect(q.result).toBe(OK);
    const m = /mem=(\d+\.\d\d) rss=(\d+)B cpu=\[(\S+)\]/.exec(messageOf(q));
    expect(m).not.toBeNull();
    // Two decimals, so within a hundredth of a percent of what this machine has.
    expect(Math.abs(Number(m![1]) - (100 * Number(m![2])) / os.totalmem())).toBeLessThan(0.02);
    // Not measured without delta=true: unknown, not 0.
    expect(m![3]).toBe("unknown");
  });

  it("check_process delta=true measures cpu_pct and keeps every process (Unix)", async () => {
    if (onWindows) return; // Needs `process cpu = true` there, which this suite leaves off.
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      delta: "true",
      warning: "cpu_pct > 100",
      critical: "count < 1",
      "top-syntax": "${list}",
      "detail-syntax": "cpu=${cpu_pct}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/cpu=\d+\.\d\d/);
  });

  it("check_process accepts 'running' as a synonym for 'started'", async () => {
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      warning: "state != 'running'",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${exe}=${state}",
    });
    expect(q.result).toBe(OK);
    // The rendered state is still "started" for back-compat.
    expect(messageOf(q)).toMatch(new RegExp(`${SELF_RE.source}=started`, "i"));
  });

  it("check_process resolve-owner=true populates username/uid (Windows)", async () => {
    if (!onWindows) return;
    // Owner resolution is opt-in. Scoped to our own process, so the lookup is a
    // single (local) account and fast. Default (no flag) leaves username empty.
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "resolve-owner": "true",
      "top-syntax": "${list}",
      "detail-syntax": "user=[${username}] uid=[${uid}]",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    // Our process has an owner; both the name and the SID should be non-empty.
    expect(msg).toMatch(/user=\[[^\]]+\]/);
    expect(msg).toMatch(/uid=\[S-\d[-\d]+\]/); // a SID string
  });

  it("check_process names the processes that have no image file (Windows)", async () => {
    if (!onWindows) return;
    // System (pid 4) has no path to read, whatever the agent's rights; it is
    // named from the process snapshot, and so is found by its name.
    const q = await executeQuery(key, "check_process", {
      process: "System",
      filter: "none",
      warning: "none",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${exe}:${pid}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toBe("System:4");
  });

  it("check_process lists the System Idle Process only with scan-idle (Windows)", async () => {
    if (!onWindows) return;
    const list = async (extra: Record<string, string>) =>
      messageOf(
        await executeQuery(key, "check_process", {
          filter: "pid = 0",
          "top-syntax": "${list}",
          "detail-syntax": "${exe}:${pid}:${state}",
          "empty-state": "ok",
          ...extra,
        }),
      );
    expect(await list({})).not.toContain("System Idle Process");
    expect(await list({ "scan-idle": "true" })).toBe("System Idle Process:0:started");
  });

  it("check_process total=true keeps its counters with scan-idle (Windows)", async () => {
    if (!onWindows) return;
    // The idle row has no counters to read. Summed into the total it would
    // turn the total's own counters to "unknown" as well.
    const total = async (extra: Record<string, string>) => {
      const q = await executeQuery(key, "check_process", {
        filter: `pid = 0 or exe = '${SELF_EXE}'`,
        total: "true",
        warning: "none",
        critical: "none",
        "top-syntax": "${list}",
        "detail-syntax": "${exe}=${handles}",
        ...extra,
      });
      return messageOf(q)
        .split(", ")
        .find((row) => row.startsWith("total="));
    };
    expect(await total({})).toMatch(/^total=\d+$/);
    expect(await total({ "scan-idle": "true" })).toMatch(/^total=\d+$/);
  });

  itOnElevatedWindows()("check_process reads a protected process's CPU times through the limited handle (Windows)", async () => {
    // csrss.exe is a protected process: even an elevated agent can only open
    // it with PROCESS_QUERY_LIMITED_INFORMATION, and an unelevated one cannot
    // open it at all - it is not listed, so these cases need elevation. Elevated,
    // it must still be listed as
    // started, and the counters that right allows must be real readings: the
    // creation time (what delta=true matches the collector's CPU% on) used to
    // be 0 here, and time/handles a 0 that looked like a measurement.
    const q = await executeQuery(key, "check_process", {
      process: "csrss.exe",
      "top-syntax": "${list}",
      "detail-syntax": "${exe}=${state} time=${time} handles=${handles} created=${creation}",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    expect(msg).toMatch(/csrss\.exe=started time=\d+ handles=\d+ created=\S+/i);
    expect(msg).not.toMatch(/created=0(\s|,|$)/);
  });

  itOnElevatedWindows()("check_process reports unread counters as unknown, not 0 (Windows)", async () => {
    // scan-info=false reads no counters at all, so this pins the contract
    // deterministically: every counter keyword renders unknown, the thresholds
    // on them do not fire (creation used to read as 1970, which tripped
    // "creation < -7d"), and they emit no perf data. csrss.exe is a protected
    // process, opened with the limited right only, so limited is set.
    const q = await executeQuery(key, "check_process", {
      process: "csrss.exe",
      "scan-info": "false",
      warning: "handles < 1000000",
      critical: "creation < -7d or working_set < 1G or time < 1000000",
      "top-syntax": "${list}",
      "detail-syntax":
        "${exe}=${state} limited=${limited} handles=${handles} ws=${working_set} time=${time} created=${creation}",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    expect(msg).toMatch(
      /csrss\.exe=started limited=(1|true) handles=unknown ws=unknown time=unknown created=unknown/i,
    );
    const labels = Object.keys(perfOf(q)).join(" | ");
    expect(labels).not.toMatch(/handle count|ws_size|total|creation/);
  });

  it("check_process leaves username empty without resolve-owner (Windows)", async () => {
    if (!onWindows) return;
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax": "user=[${username}]",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/user=\[\]/); // owner not resolved by default
  });

  it("check_process resolve-owner=true populates username (Linux)", async () => {
    if (onWindows) return; // Windows resolves a SID; covered by its own test above.
    // uid needs no flag (it is read straight out of /proc/<pid>/status), the
    // name does because it goes through NSS.
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "resolve-owner": "true",
      "top-syntax": "${list}",
      "detail-syntax": "user=[${username}] uid=[${uid}]",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    expect(msg).toMatch(/user=\[[^\]]+\]/);
    expect(msg).toMatch(/uid=\[\d+\]/); // a numeric uid, not a SID
  });

  it("check_process reports a numeric uid without resolve-owner (Linux)", async () => {
    if (onWindows) return;
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax": "user=[${username}] uid=[${uid}]",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    expect(msg).toMatch(/user=\[\]/); // name not resolved by default
    expect(msg).toMatch(/uid=\[\d+\]/); // ...but the uid is always there
  });

  it("check_process uid is numerically thresholdable (Linux)", async () => {
    if (onWindows) return;
    // The point of uid being an int rather than a string: `uid < 1000` selects
    // system accounts. Our own process is owned by whoever runs the suite, so
    // assert on the expression evaluating rather than on a specific verdict.
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      warning: "none",
      critical: "uid < 0", // never true: uid is always known for a live process
      "top-syntax": "${list}",
      "detail-syntax": "${exe} uid=${uid}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/uid=\d+/);
  });

  it("check_process exposes ppid (Linux)", async () => {
    if (onWindows) return;
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax": "pid=${pid} ppid=${ppid}",
    });
    expect(q.result).toBe(OK);
    const m = /pid=(\d+) ppid=(\d+)/.exec(messageOf(q));
    expect(m).not.toBeNull();
    const [, pid, ppid] = m!.map(Number);
    expect(pid).toBeGreaterThan(0);
    // We were started by the test harness, so we have a real parent that is
    // not ourselves.
    expect(ppid).toBeGreaterThan(0);
    expect(ppid).not.toBe(pid);
  });

  it("check_process proc_state reports the raw scheduler state (Unix)", async () => {
    if (onWindows) return;
    // A live process is in one of the running states; `state` stays "started".
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax": "state=${state} proc_state=${proc_state}",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    expect(msg).toMatch(/state=started/);
    expect(msg).toMatch(/proc_state=(running|sleeping|disk_sleep|idle)/);
  });

  it("check_process proc_state is usable in threshold expressions (Linux)", async () => {
    if (onWindows) return;
    // The canonical use: alert on zombies. We are not a zombie, so this must
    // come back OK — and it must parse, which is the real assertion (an
    // unknown state name would evaluate to `unknown` and never match).
    const q = await executeQuery(key, "check_process", {
      process: "*",
      warning: "none",
      critical: "proc_state = 'zombie' and exe = 'definitely-not-a-real-process'",
      "top-syntax": "${status}: ${count} processes",
    });
    expect(q.result).toBe(OK);
  });

  it("check_process exposes elapsed seconds since start (Linux)", async () => {
    if (onWindows) return;
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax": "elapsed=${elapsed}",
    });
    expect(q.result).toBe(OK);
    const elapsed = Number(/elapsed=(\d+)/.exec(messageOf(q))?.[1]);
    // The instance has been up since beforeAll; a sane age is seconds to
    // minutes, and certainly less than a day.
    expect(elapsed).toBeGreaterThanOrEqual(0);
    expect(elapsed).toBeLessThan(86_400);
  });

  it("check_process delta=true reports CPU as a percentage (Linux)", async () => {
    // CheckSystemUnix computes the delta in-line (sample/sleep/sample); Windows
    // sources it from the background collector, covered in its own describe below.
    if (onWindows) return;
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      delta: "true",
      "top-syntax": "${list}",
      "detail-syntax": "cpu=${time} user=${user} kernel=${kernel}",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    const cpu = Number(/cpu=(\d+)/.exec(msg)?.[1]);
    expect(cpu).toBeGreaterThanOrEqual(0);
    expect(cpu).toBeLessThanOrEqual(100);
    expect(msg).toMatch(/user=\d+ kernel=\d+/);
  });

  it("check_process delta=true is UNKNOWN and names the setting when the collector is off (Windows)", async () => {
    // On Windows the CPU% for delta comes from the 'process cpu' collector,
    // which is NOT enabled on this instance. delta=true must fail fast telling
    // the user which flag to set — regardless of whether the CPU fields appear
    // in the syntax — rather than silently returning OK / cumulative seconds.
    if (!onWindows) return;
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      delta: "true",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/process cpu/i);
  });

  // Regression: `total` is a boolean option passed over REST as the token
  // `total=true`. It must be declared po::value<bool>()->implicit_value(true),
  // not po::bool_switch — the latter rejects a value with "option '--total'
  // does not take any arguments".
  it("check_process total=true accepts a valued boolean over REST", async () => {
    const q = await executeQuery(key, "check_process", {
      process: SELF_EXE,
      total: "true",
      "top-syntax": "${total}",
      "detail-syntax": "${exe}",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments/);
    expect(q.result).toBe(OK);
  });

  // --- check_process_history -------------------------------------------------

  it("check_process_history tracks our process with times_seen=1", async () => {
    // Both platforms synthesise a seen=0 placeholder row for a requested but
    // not-yet-sampled process, so wait for a real sighting (seen >= 1). The
    // Linux collector samples /proc once per second; the Windows one only
    // refreshes process history every ~12s.
    const args = {
      process: SELF_EXE,
      "top-syntax": "${list}",
      "detail-syntax": "${exe} seen=${times_seen} running=${running}",
    };
    const q = await pollQuery(
      key,
      "check_process_history",
      args,
      (r) => r.result === OK && new RegExp(`${SELF_RE.source} seen=[1-9]`, "i").test(messageOf(r)),
    );
    expect(q.result).toBe(OK);
    // times_seen counts starts, not samples: a continuously-running process
    // must stay at exactly 1 no matter how long the collector has run.
    expect(messageOf(q)).toMatch(new RegExp(`${SELF_RE.source} seen=1 running=true`, "i"));
  });

  it("check_process_history_new sees our recently-started process", async () => {
    const q = await pollQuery(
      key,
      "check_process_history_new",
      { time: "1h", "top-syntax": "${list}", "detail-syntax": "${exe}" },
      (r) => new RegExp(SELF_RE.source, "i").test(messageOf(r)),
    );
    // nscp itself started seconds ago, so it must appear in the 1h window.
    expect(messageOf(q)).toMatch(SELF_RE);
    expect(q.result).toBe(OK);
  });

  // --- hardware-dependent checks ---------------------------------------------

  it("check_battery reports charge or the documented no-battery contract", async () => {
    // No battery flows through the filter's empty-state on both platforms
    // (default "warning"); pin it to OK so battery-less CI hosts are
    // deterministic AND the user-configurable empty-state is exercised.
    const q = await executeQuery(key, "check_battery", { "empty-state": "ok" });
    // Which contract applies is decided by the empty-syntax message, not by
    // hunting for a perf label: the perf counter is named after the battery
    // (${name} - "BAT1", "BAT0", ...), so a machine that *has* one has no perf
    // key containing "charge" and used to be mistaken for a machine without.
    if (/no battery found/i.test(messageOf(q))) {
      // No (usable) battery on this machine (typical CI/VM): zero rows match,
      // so the pinned empty-state decides the result and the empty-syntax
      // renders the informative message.
      expect(q.result).toBe(OK);
      expect(Object.keys(perfOf(q))).toHaveLength(0);
      return;
    }
    // A battery is present: one perf counter per battery carrying its charge
    // percent, and the detail-syntax renders "<name>: <n>% (<source>, <status>)".
    expect(q.result).toBeLessThanOrEqual(CRITICAL);
    const perf = Object.entries(perfOf(q));
    expect(perf.length).toBeGreaterThan(0);
    for (const [label, entry] of perf) {
      expect(label).not.toEqual("");
      expect(entry.value).toBeGreaterThanOrEqual(0);
      expect(entry.value).toBeLessThanOrEqual(100);
    }
    expect(messageOf(q)).toMatch(/\d+% \(/);
  });

  it("check_temperature reports sensors or UNKNOWN without hardware", async () => {
    // Windows serves this from the collector cache and the first WMI sweep
    // can take several seconds, during which the check reports the same
    // UNKNOWN as a machine without sensors — poll the warm-up out so a final
    // UNKNOWN is a definitive no-hardware answer. Linux reads /sys directly,
    // so the first (and only) query already settles it.
    const args = {
      warning: "temperature > 1000",
      critical: "temperature > 1000",
    };
    const q = await pollQuery(
      key,
      "check_temperature",
      args,
      (r) => r.result !== UNKNOWN,
      onWindows ? 20_000 : 1,
    );
    if (q.result === UNKNOWN) {
      expect(messageOf(q)).toMatch(/no temperature sensors/i);
      return; // No sensors (typical VM/WSL) — contract holds.
    }
    expect(q.result).toBe(OK);
    const temps = Object.values(perfOf(q)).map((p) => p.value as number);
    expect(temps.length).toBeGreaterThan(0);
    for (const t of temps) {
      expect(t).toBeGreaterThan(-60);
      expect(t).toBeLessThan(150);
    }
  });

  it("check_sensors reports fans/voltages/clocks or UNKNOWN without sensors", async () => {
    // Read when the check runs on every platform (hwmon on Linux, the
    // LibreHardwareMonitor / OpenHardwareMonitor WMI provider on Windows), so
    // there is no collector to warm up. The thresholds are pinned to values
    // no sensor reaches: the result then depends on whether the host has
    // sensors, never on what they read.
    const args = {
      warning: "rpm > 10000000",
      critical: "voltage > 10000000 or clock > 100000000",
    };
    const q = await executeQuery(key, "check_sensors", args);
    if (q.result === UNKNOWN) {
      // No sensors (a VM, a CI runner, Windows without the helper, macOS):
      // the documented contract, with the reason after the colon.
      expect(messageOf(q)).toMatch(/^No hardware sensors found: \S/);
      return;
    }
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/All \d+ sensor\(s\) seem ok/);
    const perf = Object.values(perfOf(q));
    expect(perf.length).toBeGreaterThan(0);
    for (const p of perf) {
      expect(String(p.unit ?? "")).toMatch(/^(rpm|V|MHz)$/);
      expect(p.value as number).toBeGreaterThan(-1000);
    }
  });

  it("check_sensors accepts its options over REST and filters by type", async () => {
    // A valued boolean (show-all=true) and a filter on a keyword every row
    // has: with sensors the type that does not exist matches nothing, which
    // is the empty state (UNKNOWN by default, OK when asked for); without
    // sensors the no-data answer comes first. Either way the options parsed.
    const q = await executeQuery(key, "check_sensors", {
      filter: "type = 'no-such-type'",
      "show-all": "true",
      "empty-state": "ok",
    });
    if (q.result === UNKNOWN) {
      expect(messageOf(q)).toMatch(/^No hardware sensors found: \S/);
      return;
    }
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/No sensors match the filter/);
  });

  it("check_cpu_frequency reports clocks or UNKNOWN without cpufreq", async () => {
    // Perf entries are only generated for variables referenced by thresholds
    // and are keyed by the record's ${name}, so pin the thresholds to
    // current_mhz and find its perf entry via the MHz unit. Same Windows
    // collector warm-up dance as check_temperature above.
    const args = {
      warning: "current_mhz > 999999",
      critical: "current_mhz > 999999",
    };
    const q = await pollQuery(
      key,
      "check_cpu_frequency",
      args,
      (r) => r.result !== UNKNOWN,
      onWindows ? 20_000 : 1,
    );
    if (q.result === UNKNOWN) {
      expect(messageOf(q)).toMatch(/no cpu frequency/i);
      return; // No cpufreq/WMI clock data (typical VM/WSL) — contract holds.
    }
    expect(q.result).toBe(OK);
    const mhz = Object.values(perfOf(q)).find((p) => /mhz/i.test(String(p.unit ?? "")));
    expect(mhz).toBeDefined();
    expect(mhz!.value as number).toBeGreaterThan(0);
  });

  it("check_cpu_frequency exposes CPU inventory keywords (Windows)", async () => {
    if (!onWindows) return; // architecture/l2_cache/l3_cache come from Win32_Processor.
    const q = await pollQuery(
      key,
      "check_cpu_frequency",
      {
        warning: "l2_cache > 999999G",
        critical: "l3_cache > 999999G",
        "detail-syntax": "arch=${architecture} cores=${cores}/${logical_processors} l2=${l2_cache} l3=${l3_cache}",
      },
      (r) => r.result !== UNKNOWN,
      20_000,
    );
    if (q.result === UNKNOWN) {
      expect(messageOf(q)).toMatch(/no cpu frequency/i);
      return; // Same no-WMI-clock-data contract as the base test above.
    }
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    // Architecture always maps to a name; cache sizes render as sizes (0B on
    // VMs that do not report them).
    expect(msg).toMatch(/arch=(x86|x64|ARM64|ARM|ia64|unknown)/);
    expect(msg).toMatch(/cores=[1-9]\d*\/[1-9]\d*/);
    expect(msg).toMatch(/l2=\S+ l3=\S+/);
  });

  it("check_cpu_frequency load_pct is a sample or explicitly absent (Windows, #1391)", async () => {
    if (!onWindows) return; // load_pct comes from Win32_Processor.LoadPercentage.
    const q = await pollQuery(
      key,
      "check_cpu_frequency",
      {
        // LoadPercentage is 0-100 and a missing sample compares sure-false,
        // so these never trip: deterministic OK whenever there is data at all.
        warning: "load_pct > 100",
        critical: "load_pct > 100",
        "detail-syntax": "load=${load_pct}",
      },
      (r) => r.result !== UNKNOWN,
      20_000,
    );
    if (q.result === UNKNOWN) {
      expect(messageOf(q)).toMatch(/no cpu frequency/i);
      return; // Same no-WMI-clock-data contract as the base test above.
    }
    expect(q.result).toBe(OK);
    // A cycle where WMI has no LoadPercentage sample renders the explicit
    // no-value marker; it must never become a fabricated 0 or discard the
    // whole collection (#1391).
    expect(messageOf(q)).toMatch(/load=(\d{1,3}\b|no load sample)/);
  });

  // --- check_network ----------------------------------------------------------

  it("check_network lists at least one interface with throughput perf", async () => {
    const args = {
      warning: "throughput > 999999999999",
      critical: "throughput > 999999999999",
    };
    // Both platforms serve this from the background collector: Linux returns
    // UNKNOWN before its first sample while Windows renders an empty OK, so
    // poll until interface perf data actually appears.
    const q = await pollQuery(
      key,
      "check_network",
      args,
      (r) => r.result !== UNKNOWN && Object.keys(perfOf(r)).length > 0,
    );
    expect(q.result).toBe(OK);
    expect(Object.keys(perfOf(q)).length).toBeGreaterThan(0);
  });

  // `total` adds one record that sums the interfaces the filter keeps. It is a
  // valued option over REST (`total=true`, `total=only`), on both platforms.
  it("check_network has the counters since boot beside the rates", async () => {
    const args = {
      filter: "none",
      warning: "none",
      critical: "received_total < 0 or tx_dropped < 0 or discards_in < 0 or errors_out < 0",
      "top-syntax": "${list}",
      "detail-syntax":
        "${name}=${received_total}/${sent_total}/${received_packets_total}/${sent_packets_total}/${rx_errors}/${tx_errors}/${rx_dropped}/${tx_dropped}/${errors_in}/${errors_out}/${discards_in}/${discards_out}",
    };
    const q = await pollQuery(key, "check_network", args, (r) => /=\d/.test(messageOf(r)));
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/=\d+(\/\d+){11}(,|$)/);
  });

  it("check_network compares the packet rates with each other and a list", async () => {
    const [rx, tx] = onWindows ? ["packets_in", "packets_out"] : ["received_packets", "sent_packets"];
    const args = {
      warning: `${rx} >= ${tx} or ${rx} < ${tx}`,
      critical: `${rx} in (-1, -2)`,
      "top-syntax": "%(list)",
      "detail-syntax": `%(${rx})/%(${tx})`,
      decimals: "0",
    };
    const q = await pollQuery(key, "check_network", args, (r) => r.result === WARNING);
    expect(q.result).toBe(WARNING);
    expect(messageOf(q)).toMatch(/^\d+\/\d+(, \d+\/\d+)*$/);
  });

  // One snapshot rendered the whole list, but the total is the rounded sum and
  // not the sum of the rounded rows: each number shown is off by half at most.
  const expectRoundedSum = (total: number, parts: number[]) => {
    const sum = parts.reduce((a, b) => a + b, 0);
    expect(Math.abs(total - sum)).toBeLessThanOrEqual((parts.length + 1) / 2);
  };

  it("check_network total=true adds a total record that is the sum of the interfaces", async () => {
    const args = {
      total: "true",
      warning: "none",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${name}=${throughput}",
    };
    const q = await pollQuery(
      key,
      "check_network",
      args,
      (r) => r.result !== UNKNOWN && /total=\d+/.test(messageOf(r)),
    );
    expect(q.result).toBe(OK);
    const rows = messageOf(q)
      .split(", ")
      .map((row) => {
        const at = row.lastIndexOf("=");
        return { name: row.slice(0, at), throughput: Number(row.slice(at + 1)) };
      });
    const total = rows.filter((r) => r.name === "total");
    const interfaces = rows.filter((r) => r.name !== "total");
    // One total, after the interfaces it adds up, and at least one of those.
    expect(total).toHaveLength(1);
    expect(rows[rows.length - 1].name).toBe("total");
    expect(interfaces.length).toBeGreaterThan(0);
    expectRoundedSum(total[0].throughput, interfaces.map((r) => r.throughput));
  });

  it("check_network total=only reports the total alone, of the interfaces the filter keeps", async () => {
    const base = {
      warning: "none",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${name}:${is_total}",
    };
    const only = await pollQuery(
      key,
      "check_network",
      { ...base, total: "only" },
      (r) => r.result !== UNKNOWN,
    );
    expect(only.result).toBe(OK);
    expect(messageOf(only)).toBe("total:1");

    // The filter is written for interfaces: this one does not keep a record
    // named "total". It still says what is added up, and the total is reported.
    const filtered = await executeQuery(key, "check_network", {
      ...base,
      total: "only",
      filter: "name != 'total'",
    });
    expect(filtered.result).toBe(OK);
    expect(messageOf(filtered)).toBe("total:1");

    // With the interfaces listed too, the same filter leaves the total alone.
    const withRows = await executeQuery(key, "check_network", {
      ...base,
      total: "true",
      filter: "name != 'total'",
    });
    expect(messageOf(withRows)).toMatch(/:0, total:1$/);
  });

  // show-query prints a query that runs as the same check: the filter as it
  // was written, not the one the total is let through with.
  it("check_network show-query keeps the written filter beside total", async () => {
    const q = await executeQuery(key, "check_network", {
      total: "only",
      filter: "name != 'no-such-interface'",
      "show-query": "true",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toContain(`"filter=name != 'no-such-interface'"`);
    expect(messageOf(q)).toContain(`"total=only"`);
    expect(messageOf(q)).not.toContain("is_total");
  });

  // A total of nothing is not a healthy zero: an interface that went away, or
  // a collector with no data, has to read as it does without `total`.
  it("check_network reports no total when the filter keeps no interface", async () => {
    for (const total of ["true", "only"]) {
      const none = await executeQuery(key, "check_network", {
        total,
        warning: "none",
        critical: "none",
        filter: "name = 'no-such-interface'",
        "top-syntax": "${list}",
        "detail-syntax": "${name}:${is_total}",
      });
      expect(none.result).toBe(CRITICAL);
      expect(messageOf(none)).not.toContain("total:1");

      const allowed = await executeQuery(key, "check_network", {
        total,
        warning: "none",
        critical: "none",
        filter: "name = 'no-such-interface'",
        "empty-state": "ok",
        "top-syntax": "${list}",
        "detail-syntax": "${name}:${is_total}",
      });
      expect(allowed.result).toBe(OK);
      expect(messageOf(allowed)).not.toContain("total:1");
    }
  });

  // A filter that reads no keyword of the interface lets the total through
  // like any other, so it has to add up what it lists.
  it("check_network total adds up the interfaces a constant filter lists", async () => {
    const q = await executeQuery(key, "check_network", {
      total: "true",
      warning: "none",
      critical: "none",
      filter: "1 = 1",
      "top-syntax": "${list}",
      "detail-syntax": "${name}=${throughput}",
    });
    expect(q.result).toBe(OK);
    const rows = messageOf(q)
      .split(", ")
      .map((row) => {
        const at = row.lastIndexOf("=");
        return { name: row.slice(0, at), throughput: Number(row.slice(at + 1)) };
      });
    const interfaces = rows.filter((r) => r.name !== "total");
    expect(interfaces.length).toBeGreaterThan(0);
    expect(rows[rows.length - 1].name).toBe("total");
    expectRoundedSum(rows[rows.length - 1].throughput, interfaces.map((r) => r.throughput));
  });

  it("check_network thresholds apply to the total, and total=false is the check as it was", async () => {
    const alerting = await executeQuery(key, "check_network", {
      total: "only",
      warning: "none",
      critical: "throughput >= 0",
      "top-syntax": "${status}: ${list}",
      "detail-syntax": "${name}",
    });
    expect(alerting.result).toBe(CRITICAL);
    expect(messageOf(alerting)).toContain("total");
    // Perfdata for the total is labelled by its name.
    expect(Object.keys(perfOf(alerting)).some((k) => k.startsWith("total"))).toBe(true);

    const plain = await executeQuery(key, "check_network", {
      total: "false",
      warning: "none",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "${name}:${is_total}",
    });
    expect(messageOf(plain)).not.toContain("total:1");
    expect(messageOf(plain)).toMatch(/:0/);

    const refused = await executeQuery(key, "check_network", { total: "sometimes" });
    expect(refused.result).toBe(UNKNOWN);
    expect(messageOf(refused)).toContain("expected true, false or only");
  });

  // --- check_service summary (Windows) ---------------------------------------

  // `summary` is a new opt-in boolean (§4.6). Like every REST boolean it must be
  // declared po::value<bool>()->implicit_value(true), NOT po::bool_switch, or
  // REST's `summary=true` token is rejected with "does not take any arguments".
  it("check_service summary=true emits aggregate state-count perfdata (Windows)", async () => {
    if (!onWindows) return; // summary was added to the Windows CheckSystem check_service.
    const q = await executeQuery(key, "check_service", {
      summary: "true",
      filter: "none",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments/);
    const perf = perfOf(q);
    // The five rollup counters must be present and consistent.
    expect(perf["service_count"]).toBeDefined();
    expect(perf["running_services"]).toBeDefined();
    expect(perf["stopped_services"]).toBeDefined();
    expect(perf["paused_services"]).toBeDefined();
    expect(perf["pending_services"]).toBeDefined();
    const total = perf["service_count"].value as number;
    const parts =
      (perf["running_services"].value as number) +
      (perf["stopped_services"].value as number) +
      (perf["paused_services"].value as number) +
      (perf["pending_services"].value as number);
    expect(total).toBeGreaterThan(0);
    // Every service falls into one of the tallied buckets (or an untracked state),
    // so the parts can never exceed the total.
    expect(parts).toBeLessThanOrEqual(total);
  });

  // --- check_service empty result set (#1499) --------------------------------

  // A filter which matched no service used to terminate the whole agent: the
  // default warn/crit (`not state_is_perfect()` / `not state_is_ok()`) are
  // re-evaluated with no service bound once the result set is empty, and both
  // read the service straight off the evaluation context. The check must
  // return its documented empty contract instead — and, more to the point, the
  // process has to still be there for the queries after this one.
  it("check_service with a filter that matches nothing returns UNKNOWN", async () => {
    const q = await executeQuery(key, "check_service", {
      filter: "name = 'nosuchservice-1499'",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/No services found/i);

    // The agent survived: a second query still answers.
    const alive = await executeQuery(key, "check_service", { filter: "none" });
    expect(alive.result).not.toBeUndefined();
  });

  // --- empty result sets ------------------------------------------------------

  // The same shape as #1499 for the other enumerating checks: a filter that
  // matches nothing must land on the check's documented empty contract, never
  // an error - and the agent must still be there afterwards.

  it("check_process with a filter that matches nothing returns UNKNOWN", async () => {
    // The default warn/crit (`state not in ('started')` / `state = 'stopped'`)
    // are object-bound and get force-evaluated with no process in the context.
    const q = await executeQuery(key, "check_process", {
      filter: "exe = 'nosuchprocess-1499.exe'",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/No processes found/i);
  });

  it("check_network with a filter that matches nothing takes the empty state", async () => {
    // check_network defaults to empty-state=critical: an interface list that
    // comes back empty is worth an alert. The option still relaxes it.
    const args = { filter: "name = 'nosuchinterface-1499'" };
    const q = await executeQuery(key, "check_network", args);
    expect(q.result).toBe(CRITICAL);
    const relaxed = await executeQuery(key, "check_network", { ...args, "empty-state": "ok" });
    expect(relaxed.result).toBe(OK);
  });

  it("check_registry_key with a filter that matches nothing returns UNKNOWN (Windows)", async () => {
    if (!onWindows) return; // the registry checks are Windows-only (CheckSystem).
    // The default crit is `not exists`, an object-bound keyword.
    const q = await executeQuery(key, "check_registry_key", {
      key: "HKLM\\SOFTWARE",
      filter: "name = 'nosuchkey-1499'",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/No registry keys found/i);
  });

  it("check_registry_value with a filter that matches nothing returns UNKNOWN (Windows)", async () => {
    if (!onWindows) return;
    const q = await executeQuery(key, "check_registry_value", {
      key: "HKLM\\SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion",
      filter: "name = 'nosuchvalue-1499'",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/No registry values found/i);
  });

  it("check_printqueue with a filter that matches nothing is OK (Windows)", async () => {
    if (!onWindows) return; // print queues are a Windows feature.
    const q = await executeQuery(key, "check_printqueue", {
      filter: "printer = 'nosuchprinter-1499'",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/No printers found/i);
  });

  it("check_printjobs with a filter that matches nothing is OK (Windows)", async () => {
    if (!onWindows) return;
    const q = await executeQuery(key, "check_printjobs", {
      filter: "printer = 'nosuchprinter-1499'",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/No print jobs queued/i);
  });

  // --- check_pending_reboot (Windows and Linux) -------------------------------

  it("check_pending_reboot returns one aggregate row with perf", async () => {
    if (onDarwin) return; // no macOS reader yet: the check reports UNKNOWN there.
    // Pin thresholds off so the result is deterministic regardless of the host's
    // actual reboot state; here we exercise the command and its perfdata. On
    // Linux, allow-unreadable keeps a kernel inventory the agent may not read
    // from turning the result UNKNOWN.
    const q = await executeQuery(key, "check_pending_reboot", {
      warning: "none",
      critical: "none",
      ...(onLinux ? { "allow-unreadable": "true" } : {}),
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/No reboot pending|Reboot required: /);
    const perf = perfOf(q);
    expect(perf["reboot_pending"]).toBeDefined();
    expect(perf["reboot_signals"]).toBeDefined();
    // pending is a 0/1 flag; signals is the number of active signals
    // (the keyword was renamed from `count`, which clashed with the generic
    // summary keyword).
    expect([0, 1]).toContain(perf["reboot_pending"].value as number);
    expect(perf["reboot_signals"].value as number).toBeGreaterThanOrEqual(0);
  });

  it("check_pending_reboot accepts per-cause boolean expressions over REST (Windows)", async () => {
    if (!onWindows) return;
    // Regression: the bool keywords (servicing/windows_update/…) must parse in
    // warn/crit expressions and not be rejected as valueless boolean options.
    const q = await executeQuery(key, "check_pending_reboot", {
      warning: "none",
      critical: "servicing = 1 or windows_update = 1",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments/);
    expect(messageOf(q)).not.toMatch(/invalid|error/i);
    expect(q.result).toBeLessThanOrEqual(CRITICAL);
  });

  it("check_pending_reboot accepts duration thresholds on age over REST", async () => {
    if (onDarwin) return;
    // age is optional ('unknown' without a timestamped signal) and
    // duration-typed: `3650d` must parse as ten years, not the number 3650 —
    // a plain type_int keyword would silently read it as seconds and fire.
    // No real host has had a reboot pending for a decade, so the result is a
    // deterministic OK whatever this machine's actual reboot state.
    const q = await executeQuery(key, "check_pending_reboot", {
      warning: "none",
      critical: "pending = 1 and age > 3650d",
      ...(onLinux ? { "allow-unreadable": "true" } : {}),
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments/);
    expect(messageOf(q)).not.toMatch(/invalid|error/i);
    expect(q.result).toBe(OK);
  });

  it("check_pending_reboot exposes the Linux signals and the running kernel (Linux)", async () => {
    if (!onLinux) return; // marker/kernel/running_kernel are the Linux keywords.
    // The per-cause bool keywords parse in a threshold, and running_kernel is
    // uname -r. A signal the agent could not read is 'unknown'. In a
    // container kernel must stay 0 - never a false positive.
    const q = await executeQuery(key, "check_pending_reboot", {
      warning: "none",
      critical: "none",
      "allow-unreadable": "true",
      "detail-syntax":
        "signals=${signals} marker=${marker} kernel=${kernel} running=${running_kernel} reasons=${reasons}",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|failed to parse|exception/i);
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(
      /signals=[0-2] marker=([01]|unknown) kernel=([01]|unknown) running=\S+ reasons=/,
    );
    expect(messageOf(q)).toContain(`running=${os.release()} `);
    const inContainer = ["/run/systemd/container", "/run/.containerenv", "/.dockerenv"].some((p) =>
      fs.existsSync(p),
    );
    if (inContainer) {
      expect(messageOf(q)).toContain("kernel=0");
    }
    if (!fs.existsSync("/run/reboot-required") && !fs.existsSync("/run/reboot-needed")) {
      expect(messageOf(q)).toContain("marker=0");
    }
  });

  it("check_pending_reboot takes allow-unreadable as a valued boolean over REST (Linux)", async () => {
    if (!onLinux) return; // the option is Linux-only.
    // The bool_switch trap: REST passes `allow-unreadable=true` as one token.
    // With thresholds pinned off the result is OK whatever the host's state.
    for (const value of ["true", "false"]) {
      const q = await executeQuery(key, "check_pending_reboot", {
        warning: "none",
        critical: "none",
        "allow-unreadable": value,
      });
      expect(messageOf(q)).not.toMatch(/does not take any arguments|failed to parse|exception/i);
      // false may legitimately be UNKNOWN on a host whose kernel inventory
      // this agent cannot read; it must then say so.
      if (q.result === UNKNOWN) {
        expect(value).toBe("false");
        expect(messageOf(q)).toMatch(/^Cannot tell whether a reboot is pending: /);
      } else {
        expect(q.result).toBe(OK);
      }
    }
  });

  // --- check_patch_age (Windows) ---------------------------------------------

  it("check_patch_age reports installed hotfixes with perf (Windows)", async () => {
    if (!onWindows) return; // check_patch_age is Windows-only (CheckSystem).
    // Default crit=missing>0 is inert without a hotfix= request, so a bare call
    // is OK and reports the aggregate.
    const q = await executeQuery(key, "check_patch_age", {});
    expect(q.result).toBe(OK);
    const perf = perfOf(q);
    // `patches` is the renamed keyword (was `count`, which clashed with the
    // generic summary keyword).
    expect(perf["patch_patches"]).toBeDefined();
    expect(perf["patch_missing"]).toBeDefined();
    // A real Windows host has at least one servicing hotfix and none missing.
    expect(perf["patch_patches"].value as number).toBeGreaterThan(0);
    expect(perf["patch_missing"].value as number).toBe(0);
  });

  it("check_patch_age exposes the age_known flag (Windows)", async () => {
    if (!onWindows) return;
    // age is optional ('unknown' when no hotfix carries an install date) and
    // age_known is the flag for that case. No host has gone 100000 days
    // unpatched, so this is a deterministic OK whether or not this machine
    // reports install dates; it proves both keywords parse over REST.
    const q = await executeQuery(key, "check_patch_age", {
      warning: "none",
      critical: "age_known = 1 and age > 100000",
    });
    expect(messageOf(q)).not.toMatch(/invalid|error/i);
    expect(q.result).toBe(OK);
  });

  it("check_patch_age is CRITICAL when a required hotfix is absent (Windows)", async () => {
    if (!onWindows) return;
    // KB0000001 cannot exist, so the presence check must flag it as missing.
    const q = await executeQuery(key, "check_patch_age", { hotfix: "KB0000001" });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toMatch(/missing: KB0000001/);
    expect(perfOf(q)["patch_missing"].value as number).toBe(1);
  });

  // --- check_installed_software (both platforms) ------------------------------

  it("check_installed_software inventories installed packages with count perf", async () => {
    // Windows walks the registry Uninstall hives; Linux asks dpkg/rpm/pacman.
    // Any real host has at least one visible package, so a bare call is an
    // OK inventory with the aggregate count as perf.
    const q = await executeQuery(key, "check_installed_software", {});
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/software packages installed/i);
    expect(perfValue(q, "count")).toBeGreaterThan(0);
  });

  it("check_installed_software policy expressions parse and stay quiet when nothing matches", async () => {
    // The unwanted-software pattern (crit=name like ...) and the
    // recent-install pattern (warn=install_date > -Nd) passed as single k=v
    // tokens — REST-style argument parsing. Nothing can match either
    // expression (no product has this name; nothing installed within 1s),
    // so the result must be a clean OK.
    const q = await executeQuery(key, "check_installed_software", {
      warning: "install_date > -1s",
      critical: "name like 'zz_no_such_product_zz'",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|failed to parse|exception/i);
    expect(q.result).toBe(OK);
  });

  it("check_installed_software flags matching software as critical", async () => {
    // Inverted match: every installed package trips the expression, proving
    // that a hit is escalated and named in the problem list.
    const q = await executeQuery(key, "check_installed_software", {
      critical: "name not like 'zz_no_such_product_zz'",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toMatch(/critical/i);
  });

  it("check_installed_software empty filter result takes the empty state", async () => {
    // The absent-unwanted-software probe: a filter matching nothing is OK
    // with the documented no-data message, never UNKNOWN or an error.
    const q = await executeQuery(key, "check_installed_software", {
      filter: "name like 'zz_no_such_product_zz'",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/no installed software found/i);
  });

  it("check_installed_software windows keywords filter machine-wide software (Windows)", async () => {
    if (!onWindows) return; // hive/architecture/system_component are registry-view concepts.
    const q = await executeQuery(key, "check_installed_software", {
      filter: "hive = 'machine' and system_component = 0",
    });
    expect(q.result).toBe(OK);
    expect(perfValue(q, "count")).toBeGreaterThan(0);
  });

  it("check_installed_software exposes the package manager keyword (Unix)", async () => {
    if (onWindows) return; // manager is the unix package-manager keyword.
    // Whatever manager owns this host, every entry carries one of these
    // values (macOS: its three sources), so filtering on the full known set
    // must keep the inventory non-empty.
    const q = await executeQuery(key, "check_installed_software", {
      filter: onDarwin
        ? "manager = 'pkgutil' or manager = 'bundle' or manager = 'homebrew'"
        : "manager = 'dpkg' or manager = 'rpm' or manager = 'pacman'",
    });
    expect(q.result).toBe(OK);
    expect(perfValue(q, "count")).toBeGreaterThan(0);
  });

  it("check_installed_software dates every package on dpkg and rpm (Linux)", async () => {
    if (!onLinux) return; // dpkg and rpm are Linux package managers.
    // dpkg-query (db-fsys:Last-Modified) and rpm (INSTALLTIME) date every
    // installed package, so an entry with no date means the date query broke;
    // pacman records none and is left out.
    const q = await executeQuery(key, "check_installed_software", {
      filter: "manager = 'dpkg' or manager = 'rpm'",
      critical: "install_date_s = ''",
    });
    expect(q.result).toBe(OK);
    expect(perfValue(q, "count")).toBeGreaterThan(0);
  });

  // --- check_kernel_memory (both platforms) -------------------------------------

  it("check_kernel_memory reports kernel gauges and fault rates with perf", async () => {
    // Windows samples the PDH Memory counters; Linux reads /proc/meminfo and
    // /proc/vmstat; macOS the Mach VM statistics. All take a 1s window for
    // the fault rates.
    const q = await executeQuery(key, "check_kernel_memory", {});
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/cache/i);
    const perf = perfOf(q);
    // The byte gauges are never zero on a live kernel. macOS has no slab;
    // wired memory is its counterpart.
    const gauge = onWindows
      ? "kernel_pool_nonpaged"
      : onDarwin
        ? "kernel_wired"
        : "kernel_slab_unreclaimable";
    expect(perf[gauge]).toBeDefined();
    expect(perf[gauge].value as number).toBeGreaterThan(0);
    expect(perf["kernel_cache"].value as number).toBeGreaterThan(0);
    expect(perf["kernel_page_faults_per_sec"]).toBeDefined();
  });

  it("check_kernel_memory size-unit and rate thresholds parse over REST", async () => {
    // Pool/slab thresholds use size units and the fault thresholds are rates,
    // all passed as single k=v tokens. Pinned so they can never trip.
    const gauge = onWindows ? "pool_nonpaged" : onDarwin ? "wired" : "slab_unreclaimable";
    const rate = onWindows ? "hard_faults_per_sec" : "major_faults_per_sec";
    const q = await executeQuery(key, "check_kernel_memory", {
      warning: `${gauge} > 999999G`,
      critical: `${rate} > 99999999`,
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|failed to parse|exception/i);
    expect(q.result).toBe(OK);
  });

  // --- check_pressure (Linux) ----------------------------------------------------

  // Whether this kernel reports pressure stall information: a file that exists
  // but refuses to be read (PSI disabled) counts as no.
  const hasPressure = () => {
    try {
      return fs.readFileSync("/proc/pressure/memory", "utf8").includes("some ");
    } catch {
      return false;
    }
  };

  it("check_pressure reports the stall averages, or why there are none", async () => {
    if (onWindows) return;
    // Pinned to what no percentage reaches, so the host's load is no matter.
    const q = await executeQuery(key, "check_pressure", {
      warning: "some_avg60 > 1000",
      critical: "full_avg10 > 1000",
    });
    if (!hasPressure()) {
      expect(q.result).toBe(UNKNOWN);
      expect(messageOf(q)).toMatch(/pressure stall information/);
      return;
    }
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/memory \d+\.\d\d% some, \d+\.\d\d% full/);
    const perf = perfOf(q);
    for (const window of ["avg10", "avg60", "avg300"]) {
      for (const kind of ["some", "full"]) {
        const entry = perf[`memory_${kind}_${window}`];
        expect(entry).toBeDefined();
        expect(entry.unit).toBe("%");
        expect(entry.value as number).toBeGreaterThanOrEqual(0);
        expect(entry.value as number).toBeLessThanOrEqual(100);
      }
    }
  });

  it("check_pressure filters by resource and alerts on a threshold", async () => {
    if (onWindows || !hasPressure()) return;
    const q = await executeQuery(key, "check_pressure", {
      filter: "resource = 'memory'",
      critical: "some_avg300 >= 0",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toContain("memory");
    expect(messageOf(q)).not.toMatch(/\bio \d|\bcpu \d/);
  });

  // --- check_oom (Linux) ---------------------------------------------------------

  it("check_oom reports the kills since boot without needing privileges", async () => {
    if (onWindows) return;
    // Pinned to what no host reaches: a runner may well have had a kill.
    const q = await executeQuery(key, "check_oom", {
      window: "24h",
      warning: "recent > 1000000",
      critical: "since_boot > 1000000",
    });
    if (onDarwin) {
      expect(q.result).toBe(UNKNOWN);
      expect(messageOf(q)).toMatch(/not supported on macOS/);
      return;
    }
    const count = /^oom_kill (\d+)$/m.exec(fs.readFileSync("/proc/vmstat", "utf8"));
    if (!count) {
      expect(q.result).toBe(UNKNOWN);
      expect(messageOf(q)).toMatch(/^No OOM kill count: /);
      return;
    }
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/killed by the OOM killer in the last 24h/);
    const perf = perfOf(q);
    // The file was read after the check, and the count only grows.
    expect(perf["oom_since_boot"].value as number).toBeLessThanOrEqual(Number(count[1]));
    expect(perf["oom_recent"].value as number).toBeLessThanOrEqual(
      perf["oom_since_boot"].value as number,
    );
  });

  it("check_oom refuses a window it cannot answer for", async () => {
    if (onWindows) return;
    const q = await executeQuery(key, "check_oom", { window: "25h" });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/Invalid window '25h'/);
  });

  // --- check_hostname (both platforms) -----------------------------------------

  it("check_hostname reports host identity", async () => {
    const q = await executeQuery(key, "check_hostname", {
      "detail-syntax": "h=${hostname} f=${fqdn} c=${fqdn_consistent}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/h=\S+ f=\S+ c=\d/);
  });

  it("check_hostname pinned identity expressions parse and stay quiet", async () => {
    // The identity-pinning policy patterns as single k=v tokens. None can
    // match: no host answers to these sentinel names.
    const q = await executeQuery(key, "check_hostname", {
      warning: "hostname = 'zz_no_such_host_zz'",
      critical: "fqdn = 'zz_no_such_fqdn_zz' or domain = 'zz.example.invalid'",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|failed to parse|exception/i);
    expect(q.result).toBe(OK);
  });

  it("check_hostname exposes the domain-join state (Windows)", async () => {
    if (!onWindows) return; // join/join_name have no Linux equivalent.
    const q = await executeQuery(key, "check_hostname", {
      "detail-syntax": "join=${join} nb=${netbios_matches_dns}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/join=(domain|workgroup|standalone|unknown) nb=\d/);
  });

  // --- check_hardware (Windows) ------------------------------------------------

  it("check_hardware inventories the machine with memory perf (Windows)", async () => {
    if (!onWindows) return; // WMI-based hardware inventory is Windows-only.
    // Even a stripped-down VM answers at least one of the four classes, so a
    // bare call is an OK inventory line with memory/module perf.
    const q = await executeQuery(key, "check_hardware", {});
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/memory module/i);
    const perf = perfOf(q);
    expect(perf["hardware_memory"]).toBeDefined();
    expect(perf["hardware_modules"]).toBeDefined();
    expect(perf["hardware_modules"].value as number).toBeGreaterThanOrEqual(0);
  });

  it("check_hardware pinned-expectation expressions parse over REST (Windows)", async () => {
    if (!onWindows) return;
    // The serial-pinning / DIMM-drop policy patterns as single k=v tokens.
    // Neither can trip: the sentinel serial matches nothing and the module
    // count is never that large.
    const q = await executeQuery(key, "check_hardware", {
      warning: "modules > 99999",
      critical: "serial = 'zz_no_such_serial_zz' or chassis like 'zz_no_such_chassis'",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|failed to parse|exception/i);
    expect(q.result).toBe(OK);
  });

  // --- check_hardware (Linux) ------------------------------------------------------

  // A host exposes an SMBIOS identity through /sys/class/dmi/id or the raw
  // table; a container or microVM has neither, and the check then gives its
  // documented no-data UNKNOWN rather than an all-empty inventory line.
  const linuxHasDmi = () =>
    fs.existsSync("/sys/class/dmi/id") || fs.existsSync("/sys/firmware/dmi/tables/DMI");

  it("check_hardware inventories the machine or reports the no-DMI result (Linux)", async () => {
    if (!onLinux) return;
    const q = await executeQuery(key, "check_hardware", {
      warning: "none",
      critical: "none",
      "detail-syntax":
        "${vendor} ${model} (${chassis}) modules=${modules} memory=${memory} src=${memory_source}",
    });
    if (linuxHasDmi()) {
      expect(q.result).toBe(OK);
      // modules is 'unknown' unless the agent may read the SMBIOS table (root).
      expect(messageOf(q)).toMatch(/modules=(\d+|unknown) memory=\S+ src=(smbios|sysfs|none)/);
      // Perf data only for the complete SMBIOS read: a fallback total or an
      // unknown module count is not graphed.
      if (!/modules=\d+ memory=\S+ src=smbios/.test(messageOf(q))) {
        expect(Object.keys(perfOf(q))).toHaveLength(0);
      }
    } else {
      expect(q.result).toBe(UNKNOWN);
      expect(messageOf(q)).toMatch(
        /No hardware inventory available: this host exposes no DMI\/SMBIOS data/,
      );
      expect(Object.keys(perfOf(q))).toHaveLength(0);
    }
  });

  it("check_hardware pinned-expectation expressions parse over REST (Linux)", async () => {
    if (!onLinux || !linuxHasDmi()) return; // the no-DMI result is covered above.
    // The same policy patterns as on Windows; the optional modules/slots
    // keywords never trip a numeric threshold while they are 'unknown'.
    const q = await executeQuery(key, "check_hardware", {
      warning: "modules > 99999 or slots > 99999",
      critical: "serial = 'zz_no_such_serial_zz' or chassis like 'zz_no_such_chassis'",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|failed to parse|exception/i);
    expect(q.result).toBe(OK);
  });

  // --- check_printqueue (Windows) --------------------------------------------

  it("check_printqueue runs and reports a valid status (Windows)", async () => {
    if (!onWindows) return; // print queues are a Windows feature.
    // A host with no printers takes empty-state=ok; hosts with idle printers are
    // also OK. With thresholds pinned off it must never be UNKNOWN/error.
    const q = await executeQuery(key, "check_printqueue", {
      warning: "none",
      critical: "none",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/printer|ok/i);
  });

  it("check_printqueue accepts the offline/error/age threshold keywords (Windows)", async () => {
    if (!onWindows) return;
    // Regression: the queue keywords must parse in warn/crit expressions and the
    // thresholds below never trip on a healthy/idle host, so the result is OK.
    const q = await executeQuery(key, "check_printqueue", {
      warning: "jobs > 999999 or oldest_job_age > 999999",
      critical: "error = 1 and offline = 1 and jobs > 999999",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|invalid|error parsing/i);
    expect(q.result).toBe(OK);
  });

  it("check_printqueue reports the driver and port of each queue (Windows)", async () => {
    if (!onWindows) return;
    // The device inventory is what tells "the queue is fine" from "the queue now
    // points at a different driver". Every Windows host has at least one queue
    // (Microsoft Print to PDF) with a driver and a port.
    const q = await executeQuery(key, "check_printqueue", {
      warning: "none",
      critical: "none",
      "detail-syntax": "${printer}|${driver}|${port}|${default}${shared}${network}",
      "top-syntax": "${list}",
    });
    expect(q.result).toBe(OK);
    // "<name>|<driver>|<port>|<3 flags>" — driver and port are never empty.
    expect(messageOf(q)).toMatch(/[^|]+\|[^|]+\|[^|]+\|[01][01][01]/);
  });

  it("check_printqueue filters on the new device keywords (Windows)", async () => {
    if (!onWindows) return;
    // Regression: the inventory keywords must be usable in filter/threshold
    // expressions, not just in the syntax strings.
    // Both syntaxes are set: a top syntax without ${list} lets the ok syntax win
    // while everything is fine, so the count would otherwise not be rendered.
    const q = await executeQuery(key, "check_printqueue", {
      filter: "driver like 'PDF' or port like 'PORTPROMPT'",
      warning: "none",
      critical: "none",
      "top-syntax": "matched ${count}",
      "ok-syntax": "matched ${count}",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|invalid|error parsing/i);
    // Microsoft Print to PDF matches on both halves of the expression, so the
    // filter has to have selected at least one queue.
    expect(messageOf(q)).toMatch(/^matched [1-9]\d*$/);
  });

  // --- check_printjobs (Windows) -----------------------------------------------

  it("check_printjobs reports the queued jobs or the empty contract (Windows)", async () => {
    if (!onWindows) return; // check_printjobs is Windows-only (CheckSystem).
    // A runner usually has an empty spooler, which is OK with the documented
    // message; when something is queued the row names it. Accept either, and
    // always expect the count perf so the queue depth can be graphed.
    const q = await executeQuery(key, "check_printjobs", { warning: "none", critical: "none" });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/No print jobs queued|by /);
    expect(perfOf(q)["count"]).toBeDefined();
  });

  it("check_printjobs exposes the per-job detail keywords (Windows)", async () => {
    if (!onWindows) return;
    // With an empty queue the detail syntax renders nothing, so this asserts the
    // keywords parse and, when a job is present, that each field is populated.
    const q = await executeQuery(key, "check_printjobs", {
      warning: "none",
      critical: "none",
      "detail-syntax": "id=${id} doc=[${document}] owner=[${owner}] status=${job_status} size=${size} pages=${pages}/${pages_printed} age=${age}",
      "top-syntax": "${list}",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|invalid|error parsing/i);
    if (/id=/.test(messageOf(q))) {
      expect(messageOf(q)).toMatch(/id=\d+ doc=\[.*\] owner=\[.*\] status=\S+ size=\d+ pages=\d+\/\d+ age=-?\d+/);
    }
  });

  it("check_printjobs accepts its status and size thresholds over REST (Windows)", async () => {
    if (!onWindows) return;
    // The status bits are valued booleans in expressions (the bool_switch trap)
    // and none of these can trip on a healthy/empty spooler. `size` is a
    // size-typed keyword, so the literal carries a unit.
    const q = await executeQuery(key, "check_printjobs", {
      warning: "size > 100G or pages > 999999 or age > 24h",
      critical: "error = 1 and blocked = 1 and user_intervention = 1",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|invalid|error parsing/i);
    expect(q.result).toBe(OK);
  });

  // --- check_gpu (Windows) ------------------------------------------------------

  it("check_gpu reports adapters or the documented no-GPU contract (Windows)", async () => {
    if (!onWindows) return; // check_gpu reads the Windows GPU performance counter sets.
    // A CI runner or a VM usually has no real GPU: the default filter drops the
    // software rasteriser and the check lands in its UNKNOWN empty state. A
    // host older than Windows 10 1709 has no counter sets at all. With a GPU,
    // thresholds that cannot fire make the verdict independent of its load.
    const q = await executeQuery(key, "check_gpu", {
      warning: "utilization > 1000",
      critical: "utilization > 1000",
    });
    if (q.result === UNKNOWN) {
      expect(messageOf(q)).toMatch(
        /No GPU adapters found|GPU performance counters are not available|could not be identified through DXGI/,
      );
      return;
    }
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/\d+% busy, .+ dedicated memory used \(\d+%\)/);
    const loads = Object.entries(perfOf(q)).filter(([label]) => label.endsWith("_utilization"));
    expect(loads.length).toBeGreaterThan(0);
    for (const [, entry] of loads) {
      expect(entry.value as number).toBeGreaterThanOrEqual(0);
      expect(entry.value as number).toBeLessThanOrEqual(100);
    }
  });

  it("check_gpu exposes its keywords for every adapter, software ones included (Windows)", async () => {
    if (!onWindows) return;
    // filter=none keeps the Microsoft Basic Render Driver, so the keywords are
    // rendered from live counters even on a host without a GPU; empty-state=ok
    // covers the host that has no display adapter at all.
    const q = await executeQuery(key, "check_gpu", {
      filter: "none",
      warning: "none",
      critical: "none",
      "empty-state": "ok",
      "top-syntax": "${list}",
      "detail-syntax": "type=${adapter_type} luid=${luid} load=${utilization} mem=${dedicated_pct}/${shared_pct} procs=${processes}",
    });
    if (q.result === UNKNOWN) {
      // No counter sets (pre-1709), or DXGI could not name the adapters -
      // empty-state=ok does not turn either into an OK.
      expect(messageOf(q)).toMatch(
        /GPU performance counters are not available|could not be identified through DXGI/,
      );
      return;
    }
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    if (/No GPU adapters found/.test(msg)) return;
    for (const row of msg.split(", ")) {
      expect(row).toMatch(/^type=(hardware|software|unknown) luid=0x[0-9A-F]{8}_0x[0-9A-F]{8} load=\d+ mem=\d+\/\d+ procs=\d+$/);
    }
  });

  // --- check_vmware_guest (Windows) ---------------------------------------------

  it("check_vmware_guest reports host contention or the documented not-a-guest contract (Windows)", async () => {
    if (!onWindows) return; // check_vmware_guest reads the VMware Tools counter sets (CheckSystem).
    // CI runners are not VMware guests: no "VM Processor" / "VM Memory" counter
    // set exists, no row is built and the check lands in its UNKNOWN empty
    // state. On a VMware guest, thresholds pinned off make the verdict
    // independent of how contended its host is.
    const q = await executeQuery(key, "check_vmware_guest", { warning: "none", critical: "none" });
    if (q.result === UNKNOWN) {
      expect(messageOf(q)).toMatch(/No VMware guest counters found \(VM Processor, VM Memory\)/);
      expect(Object.keys(perfOf(q))).toHaveLength(0);
      return;
    }
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/VMware guest: CPU stolen [\d.]+%, ballooned .+, swapped .+, host info (available|hidden|partial)/);
  });

  it("check_vmware_guest empty-state=ok makes a non-guest OK and renders its keywords on a guest (Windows)", async () => {
    if (!onWindows) return;
    const q = await executeQuery(key, "check_vmware_guest", {
      warning: "none",
      critical: "none",
      "empty-state": "ok",
      "top-syntax": "${list}",
      "detail-syntax": "info=${host_info} vcpus=${vcpus} steal=${cpu_stolen_pct} limit=${cpu_limit}",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    if (/No VMware guest counters found/.test(msg)) return;
    expect(msg).toMatch(/^info=(available|hidden|partial) vcpus=\d+ steal=[\d.]+ limit=-?\d+$/);
  });

  // --- check_w32time (Windows) -------------------------------------------------

  it("check_w32time reports the Windows Time state (Windows)", async () => {
    if (!onWindows) return; // check_w32time is Windows-only (CheckSystem).
    // The service is trigger-started on a workgroup client and always running on
    // a domain member, so pin the thresholds off and assert on the verdict text
    // rather than on a status that depends on the host's role.
    const q = await executeQuery(key, "check_w32time", { warning: "none", critical: "none" });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/Windows Time service|synchroniz/i);
  });

  it("check_w32time exposes the service, configuration and source keywords (Windows)", async () => {
    if (!onWindows) return;
    const q = await executeQuery(key, "check_w32time", {
      warning: "none",
      critical: "none",
      "detail-syntax": "svc=${service_state}/${start_type} type=${sync_type} from=${source_from} peers=${peer_count} run=${running} sync=${synchronized}",
      "top-syntax": "${list}",
    });
    // service_state and start_type come from the SCM, sync_type from the W32Time
    // registry, source_from says whether the source is live or the configured one.
    expect(messageOf(q)).toMatch(/svc=(running|stopped|starting|stopping|paused|not installed)\/\w+/);
    expect(messageOf(q)).toMatch(/type=(NT5DS|NTP|AllSync|NoSync|unknown)/);
    expect(messageOf(q)).toMatch(/from=(service|configuration|unknown)/);
    expect(messageOf(q)).toMatch(/peers=\d+ run=[01] sync=[01]/);
  });

  it("check_w32time renders unmeasured counters as unknown rather than a number (Windows)", async () => {
    if (!onWindows) return;
    // The "Windows Time Service" counters only carry data while the service is
    // running; when it is not, offset must read 'unknown' (and emit no perfdata)
    // instead of a fake zero or -1. Either outcome is valid on a given host.
    const q = await executeQuery(key, "check_w32time", {
      warning: "none",
      critical: "none",
      "detail-syntax": "offset=${offset}",
      "top-syntax": "${list}",
    });
    expect(messageOf(q)).toMatch(/^offset=(unknown|\d+)$/);
    if (/offset=unknown/.test(messageOf(q))) {
      expect(perfOf(q)["w32time_offset"]).toBeUndefined();
    }
  });

  it("check_w32time accepts its threshold keywords over REST (Windows)", async () => {
    if (!onWindows) return;
    // Regression: the keywords must parse in warn/crit expressions, including
    // the optional numbers, which compare false while they are unknown.
    const q = await executeQuery(key, "check_w32time", {
      warning: "offset > 999999",
      critical: "synchronized = 0 and running = 1 and local_clock = 1",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments|invalid|error parsing/i);
    expect(q.result).toBe(OK);
  });

  it("check_w32time is CRITICAL when the machine follows no time source (Windows)", async () => {
    if (!onWindows) return;
    // The default critical is synchronized = 0; assert the two agree, whichever
    // way this host is configured, so the default is pinned to the real state.
    const state = await executeQuery(key, "check_w32time", {
      warning: "none",
      critical: "none",
      "detail-syntax": "sync=${synchronized}",
      "top-syntax": "${list}",
    });
    const synchronized = /sync=1/.test(messageOf(state));
    // Leave the default critical in place but silence the drift warning, so the
    // outcome depends only on whether the host follows a source.
    const q = await executeQuery(key, "check_w32time", { warning: "none" });
    expect(q.result).toBe(synchronized ? OK : CRITICAL);
  });

  // --- check_load (both platforms) ---------------------------------------------

  it("check_load reports the three load averages", async () => {
    // Linux reads /proc/loadavg; Windows synthesises the averages on the 1 Hz
    // collector tick (processor queue length + busy cores) and reports "not
    // available yet" until the first sample lands, so poll until it is OK.
    const q = await pollQuery(
      key,
      "check_load",
      { "detail-syntax": "l1=${load1} l5=${load5} l15=${load15} type=${type}" },
      (r) => r.result === OK,
    );
    expect(q.result).toBe(OK); // no default thresholds -> always OK
    expect(messageOf(q)).toMatch(/l1=[\d.]+ l5=[\d.]+ l15=[\d.]+ type=total/);
    // load1/5/15 perf is emitted.
    expect(Object.keys(perfOf(q)).some((k) => /load1/.test(k))).toBe(true);
  });

  it("check_load percpu reports the scaled per-core load", async () => {
    // percpu is a valued boolean over REST (the bool_switch trap).
    const q = await pollQuery(key, "check_load", { percpu: "true", "detail-syntax": "${type}" }, (r) => r.result === OK);
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/scaled/);
  });

  // --- Linux-only checks (no Windows CheckSystem equivalent) ------------------

  it("check_cpu_utilization exposes iowait/steal breakdown (Linux)", async () => {
    if (onWindows) return; // check_cpu_utilization is CheckSystemUnix-only.
    const q = await executeQuery(key, "check_cpu_utilization", {
      warning: "usage > 101", // never trips; just exercise the check
      critical: "usage > 101",
      "detail-syntax": "usage=${usage} iowait=${iowait} steal=${steal}",
    });
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/usage=[\d.]+ iowait=[\d.]+ steal=[\d.]+/);
    const usage = perfValue(q, "cpu_usage"); // perf label is "<perf-syntax>_<keyword>"
    expect(usage).toBeGreaterThanOrEqual(0);
    expect(usage).toBeLessThanOrEqual(100);
  });

  it("check_kernel_stats reports ctxt/processes/threads", async () => {
    // Linux reads /proc/stat; Windows samples the PDH System counters. Both
    // expose ctxt/processes/threads rows (Windows adds a syscalls row, and its
    // processes row is a gauge rather than a fork rate). macOS has only the
    // threads row.
    const q = await executeQuery(key, "check_kernel_stats", {
      "detail-syntax": "${name}=${current}",
    });
    expect(q.result).toBeLessThanOrEqual(CRITICAL);
    const msg = messageOf(q);
    if (onDarwin) {
      expect(msg).not.toMatch(/ctxt|processes/);
    } else {
      expect(msg).toMatch(/ctxt=\d+/);
      expect(msg).toMatch(/processes=\d+/);
    }
    expect(msg).toMatch(/threads=[1-9]\d*/); // there is always at least one thread
  });

  it("check_kernel_stats type=ctxt is UNKNOWN where the kernel keeps no such counter (macOS)", async () => {
    if (!onDarwin) return;
    const q = await executeQuery(key, "check_kernel_stats", {
      type: "ctxt",
      warning: "none",
      critical: "none",
    });
    expect(q.result).toBe(UNKNOWN);
    expect(messageOf(q)).toMatch(/'ctxt' is not available/);
  });

  it("check_kernel_stats type= selects a single metric", async () => {
    const q = await executeQuery(key, "check_kernel_stats", {
      type: "threads",
      "detail-syntax": "${name}",
    });
    expect(messageOf(q)).toMatch(/threads/);
    expect(messageOf(q)).not.toMatch(/ctxt/);
  });

  it("check_swap_io reports paging rates (Linux)", async () => {
    if (onWindows) return; // check_swap_io is CheckSystemUnix-only.
    const q = await executeQuery(key, "check_swap_io", {
      "detail-syntax": "in=${swap_in} out=${swap_out} count=${swap_count}",
    });
    expect(q.result).toBe(OK); // no default thresholds
    expect(messageOf(q)).toMatch(/in=[\d.]+ out=[\d.]+ count=\d+/);
  });

  it("check_swap_io rates=false answers at once with the totals (Unix)", async () => {
    if (onWindows) return;
    const q = await executeQuery(key, "check_swap_io", {
      rates: "false",
      critical: "swap_in_total_bytes < 0 or swap_in >= 0",
    });
    expect(q.result).toBe(OK); // swap_in is unknown, which is no number
    expect(messageOf(q)).toMatch(/in \d+ bytes, out \d+ bytes since boot/);
    const measured = await executeQuery(key, "check_swap_io", { rates: "true" });
    expect(messageOf(measured)).toMatch(/pages\/s/);
  });

  it("check_os_version reports the distribution (Unix)", async () => {
    if (onWindows) return; // distribution keywords are unix-only.
    const q = await executeQuery(key, "check_os_version", {
      "detail-syntax":
        "os=${os}|distro=${distribution}|ver=${version}|fam=${family}|proc=${processor}",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    // ${os} and ${processor} used to render empty (the fixed bug); assert both
    // are now populated, plus the new distribution identity keywords.
    expect(msg).toMatch(/os=\S+/);
    expect(msg).not.toMatch(/os=\|/);
    expect(msg).toMatch(/distro=\w+/);
    expect(msg).toMatch(/proc=\w+/);
    expect(msg).not.toMatch(/proc=$/);
    if (onDarwin) {
      expect(msg).toMatch(/os=macOS \d/);
      expect(msg).toMatch(/distro=macos\|/);
      expect(msg).toMatch(/fam=macos\|/);
    }
  });

  it("check_service maps systemd state and exposes process metrics (Linux)", async () => {
    if (!onLinux) return; // systemd semantics differ from Windows services and launchd jobs.
    const q = await executeQuery(key, "check_service", {
      "top-syntax": "${list}",
      "detail-syntax": "${name}=${state}/${active} rss=${rss} tasks=${tasks}",
    });
    // Hosts without systemd (some CI containers) yield no services -> UNKNOWN.
    if (q.result === UNKNOWN) return;
    expect(q.result).toBeLessThanOrEqual(CRITICAL);
    const msg = messageOf(q);
    if (msg.includes("=")) {
      expect(msg).toMatch(/=(running|oneshot|static|starting|stopped|unknown)\//);
      expect(msg).toMatch(/rss=\d+ tasks=\d+/);
    }
  });

  it("check_service checks a launchd job by label (macOS)", async () => {
    if (!onDarwin) return;
    // logd is running on every Mac. The suite runs as root, so its metrics are
    // readable too.
    const q = await executeQuery(key, "check_service", {
      service: "com.apple.logd",
      "top-syntax": "${list}",
      "detail-syntax": "${name}=${state}/${active} pid=${pid} metrics=${has_metrics}",
    });
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    expect(msg).toMatch(/com\.apple\.logd=running\/active pid=[1-9]\d*/);
    expect(msg).not.toMatch(/\.service/);
  });

  it("check_service reports a missing launchd job as not found (macOS)", async () => {
    if (!onDarwin) return;
    const q = await executeQuery(key, "check_service", {
      service: "org.nsclient.no-such-job-1499",
      filter: "none",
      "detail-syntax": "${name}=${state}",
    });
    expect(q.result).toBe(CRITICAL);
    expect(messageOf(q)).toMatch(/org\.nsclient\.no-such-job-1499=stopped/);
  });

  it("check_os_updates reads the macOS update cache and accepts a valued live flag (macOS)", async () => {
    if (!onDarwin) return;
    // live=false is the default path (the cached list); passing it as a
    // valued boolean is what REST does, and must not be rejected. A runner
    // that has never run a background check has no cache: UNKNOWN, saying so.
    const q = await executeQuery(key, "check_os_updates", {
      live: "false",
      warning: "none",
      critical: "none",
      "top-syntax": "${list}",
      "detail-syntax": "manager=${manager} updates=${updates}",
    });
    expect(messageOf(q)).not.toMatch(/does not take any arguments/);
    if (q.result === UNKNOWN) {
      expect(messageOf(q)).toMatch(/No cached update list/);
      return;
    }
    expect(q.result).toBe(OK);
    expect(messageOf(q)).toMatch(/manager=softwareupdate updates=\d+/);
  });
});

describeOnWindows("CheckSystem check_cpu read from PDH counters (Windows)", () => {
  let nscp: NscpInstance;
  let key: string;

  beforeAll(async () => {
    nscp = new NscpInstance();
    key = await setupQueryNscp(nscp, "CheckSystem", {
      [SYSTEM_PATH]: { "use pdh for cpu": true },
    });
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  it("reports the total and one row per logical CPU, each numbered once (#780)", async () => {
    // A host with more than one processor group is switched to this reader
    // automatically. PDH numbers the CPUs of each group from 0, so the rows
    // are numbered across groups; on one group that is PDH's own numbering.
    // The rows are named `core N`, as the native reader names them.
    const q = await pollQuery(
      key,
      "check_cpu",
      {
        cores: "true",
        time: "5s",
        warning: "none",
        critical: "none",
        "top-syntax": "${list}",
        "detail-syntax": "${core}",
      },
      (r) => r.result === OK && /\btotal\b/.test(messageOf(r)),
    );
    expect(q.result).toBe(OK);
    const rows = messageOf(q)
      .split(",")
      .map((s) => s.trim())
      .filter((s) => s.length > 0);
    expect(rows).toContain("total");
    const cores = rows.filter((r) => r !== "total");
    const expected = os.cpus().length;
    expect(cores).toHaveLength(expected);
    const number = (r: string) => Number(r.replace(/^core /, ""));
    expect([...new Set(cores)].sort((a, b) => number(a) - number(b))).toEqual(
      Array.from({ length: expected }, (_, i) => `core ${i}`),
    );
  });
});

// The Windows delta=true CPU path is backed by the 'process cpu' background
// collector. This runs in its own nscp instance (own describe) so the main
// suite can assert the collector-off contract while this one asserts the
// collector-on behaviour. Skipped entirely off Windows.
describeOnWindows("CheckSystem check_process delta with the CPU collector (Windows)", () => {
  let nscp: NscpInstance;
  let key: string;

  beforeAll(async () => {
    nscp = new NscpInstance();
    key = await setupQueryNscp(nscp, "CheckSystem", {
      [SYSTEM_PATH]: { "process cpu": true },
    });
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  it("reports CPU as a percentage when 'process cpu' is enabled", async () => {
    // The collector needs two 1 Hz samples before a delta exists. Even before
    // that a matched process reports 0%, so poll until the field is present and
    // numeric rather than asserting an exact value.
    const q = await pollQuery(
      key,
      "check_process",
      {
        process: SELF_EXE,
        delta: "true",
        "top-syntax": "${list}",
        "detail-syntax": "cpu=${time} user=${user} kernel=${kernel}",
      },
      (r) => r.result === OK && /cpu=\d+/.test(messageOf(r)),
    );
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    const cpu = Number(/cpu=(\d+)/.exec(msg)?.[1]);
    expect(cpu).toBeGreaterThanOrEqual(0);
    expect(cpu).toBeLessThanOrEqual(100);
    expect(msg).toMatch(/user=\d+ kernel=\d+/);
  });

  it("measures cpu_pct once the collector has sampled the process", async () => {
    // Unknown until then, never a 0 that nothing measured.
    const q = await pollQuery(
      key,
      "check_process",
      {
        process: SELF_EXE,
        delta: "true",
        warning: "none",
        critical: "none",
        "top-syntax": "${list}",
        "detail-syntax": "cpu=[${cpu_pct}]",
      },
      (r) => /^cpu=\[\d+\.\d\d\]/.test(messageOf(r)),
    );
    expect(messageOf(q)).toMatch(/^cpu=\[\d+\.\d\d\]/);
  });

  itOnElevatedWindows()("reports a CPU value for a protected process (csrss.exe)", async () => {
    // The collector's CPU% is matched to a process by PID and creation time.
    // A protected process used to have no creation time (it can only be opened
    // with the limited right), so it never matched and read 0% forever.
    const q = await pollQuery(
      key,
      "check_process",
      {
        process: "csrss.exe",
        delta: "true",
        "top-syntax": "${list}",
        "detail-syntax": "${exe} cpu=${time} user=${user} kernel=${kernel}",
      },
      (r) => r.result === OK && /cpu=\d+/.test(messageOf(r)),
    );
    expect(q.result).toBe(OK);
    const msg = messageOf(q);
    expect(msg).not.toMatch(/unknown/i);
    const cpu = Number(/cpu=(\d+)/.exec(msg)?.[1]);
    expect(cpu).toBeGreaterThanOrEqual(0);
    expect(cpu).toBeLessThanOrEqual(100);
    expect(msg).toMatch(/user=\d+ kernel=\d+/);
  });
});

describeWithModules("CheckSystem")("CheckSystem check_uptime timezone and max-unit (#365, #452, #590)", () => {
  // Port of scripts/python/test_uptime.py. The module reads
  // `/settings/default/timezone` once, in loadModuleEx, so each zone gets its
  // own one-shot boot over the client-query path rather than a live reload.
  // That path prints the raw Nagios message with no status word, so the
  // verdict is read from the exit code.
  let nscp: NscpInstance;

  async function uptime(args: string[]): Promise<{ out: string; code: number }> {
    const r = await nscp.run(["client", "--module", "CheckSystem", "--boot", "--query", "check_uptime", ...args], {
      allowFailure: true,
    });
    return { out: r.stdout, code: r.exitCode };
  }

  beforeAll(() => {
    nscp = new NscpInstance();
  });

  describe.each([
    ["local", "local", "UTC"],
    ["utc", "UTC", "local"],
  ])("timezone=%s", (tz, label, opposite) => {
    beforeAll(async () => {
      await nscp.configure({ "/settings/default": { timezone: tz } });
    });

    it("names the zone in the default detail-syntax", async () => {
      // Thresholds that never trip: the defaults (warn < 2d) alert on a freshly
      // booted CI machine.
      const { out, code } = await uptime(["show-all", "warn=uptime < 0", "crit=uptime < 0"]);
      expect(code).toBe(OK);
      expect(out).toContain(label);
      expect(out).not.toContain(opposite);
      expect(out).toContain("boot:");
      expect(out).toContain("uptime:");
    });

    it("max-unit=d rolls weeks into days and ${tz} resolves", async () => {
      const { out, code } = await uptime([
        "show-all",
        "max-unit=d",
        "warn=uptime < 0",
        "crit=uptime < 0",
        "detail-syntax=uptime=${uptime} tz=${tz}",
      ]);
      expect(code).toBe(OK);
      expect(out).toMatch(/uptime=\S/);
      expect(out).not.toMatch(/\dw\b/);
      expect(out).toContain(`tz=${label}`);
    });

    it("rejects an unknown max-unit", async () => {
      const { code } = await uptime(["show-all", "max-unit=foo"]);
      expect(code).toBe(UNKNOWN);
    });

    it.each(["30m", "2h", "1d", "2w"])("parses a %s duration threshold", async (spec) => {
      const { out, code } = await uptime(["show-all", `warn=uptime < ${spec}`, "detail-syntax=ok"]);
      expect(out).not.toMatch(/parse|invalid/i);
      expect(code).not.toBe(UNKNOWN);
    });
  });
});

describeWithModules("CheckSystem")("CheckSystem show-query (client query)", () => {
  // show-query is answered by build_filter(), after the check has made its own
  // changes to the query, and before the collector is read: a one-shot boot
  // with no samples yet still answers it. The client-query path prints the
  // raw message, so the line is the whole output.
  let nscp: NscpInstance;

  async function run(command: string, args: string[]): Promise<{ out: string; code: number }> {
    const r = await nscp.run(["client", "--module", "CheckSystem", "--boot", "--query", command, ...args], {
      allowFailure: true,
    });
    return { out: r.stdout, code: r.exitCode };
  }

  beforeAll(() => {
    nscp = new NscpInstance();
  });

  it("check_cpu shows its default query with -w / -c resolved", async () => {
    if (onWindows) return;
    const { out, code } = await run("check_cpu", ["-w", "70", "show-query"]);
    expect(code).toBe(OK);
    expect(out).toContain(`"filter=core = 'total'" `);
    expect(out).toContain(`"warning=load > 70" `);
    expect(out).toContain(`"critical=load > 90" `);
    expect(out).not.toMatch(/"w=|"c=|"show-query=/);
    // Not run: no collector warm-up message and no perfdata.
    expect(out).not.toMatch(/collector|=\d+%;/);
  });

  it("check_cpu shows the filter cores=true removes", async () => {
    if (onWindows) return;
    // The check clears its default filter between parsing and building it;
    // show-query prints what runs, which is no filter at all.
    const { out, code } = await run("check_cpu", ["cores", "show-query"]);
    expect(code).toBe(OK);
    expect(out).toContain(`"filter=none" `);
    expect(out).not.toContain("core = 'total'");
    expect(out).toContain(`"cores=true" `);
    // Pasted back, the line is the same query.
    const tokens = [...out.matchAll(/"([^"]*)"/g)].map((m) => m[1]);
    const again = await run("check_cpu", [...tokens, "show-query"]);
    expect(again.code).toBe(OK);
    expect(again.out.trim()).toBe(out.trim());
  });

  it("check_cpu show-all is shown as the top-syntax it produces, and round-trips", async () => {
    if (onWindows) return;
    // show-all turns the default problem_list into a detail_list. Echoed as
    // an option next to that syntax, a second run would rewrite it again and
    // lose the "${status}: " prefix.
    const { out, code } = await run("check_cpu", ["show-all", "show-query"]);
    expect(code).toBe(OK);
    expect(out).toContain('"top-syntax=${status}: ${detail_list}" ');
    expect(out).not.toContain("show-all");
    const tokens = [...out.matchAll(/"([^"]*)"/g)].map((m) => m[1]);
    const again = await run("check_cpu", [...tokens, "show-query"]);
    expect(again.code).toBe(OK);
    expect(again.out.trim()).toBe(out.trim());
  });
});
