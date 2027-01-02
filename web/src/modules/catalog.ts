// What the web UI knows about the modules and check commands that ship with
// the agent: an icon for each, and tags for the commands so the queries list
// can be narrowed to "disk" or "security". None of this comes from the agent;
// a module or command that is not listed here gets a default icon and no
// tags, so an out-of-tree module still lists fine.
//
// catalog.test.ts holds this to the in-tree module.json files: a command a
// module declares must be tagged here, and a name here must still exist.
import type { SvgIconComponent } from "@mui/icons-material";
import AccessTimeIcon from "@mui/icons-material/AccessTime";
import AccountTreeIcon from "@mui/icons-material/AccountTree";
import AppsIcon from "@mui/icons-material/Apps";
import ArticleIcon from "@mui/icons-material/Article";
import BatteryFullIcon from "@mui/icons-material/BatteryFull";
import BuildIcon from "@mui/icons-material/Build";
import CachedIcon from "@mui/icons-material/Cached";
import CodeIcon from "@mui/icons-material/Code";
import ComputerIcon from "@mui/icons-material/Computer";
import DatasetIcon from "@mui/icons-material/Dataset";
import DesktopWindowsIcon from "@mui/icons-material/DesktopWindows";
import DeveloperBoardIcon from "@mui/icons-material/DeveloperBoard";
import DnsIcon from "@mui/icons-material/Dns";
import EmailIcon from "@mui/icons-material/Email";
import EventNoteIcon from "@mui/icons-material/EventNote";
import EventRepeatIcon from "@mui/icons-material/EventRepeat";
import ExtensionIcon from "@mui/icons-material/Extension";
import FactCheckIcon from "@mui/icons-material/FactCheck";
import FolderIcon from "@mui/icons-material/Folder";
import HandymanIcon from "@mui/icons-material/Handyman";
import HubIcon from "@mui/icons-material/Hub";
import LanIcon from "@mui/icons-material/Lan";
import LanguageIcon from "@mui/icons-material/Language";
import LayersIcon from "@mui/icons-material/Layers";
import ManageSearchIcon from "@mui/icons-material/ManageSearch";
import MemoryIcon from "@mui/icons-material/Memory";
import MonitorHeartIcon from "@mui/icons-material/MonitorHeart";
import PersonIcon from "@mui/icons-material/Person";
import PlaylistAddCheckIcon from "@mui/icons-material/PlaylistAddCheck";
import PrintIcon from "@mui/icons-material/Print";
import SaveAltIcon from "@mui/icons-material/SaveAlt";
import ScheduleIcon from "@mui/icons-material/Schedule";
import SdStorageIcon from "@mui/icons-material/SdStorage";
import SecurityIcon from "@mui/icons-material/Security";
import SendIcon from "@mui/icons-material/Send";
import SettingsApplicationsIcon from "@mui/icons-material/SettingsApplications";
import SettingsRemoteIcon from "@mui/icons-material/SettingsRemote";
import StorageIcon from "@mui/icons-material/Storage";
import SystemUpdateAltIcon from "@mui/icons-material/SystemUpdateAlt";
import TerminalIcon from "@mui/icons-material/Terminal";
import ThermostatIcon from "@mui/icons-material/Thermostat";
import TimerIcon from "@mui/icons-material/Timer";
import ViewInArIcon from "@mui/icons-material/ViewInAr";

// ---------------------------------------------------------------------------
// Modules

// A module's icon when it has none of its own, by its category.
const CATEGORY_ICONS: Record<string, SvgIconComponent> = {
  check: FactCheckIcon,
  database: DatasetIcon,
  container: ViewInArIcon,
  server: DnsIcon,
  client: SendIcon,
  script: CodeIcon,
  scheduling: ScheduleIcon,
  tool: HandymanIcon,
};

const MODULE_ICONS: Record<string, SvgIconComponent> = {
  CheckActiveDirectory: AccountTreeIcon,
  CheckDisk: StorageIcon,
  CheckDocker: ViewInArIcon,
  CheckEventLog: EventNoteIcon,
  CheckExternalScripts: TerminalIcon,
  CheckHelpers: BuildIcon,
  CheckHyperV: LayersIcon,
  CheckKubernetes: HubIcon,
  CheckProxmox: LayersIcon,
  CheckLogFile: ArticleIcon,
  CheckNSCP: MonitorHeartIcon,
  CheckNet: LanIcon,
  CheckPowershell: TerminalIcon,
  CheckSecurity: SecurityIcon,
  CheckSystem: ComputerIcon,
  CheckSystemUnix: ComputerIcon,
  CheckTaskSched: EventRepeatIcon,
  CheckWMI: ManageSearchIcon,
  CheckWindowsApps: AppsIcon,
  CommandClient: TerminalIcon,
  SMTPClient: EmailIcon,
  SimpleCache: CachedIcon,
  SimpleFileWriter: SaveAltIcon,
  WEBServer: LanguageIcon,
};

