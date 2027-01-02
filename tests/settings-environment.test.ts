/**
 * Settings overridden from the environment: a key under /settings that is read
 * by name takes its value from NSCP_SETTINGS_<PATH>_<KEY> when the agent was
 * started with that variable.
 *
 * Covers, against the real binary: the core and a module reading an
 * overridden key, the override staying out of the file when the configuration
 * is written, the variables not reaching a script the agent starts, what
 * `settings --validate` says about a variable that overrides nothing, and how
 * REST reports an overridden key and refuses to change it.
 */
import * as fs from "fs";
import * as path from "path";
import request from "supertest";
import { NscpInstance, REST_URL, describeOnUnix, setupRestNscp } from "@fixtures/index";

jest.setTimeout(120_000);

function withConfig(content: string): NscpInstance {
  const nscp = new NscpInstance();
  fs.writeFileSync(nscp.settingsFile, content);
  return nscp;
}

describe("settings from the environment (CLI)", () => {
  const STORED = ["[/settings/NRPE/server]", "port = 5666", ""].join("\n");

  async function show(
    nscp: NscpInstance,
    section: string,
    key: string,
    env?: Record<string, string>,
  ) {
    const r = await nscp.run(["settings", "--show", "--path", section, "--key", key], {
      allowFailure: true,
      env,
    });
    return r.stdout.trim();
  }

  it("a variable named after a key wins over the stored value", async () => {
    const nscp = withConfig(STORED);
    expect(await show(nscp, "/settings/NRPE/server", "port")).toBe("5666");
    expect(
      await show(nscp, "/settings/NRPE/server", "port", {
        NSCP_SETTINGS_NRPE_SERVER_PORT: "15666",
      }),
    ).toBe("15666");
  });

  it("a variable supplies a key the store does not have", async () => {
    const nscp = withConfig(STORED);
    expect(
      await show(nscp, "/settings/NRPE/server", "allowed hosts", {
        NSCP_SETTINGS_NRPE_SERVER_ALLOWED_HOSTS: "10.0.0.0/8",
      }),
    ).toBe("10.0.0.0/8");
  });

  it("only /settings can be overridden", async () => {
    const nscp = withConfig("[/modules]\nCheckHelpers = disabled\n");
    expect(
      await show(nscp, "/modules", "CheckHelpers", {
        NSCP_MODULES_CHECKHELPERS: "enabled",
        NSCP_SETTINGS_MODULES_CHECKHELPERS: "enabled",
      }),
    ).toBe("disabled");
  });

  it("writing the configuration does not write the override", async () => {
    const nscp = withConfig(STORED);
    const env = {
      NSCP_SETTINGS_NRPE_SERVER_PORT: "15666",
      NSCP_SETTINGS_DEFAULT_PASSWORD: "from-the-environment",
    };
    // Rewrites every key the store holds, and fills in the defaults.
    await nscp.run(["settings", "--generate", "--add-defaults"], { env });
    await nscp.run(
      ["settings", "--path", "/settings/NRPE/server", "--key", "timeout", "--set", "30"],
      { env },
    );

    const written = fs.readFileSync(nscp.settingsFile, "utf8");
    expect(written).toMatch(/^port = 5666$/m);
    expect(written).toMatch(/^timeout = 30$/m);
    expect(written).not.toContain("15666");
    expect(written).not.toContain("from-the-environment");
  });

  // A key in an included file is answered by that file's own store, which
  // used to hand the override back as its stored value - and adding the
  // defaults then wrote the variable into the include.
  it("adding the defaults does not write an override into an included file", async () => {
    const nscp = withConfig(
      [
        "[/modules]",
        "CheckExternalScripts = enabled",
        "",
        "[/includes]",
        "extra = extra.ini",
        "",
      ].join("\n"),
    );
    const extra = path.join(nscp.workDir, "extra.ini");
    fs.writeFileSync(extra, "[/settings/external scripts]\ntimeout = 30\n");

    await nscp.run(["settings", "--update", "--add-defaults"], {
      env: { NSCP_SETTINGS_EXTERNAL_SCRIPTS_TIMEOUT: "9876" },
    });

    expect(fs.readFileSync(extra, "utf8")).toMatch(/^timeout = 30$/m);
    expect(fs.readFileSync(extra, "utf8")).not.toContain("9876");
    expect(fs.readFileSync(nscp.settingsFile, "utf8")).not.toContain("9876");
  });

  it("--validate warns about a variable that is a typo away from a key", async () => {
    const nscp = withConfig("[/modules]\nCheckExternalScripts = enabled\n");
    const r = await nscp.run(["settings", "--validate"], {
      allowFailure: true,
      env: {
        NSCP_SETTINGS_EXTERNAL_SCRIPTS_ALOW_ARGUMENTS: "true",
        NSCP_SETTINGS_EXTERNAL_SCRIPTS_TIMEOUT: "30",
        NSCP_SETTINGS_NRPE_SERVER_PORT: "15666",
      },
    });

    expect(r.stdout).toContain("environment:");
    expect(r.stdout).toContain(
      "warning: Environment variable NSCP_SETTINGS_EXTERNAL_SCRIPTS_ALOW_ARGUMENTS overrides no setting. " +
        "Did you mean NSCP_SETTINGS_EXTERNAL_SCRIPTS_ALLOW_ARGUMENTS?",
    );
    // NRPEServer is not enabled: its variable is info, as its section would be.
    expect(r.stdout).toMatch(
      /info: {4}Environment variable NSCP_SETTINGS_NRPE_SERVER_PORT overrides no setting of any loaded module/,
    );
    // One that a loaded module reads is not mentioned, and no value ever is.
    expect(r.stdout).not.toContain("NSCP_SETTINGS_EXTERNAL_SCRIPTS_TIMEOUT");
    expect(r.stdout).not.toContain("15666");
    expect(r.exitCode).toBe(1);
  });
});

