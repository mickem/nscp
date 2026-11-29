import { describe, expect, it } from "vitest";
import { counterArgument, discoveryFailure, matchesFilter, recordColumns } from "./discovery";
import { splitArguments } from "./arguments";

describe("counterArgument", () => {
  it("survives the argument line as exactly one counter= token", () => {
    // The line treats a backslash as an escape and a space as a separator,
    // and every counter path has both.
    const path = "\\Processor(_Total)\\% Processor Time";
    expect(splitArguments(counterArgument(path))).toEqual([`counter=${path}`]);
  });

  it("keeps a quote in a name", () => {
    const path = '\\Odd "quoted" object\\Count';
    expect(splitArguments(`filter=x ${counterArgument(path)}`)).toEqual(["filter=x", `counter=${path}`]);
  });
});

describe("recordColumns", () => {
  it("puts id first and keeps every key in the order met", () => {
    expect(
      recordColumns([
        { id: "a", object: "Memory" },
        { id: "b", counter: "Bytes", object: "Memory" },
      ]),
    ).toEqual(["id", "object", "counter"]);
  });
});

describe("matchesFilter", () => {
  const record = { id: "\\Processor\\% Processor Time", object: "Processor", counter: "% Processor Time" };
  it("needs every word, in any case", () => {
    expect(matchesFilter(record, "processor TIME")).toBe(true);
    expect(matchesFilter(record, "processor memory")).toBe(false);
    expect(matchesFilter(record, "  ")).toBe(true);
  });
});

describe("discoveryFailure", () => {
  it("explains a missing grant", () => {
    expect(discoveryFailure({ status: 403, data: { error: "403 Forbidden", status: 403 } })?.message).toMatch(
      /discovery\.run/,
    );
  });
  it("passes the agent's reason through", () => {
    expect(
      discoveryFailure({ status: 500, data: { error: "Probe failed: access denied", status: 500 } })?.message,
    ).toBe("Probe failed: access denied");
  });
  it("names the candidates when several modules answer", () => {
    const body = JSON.stringify({
      error: "Several modules answer",
      probe: "mssql.databases",
      candidates: [
        { module: "CheckMSSQL", instance: "CheckMSSQL" },
        { module: "CheckMSSQL", instance: "reporting" },
      ],
    });
    const failure = discoveryFailure({ status: 409, data: { error: body, status: 409 } });
    expect(failure?.message).toBe("Several modules answer");
    expect(failure?.candidates?.map((c) => c.instance)).toEqual(["CheckMSSQL", "reporting"]);
  });
  it("is nothing when there is no error", () => {
    expect(discoveryFailure(undefined)).toBeUndefined();
  });
});