export const DEFAULT_MODULE_ICON: SvgIconComponent = ExtensionIcon;

/** The module's icon: its own, else its category's, else the default. */
export function moduleIcon(id: string | undefined, category?: string): SvgIconComponent {
  return MODULE_ICONS[id ?? ""] ?? CATEGORY_ICONS[category ?? ""] ?? DEFAULT_MODULE_ICON;
}

// ---------------------------------------------------------------------------
// Check commands

export interface CheckTag {
  label: string;
  icon: SvgIconComponent;
}

// The tags, in the order the queries list offers them.
export const CHECK_TAGS = {
  cpu: { label: "CPU", icon: MemoryIcon },
  memory: { label: "Memory", icon: SdStorageIcon },
  disk: { label: "Disk", icon: StorageIcon },
  files: { label: "Files", icon: FolderIcon },
  network: { label: "Network", icon: LanIcon },
  web: { label: "Web", icon: LanguageIcon },
  process: { label: "Processes", icon: AppsIcon },
  service: { label: "Services", icon: SettingsApplicationsIcon },
  system: { label: "System", icon: ComputerIcon },
  hardware: { label: "Hardware", icon: DeveloperBoardIcon },
  updates: { label: "Updates", icon: SystemUpdateAltIcon },
  time: { label: "Time", icon: AccessTimeIcon },
  logs: { label: "Logs", icon: ArticleIcon },
  security: { label: "Security", icon: SecurityIcon },
  users: { label: "Users", icon: PersonIcon },
  directory: { label: "Active Directory", icon: AccountTreeIcon },
  database: { label: "Database", icon: DatasetIcon },
  container: { label: "Containers", icon: ViewInArIcon },
  virtualization: { label: "Virtualization", icon: LayersIcon },
  cluster: { label: "Cluster", icon: HubIcon },
  rds: { label: "Remote Desktop", icon: DesktopWindowsIcon },
  printing: { label: "Printing", icon: PrintIcon },
  scheduling: { label: "Scheduling", icon: EventRepeatIcon },
  remote: { label: "Remote agent", icon: SettingsRemoteIcon },
  submit: { label: "Submit result", icon: SendIcon },
  agent: { label: "Agent", icon: MonitorHeartIcon },
  helper: { label: "Helpers", icon: BuildIcon },
} satisfies Record<string, CheckTag>;

export type CheckTagId = keyof typeof CHECK_TAGS;

// A command's tags, the first being what it is mostly about: that one gives
// the command its icon unless it names another.
type Entry = CheckTagId[] | { tags: CheckTagId[]; icon: SvgIconComponent };

