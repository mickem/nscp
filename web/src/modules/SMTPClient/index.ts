// SMTP targets: the mail servers results are sent through.
import { targetsCollection } from "../kit/targetsCollection.tsx";
import { connectionFields, isOn } from "../kit/targetFields.ts";
import type { TargetSpec } from "../kit/targets.ts";
import type { ModulePage } from "../types.ts";
import { HOSTNAME_WIDGET } from "../kit/hostnameWidget.ts";

const SECURITY = ["starttls", "tls", "none"];
const FORMAT = ["html", "text"];
const NOTIFY = ["all", "changes"];
const MINIMUM = ["warning", "unknown", "critical"];
const CONTEXT = ["none", "diagnostics"];

export const SMTP_CLIENT_TARGETS: TargetSpec = {
  moduleId: "SMTPClient",
  path: "/settings/SMTP/client/targets",
  noun: "mail server",
  fields: {
    ...connectionFields("587"),
    security: {
      label: "Connection security",
      kind: (v) => ({
        options: SECURITY.includes(v("security")) ? SECURITY : [...SECURITY, v("security")],
      }),
      builtIn: "starttls",
      help: "starttls upgrades a plain connection before logging in (port 587); tls connects with TLS (port 465, which the address has to name); none is plain SMTP.",
    },
    username: {
      label: "User name",
      kind: "text",
      builtIn: "",
      help: "Empty sends without logging in, for a relay that allows it.",
    },
    password: { label: "Password", kind: "secret", builtIn: "" },
    ca: {
      label: "CA",
      kind: "text",
      builtIn: "${ca-path}",
      help: "${ca-path} is the system's trusted roots; none uses OpenSSL's own.",
    },
    "insecure-skip-verify": {
      label: "Do not verify the server",
      kind: "bool",
      builtIn: "false",
      help: "Only for a test server with a self-signed certificate.",
    },
    sender: { label: "From", kind: "text", builtIn: "nscp@localhost" },
    recipient: {
      label: "To",
      kind: "text",
      builtIn: "nscp@localhost",
      help: "One address, or several separated by commas. If the server refuses one of them the mail goes to none.",
    },
    subject: {
      label: "Subject",
      kind: "text",
      builtIn: "[${kind_title}] ${alias} on ${host} is ${status}",
      help: "${alias} is the check (the schedule's name), ${host} the host, ${status} OK, WARNING, CRITICAL or UNKNOWN, ${output} what the check said, ${kind_title} PROBLEM, REMINDER, RECOVERY, CHANGE or REMOVED when the target mails changes only, NSClient++ otherwise. %source% and %message% still work.",
    },
    template: {
      label: "Body",
      kind: "text",
      builtIn: "",
      help: "Empty sends the built-in mail: the check, its status, its output and its performance data. A one-line body here is sent as plain text instead, with the same placeholders as the subject; \\n breaks the line. Not used when a body template file is set.",
    },
    format: {
      label: "Format",
      kind: (v) => ({
        options: FORMAT.includes(v("format")) ? FORMAT : [...FORMAT, v("format")],
      }),
      builtIn: "html",
      help: "html sends an HTML mail with a plain-text alternative, when the body is the built-in mail or an .html template file; text sends the plain text alone.",
    },
    "template file": {
      label: "Body template file",
      kind: "text",
      builtIn: "",
      help: "A Mustache template for the body, for more than one line: {{output}}, and {{#lines}}{{#perf}}...{{/perf}}{{/lines}} for the performance data. A file named .html is an HTML body; any other is plain text.",
    },
    "text template file": {
      label: "Text template file",
      kind: "text",
      builtIn: "",
      help: "A Mustache template for the plain-text alternative of an HTML body. Empty uses the HTML without its tags.",
    },
    "ehlo-hostname": {
      label: "EHLO host name",
      kind: "text",
      builtIn: "",
      help: "When empty, the host the mail is about: the result's source host, otherwise the module's host name setting. Some services want a real FQDN.",
    },
    notify: {
      label: "Send",
      kind: (v) => ({
        options: NOTIFY.includes(v("notify")) ? NOTIFY : [...NOTIFY, v("notify")],
      }),
      builtIn: "all",
      help: "all mails every result the target is sent. changes mails a problem once it is confirmed, reminders while it lasts, a change of severity and the recovery, from a queue that retries a mail the server does not take.",
    },
    confirm: {
      label: "Confirm after",
      kind: "text",
      builtIn: "1",
      help: "How many results in a row a new status needs before it counts, with changes. 3 keeps a check that fails once from sending a mail.",
    },
    "remind every": {
      label: "Remind every",
      kind: "text",
      builtIn: "0",
      help: "How often to mail again while a problem lasts, with changes: 4h, 30m. 0 sends no reminders.",
    },
    "minimum status": {
      label: "Least severe problem",
      kind: (v) => ({
        options: MINIMUM.includes(v("minimum status")) ? MINIMUM : [...MINIMUM, v("minimum status")],
      }),
      builtIn: "warning",
      help: "With changes, the least severe status that is a problem. A status below it sends no mail, and a recovery is mailed only for a problem that was.",
    },
    "forget after": {
      label: "Forget a silent check after",
      kind: "text",
      builtIn: "48h",
      help: "With changes, how long a check may go without a result before it counts as removed: 48h, 8d. Set it above the longest interval of the checks sent here. 0 never forgets. Time the agent was stopped does not count.",
    },
    "notify removed": {
      label: "Mail a removed check",
      kind: "bool",
      builtIn: "false",
      help: "With changes, mail every tracked check that stops reporting once more before it is forgotten, as REMOVED and UNKNOWN (in the problem's thread when one is open). Removing many schedules at once sends one mail per check. Off only logs a warning for an open problem.",
    },
    heartbeat: {
      label: "Heartbeat every",
      kind: "text",
      builtIn: "0",
      help: "With changes, how often to mail a summary of the target even when nothing changed: 24h, 7d. A heartbeat that does not arrive says the agent is down or cannot reach the server, which the agent itself cannot. 0 sends none.",
    },
    "heartbeat subject": {
      label: "Heartbeat subject",
      kind: "text",
      builtIn: "[${kind_title}] NSClient++ on ${host}: ${summary}",
      help: "The subject of a heartbeat mail: ${summary}, ${checks}, ${problems}, ${status}, ${host}. A heartbeat never uses the alert subject.",
    },
    "heartbeat template file": {
      label: "Heartbeat template file",
      kind: "text",
      builtIn: "",
      help: "A Mustache template for the body of a heartbeat mail: {{summary}}, and {{#open}}{{alias}} {{status}} {{since}}{{/open}} for the open problems. A file named .html is an HTML body; any other is plain text. Empty sends the built-in heartbeat mail.",
    },
    "heartbeat text template file": {
      label: "Heartbeat text template file",
      kind: "text",
      builtIn: "",
      help: "A Mustache template for the plain-text alternative of an HTML heartbeat body. Empty uses the HTML without its tags.",
    },
    "include context": {
      label: "Add what the machine looked like",
      kind: (v) => ({
        options: CONTEXT.includes(v("include context")) ? CONTEXT : [...CONTEXT, v("include context")],
      }),
      builtIn: "none",
      help: "diagnostics adds the agent's diagnostics tables (top processes, services in trouble, the last failed checks) to a mail about a problem, as they were when the latest check failed. Needs capture diagnostics under /settings/core/failed checks. Process names, service accounts and log messages then leave the host with the mail. Never added to a recovery, a heartbeat or a test mail.",
    },
    "allow recipient override": {
      label: "Let a request choose From and To",
      kind: "bool",
      builtIn: "false",
      help: "Off refuses recipient= and sender= on a request that logs in with this target's credentials.",
    },
  },
  sections: [
    { title: "Connection", keys: ["address", "timeout", "retries"] },
    { title: "Security", keys: ["security", "username", "password", "insecure-skip-verify"] },
    {
      title: "Message",
      keys: [
        "sender",
        "recipient",
        "subject",
        "format",
        "template",
        "template file",
        "text template file",
        "include context",
      ],
    },
    {
      title: "When to mail",
      keys: [
        "notify",
        "confirm",
        "remind every",
        "minimum status",
        "forget after",
        "notify removed",
        "heartbeat",
        "heartbeat subject",
        "heartbeat template file",
        "heartbeat text template file",
      ],
    },
  ],
  risks: (v) => {
    const out = [];
    const plain = v("security") === "none";
    if (plain && v("username") !== "")
      out.push({
        severity: "error" as const,
        title: "Every mail is refused",
        reason: "The agent will not send a login over plain SMTP. Use starttls or tls, or no user name.",
      });
    else if (plain)
      out.push({
        severity: "warning" as const,
        title: "Sent in clear",
        reason: "Plain SMTP: only for a trusted internal relay.",
      });
    if (plain && v("include context") === "diagnostics")
      out.push({
        severity: "warning" as const,
        title: "The machine's diagnostics are sent in clear",
        reason:
          "Process names, service accounts and log messages go out with every problem mail, readable by anyone on the way.",
      });
    if (!plain && isOn(v("insecure-skip-verify")))
      out.push({
        severity: "warning" as const,
        title: "The server is not verified",
        reason: "Anyone who can intercept the connection can pose as the mail server and collect the login.",
      });
    return out;
  },
  security: (v) => (v("security") === "none" ? "Plain SMTP" : v("security").toUpperCase()),
  test: {
    query: "submit_smtp",
    // The saved target, and nothing that would stand in for one of its
    // settings: the mail goes where the target sends it, looking the way the
    // target makes it look.
    args: (t) => [
      `target=${t}`,
      "command=test alert",
      "result=WARNING",
      "message=This is a test alert sent from the web interface. Nothing is wrong.",
    ],
    label: "Send test mail",
    what: "Sends a test mail to the target's recipients: proves the server accepts the login and the addresses, and shows what an alert looks like. Tests the saved settings.",
  },
};

const SMTPClient: ModulePage = {
  id: "SMTPClient",
  purpose: {
    tools: ["Email"],
    transport: "SMTP",
    direction: "passive",
    platforms: ["windows", "linux", "macos"],
  },
  sections: { "/settings/SMTP/client": HOSTNAME_WIDGET },
  collections: { [SMTP_CLIENT_TARGETS.path]: targetsCollection(SMTP_CLIENT_TARGETS) },
};

export default SMTPClient;
