import Divider from "@mui/material/Divider";
import { List, ListItem, ListItemButton, ListItemIcon, ListItemText, Toolbar } from "@mui/material";
import type { SvgIconComponent } from "@mui/icons-material";
import HomeIcon from "@mui/icons-material/Home";
import AppsIcon from "@mui/icons-material/Apps";
import TaskAltIcon from "@mui/icons-material/TaskAlt";
import MessageIcon from "@mui/icons-material/Message";
import NotificationsIcon from "@mui/icons-material/Notifications";
import ReportProblemOutlinedIcon from "@mui/icons-material/ReportProblemOutlined";
import SettingsIcon from "@mui/icons-material/Settings";
import ShowChartIcon from "@mui/icons-material/ShowChart";
import FactCheckIcon from "@mui/icons-material/FactCheck";
import TableChartOutlinedIcon from "@mui/icons-material/TableChartOutlined";
import InfoOutlinedIcon from "@mui/icons-material/InfoOutlined";
import TravelExploreIcon from "@mui/icons-material/TravelExplore";
import SystemUpdateAltIcon from "@mui/icons-material/SystemUpdateAlt";
import TipsAndUpdatesOutlinedIcon from "@mui/icons-material/TipsAndUpdatesOutlined";
import { Fragment } from "react";
import { useNavigate, useLocation } from "react-router";

interface Item {
  path: string;
  label: string;
  icon: SvgIconComponent;
}

// The menu, in groups with a divider between them: the overview; what the
// agent does; what it has seen; how it is run; and the about page.
const GROUPS: Item[][] = [
  [{ path: "/", label: "Dashboard", icon: HomeIcon }],
  [
    { path: "/suggestions", label: "Suggestions", icon: TipsAndUpdatesOutlinedIcon },
    { path: "/modules", label: "Modules", icon: AppsIcon },
    // The checks are "queries" to the agent and its REST API, and so in the
    // address; "checks" is what everyone calls them.
    { path: "/queries", label: "Checks", icon: TaskAltIcon },
    { path: "/metrics", label: "Metrics", icon: ShowChartIcon },
  ],
  [
    { path: "/facts", label: "Facts", icon: FactCheckIcon },
    { path: "/diagnostics", label: "Diagnostics", icon: TableChartOutlinedIcon },
    { path: "/events", label: "Events", icon: NotificationsIcon },
    { path: "/failures", label: "Failed checks", icon: ReportProblemOutlinedIcon },
  ],
  [
    { path: "/discovery", label: "Discovery", icon: TravelExploreIcon },
    { path: "/logs", label: "Logs", icon: MessageIcon },
    { path: "/settings", label: "Settings", icon: SettingsIcon },
    { path: "/upgrades", label: "Upgrade notes", icon: SystemUpdateAltIcon },
  ],
  [{ path: "/about", label: "About", icon: InfoOutlinedIcon }],
];

export default function SideMenu() {
  const navigate = useNavigate();
  const location = useLocation();

  const isActive = (path: string) => {
    if (path === "/") return location.pathname === "/";
    return location.pathname.startsWith(path);
  };

  return (
    <div>
      <Toolbar />
      {GROUPS.map((group, i) => (
        <Fragment key={group[0].path}>
          {i > 0 && <Divider />}
          <List>
            {group.map(({ path, label, icon: Icon }) => (
              <ListItem key={path} disablePadding>
                <ListItemButton selected={isActive(path)} onClick={() => navigate(path)}>
                  <ListItemIcon>
                    <Icon />
                  </ListItemIcon>
                  <ListItemText primary={label} />
                </ListItemButton>
              </ListItem>
            ))}
          </List>
        </Fragment>
      ))}
    </div>
  );
}