const CHECKS: Record<string, Entry> = {
  // CheckActiveDirectory
  check_ad_replication: ["directory"],
  check_secure_channel: ["directory", "security"],
  check_kdc: ["directory", "security"],
  // CheckDisk
  check_drivesize: ["disk"],
  check_files: ["files"],
  check_single_file: ["files"],
  check_largest_files: ["files", "disk"],
  check_disk_io: ["disk"],
  check_disk_write: ["disk"],
  check_disk_health: ["disk", "hardware"],
  check_smart: ["disk", "hardware"],
  check_mount: ["disk"],
  check_storagepool: ["disk"],
  check_shadowcopy: ["disk"],
  check_fsrm_quota: ["disk", "files"],
  check_uncpath: ["disk", "network"],
  check_share: ["files", "network"],
  check_smb_client: ["network", "files"],
  // CheckDocker, CheckKubernetes, CheckHyperV, CheckProxmox
  check_docker: ["container"],
  check_docker_info: ["container"],
  check_docker_stats: ["container"],
  check_docker_restarts: ["container"],
  check_docker_df: ["container", "disk"],
  check_kubernetes: ["container", "cluster"],
  check_pods: ["container", "cluster"],
  check_nodes: ["container", "cluster"],
  check_workloads: ["container", "cluster"],
  check_hyperv_host: ["virtualization"],
  check_hyperv_cpu: ["virtualization", "cpu"],
  check_hyperv_vms: ["virtualization"],
  check_hyperv_switches: ["virtualization", "network"],
  check_proxmox: ["virtualization", "cluster"],
  check_proxmox_vms: ["virtualization"],
  check_proxmox_nodes: ["virtualization", "cluster"],
  check_proxmox_storage: ["virtualization", "disk"],
  // CheckEventLog, CheckLogFile
  check_eventlog: { tags: ["logs"], icon: EventNoteIcon },
  check_logfile: ["logs", "files"],
  check_csv: ["files"],
  // CheckHelpers, SimpleCache, Scheduler
  check_always_ok: ["helper"],
  check_always_warning: ["helper"],
  check_always_critical: ["helper"],
  check_ok: ["helper"],
  check_warning: ["helper"],
  check_critical: ["helper"],
  check_multi: ["helper"],
  check_negate: ["helper"],
  check_timeout: ["helper"],
  check_and_forward: ["helper", "submit"],
  filter_perf: ["helper"],
  render_perf: ["helper"],
  xform_perf: ["helper"],
  check_version: ["agent"],
  check_cache: { tags: ["helper"], icon: CachedIcon },
  list_cache: { tags: ["helper"], icon: CachedIcon },
  run_schedules: { tags: ["scheduling"], icon: ScheduleIcon },
  // CheckNSCP
  check_nscp: ["agent"],
  check_nscp_version: ["agent"],
  check_nscp_update: ["agent", "updates"],
  // CheckMSSQL, CheckMySQL
  check_mssql: ["database"],
  check_mssql_query: ["database"],
  check_mssql_databases: ["database"],
  check_mssql_backup: ["database"],
  check_mssql_jobs: ["database"],
  check_mssql_sessions: ["database"],
  check_mssql_blocking: ["database"],
  check_mssql_counters: ["database"],
  check_mssql_availability_groups: ["database", "cluster"],
  check_mssql_waits: ["database"],
  check_mssql_tempdb: ["database"],
  check_mssql_integrity: ["database"],
  check_mssql_transactions: ["database"],
  check_mysql: ["database"],
  check_mysql_query: ["database"],
  // CheckNet
  check_ping: ["network"],
  check_tcp: ["network"],
  check_ssh: ["network"],
  check_dns: ["network"],
  check_domain: ["network"],
  check_connections: ["network"],
  check_radius: ["network", "security"],
  check_ntp_offset: ["time", "network"],
  check_http: ["web", "network"],
  check_nsclient_web_online: ["web", "agent"],
  check_apache_status: ["web"],
  check_nginx_status: ["web"],
  check_phpfpm_status: ["web"],
  check_tomcat_status: ["web"],
  check_jvm: ["web", "process"],
  // CheckSecurity
  check_certificate: ["security"],
  check_firewall: ["security", "network"],
  check_firewall_rules: ["security", "network"],
  check_nla: ["network", "security"],
  check_users: ["users", "security"],
  check_local_accounts: ["users", "security"],
  check_group_members: ["users", "security"],
  check_antivirus: ["security"],
  check_defender: ["security"],
  check_bitlocker: ["security", "disk"],
  check_secureboot: ["security", "hardware"],
  check_file_security: ["security", "files"],
  check_activation: ["system"],
  // CheckSystem, CheckSystemUnix
  check_cpu: ["cpu"],
  check_load: ["cpu"],
  check_cpu_utilization: ["cpu"],
  check_cpu_frequency: ["cpu", "hardware"],
  check_memory: ["memory"],
  check_pagefile: ["memory"],
  check_swap_io: ["memory"],
  check_pressure: ["system", "cpu", "memory"],
  check_oom: ["memory", "process"],
  check_kernel_memory: ["memory", "system"],
  check_kernel_stats: ["system"],
  check_uptime: { tags: ["system"], icon: TimerIcon },
  check_os_version: ["system"],
  check_hostname: ["system"],
  check_pdh: ["system"],
  check_registry_key: ["system"],
  check_registry_value: ["system"],
  check_installed_software: ["system"],
  check_service: ["service"],
  check_process: ["process"],
  check_process_history: ["process"],
  check_process_history_new: ["process"],
  check_network: ["network"],
  check_hardware: ["hardware"],
  check_gpu: ["hardware"],
  check_vmware_guest: ["virtualization", "cpu", "memory"],
  check_temperature: { tags: ["hardware"], icon: ThermostatIcon },
  check_sensors: ["hardware"],
  check_battery: { tags: ["hardware"], icon: BatteryFullIcon },
  check_os_updates: ["updates"],
  check_patch_age: ["updates"],
  check_pending_reboot: ["updates", "system"],
  check_printqueue: ["printing"],
  check_printjobs: ["printing"],
  check_w32time: ["time"],
  // CheckTaskSched, CheckWMI
  check_tasksched: ["scheduling"],
  check_wmi: { tags: ["system"], icon: ManageSearchIcon },
  // CheckWindowsApps
  check_nps_auth: ["network", "security"],
  check_nps_accounting: ["network", "security"],
  check_nps_counters: ["network", "security"],
  check_dhcp_scopes: ["network"],
  check_dhcp_server: ["network"],
  check_cluster_groups: ["cluster"],
  check_cluster_resources: ["cluster"],
  check_cluster_nodes: ["cluster"],
  check_cluster_networks: ["cluster", "network"],
  check_iis_app_pools: ["web"],
  check_iis_sites: ["web"],
  check_iis_worker_processes: ["web", "process"],
  check_iis_request_queues: ["web"],
  check_rds_licenses: ["rds"],
  check_rds_sessions: ["rds", "users"],
  check_rds_session_load: ["rds"],
  check_rds_experience: ["rds", "network"],
  check_rds_broker: ["rds"],
  // Clients: checks answered by another agent, and results sent on.
  check_nrpe: ["remote"],
  nrpe_query: ["remote"],
  exec_nrpe: ["remote"],
  nrpe_forward: ["remote"],
  check_remote_nscp: ["remote"],
  remote_nscp_query: ["remote"],
  remote_nscpforward: ["remote"],
  check_mk_query: ["remote"],
  submit_nrpe: ["submit", "remote"],
  submit_nsca: ["submit"],
  submit_nsca_ng: ["submit"],
  submit_nrdp: ["submit"],
  submit_gearman: ["submit"],
  submit_graphite: ["submit"],
  submit_icinga: ["submit"],
  submit_smtp: ["submit"],
  submit_syslog: ["submit"],
  // PrometheusExporters
  check_exporter: ["web", "network"],
};

