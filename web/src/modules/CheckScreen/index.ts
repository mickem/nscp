// Kiosk and wall screens (modules/CheckScreen): how long a check waits for
// the capture helper, and the screen regions check_screen watches. A region's
// reference is learned on the device (nscp screen --learn), not here.
import { fixed, KeyTable, tableKeys } from "../kit/keys.ts";
import { simplePage } from "../kit/SimplePage.tsx";
import type { ModulePage } from "../types.ts";

const PATH = "/settings/screen";
const REGIONS = `${PATH}/regions`;
const TABLE: KeyTable = { [PATH]: { timeout: { builtIn: fixed("30") } } };

const CheckScreen: ModulePage = {
  id: "CheckScreen",
  Panel: simplePage({
    moduleId: "CheckScreen",
    title: "Kiosk and wall screens",
    subheader:
      "Checks that the console's screen shows what it should, and which windows are on it (Windows). Learn each region's reference on the device with nscp screen --learn while the screen is correct.",
    path: PATH,
    table: TABLE,
    section: "Capture",
    fields: [
      {
        key: "timeout",
        label: "Capture timeout (seconds)",
        kind: "number",
        help: "How long a check waits for the capture helper; it normally answers in well under a second.",
      },
    ],
  }),
  handledKeys: tableKeys(TABLE),
  collections: {
    [REGIONS]: {
      kind: "instances",
      previewColumn: { key: "area", label: "Area" },
      // A region is a monitor, an area and a mask: too little for templates
      // to pay off.
      templates: false,
    },
  },
};

export default CheckScreen;
