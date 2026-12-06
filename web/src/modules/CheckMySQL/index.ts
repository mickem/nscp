import type { ModulePage } from "../types.ts";
import { tableKeys } from "../kit/keys.ts";
import MysqlPage from "./MysqlPage.tsx";
import MysqlTargets from "./MysqlTargets.tsx";
import { MYSQL_TABLE, MYSQL_TARGETS } from "./mysql.ts";

const CheckMySQL: ModulePage = {
  id: "CheckMySQL",
  Panel: MysqlPage,
  handledKeys: tableKeys(MYSQL_TABLE),
  collections: { [MYSQL_TARGETS]: { kind: "keyValue", Editor: MysqlTargets } },
};

export default CheckMySQL;
