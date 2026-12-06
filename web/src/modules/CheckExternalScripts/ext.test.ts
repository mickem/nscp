import { describe, expect, it } from "vitest";
import { commandFor } from "./ext";

describe("commandFor", () => {
  it("leaves a path without blanks as it is", () => {
    expect(commandFor("scripts\\check_foo.bat")).toBe("scripts\\check_foo.bat");
  });
  it("quotes a path with a blank, so the command line keeps it whole", () => {
    expect(commandFor("scripts/my checks/check foo.sh")).toBe('"scripts/my checks/check foo.sh"');
  });
});