describeOnUnix("settings from the environment (a module and what it starts)", () => {
  let nscp: NscpInstance;

  async function query(command: string, args: string[], env: Record<string, string>) {
    const r = await nscp.run(
      ["client", "--module", "CheckExternalScripts", "--boot", "--query", command, ...args],
      {
        allowFailure: true,
        env,
      },
    );
    return r.all ?? `${r.stdout}\n${r.stderr}`;
  }

  beforeAll(async () => {
    nscp = new NscpInstance();
    await nscp.configure({
      "/modules": { CheckExternalScripts: "enabled" },
      "/settings/external scripts": { "allow arguments": "false" },
      "/settings/external scripts/scripts": {
        check_echo: "/bin/echo got-$ARG1$",
        check_env: "/usr/bin/env",
      },
    });
  });

  it("a module reads an overridden key", async () => {
    // The file refuses arguments; the variable allows them.
    expect(await query("check_echo", ["hello"], {})).not.toContain("got-hello");
    expect(
      await query("check_echo", ["hello"], {
        NSCP_SETTINGS_EXTERNAL_SCRIPTS_ALLOW_ARGUMENTS: "true",
      }),
    ).toContain("got-hello");
  });

  it("a script the agent starts does not inherit the variables", async () => {
    const out = await query("check_env", [], {
      NSCP_SETTINGS_DEFAULT_PASSWORD: "from-the-environment",
      NSCP_SETTINGS_EXTERNAL_SCRIPTS_TIMEOUT: "30",
      NSCP_IT_MARKER: "present",
    });
    // The rest of the environment is passed on as before.
    expect(out).toContain("NSCP_IT_MARKER=present");
    expect(out).not.toContain("NSCP_SETTINGS_");
    expect(out).not.toContain("from-the-environment");
  });
});

