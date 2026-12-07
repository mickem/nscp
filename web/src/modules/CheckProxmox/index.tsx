// Proxmox VE (modules/CheckProxmox): where the API is and the token the
// checks use, and the fact sets. No check argument picks the server or the
// credential, so everything the module reaches is decided here.
import { readStored } from "../kit/changes.ts";
import { fixed, KeyTable, tableIni, tableKeys } from "../kit/keys.ts";
import PanelShell, { AdvancedSection, KeyField, PanelSection } from "../kit/PanelShell.tsx";
import type { FieldSpec } from "../kit/socketServer.ts";
import { usePanel } from "../kit/usePanel.ts";
import type { ModulePage } from "../types.ts";

const MODULE = "CheckProxmox";
const PATH = "/settings/proxmox";
const FACTS = `${PATH}/facts`;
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
    metrics: { builtIn: fixed("false") },
    "metrics interval": { builtIn: fixed("60") },
  },
  [FACTS]: {
    proxmox: { builtIn: fixed("false") },
    "proxmox.vms": { builtIn: fixed("false") },
    "proxmox.containers": { builtIn: fixed("false") },
  },
};

const API: FieldSpec[] = [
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
    help: "The nodes the checks and facts look at. Empty: this host when the agent runs on a node, else every node. * for every node.",
  },
  {
    key: "ca",
    label: "CA file",
    kind: "text",
    help: "The CA that signed the API certificate: the cluster CA (/etc/pve/pve-root-ca.pem on a node) for the one Proxmox VE generates, the system CA bundle (the default) for a publicly trusted one. Empty trusts nothing.",
  },
  {
    key: "verify mode",
    label: "Verify the certificate",
    kind: "text",
    help: "peer checks the API certificate against the CA; none checks nothing and lets anyone on the path collect the token.",
  },
];

const FACT_FIELDS: FieldSpec[] = [
  {
    key: "proxmox",
    label: "Report the cluster",
    kind: "bool",
    help: "Version, release, cluster name and the nodes in scope, as the proxmox fact set.",
  },
  {
    key: "proxmox.vms",
    label: "Report the virtual machines",
    kind: "bool",
    help: "VMID, node, vCPUs, memory, disk, tags, pool, template and HA flags of each VM in scope, as proxmox.vms. Not state or load.",
  },
  {
    key: "proxmox.containers",
    label: "Report the containers",
    kind: "bool",
    help: "The same for each LXC container in scope, as proxmox.containers.",
  },
];

const METRIC_FIELDS: FieldSpec[] = [
  {
    key: "metrics",
    label: "Publish metrics",
    kind: "bool",
    help: "Quorum and the state and usage of every node, guest and storage in scope, as the proxmox metrics. While on, the agent reads the API every metrics interval for as long as it runs.",
  },
];

const ADVANCED: FieldSpec[] = [
  { key: "tls version", label: "TLS version", kind: "text" },
  { key: "timeout", label: "Timeout (seconds)", kind: "number" },
  { key: "max response size", label: "Largest response (MiB)", kind: "number" },
  {
    key: "metrics interval",
    label: "Metrics interval (seconds)",
    kind: "number",
    help: "How often the proxmox metrics read the API (at least 10), while Publish metrics is on.",
  },
];

function ProxmoxPage() {
  const panel = usePanel(MODULE, TABLE);
  const changes = panel.pending();
  const f = (path: string) => (s: FieldSpec) => (
    <KeyField key={s.key} panel={panel} path={path} k={s.key} label={s.label} kind={s.kind} help={s.help} />
  );
  const advancedSet = ADVANCED.filter((a) => readStored(panel.stored, PATH, a.key) !== undefined).length;
  return (
    <PanelShell
      title="Proxmox VE"
      subheader="Checks a Proxmox VE cluster, its nodes, storage and guests through the Proxmox VE API with a read-only API token."
      panel={panel}
      changes={changes}
      problem={null}
      test={{
        query: "check_proxmox",
        what: "Asks the API for its version and the cluster status: proves the address, the trust and the token.",
      }}
      ini={(stored, d) => tableIni(stored, MODULE, TABLE, d)}
    >
      <PanelSection title="API">{API.map(f(PATH))}</PanelSection>
      <PanelSection title="Facts">{FACT_FIELDS.map(f(FACTS))}</PanelSection>
      <PanelSection title="Metrics">{METRIC_FIELDS.map(f(PATH))}</PanelSection>
      <AdvancedSection count={advancedSet}>{ADVANCED.map(f(PATH))}</AdvancedSection>
    </PanelShell>
  );
}

const CheckProxmox: ModulePage = {
  id: MODULE,
  Panel: ProxmoxPage,
  handledKeys: tableKeys(TABLE),
};

export default CheckProxmox;
