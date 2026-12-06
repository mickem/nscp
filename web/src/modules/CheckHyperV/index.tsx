// Hyper-V (modules/CheckHyperV): the checks take no settings; the per-VM
// metrics walk and the VM inventory fact set are switched on here.
import { fixed, KeyTable, tableIni, tableKeys } from "../kit/keys.ts";
import PanelShell, { KeyField, PanelSection } from "../kit/PanelShell.tsx";
import { usePanel } from "../kit/usePanel.ts";
import type { ModulePage } from "../types.ts";

const MODULE = "CheckHyperV";
const PATH = "/settings/hyperv";
const FACTS = `${PATH}/facts`;
const TABLE: KeyTable = {
  [PATH]: { "vm metrics": { builtIn: fixed("false") } },
  [FACTS]: { "hyperv.vms": { builtIn: fixed("false") } },
};

function HyperVPage() {
  const panel = usePanel(MODULE, TABLE);
  const changes = panel.pending();
  return (
    <PanelShell
      title="Hyper-V"
      subheader="Checks the virtual machines and the Hyper-V host (Windows)."
      panel={panel}
      changes={changes}
      problem={null}
      ini={(stored, d) => tableIni(stored, MODULE, TABLE, d)}
    >
      <PanelSection title="Metrics">
        <KeyField
          panel={panel}
          path={PATH}
          k="vm metrics"
          label="Publish per-VM metrics"
          kind="bool"
          help="State, heartbeat, uptime, load, memory, vCPUs and snapshots of each VM in the hyperv metrics bundle, from a WMI walk once a minute. The host counters are published either way."
        />
      </PanelSection>
      <PanelSection title="Facts">
        <KeyField
          panel={panel}
          path={FACTS}
          k="hyperv.vms"
          label="Report the virtual machines"
          kind="bool"
          help="Name, GUID, generation, processors, memory, checkpoints and replica role of each VM, as hyperv.vms. Not state or load."
        />
      </PanelSection>
    </PanelShell>
  );
}

const CheckHyperV: ModulePage = {
  id: MODULE,
  Panel: HyperVPage,
  handledKeys: tableKeys(TABLE),
};

export default CheckHyperV;
