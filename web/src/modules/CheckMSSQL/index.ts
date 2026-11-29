import type { ModulePage } from "../types.ts";
import { tableKeys } from "../kit/keys.ts";
import MssqlPage from "./MssqlPage.tsx";
import MssqlTargets from "./MssqlTargets.tsx";
import { MSSQL_TABLE, MSSQL_TARGETS } from "./mssql.ts";

const CheckMSSQL: ModulePage = {
  id: "CheckMSSQL",
  Panel: MssqlPage,
  handledKeys: tableKeys(MSSQL_TABLE),
  collections: { [MSSQL_TARGETS]: { kind: "keyValue", Editor: MssqlTargets } },
};

export default CheckMSSQL;
