import type { ModulePage } from "../types.ts";
import { tableKeys } from "../kit/keys.ts";
import SecurityFiles from "./SecurityFiles.tsx";
import SecurityPage from "./SecurityPage.tsx";
import { SECURITY_FILES, SECURITY_TABLE } from "./security.ts";

const CheckSecurity: ModulePage = {
  id: "CheckSecurity",
  Panel: SecurityPage,
  handledKeys: tableKeys(SECURITY_TABLE),
  collections: { [SECURITY_FILES]: { kind: "keyValue", Editor: SecurityFiles } },
};

export default CheckSecurity;
