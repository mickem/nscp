/**
 * Module commands: `nscp <module> <verb> ...`.
 *
 * A module declares its commands under "cli" in its module.json. The core
 * then resolves the verb, and answers `help` and an unknown verb itself from
 * the declarations - the module is only ever called for a verb it declared,
 * with the verb's own arguments. WEBServer is the first module on that path,
 * so it is what these cases drive; none of them needs a running agent.
 */
import { NscpInstance } from "@fixtures/index";

jest.setTimeout(60_000);

const VERBS = [
  "install",
  "password",
  "add-user",
  "add-role",
  "install-ui",
  "uninstall-ui",
  "ui-status",
];

function output(r: { all?: string; stdout: string; stderr: string }): string {
  return r.all ?? `${r.stdout}\n${r.stderr}`;
}

describe("nscp web (module commands)", () => {
  it("lists the declared commands when no command is given", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["web"]);
    const out = output(r);
    expect(r.exitCode).toBe(0);
    expect(out).toContain("Commands for WEBServer:");
    for (const verb of VERBS) expect(out).toMatch(new RegExp(`^  ${verb}\\s+\\S`, "m"));
  });

  it("lists them for help as well", async () => {
    const nscp = new NscpInstance();
    const out = output(await nscp.run(["web", "help"]));
    expect(out).toContain("Commands for WEBServer:");
    expect(out).toMatch(/^  add-user\s+\S/m);
  });

  it("names an unknown command and lists the ones there are", async () => {
    const nscp = new NscpInstance();
    const r = await nscp.run(["web", "remove-user", "--user", "nobody"], { allowFailure: true });
    const out = output(r);
    expect(r.exitCode).not.toBe(0);
    expect(out).toContain("Unknown command: remove-user");
    expect(out).toContain("Commands for WEBServer:");
  });

  it("hands a command its own options: --help is the command's help", async () => {
    const nscp = new NscpInstance();
    const out = output(await nscp.run(["web", "add-user", "--help"]));
    expect(out).toContain("user=ARG");
    expect(out).toContain("role=ARG");
    // The verb list is the core's answer, not this command's.
    expect(out).not.toContain("Commands for WEBServer:");
  });

  it("runs a command with its arguments", async () => {
    const nscp = new NscpInstance();
    const out = output(
      await nscp.run(["web", "add-role", "--role", "probe", "--grant", "info.get"]),
    );
    expect(out).toContain("probe");
    expect(out).not.toContain("Unknown command");
  });

  it("reaches the same command through --exec", async () => {
    const nscp = new NscpInstance();
    const out = output(
      await nscp.run(["client", "--module", "WEBServer", "--exec", "add-user", "--", "--help"], {
        allowFailure: true,
      }),
    );
    expect(out).toContain("user=ARG");
  });
});
