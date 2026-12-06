import { Box, Toolbar } from "@mui/material";
import SideBar from "../components/SideBar.tsx";
import AppNavbar from "../components/AppNavbar.tsx";
import { Outlet } from "react-router";
import { useState } from "react";
import SettingsChangedWidget from "../components/atoms/SettingsChangedWidget.tsx";
import SettingsProblemsWidget from "../components/atoms/SettingsProblemsWidget.tsx";
import { useMetricsCollector } from "../common/hooks/useMetricsCollector.ts";

const drawerWidth = 240;

export default function MainPage() {
  useMetricsCollector();
  const [mobileOpen, setMobileOpen] = useState(false);
  const [isClosing, setIsClosing] = useState(false);

  const handleDrawerClose = () => {
    setIsClosing(true);
    setMobileOpen(false);
  };
  const handleDrawerTransitionEnd = () => {
    setIsClosing(false);
  };

  const handleDrawerToggle = () => {
    if (!isClosing) {
      setMobileOpen(!mobileOpen);
    }
  };
  return (
    <Box sx={{ display: "flex" }}>
      <AppNavbar handleDrawerToggle={handleDrawerToggle} />
      <SideBar mobileOpen={mobileOpen} onClose={handleDrawerClose} onTransitionEnd={handleDrawerTransitionEnd} />

      <Box
        component="main"
        sx={{
          flexGrow: 1,
          p: { xs: 0, sm: 3 },
          width: { sm: `calc(100% - ${drawerWidth}px)` },
        }}
      >
        <Toolbar />
        <SettingsChangedWidget />
        <SettingsProblemsWidget />
        <Outlet />
      </Box>
    </Box>
  );
}
