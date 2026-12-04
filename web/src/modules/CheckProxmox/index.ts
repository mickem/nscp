// Proxmox VE (modules/CheckProxmox): where the API is and the token the
// checks use. No check argument picks the server or the credential, so
// everything the module reaches is decided here.
import { fixed, KeyTable, tableKeys } from "../kit/keys.ts";
import { simplePage } from "../kit/SimplePage.tsx";
import type { ModulePage } from "../types.ts";

const PATH = "/settings/proxmox";
const TABLE: KeyTable = {
  [PATH]: {
    url: { builtIn: fixed("https://localhost:8006") },
    "token id": { builtIn: fixed("") },
    "token secret": { builtIn: fixed("") },
    "token file": { builtIn: fixed("") },
    node: { builtIn: fixed("") },
    ca: { builtIn: fixed("${ca-path}") },
    "verify mode": { builtIn: fixed("peer") },
    "tls version": { builtIn: fixed("tlsv1.2+") },
    timeout: { builtIn: fixed("10") },
    "max response size": { builtIn: fixed("16") },
  },
};

const CheckProxmox: ModulePage = {
  id: "CheckProxmox",
  Panel: simplePage({
    moduleId: "CheckProxmox",
    title: "Proxmox VE",
    subheader:
      "Checks a Proxmox VE cluster, its nodes, storage and guests through the Proxmox VE API with a read-only API token.",
    path: PATH,
    table: TABLE,
    section: "API",
    fields: [
      {
        key: "url",
        label: "API address",
        kind: "text",
        help: "https://host:8006, or several separated by commas: the next one is tried when one is down.",
      },
      {
        key: "token id",
        label: "Token id",
        kind: "text",
        help: "user@realm!tokenname, e.g. nscp@pve!monitoring. Give it the PVEAuditor role on /.",
      },
      { key: "token secret", label: "Token secret", kind: "secret" },
      {
        key: "token file",
        label: "Token secret file",
        kind: "text",
        help: "A file holding the token secret, read on every call; wins over the token secret.",
      },
      {
        key: "node",
        label: "Node",
        kind: "text",
        help: "The node the checks look at. Empty: this host when the agent runs on a node, else every node. * for every node.",
      },
      {
        key: "ca",
        label: "CA file",
        kind: "text",
        help: "The CA that signed the API certificate (the cluster CA is /etc/pve/pve-root-ca.pem on a node).",
      },
      {
        key: "verify mode",
        label: "Verify the certificate",
        kind: "text",
        help: "peer checks the API certificate against the CA; none checks nothing and lets anyone on the path collect the token.",
      },
    ],
    advanced: [
      { key: "tls version", label: "TLS version", kind: "text" },
      { key: "timeout", label: "Timeout (seconds)", kind: "number" },
      { key: "max response size", label: "Largest response (MiB)", kind: "number" },
    ],
  }),
  handledKeys: tableKeys(TABLE),
};

export default CheckProxmox;
