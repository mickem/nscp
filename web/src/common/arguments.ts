const CMD_REGEXP = /\\?.|^$/g;

/**
 * Split the query page's argument line into the tokens sent to the agent:
 * spaces separate arguments, double quotes group, and a backslash makes the
 * next character literal (so `\"` is a quote and `\\` a backslash).
 */
export function splitArguments(line: string): string[] {
  return (
    line.match(CMD_REGEXP)?.reduce(
      (p, c) => {
        if (c === '"') {
          p.quote ^= 1;
        } else if (!p.quote && c === " ") {
          p.a.push("");
        } else {
          p.a[p.a.length - 1] += c.replace(/\\(.)/, "$1");
        }
        return p;
      },
      { a: [""], quote: 0 },
    ).a || []
  );
}
