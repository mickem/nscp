import { useState } from "react";
import { Alert, Button, Card, CardContent, Chip, Stack, Tooltip, Typography } from "@mui/material";
import DoneAllIcon from "@mui/icons-material/DoneAll";
import {
  DiscoveryCheck,
  ModuleListItem,
  Settings,
  useGetDiscoveryChecksQuery,
  useGetModulesQuery,
  useGetSettingsQuery,
  useGetSettingsStatusQuery,
  useUpdateSettingsMutation,
} from "../api/api.ts";
import { Spacing } from "./atoms/Spacing.tsx";
import { discoveryFailure } from "../common/discovery.ts";
import { useLoadAndEnable } from "../common/hooks/useLoadAndEnable.ts";
import { apiErrorText } from "../api/reload.ts";
import { CHECK_HELPERS_ALIAS_PATH } from "../modules/CheckHelpers/paths.ts";
import { EXT_ALIAS } from "../modules/CheckExternalScripts/ext.ts";
import { joinCommand, tokenize } from "../modules/kit/commandLine.ts";
import RunCheckButton from "../modules/kit/RunCheckButton.tsx";
import { SuggestionNotes, SuggestionSection } from "./SuggestionSection.tsx";

// Aliases run a check and nothing else, so CheckHelpers rather than External
// scripts, which would also let the agent run programs.
const ALIAS_MODULE = "CheckHelpers";

/**
 * The checks worth adding on this host, each with what was found that it is
 * proposed for (`nscp discovery --suggest-checks` in a terminal). A check can
 * be run to see what it says here, and added as an alias under its id.
 */
export default function SuggestedChecks() {
  const { data, error } = useGetDiscoveryChecksQuery();
  const { data: modules } = useGetModulesQuery({ all: true });
  const { data: settings } = useGetSettingsQuery();
  const failure = discoveryFailure(error);
  const cards = (baseline: boolean) =>
    (data?.checks ?? [])
      .filter((c) => c.baseline === baseline)
      .map((c) => <CheckCard key={c.id} check={c} modules={modules} settings={settings} />);

  return (
    <Stack spacing={3}>
      <Typography variant="body2" color="text.secondary">
        Checks worth adding on this host, each with what it is suggested for. Adding one saves it as an alias: a name
        the monitoring server can call like any other check.
      </Typography>
      {failure && (
        <Alert severity={failure.status === 403 ? "warning" : "error"}>
          {failure.status === 404
            ? "This agent cannot suggest checks over the web yet; that needs a newer version of the agent."
            : failure.message}
        </Alert>
      )}
      {data && (
        <>
          <UnloadedSources modules={modules} />
          <SuggestionSection title="Found on this host" empty="Nothing on this host that a check is suggested for.">
            {cards(false)}
          </SuggestionSection>
          <SuggestionSection title="For every host" empty="">
            {cards(true)}
          </SuggestionSection>
          <SuggestionNotes notes={data.notes} />
        </>
      )}
    </Stack>
  );
}

// The modules that report the volumes and the scheduled tasks. The agent only
// asks what is loaded, and a module that is not loaded is no failed probe, so
// nothing in the answer says these checks are missing.
function UnloadedSources({ modules }: { modules: ModuleListItem[] | undefined }) {
  const unloaded = (id: string) => modules?.some((m) => m.id === id && !m.loaded) ?? false;
  // Checks are proposed for Windows' tasks only, not for systemd timers.
  // CheckEventLog is built on Windows alone, so listing it says which this is.
  const windows = modules?.some((m) => m.id === "CheckEventLog") ?? false;
  return (
    <>
      {unloaded("CheckDisk") && <UnloadedSource module="CheckDisk" what="the volumes of this host" />}
      {windows && unloaded("CheckTaskSched") && (
        <UnloadedSource module="CheckTaskSched" what="the scheduled tasks of this host" />
      )}
    </>
  );
}

function UnloadedSource({ module, what }: { module: string; what: string }) {
  const loadAndEnable = useLoadAndEnable();
  const [busy, setBusy] = useState(false);
  const [failed, setFailed] = useState<string | undefined>(undefined);
  const load = async () => {
    setBusy(true);
    setFailed(await loadAndEnable(module));
    setBusy(false);
  };
  return (
    <Alert
      severity="info"
      action={
        <Button color="inherit" size="small" onClick={load} loading={busy}>
          Load {module}
        </Button>
      }
    >
      {module} is not loaded, so no checks are suggested for {what}.{failed && ` ${failed}`}
    </Alert>
  );
}

