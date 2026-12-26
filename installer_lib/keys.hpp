// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#define INT_NSCP_ERROR_CONTEXT L"NSCP_ERROR_CONTEXT"
#define INT_NSCP_ERROR L"NSCP_ERROR"
#define INT_LAST_LOG L"NSCP_LAST_LOG"
#define INT_CONF_CAN_CHANGE L"CONF_CAN_CHANGE"
#define INT_CONF_CAN_CHANGE_REASON L"CONF_CAN_CHANGE_REASON"
#define INT_CONF_HAS_ERRORS L"CONF_HAS_ERRORS"
// Set to 1 when a configuration named on the command line could not be loaded
// and the wizard is running: the invalid-configuration page then shows why and
// offers no way on (see named_config_failed in installer_lib.cpp).
#define INT_CONF_NAMED_FAILED L"CONF_NAMED_FAILED"
// The password the installer generated for itself, so the writer can tell one
// nobody has ever seen from one the operator gave.
#define INT_NSCLIENT_PWD_GENERATED L"NSCP_GENERATED_PWD"

#define ALLOW_CONFIGURATION L"ALLOW_CONFIGURATION"

// Prefixes for properties:
// No prefix: Actual value set on command line
#define PREFIX_NA L""
// KEY_: Value which is currently in use
#define PREFIX_KEY L"KEY_"
// DEFAULT_: Value used by either existing config or default value in the system.
#define PREFIX_DEF L"DEFAULT_"
// When detetmaning which config keys to update only values different from default will be set:
// I.e.:
// XXX=1, config xxx=2, tool says DEFAULT_XXX=3 => xxx=1 as 1 is the wanted value and different from 3
// XXX= , config xxx=2, tool says DEFAULT_XXX=3 => no action as value is same as default.
// XXX=1, config xxx=1, tool says DEFAULT_XXX=2 => no action as value is same as default.
// XXX=1, config xxx=2, tool says DEFAULT_XXX=2 => xxx=1 as 1 is the wanted value and different from 2

// Prefixed properties
#define ALLOWED_HOSTS L"ALLOWED_HOSTS"
#define NSCLIENT_PWD L"NSCLIENT_PWD"
#define CONF_SCHEDULER L"CONF_SCHEDULER"
#define CONF_CHECKS L"CONF_CHECKS"
#define CONF_NRPE L"CONF_NRPE"
#define CONF_NSCA L"CONF_NSCA"
#define CONF_WEB L"CONF_WEB"
#define CONF_NSCLIENT L"CONF_NSCLIENT"
#define CONF_WMI L"CONF_WMI"
#define NRPEMODE L"NRPEMODE"
#define MONITORING_TOOL L"MONITORING_TOOL"
#define CONFIGURATION_TYPE L"CONFIGURATION_TYPE"
#define CONF_INCLUDES L"CONF_INCLUDES"
#define IMPORT_CONFIG L"IMPORT_CONFIG"

#define MONITORING_TOOL_OP5 L"OP5"

// Fleet onboarding: enroll this host against an NSClient fleet server during
// install. FLEET_SERVER + FLEET_TOKEN come from the install command generated
// by the fleet server; the rest are escape hatches for unusual deployments.
// These are plain properties (no KEY_/DEFAULT_ prefixes): they are one-shot
// install-time instructions, not configuration we read back and diff.
#define FLEET_SERVER L"FLEET_SERVER"
#define FLEET_TOKEN L"FLEET_TOKEN"
#define FLEET_HOSTNAME L"FLEET_HOSTNAME"
#define FLEET_CA L"FLEET_CA"
#define FLEET_VERIFY_MODE L"FLEET_VERIFY_MODE"
#define FLEET_INSECURE L"FLEET_INSECURE"
// Bundle encryption key(s), base64, comma separated when rotating. Reaches the
// host only this way or via `nscp enroll --bundle-key`: never from the server.
#define FLEET_BUNDLE_KEY L"FLEET_BUNDLE_KEY"
// 1 to refuse every bundle that is not sealed. Stored in the manifest with the
// keys, out of the server's reach.
#define FLEET_REQUIRE_ENCRYPTED_BUNDLES L"FLEET_REQUIRE_ENCRYPTED_BUNDLES"

// Operator-supplied TLS material (GitHub #568): install your own certificate,
// private key and CA into ${certificate-path} instead of letting the service
// generate a self-signed certificate on first use. Like the fleet properties
// these are one-shot install-time instructions (paths to files on the
// installing machine), not configuration we read back and diff.
#define CERTIFICATE L"CERTIFICATE"
#define CERTIFICATE_KEY L"CERTIFICATE_KEY"
#define CERTIFICATE_CA L"CERTIFICATE_CA"

// On-disk layout (experimental): LAYOUT=modern moves the writable state to
// %ProgramData%\NSClient++ and restricts it to SYSTEM and administrators, while
// the program stays in Program Files. A plain property for now, with no UI.
//
// Absent means "keep whatever this host already uses", read from boot.ini - so
// an upgrade never silently moves an installation, and never silently moves a
// modern one back. See docs/design/shared-folder-migration.md.
#define LAYOUT_MODE L"LAYOUT"

// NSCA submission, the passive counterpart to the NRPE/check_nt listeners this
// installer configures. NSCA_PASSWORD is the shared key the nsca daemon
// encrypts with, so it goes to the NSCA client's target and never to
// /settings/default - that is the password the web UI and check_nt verify
// inbound callers against, and it is stored hashed, which is not a key.
#define NSCA_SERVER L"NSCA_SERVER"
#define NSCA_PORT L"NSCA_PORT"
#define NSCA_PASSWORD L"NSCA_PASSWORD"
#define NSCA_ENCRYPTION L"NSCA_ENCRYPTION"
#define NSCA_HOSTNAME L"NSCA_HOSTNAME"

#define OP5_SERVER L"OP5_SERVER"
#define OP5_USER L"OP5_USER"
#define OP5_PASSWORD L"OP5_PASSWORD"
#define OP5_HOSTGROUPS L"OP5_HOSTGROUPS"
#define OP5_CONTACTGROUP L"OP5_CONTACTGROUP"

#define BACKUP_FILE L"BACKUP_FILE"