export const DEFAULT_CHECK_ICON: SvgIconComponent = PlaylistAddCheckIcon;

/** The commands the catalog knows, for the test that holds it to the tree. */
export const KNOWN_CHECKS: ReadonlyArray<string> = Object.keys(CHECKS);

/** The tags of a command; none for one the catalog does not know. */
export function checkTags(name: string): CheckTagId[] {
  const entry = CHECKS[name];
  if (!entry) return [];
  return Array.isArray(entry) ? entry : entry.tags;
}

/**
 * A command's icon: its own, else its first tag's. A command the catalog
 * does not know gets `fallback` (its module's icon, when the caller knows
 * the module), else the default.
 */
export function checkIcon(name: string, fallback?: SvgIconComponent): SvgIconComponent {
  const entry = CHECKS[name];
  if (!entry) return fallback ?? DEFAULT_CHECK_ICON;
  return Array.isArray(entry) ? CHECK_TAGS[entry[0]].icon : entry.icon;
}

// Commands that run another command, named by their `command=` argument.
const WRAPPERS = new Set([
  "filter_perf",
  "render_perf",
  "xform_perf",
  "check_negate",
  "check_timeout",
  "check_and_forward",
  "check_multi",
]);

/**
 * The command an alias stands for, read off the description the agent gives
 * it: "Alias for: check_cpu warn=..." (an alias from the settings) or
 * "Alternative name for: check_pdh" (a second name a module registers). An
 * alias for a wrapper is about the command wrapped, so `filter_perf ...
 * command=check_process` answers check_process. Undefined for anything else.
 */
export function aliasTarget(description: string | undefined): string | undefined {
  const m = /^\s*(?:Alias for|Alternative name for):\s*(\S+)(.*)$/s.exec(description ?? "");
  if (!m) return undefined;
  const wrapped = WRAPPERS.has(m[1]) ? /(?:^|\s)command=(\S+)/.exec(m[2]) : null;
  return wrapped ? wrapped[1] : m[1];
}