describe("settings from the environment (REST)", () => {
  let nscp: NscpInstance;
  let key: string | undefined;
  const VARIABLE = "NSCP_SETTINGS_DEFAULT_ALLOWED_HOSTS";

  beforeAll(async () => {
    nscp = new NscpInstance({ env: { [VARIABLE]: "127.0.0.1,::1" } });
    // The file lets nobody in from here. That the suite can log in at all is
    // the web server reading the override.
    await setupRestNscp(nscp, { "/settings/default": { "allowed hosts": "192.0.2.1" } });
    await request(REST_URL)
      .get("/api/v2/login")
      .auth("admin", "default-password")
      .trustLocalhost(true)
      .expect(200)
      .then((response) => {
        key = response.body.key;
      });
  });

  afterAll(async () => {
    await nscp?.stop();
  });

  it("the descriptions name the variable and give its value", async () => {
    const response = await request(REST_URL)
      .get("/api/v2/settings/descriptions/settings/default")
      .set("Authorization", `Bearer ${key}`)
      .trustLocalhost(true)
      .expect(200);
    const entry = response.body.find(
      (d: { path: string; key: string }) =>
        d.path === "/settings/default" && d.key === "allowed hosts",
    );
    expect(entry).toBeDefined();
    expect(entry.overridden_by).toBe(VARIABLE);
    expect(entry.value).toBe("127.0.0.1,::1");
    // A key the environment does not override says nothing about it.
    const other = response.body.find(
      (d: { path: string; key: string }) => d.path === "/settings/default" && d.key === "password",
    );
    expect(other).toBeDefined();
    expect(other.overridden_by).toBeUndefined();
  });

  it("an overridden key cannot be changed", async () => {
    const response = await request(REST_URL)
      .put("/api/v2/settings/settings/default")
      .set("Authorization", `Bearer ${key}`)
      .send([{ key: "allowed hosts", value: "10.0.0.1" }])
      .trustLocalhost(true)
      .expect(500);
    expect(response.text).toContain(VARIABLE);

    // Nor was the stored value touched.
    expect(fs.readFileSync(nscp.settingsFile, "utf8")).toMatch(/^allowed hosts = 192\.0\.2\.1$/m);
  });
});

// The admin web user is seeded from the shared password into a row of its
// own. From a variable that would be a stored copy of a value the environment
// is meant to keep out of the file - and the row would win from then on, so
// changing the variable would not change the login.
describe("settings from the environment (the web admin password)", () => {
  const PORT = 18473;
  const VARIABLE = "NSCP_SETTINGS_DEFAULT_PASSWORD";

  const login = (password: string) =>
    request(`https://127.0.0.1:${PORT}`)
      .get("/api/v2/login")
      .auth("admin", password)
      .trustLocalhost(true);

  async function serve(password: string, check: () => Promise<void>): Promise<NscpInstance> {
    return serveOn(new NscpInstance({ env: { [VARIABLE]: password } }), check, true);
  }
  async function serveOn(
    nscp: NscpInstance,
    check: () => Promise<void>,
    configure: boolean,
  ): Promise<NscpInstance> {
    if (configure) {
      await nscp.configure({
        "/modules": { WEBServer: "enabled" },
        "/settings/default": { "allowed hosts": "127.0.0.1" },
        "/settings/WEB/server": { port: String(PORT) },
      });
    }
    await nscp.waitForPortFree(PORT, { timeoutMs: 30_000 });
    nscp.start();
    await nscp.waitForPort(PORT, { timeoutMs: 30_000 });
    try {
      await check();
    } finally {
      await nscp.stop();
    }
    return nscp;
  }

  // `nscp web install` seeds the same row, from the password it finds when it
  // is given none - which with the variable set is the variable.
  it("web install does not store a password it was only handed by the environment", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["web", "install", "--port", String(PORT)], {
      env: { [VARIABLE]: "install-first" },
    });
    expect(r.all ?? `${r.stdout}\n${r.stderr}`).toContain("set from the agent's environment");

    const written = fs.readFileSync(nscp.settingsFile, "utf8");
    expect(written).not.toContain("[/settings/WEB/server/users/admin]");
    expect(written).not.toContain("install-first");
    expect(written).not.toMatch(/^password\s*=/m);

    // And the login follows the variable, started with another value.
    const second = new NscpInstance({
      settingsFile: nscp.settingsFile,
      env: { [VARIABLE]: "install-second" },
    });
    await serveOn(
      second,
      async () => {
        expect((await login("install-second")).status).toBe(200);
        expect((await login("install-first")).status).toBe(403);
      },
      false,
    );
  });

  it("logs admin in without storing a user row, and follows the variable", async () => {
    const first = await serve("first-password", async () => {
      expect((await login("first-password")).status).toBe(200);
      expect((await login("not-the-password")).status).toBe(403);
    });
    const written = fs.readFileSync(first.settingsFile, "utf8");
    expect(written).not.toContain("[/settings/WEB/server/users/admin]");
    expect(written).not.toContain("first-password");

    // The same configuration, started with another value.
    const second = new NscpInstance({
      settingsFile: first.settingsFile,
      env: { [VARIABLE]: "second-password" },
    });
    await serveOn(
      second,
      async () => {
        expect((await login("second-password")).status).toBe(200);
        expect((await login("first-password")).status).toBe(403);
      },
      false,
    );
  });
});
