import { Box, Button, Stack, Tab, Tabs } from "@mui/material";
import NavigateBeforeIcon from "@mui/icons-material/NavigateBefore";
import NavigateNextIcon from "@mui/icons-material/NavigateNext";
import { useSearchParams } from "react-router";
import { nsclientApi, useGetDiscoveryChecksQuery, useGetDiscoveryRecommendationsQuery } from "../api/api.ts";
import { Toolbar } from "../components/atoms/Toolbar.tsx";
import { Spacing } from "../components/atoms/Spacing.tsx";
import { RefreshButton } from "../components/atoms/RefreshButton.tsx";
import Trail from "../components/atoms/Trail.tsx";
import { useAppDispatch } from "../store/store.ts";
import SystemModuleWarning from "../components/SystemModuleWarning.tsx";
import SuggestedModules from "../components/SuggestedModules.tsx";
import SuggestedChecks from "../components/SuggestedChecks.tsx";
import { discoveryFailure } from "../common/discovery.ts";

/**
 * Suggestions, in two steps: the modules worth enabling on this host, then
 * the checks worth adding. In that order because a check needs its module,
 * and because some modules report what further checks are suggested from.
 * The step is in the address, so a reload or the back button keeps it.
 */
export default function Suggestions() {
  const dispatch = useAppDispatch();
  const [params, setParams] = useSearchParams();
  const tab = params.get("tab") === "checks" ? "checks" : "modules";
  const show = (next: string) => {
    setParams(next === "checks" ? { tab: "checks" } : {});
    window.scrollTo?.(0, 0);
  };

  // The checks are only asked for once their tab is opened: it runs four
  // probes on the agent, and loading a module would ask again every time.
  const modules = useGetDiscoveryRecommendationsQuery(undefined, { skip: tab !== "modules" });
  const checks = useGetDiscoveryChecksQuery(undefined, { skip: tab !== "checks" });
  const { error, isFetching } = tab === "checks" ? checks : modules;

  return (
    <Stack direction="column" sx={{ width: "100%" }}>
      <Toolbar>
        <Trail title="Suggestions" />
        <Spacing />
        <RefreshButton
          onRefresh={() => dispatch(nsclientApi.util.invalidateTags(["Discovery"]))}
          isFetching={isFetching}
        />
      </Toolbar>

      <Tabs
        value={tab}
        onChange={(_e, next: string) => show(next)}
        aria-label="Suggestions"
        sx={{ mx: 2, mb: 2, borderBottom: 1, borderColor: "divider" }}
      >
        <Tab value="modules" label="Modules" id="suggestions-tab-modules" aria-controls="suggestions-panel" />
        <Tab value="checks" label="Checks" id="suggestions-tab-checks" aria-controls="suggestions-panel" />
      </Tabs>

      {!discoveryFailure(error) && <SystemModuleWarning />}

      <Box role="tabpanel" id="suggestions-panel" aria-labelledby={`suggestions-tab-${tab}`} sx={{ px: 2, pb: 2 }}>
        {tab === "modules" ? <SuggestedModules /> : <SuggestedChecks />}
        <Stack direction="row" sx={{ mt: 3 }}>
          {tab === "checks" && (
            <Button startIcon={<NavigateBeforeIcon />} onClick={() => show("modules")}>
              Back
            </Button>
          )}
          <Spacing />
          {tab === "modules" && (
            <Button variant="contained" endIcon={<NavigateNextIcon />} onClick={() => show("checks")}>
              Next
            </Button>
          )}
        </Stack>
      </Box>
    </Stack>
  );
}