/** The line stored under this alias name, by either module that has aliases. Names are matched without case. */
function storedAlias(settings: Settings[] | undefined, id: string): string | undefined {
  return settings?.find(
    (s) => (s.path === CHECK_HELPERS_ALIAS_PATH || s.path === EXT_ALIAS) && s.key.toLowerCase() === id,
  )?.value;
}

function CheckCard({
  check,
  modules,
  settings,
}: {
  check: DiscoveryCheck;
  modules: ModuleListItem[] | undefined;
  settings: Settings[] | undefined;
}) {
  const loadAndEnable = useLoadAndEnable();
  const [updateSettings] = useUpdateSettingsMutation();
  const [busy, setBusy] = useState(false);
  const [failed, setFailed] = useState<string | undefined>(undefined);
  const [added, setAdded] = useState(false);
  const { data: status } = useGetSettingsStatusQuery();

  const line = joinCommand(check.command, check.arguments);
  const loaded = modules?.some((m) => m.id === check.module && m.loaded) ?? false;
  const helpers = modules?.find((m) => m.id === ALIAS_MODULE);
  const existing = storedAlias(settings, check.id);
  const taken = existing !== undefined && existing !== line;

  const add = async () => {
    setBusy(true);
    setFailed(undefined);
    try {
      const problem = loaded ? undefined : await loadAndEnable(check.module);
      if (problem) {
        setFailed(problem);
        return;
      }
      // Stored before CheckHelpers is loaded: it reads its aliases then.
      await updateSettings({ path: CHECK_HELPERS_ALIAS_PATH, key: check.id, value: line }).unwrap();
      setAdded(true);
      if (!helpers?.loaded) setFailed(await loadAndEnable(ALIAS_MODULE));
    } catch (e) {
      setFailed(`Could not add ${check.id}: ${apiErrorText(e)}`);
    } finally {
      setBusy(false);
    }
  };

  return (
    <Card variant="outlined" role="group" aria-label={check.id}>
      <CardContent>
        <Stack direction="row" spacing={1} sx={{ alignItems: "center", mb: 1 }}>
          <Typography variant="subtitle1" component="div" sx={{ fontWeight: 500 }}>
            {check.id}
          </Typography>
          {/* Every check offered to every host is optional: saying so on each is noise. */}
          {!check.baseline && (
            <Chip
              size="small"
              variant="outlined"
              color={check.tier === "recommended" ? "primary" : "default"}
              label={check.tier === "recommended" ? "Recommended" : "Optional"}
            />
          )}
          {existing === line && (
            <Chip size="small" color="success" variant="outlined" icon={<DoneAllIcon />} label="Added" />
          )}
          <Spacing />
          <Tooltip title={loaded ? "" : `Load ${check.module} to try this check`}>
            <span>
              <RunCheckButton query={check.command} args={tokenize(check.arguments)} disabled={!loaded} />
            </span>
          </Tooltip>
          {existing !== line && helpers && (
            <Tooltip title={taken ? `Another alias is already called ${check.id}` : ""}>
              <span>
                <Button
                  variant="contained"
                  size="small"
                  onClick={add}
                  loading={busy}
                  // Until the settings are read, an alias of this name could be overwritten unseen.
                  disabled={taken || settings === undefined}
                >
                  {loaded ? "Add check" : "Load module and add"}
                </Button>
              </span>
            </Tooltip>
          )}
        </Stack>
        <Typography variant="body2" sx={{ mb: 1 }}>
          {check.why}
        </Typography>
        <Typography variant="body2" color="text.secondary" sx={{ fontFamily: "monospace", wordBreak: "break-word" }}>
          {line}
        </Typography>
        {/* Until the banner at the top has saved and reloaded. */}
        {added && !failed && status?.has_changed && (
          <Alert severity="success" sx={{ mt: 1 }}>
            Added as the alias {check.id}. Save and reload the settings to put it in use.
          </Alert>
        )}
        {failed && (
          <Alert severity="error" sx={{ mt: 1 }}>
            {failed}
          </Alert>
        )}
      </CardContent>
    </Card>
  );
}
