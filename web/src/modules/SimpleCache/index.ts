// The result cache (modules/SimpleCache): results submitted on a channel,
// kept by a key and read back with check_cache.
import { HOSTNAME_WIDGET } from "../kit/hostnameWidget.ts";
import { fixed, KeyTable, tableKeys } from "../kit/keys.ts";
import { simplePage } from "../kit/SimplePage.tsx";
import type { ModulePage } from "../types.ts";

const PATH = "/settings/cache";
const TABLE: KeyTable = {
  [PATH]: {
    channel: { builtIn: fixed("CACHE") },
    "primary index": { builtIn: fixed("${alias-or-command}") },
    hostname: { builtIn: fixed("auto") },
  },
};

const SimpleCache: ModulePage = {
  id: "SimpleCache",
  Panel: simplePage({
    moduleId: "SimpleCache",
    title: "Result cache",
    subheader: "Keeps the latest result submitted on a channel, for check_cache to read back.",
    path: PATH,
    table: TABLE,
    section: "What is cached",
    fields: [
      {
        key: "channel",
        label: "Channel",
        kind: "text",
        help: "Results submitted here are cached: point a scheduler or a real-time check at it.",
      },
      {
        key: "primary index",
        label: "Cache key",
        kind: "text",
        help: "What a result is kept by, and what check_cache asks for: ${alias-or-command}, ${command}, ${alias}, ${host}, ${channel}.",
      },
    ],
    advanced: [
      {
        key: "hostname",
        label: "Host name",
        kind: "text",
        help: "The ${host} of a result that names no host of its own (a schedule without source, a script's simple_submit), and of a check_cache without host=. auto is the computer's name; auto-lc, auto-uc or a pattern such as ${host_lc} also work.",
      },
    ],
  }),
  handledKeys: tableKeys(TABLE),
  // The host name picker, for expert mode's form of the same section.
  sections: { [PATH]: HOSTNAME_WIDGET },
};

export default SimpleCache;
