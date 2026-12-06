// The security page: which paths callers may have check_file_security describe.
import { FormControlLabel, RadioGroup, Radio, Typography } from "@mui/material";
import { tableIni } from "../kit/keys.ts";
import PanelShell, { KeyField, PanelSection } from "../kit/PanelShell.tsx";
import RiskBanner from "../kit/RiskBanner.tsx";
import { usePanel } from "../kit/usePanel.ts";
import { fileAccessOf } from "../CheckDisk/disk.ts";
import { accessRisk, SECURITY_MODULE, SECURITY_PATH, SECURITY_TABLE } from "./security.ts";

export default function SecurityPage() {
  const panel = usePanel(SECURITY_MODULE, SECURITY_TABLE);
  const changes = panel.pending();
  const mode = fileAccessOf(panel.value(SECURITY_PATH, "file access"));
  const risk = accessRisk(mode, panel.value(SECURITY_PATH, "allowed files"));

  return (
    <PanelShell
      title="Security posture"
      subheader="Checks certificates, file ownership and permissions, the firewall, accounts and the host's security features."
      panel={panel}
      changes={changes}
      problem={null}
      ini={(stored, d) => tableIni(stored, SECURITY_MODULE, SECURITY_TABLE, d)}
    >
      <PanelSection title="Which paths callers may name">
        {risk && <RiskBanner risk={risk} />}
        <RadioGroup value={mode ?? ""} onChange={(e) => panel.set(SECURITY_PATH, "file access", e.target.value)}>
          <FormControlLabel value="any" control={<Radio size="small" />} label="Any path" />
          <FormControlLabel
            value="allowed"
            control={<Radio size="small" />}
            label="Paths under the ones listed, and the named paths below"
          />
          <FormControlLabel value="predefined" control={<Radio size="small" />} label="Only the named paths below" />
        </RadioGroup>
        {mode === "allowed" && (
          <KeyField
            panel={panel}
            path={SECURITY_PATH}
            k="allowed files"
            label="Allowed paths"
            kind="text"
            help="Comma separated. A folder allows everything beneath it; * and ? do not cross a separator, ** does: C:\ProgramData\app, /etc/myapp, /usr/sbin"
          />
        )}
        <Typography variant="caption" color="text.secondary">
          Applies to check_file_security, service= included: the program a service runs has to be allowed like any
          other path. check_certificate and the other checks are not affected.
        </Typography>
      </PanelSection>
    </PanelShell>
  );
}
