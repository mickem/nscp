# CheckSecurity

!!! warning "Experimental"

    This module is experimental: it works, but its options, filter keywords
    and output may change in a future release. Please try it and report
    anything that does not behave the way you expect.

=== "Windows"

    CheckSecurity checks host security posture: certificate expiry and (on Windows) the firewall profile state.

=== "Linux"

    CheckSecurity checks host security posture: certificate expiry, logged-on sessions, file ownership and permissions and (on Windows) the firewall profile state.


## Enable module

To enable this module and allow using the commands you need to add `CheckSecurity = enabled` to the `[/modules]` section in nsclient.ini:

```
[/modules]
CheckSecurity = enabled
```

## Queries

A quick reference for all available queries (check commands) in the CheckSecurity module.

**List of commands:**

A list of all available queries (check commands)

| Command                                                        | Description                                                                                                                                                                   |
|----------------------------------------------------------------|-------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
| [check_activation](#check_activation) *(experimental)*         | Check the Windows activation/licensing state: license status, remaining grace or KMS renewal period and genuineness. Windows only.                                            |
| [check_antivirus](#check_antivirus) *(experimental)*           | Check registered antivirus products' enabled/up-to-date state (Windows Security Center). Windows only.                                                                        |
| [check_bitlocker](#check_bitlocker) *(experimental)*           | Check BitLocker drive-encryption protection status per volume. Windows only.                                                                                                  |
| [check_certificate](#check_certificate) *(experimental)*       | Check X.509 certificate expiry/validity/hygiene from files (all platforms) or the Windows certificate store.                                                                  |
| [check_defender](#check_defender) *(experimental)*             | Check Microsoft Defender status: signature/scan age, real-time and tamper protection, engine/signature versions. Windows only.                                                |
| [check_file_security](#check_file_security) *(experimental)*   | Check the owner and DACL of files, folders or service binaries; alerts on world-writable paths and unexpected owners. Windows only.                                           |
| [check_firewall](#check_firewall) *(experimental)*             | Check the Windows firewall profile (Domain/Private/Public) enabled state. Windows only.                                                                                       |
| [check_firewall_rules](#check_firewall_rules) *(experimental)* | Check individual Windows firewall rules: assert that specific rules exist and are enabled, and find inbound allow rules that restrict neither address nor port. Windows only. |
| [check_group_members](#check_group_members) *(experimental)*   | Check local group membership (default Administrators) and alert on members not on an expected allow-list. Windows only.                                                       |
| [check_local_accounts](#check_local_accounts) *(experimental)* | Check local user account hygiene: enabled/disabled, locked, password-required/expires, built-in admin/guest. Windows only.                                                    |
| [check_nla](#check_nla) *(experimental)*                       | Check the Network Location Awareness profile (public/private/domain) per network. Windows only.                                                                               |
| [check_secureboot](#check_secureboot) *(experimental)*         | Check whether UEFI Secure Boot is enabled. Windows only.                                                                                                                      |
| [check_users](#check_users) *(experimental)*                   | Check the count and detail of logged-on / RDP sessions (Windows and Linux).                                                                                                   |

### check_activation

*Available on Windows only.*

Check the Windows activation/licensing state: license status, remaining grace or KMS renewal period and genuineness. Windows only.

#### About `check_activation`

`check_activation` reports the Windows activation and licensing state: whether
the installed product is licensed, how much of a grace or KMS renewal period is
left and whether Windows considers itself genuine. An expiring grace period is
worth knowing about before it ends — Windows starts nagging users, then blocks
personalisation and eventually restricts functionality.

The data comes from `SoftwareLicensingProduct` (WMI, `root\CIMV2`), limited to
products that have a product key installed. The genuine state is taken from the
same class where it is exposed and otherwise from `SLIsGenuineLocal` in
`slc.dll`; both are local calls that do not contact Microsoft.

By default only Windows itself is reported. `all-products=true` adds every other
licensed product with an installed key (Office, for instance).

The `activation_status` keyword renders the licensing status as a word (the raw
number is available as `license_status`). The old name `status` still works as a
deprecated alias, but clashes with the generic status summary keyword.

Options:

| Option | Default | Meaning |
|---|---|---|
| `all-products` | `false` | Report every licensed product with an installed key, not only Windows. |
| `skip-genuine` | `false` | Do not evaluate the genuine state; `genuine_state` then reads `unknown`. |

Default thresholds: **critical** when `licensed = 0` — that covers an unlicensed
machine as well as one running on a grace period or already in the notification
("activate Windows") state — and **warning** when
`grace_days > 0 and grace_days < 30`. A permanently activated machine reports
`grace_days = 0`, so the warning only fires where a countdown is actually
running: the out-of-box grace period, or a KMS client that has not managed to
renew. Note that a KMS client normally shows a large `grace_days` value (up to
180) even though it is perfectly healthy.

Only one row is expected, so the default perfdata label is the fixed word
`license`; pass `perf-syntax=${name}` (or `${key}`) to tell several products
apart when using `all-products=true`. **Windows only.**

**Jump to section:**

* [Sample Commands](#check_activation_samples)
* [Data sources and privileges](#check_activation_sources)
* [Command-line Arguments](#check_activation_options)
* [Filter keywords](#check_activation_filter_keys)


<a id="check_activation_samples"></a>
#### Sample Commands

**Check that Windows is activated (Windows)**

The default is critical when Windows is not licensed and warning when a grace or
KMS renewal period has less than 30 days left.

```
check_activation
L        cli OK: Windows(R), Professional edition: licensed (genuine, grace 0d)|'license_grace'=0d;0;0
```

```
check_activation
L        cli CRITICAL: Windows(R), Professional edition: initial_grace (genuine, grace 12d)|'license_grace'=12d;0;0
```

**Show the channel, genuine state and remaining grace period**

```
check_activation "top-syntax=${status}: ${list}" "detail-syntax=${name} [${channel}] status=${activation_status} genuine=${genuine_state} grace=${grace_days}d"
L        cli OK: Windows(R), Professional edition [Volume:GVLK] status=licensed genuine=genuine grace=178d|'license_grace'=178d;0;0
```

**Warn earlier on a KMS client whose renewal is falling behind**

A KMS activation is good for 180 days and is renewed every 7 days, so a
countdown that gets far down means renewal has been failing for months.

```
check_activation "warning=grace_days > 0 and grace_days < 90"
L        cli WARNING: Windows(R), Professional edition: licensed (genuine, grace 61d)|'license_grace'=61d;0;0
```

**Include every licensed product, not just Windows**

Give each product its own perfdata label when you do.

```
check_activation all-products=true "detail-syntax=${name}: ${activation_status}" "perf-syntax=${key}"
L        cli OK: Windows(R), Professional edition: licensed, Office 16, Office16ProPlus edition: licensed|'W269N_grace'=0d;0;0 '6MWKP_grace'=0d;0;0
```

**Alert only when Windows reports itself as non-genuine**

`genuine_state` is `unknown` when the state could not be determined, so exclude
it to avoid alerting on a missing answer.

```
check_activation "critical=genuine = 0 and genuine_state != 'unknown'"
L        cli CRITICAL: Windows(R), Professional edition: notification (invalid_license, grace 0d)|'license_grace'=0d;0;0
```

**Skip the genuine evaluation**

```
check_activation skip-genuine=true
L        cli OK: Windows(R), Professional edition: licensed (unknown, grace 0d)|'license_grace'=0d;0;0
```

**On non-Windows platforms**

```
check_activation
L        cli UNKNOWN: check_activation is not supported on this platform (Windows Software Licensing only)
```



<a id="check_activation_sources"></a>
#### Data sources and privileges

| Platform | Source                                                      | Provides                                                                                                          | Privilege        | Notes  |
|----------|-------------------------------------------------------------|-------------------------------------------------------------------------------------------------------------------|------------------|--------|
| Windows  | WMI `root\CIMV2` `SoftwareLicensingProduct`                 | license_status, grace period, channel, partial key, description, and the genuine state where the class exposes it | *not determined* | note 1 |
| Windows  | `SLIsGenuineLocal` in `slc.dll` (Software Licensing client) | genuine_state of the Windows product when WMI does not expose `GenuineStatus`                                     | *not determined* | note 2 |

1. Only products with an installed key (`PartialProductKey is not null`), and only the Windows application ID unless `all-products=true`. A local query; nothing contacts Microsoft. *Without it:* The check returns UNKNOWN: "Failed to query the licensing state (SoftwareLicensingProduct): ..."
2. Loaded at run time and only called when needed; skipped entirely with `skip-genuine=true`. *Without it:* genuine_state stays unknown when `slc.dll` or the export is unavailable or the call fails

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_activation_options"></a>
#### Command-line Arguments

=== "Windows"



    | Option                                         | Default Value | Description                                                                                              |
    |------------------------------------------------|---------------|----------------------------------------------------------------------------------------------------------|
    | [all-products](#check_activation_all-products) | false         | Report every licensed product with an installed key (Office, ...) instead of only Windows itself.        |
    | [skip-genuine](#check_activation_skip-genuine) | false         | Do not evaluate the genuine state (skips the SLIsGenuineLocal call); genuine_state then reads 'unknown'. |



    <h5 id="check_activation_all-products">all-products:</h5>

    Report every licensed product with an installed key (Office, ...) instead of only Windows itself.

    *Default Value:* `false`

    <h5 id="check_activation_skip-genuine">skip-genuine:</h5>

    Do not evaluate the genuine state (skips the SLIsGenuineLocal call); genuine_state then reads 'unknown'.

    *Default Value:* `false`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                           | Default Value                                                                       |
    |------------------------------------------------------------------------------------------------------------------|-------------------------------------------------------------------------------------|
    | <a id="check_activation_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                     |
    | <a id="check_activation_warning"></a>[warning](../common-options.md#warning)                                     | grace_days > 0 and grace_days < 30                                                  |
    | <a id="check_activation_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                     |
    | <a id="check_activation_critical"></a>[critical](../common-options.md#critical)                                  | licensed = 0                                                                        |
    | <a id="check_activation_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                     |
    | <a id="check_activation_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                     |
    | <a id="check_activation_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                               |
    | <a id="check_activation_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                               |
    | <a id="check_activation_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                             |
    | <a id="check_activation_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                     |
    | <a id="check_activation_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                               |
    | <a id="check_activation_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                   |
    | <a id="check_activation_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                  |
    | <a id="check_activation_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): ${list}                                                                  |
    | <a id="check_activation_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No licensing information found (Software Licensing service unavailable?) |
    | <a id="check_activation_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}: ${activation_status} (${genuine_state}, grace ${grace_days}d)              |
    | <a id="check_activation_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | license                                                                             |
    | <a id="check_activation_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                     |
    | <a id="check_activation_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                     |
    | <a id="check_activation_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                  |
    | <a id="check_activation_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                     |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"



    | Option                                         | Default Value | Description                                                                                              |
    |------------------------------------------------|---------------|----------------------------------------------------------------------------------------------------------|
    | [all-products](#check_activation_all-products) | false         | Report every licensed product with an installed key (Office, ...) instead of only Windows itself.        |
    | [skip-genuine](#check_activation_skip-genuine) | false         | Do not evaluate the genuine state (skips the SLIsGenuineLocal call); genuine_state then reads 'unknown'. |



    <h5 id="check_activation_all-products">all-products:</h5>

    Report every licensed product with an installed key (Office, ...) instead of only Windows itself.

    *Default Value:* `false`

    <h5 id="check_activation_skip-genuine">skip-genuine:</h5>

    Do not evaluate the genuine state (skips the SLIsGenuineLocal call); genuine_state then reads 'unknown'.

    *Default Value:* `false`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                           | Default Value                                                                       |
    |------------------------------------------------------------------------------------------------------------------|-------------------------------------------------------------------------------------|
    | <a id="check_activation_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                     |
    | <a id="check_activation_warning"></a>[warning](../common-options.md#warning)                                     | grace_days > 0 and grace_days < 30                                                  |
    | <a id="check_activation_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                     |
    | <a id="check_activation_critical"></a>[critical](../common-options.md#critical)                                  | licensed = 0                                                                        |
    | <a id="check_activation_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                     |
    | <a id="check_activation_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                     |
    | <a id="check_activation_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                               |
    | <a id="check_activation_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                               |
    | <a id="check_activation_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                             |
    | <a id="check_activation_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                     |
    | <a id="check_activation_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                               |
    | <a id="check_activation_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                   |
    | <a id="check_activation_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                  |
    | <a id="check_activation_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): ${list}                                                                  |
    | <a id="check_activation_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No licensing information found (Software Licensing service unavailable?) |
    | <a id="check_activation_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}: ${activation_status} (${genuine_state}, grace ${grace_days}d)              |
    | <a id="check_activation_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | license                                                                             |
    | <a id="check_activation_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                               |
    | <a id="check_activation_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                     |
    | <a id="check_activation_c"></a>[c](../common-options.md#c)                                                       |                                                                                     |
    | <a id="check_activation_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                     |
    | <a id="check_activation_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                  |
    | <a id="check_activation_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                     |
    | <a id="check_activation_w"></a>[w](../common-options.md#w)                                                       |                                                                                     |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_activation_filter_keys"></a>
#### Filter keywords

=== "Windows"

    | Option                | Description                                                                                                                             |
    |-----------------------|-----------------------------------------------------------------------------------------------------------------------------------------|
    | activation_status     | Licensing status as a word: licensed, unlicensed, initial_grace, additional_grace, non_genuine_grace, notification, extended_grace      |
    | channel               | Product key channel: Retail, Volume:MAK, Volume:GVLK, OEM, ...                                                                          |
    | description           | Product description including the licensing channel                                                                                     |
    | genuine               | True when Windows reports itself as genuine (false also when it could not be determined)                                                |
    | genuine_state         | Genuine status as a word: genuine, invalid_license, tampered, offline, unknown                                                          |
    | grace_days            | Remaining grace/renewal period in whole days (0 when no grace period applies)                                                           |
    | grace_minutes         | Remaining grace/renewal period in minutes, as Windows reports it (0 when no grace period applies)                                       |
    | id                    | Product SKU id (GUID)                                                                                                                   |
    | is_windows            | True when the product is Windows itself (as opposed to another licensed product)                                                        |
    | key                   | Partial product key (the last five characters of the installed key)                                                                     |
    | license_status        | Raw LicenseStatus: 0 unlicensed, 1 licensed, 2 initial grace, 3 additional grace, 4 non-genuine grace, 5 notification, 6 extended grace |
    | license_status_reason | Raw LicenseStatusReason code explaining the status                                                                                      |
    | licensed              | True when the product is fully licensed (activated)                                                                                     |
    | name                  | Product name, e.g. 'Windows(R), Professional edition'                                                                                   |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

=== "Linux"

    | Option                | Description                                                                                                                             |
    |-----------------------|-----------------------------------------------------------------------------------------------------------------------------------------|
    | activation_status     | Licensing status as a word: licensed, unlicensed, initial_grace, additional_grace, non_genuine_grace, notification, extended_grace      |
    | channel               | Product key channel: Retail, Volume:MAK, Volume:GVLK, OEM, ...                                                                          |
    | description           | Product description including the licensing channel                                                                                     |
    | genuine               | True when Windows reports itself as genuine (false also when it could not be determined)                                                |
    | genuine_state         | Genuine status as a word: genuine, invalid_license, tampered, offline, unknown                                                          |
    | grace_days            | Remaining grace/renewal period in whole days (0 when no grace period applies); takes d and w                                            |
    | grace_minutes         | Remaining grace/renewal period in minutes, as Windows reports it (0 when no grace period applies)                                       |
    | id                    | Product SKU id (GUID)                                                                                                                   |
    | is_windows            | True when the product is Windows itself (as opposed to another licensed product)                                                        |
    | key                   | Partial product key (the last five characters of the installed key)                                                                     |
    | license_status        | Raw LicenseStatus: 0 unlicensed, 1 licensed, 2 initial grace, 3 additional grace, 4 non-genuine grace, 5 notification, 6 extended grace |
    | license_status_reason | Raw LicenseStatusReason code explaining the status                                                                                      |
    | licensed              | True when the product is fully licensed (activated)                                                                                     |
    | name                  | Product name, e.g. 'Windows(R), Professional edition'                                                                                   |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_antivirus

*Available on Windows only.*

Check registered antivirus products' enabled/up-to-date state (Windows Security Center). Windows only.

#### About `check_antivirus`

`check_antivirus` reports the antivirus products registered with the **Windows
Security Center** (WMI `root\SecurityCenter2` `AntiVirusProduct`), including
third-party AV and Windows Defender. This is distinct from `check_os_updates`
(which counts pending OS/Defender updates) — this check answers "is AV actually
running and current."

`enabled`/`up_to_date` are decoded from `productState` using the well-known
heuristic (the `0x1000` bit = real-time protection on, the `0x10` bit = stale
definitions); the raw value is exposed as `product_state` for auditing. Default
threshold: **critical** if any product has `enabled = 0` or `up_to_date = 0`.
**Windows only.**

**Jump to section:**

* [Sample Commands](#check_antivirus_samples)
* [Data sources and privileges](#check_antivirus_sources)
* [Command-line Arguments](#check_antivirus_options)
* [Filter keywords](#check_antivirus_filter_keys)


<a id="check_antivirus_samples"></a>
#### Sample Commands

**Check that antivirus is enabled and up to date (Windows)**

The default is critical if any registered product has real-time protection off
or stale definitions.

```
check_antivirus
L        cli OK: 1 antivirus product(s) healthy
```

```
check_antivirus
L        cli CRITICAL: Windows Defender (enabled=1 up_to_date=0)
```

**Only require definitions to be current**

```
check_antivirus "crit=up_to_date = 0"
L        cli OK: 1 antivirus product(s) healthy
```

**Show each product's state**

```
check_antivirus "top-syntax=${list}" "detail-syntax=${name}: enabled=${enabled} current=${up_to_date} state=${product_state}"
L        cli OK: Windows Defender: enabled=1 current=1 state=397568
```

**On non-Windows platforms**

```
check_antivirus
L        cli UNKNOWN: check_antivirus is not supported on this platform (Windows Security Center only)
```



<a id="check_antivirus_sources"></a>
#### Data sources and privileges

| Platform | Source                                        | Provides                                                                | Privilege        | Requires                                                                           | Notes  |
|----------|-----------------------------------------------|-------------------------------------------------------------------------|------------------|------------------------------------------------------------------------------------|--------|
| Windows  | WMI `root\SecurityCenter2` `AntiVirusProduct` | name, product_state, and enabled / up_to_date decoded from productState | *not determined* | Windows client edition (the Security Center namespace is absent on Windows Server) | note 1 |

1. *Without it:* The check returns UNKNOWN: "Failed to query Security Center: ..."

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_antivirus_options"></a>
#### Command-line Arguments

=== "Windows"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                          | Default Value                                         |
    |-----------------------------------------------------------------------------------------------------------------|-------------------------------------------------------|
    | <a id="check_antivirus_filter"></a>[filter](../common-options.md#filter)                                        |                                                       |
    | <a id="check_antivirus_warning"></a>[warning](../common-options.md#warning)                                     |                                                       |
    | <a id="check_antivirus_warn"></a>[warn](../common-options.md#warn)                                              |                                                       |
    | <a id="check_antivirus_critical"></a>[critical](../common-options.md#critical)                                  | enabled = 0 or up_to_date = 0                         |
    | <a id="check_antivirus_crit"></a>[crit](../common-options.md#crit)                                              |                                                       |
    | <a id="check_antivirus_ok"></a>[ok](../common-options.md#ok)                                                    |                                                       |
    | <a id="check_antivirus_debug"></a>[debug](../common-options.md#debug)                                           | false                                                 |
    | <a id="check_antivirus_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                 |
    | <a id="check_antivirus_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                               |
    | <a id="check_antivirus_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                       |
    | <a id="check_antivirus_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                 |
    | <a id="check_antivirus_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                     |
    | <a id="check_antivirus_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                    |
    | <a id="check_antivirus_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | ${status}: ${count} antivirus product(s) healthy      |
    | <a id="check_antivirus_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No antivirus product registered                       |
    | <a id="check_antivirus_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name} (enabled=${enabled} up_to_date=${up_to_date}) |
    | <a id="check_antivirus_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                               |
    | <a id="check_antivirus_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                       |
    | <a id="check_antivirus_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                       |
    | <a id="check_antivirus_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                    |
    | <a id="check_antivirus_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                       |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                          | Default Value                                         |
    |-----------------------------------------------------------------------------------------------------------------|-------------------------------------------------------|
    | <a id="check_antivirus_filter"></a>[filter](../common-options.md#filter)                                        |                                                       |
    | <a id="check_antivirus_warning"></a>[warning](../common-options.md#warning)                                     |                                                       |
    | <a id="check_antivirus_warn"></a>[warn](../common-options.md#warn)                                              |                                                       |
    | <a id="check_antivirus_critical"></a>[critical](../common-options.md#critical)                                  | enabled = 0 or up_to_date = 0                         |
    | <a id="check_antivirus_crit"></a>[crit](../common-options.md#crit)                                              |                                                       |
    | <a id="check_antivirus_ok"></a>[ok](../common-options.md#ok)                                                    |                                                       |
    | <a id="check_antivirus_debug"></a>[debug](../common-options.md#debug)                                           | false                                                 |
    | <a id="check_antivirus_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                 |
    | <a id="check_antivirus_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                               |
    | <a id="check_antivirus_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                       |
    | <a id="check_antivirus_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                 |
    | <a id="check_antivirus_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                     |
    | <a id="check_antivirus_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                    |
    | <a id="check_antivirus_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | ${status}: ${count} antivirus product(s) healthy      |
    | <a id="check_antivirus_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No antivirus product registered                       |
    | <a id="check_antivirus_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name} (enabled=${enabled} up_to_date=${up_to_date}) |
    | <a id="check_antivirus_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                               |
    | <a id="check_antivirus_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                 |
    | <a id="check_antivirus_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                       |
    | <a id="check_antivirus_c"></a>[c](../common-options.md#c)                                                       |                                                       |
    | <a id="check_antivirus_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                       |
    | <a id="check_antivirus_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                    |
    | <a id="check_antivirus_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                       |
    | <a id="check_antivirus_w"></a>[w](../common-options.md#w)                                                       |                                                       |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_antivirus_filter_keys"></a>
#### Filter keywords

| Option        | Description                               |
|---------------|-------------------------------------------|
| enabled       | True if real-time protection is enabled   |
| name          | Antivirus product display name            |
| product_state | Raw Security Center productState bitfield |
| up_to_date    | True if virus definitions are current     |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_bitlocker

*Available on Windows only.*

Check BitLocker drive-encryption protection status per volume. Windows only.

#### About `check_bitlocker`

`check_bitlocker` reports the BitLocker protection state of each encryptable
volume (WMI `Win32_EncryptableVolume` in
`root\CIMV2\Security\MicrosoftVolumeEncryption`). Use it to confirm disk
encryption is actually on where policy requires it.

Default threshold: **critical** if any volume has `protected = 0`. Filter to the
volumes you care about (e.g. `filter=drive = 'C:'`) to avoid alerting on
recovery/utility partitions. **Windows only.** Reading this class requires
elevation, so the agent service must run with sufficient privilege.

**Jump to section:**

* [Sample Commands](#check_bitlocker_samples)
* [Data sources and privileges](#check_bitlocker_sources)
* [Command-line Arguments](#check_bitlocker_options)
* [Filter keywords](#check_bitlocker_filter_keys)


<a id="check_bitlocker_samples"></a>
#### Sample Commands

**Check that all volumes are BitLocker-protected (Windows)**

The default is critical if any encryptable volume is not protected.

```
check_bitlocker
L        cli OK: all 2 volume(s) protected
```

```
check_bitlocker
L        cli CRITICAL: D: protected=0
```

**Only require the system drive to be protected**

```
check_bitlocker "filter=drive = 'C:'" "crit=protected = 0"
L        cli OK: all 1 volume(s) protected
```

**Show each volume's protection state**

```
check_bitlocker "top-syntax=${list}" "detail-syntax=${drive} protected=${protected} status=${protection_status}"
L        cli OK: C: protected=1 status=1, D: protected=1 status=1
```

**On non-Windows platforms**

```
check_bitlocker
L        cli UNKNOWN: check_bitlocker is not supported on this platform (Windows BitLocker only)
```



<a id="check_bitlocker_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                        | Provides                            | Privilege | Requires                                                        | Notes  |
|----------|-------------------------------------------------------------------------------|-------------------------------------|-----------|-----------------------------------------------------------------|--------|
| Windows  | WMI `root\CIMV2\Security\MicrosoftVolumeEncryption` `Win32_EncryptableVolume` | drive, protection_status, protected | elevated  | BitLocker Drive Encryption feature (provides the WMI namespace) | note 1 |

1. Administrator rights are required to read this class; the default LocalSystem service account has them. *Without it:* The check returns UNKNOWN: "Failed to query BitLocker volumes: ..." (access denied, or the namespace is missing)

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_bitlocker_options"></a>
#### Command-line Arguments

=== "Windows"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                          | Default Value                               |
    |-----------------------------------------------------------------------------------------------------------------|---------------------------------------------|
    | <a id="check_bitlocker_filter"></a>[filter](../common-options.md#filter)                                        |                                             |
    | <a id="check_bitlocker_warning"></a>[warning](../common-options.md#warning)                                     |                                             |
    | <a id="check_bitlocker_warn"></a>[warn](../common-options.md#warn)                                              |                                             |
    | <a id="check_bitlocker_critical"></a>[critical](../common-options.md#critical)                                  | protected = 0                               |
    | <a id="check_bitlocker_crit"></a>[crit](../common-options.md#crit)                                              |                                             |
    | <a id="check_bitlocker_ok"></a>[ok](../common-options.md#ok)                                                    |                                             |
    | <a id="check_bitlocker_debug"></a>[debug](../common-options.md#debug)                                           | false                                       |
    | <a id="check_bitlocker_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                       |
    | <a id="check_bitlocker_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                     |
    | <a id="check_bitlocker_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                             |
    | <a id="check_bitlocker_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                       |
    | <a id="check_bitlocker_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                           |
    | <a id="check_bitlocker_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                          |
    | <a id="check_bitlocker_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | ${status}: all ${count} volume(s) protected |
    | <a id="check_bitlocker_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No encryptable volumes found                |
    | <a id="check_bitlocker_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${drive} protected=${protected}             |
    | <a id="check_bitlocker_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${drive}                                    |
    | <a id="check_bitlocker_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                             |
    | <a id="check_bitlocker_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                             |
    | <a id="check_bitlocker_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                          |
    | <a id="check_bitlocker_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                             |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                          | Default Value                               |
    |-----------------------------------------------------------------------------------------------------------------|---------------------------------------------|
    | <a id="check_bitlocker_filter"></a>[filter](../common-options.md#filter)                                        |                                             |
    | <a id="check_bitlocker_warning"></a>[warning](../common-options.md#warning)                                     |                                             |
    | <a id="check_bitlocker_warn"></a>[warn](../common-options.md#warn)                                              |                                             |
    | <a id="check_bitlocker_critical"></a>[critical](../common-options.md#critical)                                  | protected = 0                               |
    | <a id="check_bitlocker_crit"></a>[crit](../common-options.md#crit)                                              |                                             |
    | <a id="check_bitlocker_ok"></a>[ok](../common-options.md#ok)                                                    |                                             |
    | <a id="check_bitlocker_debug"></a>[debug](../common-options.md#debug)                                           | false                                       |
    | <a id="check_bitlocker_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                       |
    | <a id="check_bitlocker_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                     |
    | <a id="check_bitlocker_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                             |
    | <a id="check_bitlocker_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                       |
    | <a id="check_bitlocker_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                           |
    | <a id="check_bitlocker_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                          |
    | <a id="check_bitlocker_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | ${status}: all ${count} volume(s) protected |
    | <a id="check_bitlocker_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No encryptable volumes found                |
    | <a id="check_bitlocker_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${drive} protected=${protected}             |
    | <a id="check_bitlocker_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${drive}                                    |
    | <a id="check_bitlocker_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                       |
    | <a id="check_bitlocker_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                             |
    | <a id="check_bitlocker_c"></a>[c](../common-options.md#c)                                                       |                                             |
    | <a id="check_bitlocker_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                             |
    | <a id="check_bitlocker_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                          |
    | <a id="check_bitlocker_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                             |
    | <a id="check_bitlocker_w"></a>[w](../common-options.md#w)                                                       |                                             |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_bitlocker_filter_keys"></a>
#### Filter keywords

| Option            | Description                                                        |
|-------------------|--------------------------------------------------------------------|
| conversion_status | Raw conversion status (0 decrypted, 1 encrypted, ...)              |
| drive             | Drive letter of the volume (may be empty for non-lettered volumes) |
| protected         | True if BitLocker protection is on (protection_status is 1)        |
| protection_status | Raw protection status (0 off, 1 on, 2 unknown)                     |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_certificate

Check X.509 certificate expiry/validity/hygiene from files (all platforms) or the Windows certificate store.

#### About `check_certificate`

`check_certificate` inspects X.509 certificates **at rest** and alerts on
expiry, validity and TLS hygiene (weak keys/signatures, trust). It reads
certificates from:

* **Files on disk** (`file=`/`path=`) — PEM (including multi-certificate
  bundles), DER, and PKCS#12 (`.pfx`/`.p12`, with `password=`). A directory is
  scanned (add `recursive=true` to descend). This works on **all platforms**
  (parsing is OpenSSL-based).
* **The Windows certificate store** (`store=`, e.g. `My`, `Root`, `CA`) at a
  `location=` of `LocalMachine` (default) or `CurrentUser`. **Windows only** —
  on other platforms `store=` returns a clear "not supported" message.

This is distinct from `check_http`'s `ssl_expiry_days`, which checks the
certificate a live TLS endpoint *serves*. Use `check_http` for "is my website's
cert expiring"; use `check_certificate` for certificates in the store or on
disk that are not served over HTTP (code-signing, RDP, client-auth, service
certs, CA certs, or files a service loads at start-up).

Default thresholds: **warn** when `expires_in < 30` days, **critical** when
`expires_in < 10` days.

Options: `ca=` supplies a CA bundle for the `trusted` check (defaults to the
system trust store); `password=` unlocks a PKCS#12 file. When neither `file=`
nor `store=` is given, or nothing matches, the check returns UNKNOWN rather than
a silent OK.

> **Trust caveat:** `trusted` requires the issuing chain to be resolvable —
> either present in the same file/batch (e.g. a full-chain PEM or a `.pfx` that
> bundles its CA) or reachable from the `ca=`/system store. A lone leaf whose
> intermediates are absent will read as `trusted=0`. Chain time validity is not
> checked here by design; combine with `expired`.

**Jump to section:**

* [Sample Commands](#check_certificate_samples)
* [Data sources and privileges](#check_certificate_sources)
* [Command-line Arguments](#check_certificate_options)
* [Filter keywords](#check_certificate_filter_keys)


<a id="check_certificate_samples"></a>
#### Sample Commands

**Check a certificate file's expiry (default thresholds)**

The default thresholds warn when a certificate expires within 30 days and go
critical within 10 days (matching common practice).

```
check_certificate file=/etc/ssl/certs/mysite.pem
L        cli OK: all 1 certificate(s) are ok
```

**A certificate close to expiry trips the default critical**

```
check_certificate file=/etc/ssl/certs/soon.pem
L        cli CRITICAL: /CN=soon.example.com expires in 5d (2026-07-09 19:16:12)
```

**Custom thresholds and perfdata**

`expires_in` is the number of whole days until expiry (negative once expired)
and is emitted as perfdata (unit `d`).

```
check_certificate file=/etc/ssl/certs/mysite.pem warning=expires_in<900
L        cli  Performance data: '/CN=valid.example.com'=825d;900;10
```

**Scan a directory of certificates**

```
check_certificate file=/etc/ssl/certs recursive=true "detail-syntax=${subject}: ${expires_in}d"
L        cli OK: all 137 certificate(s) are ok
```

**Alert only on already-expired certificates**

```
check_certificate file=/etc/pki/tls/certs critical=expired=1
L        cli OK: all 4 certificate(s) are ok
```

**Flag weak keys or signatures (TLS hygiene)**

```
check_certificate file=/etc/ssl/certs/mysite.pem "crit=weak_signature = 1 or weak_key = 1"
L        cli CRITICAL: /CN=legacy.example.com expires in 40d (2026-08-14 00:00:00)
```

Show the crypto detail for an audit:

```
check_certificate file=/etc/ssl/certs/mysite.pem "top-syntax=${list}" "detail-syntax=${subject}: ${signature_algorithm}, ${key_type}/${key_size}"
L        cli OK: /CN=mysite.example.com: sha256WithRSAEncryption, RSA/2048
```

**Verify the certificate is trusted**

`trusted` checks that the chain resolves to a trusted CA (time validity is
ignored — combine with `expired`). Point `ca=` at a bundle, or omit it to use the
system trust store:

```
check_certificate file=/etc/nginx/fullchain.pem "crit=not trusted or expired = 1"
check_certificate file=/etc/ssl/leaf.pem ca=/etc/ssl/corp-ca.pem "crit=not trusted"
```

**Read a PKCS#12 (.pfx) file**

```
check_certificate file=/opt/app/keystore.pfx password=changeit "crit=expires_in < 14"
L        cli OK: all 1 certificate(s) are ok
```

**Windows certificate store (Windows only)**

On Windows, `store=` enumerates a system certificate store; `location=` selects
`LocalMachine` (default) or `CurrentUser`.

```
check_certificate store=My location=LocalMachine
L        cli OK: all 6 certificate(s) are ok
```

```
check_certificate store=My "filter=subject like 'CN=*.example.com'" "crit=expires_in < 14"
L        cli WARNING: CN=web.example.com expires in 9d (2026-07-13 00:00:00)
```

On non-Windows platforms `store=` is rejected with a clear message:

```
check_certificate store=My
L        cli UNKNOWN: store= (certificate store) is only supported on Windows; use file= on this platform
```



<a id="check_certificate_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                   | Provides                                                                                   | Privilege        | Notes  |
|----------|------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------|------------------|--------|
| All      | Certificate files parsed with OpenSSL (PEM bundles, DER, PKCS#12)                        | certificates given with `file=` / `path=` (directories scanned, `recursive=true` descends) | conditional      | note 1 |
| All      | OpenSSL default trust locations (`X509_STORE_set_default_paths`), or the `ca=` bundle    | trusted                                                                                    | *not determined* | note 2 |
| Windows  | CryptoAPI system certificate store (`CertOpenStore` `CERT_STORE_PROV_SYSTEM`, read-only) | certificates from `store=` at `location=` LocalMachine (default) or CurrentUser            | *not determined* | note 3 |

1. The agent account needs read access to each file (and to list a scanned directory); a PKCS#12 file also needs `password=`. *Without it:* An unreadable file adds "cannot open &lt;path&gt;"; these errors are only reported when no certificate at all was read, as UNKNOWN "No certificates found: ..."
2. Used for files and for Windows store certificates alike. On Windows these are the OpenSSL build's default locations, not the Windows Root store. *Without it:* An issuer chain that cannot be resolved reads as trusted = 0
3. CurrentUser is the store of the account the agent service runs as (LocalSystem by default), not that of a logged-on user. *Without it:* Adds "Failed to open certificate store '&lt;location&gt;\&lt;store&gt;'", reported only when no certificate at all was read (UNKNOWN "No certificates found: ...")

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_certificate_options"></a>
#### Command-line Arguments

=== "Windows"

    <a id="check_certificate_file"></a>
    <a id="check_certificate_path"></a>
    <a id="check_certificate_password"></a>
    <a id="check_certificate_ca"></a>
    <a id="check_certificate_store"></a>








    | Option                                    | Default Value | Description                                                                               |
    |-------------------------------------------|---------------|-------------------------------------------------------------------------------------------|
    | file                                      |               | A certificate file (PEM or DER) or a directory of them. Can be given multiple times.      |
    | path                                      |               | Alias for file.                                                                           |
    | [recursive](#check_certificate_recursive) | false         | Recurse into directories given via file=/path=.                                           |
    | password                                  |               | Password for PKCS#12 (.pfx/.p12) files.                                                   |
    | ca                                        |               | CA bundle to evaluate the 'trusted' keyword against (defaults to the system trust store). |
    | store                                     |               | Windows certificate store to enumerate (e.g. My, Root, CA). Windows only.                 |
    | [location](#check_certificate_location)   | LocalMachine  | Windows store location: LocalMachine or CurrentUser. Windows only.                        |



    <h5 id="check_certificate_recursive">recursive:</h5>

    Recurse into directories given via file=/path=.

    *Default Value:* `false`

    <h5 id="check_certificate_location">location:</h5>

    Windows store location: LocalMachine or CurrentUser. Windows only.

    *Default Value:* `LocalMachine`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                            | Default Value                                      |
    |-------------------------------------------------------------------------------------------------------------------|----------------------------------------------------|
    | <a id="check_certificate_filter"></a>[filter](../common-options.md#filter)                                        |                                                    |
    | <a id="check_certificate_warning"></a>[warning](../common-options.md#warning)                                     | expires_in < 30                                    |
    | <a id="check_certificate_warn"></a>[warn](../common-options.md#warn)                                              |                                                    |
    | <a id="check_certificate_critical"></a>[critical](../common-options.md#critical)                                  | expires_in < 10                                    |
    | <a id="check_certificate_crit"></a>[crit](../common-options.md#crit)                                              |                                                    |
    | <a id="check_certificate_ok"></a>[ok](../common-options.md#ok)                                                    |                                                    |
    | <a id="check_certificate_debug"></a>[debug](../common-options.md#debug)                                           | false                                              |
    | <a id="check_certificate_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                              |
    | <a id="check_certificate_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                            |
    | <a id="check_certificate_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                    |
    | <a id="check_certificate_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                              |
    | <a id="check_certificate_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                  |
    | <a id="check_certificate_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                         |
    | <a id="check_certificate_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): all %(count) certificate(s) are ok      |
    | <a id="check_certificate_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No certificates found                              |
    | <a id="check_certificate_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${subject} expires in ${expires_in}d (${valid_to}) |
    | <a id="check_certificate_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${subject}                                         |
    | <a id="check_certificate_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                    |
    | <a id="check_certificate_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                    |
    | <a id="check_certificate_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                 |
    | <a id="check_certificate_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                    |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    <a id="check_certificate_file"></a>
    <a id="check_certificate_path"></a>
    <a id="check_certificate_password"></a>
    <a id="check_certificate_ca"></a>
    <a id="check_certificate_store"></a>










    | Option                                    | Default Value | Description                                                                                              |
    |-------------------------------------------|---------------|----------------------------------------------------------------------------------------------------------|
    | file                                      |               | A certificate file (PEM or DER) or a directory of them. Can be given multiple times.                     |
    | path                                      |               | Alias for file.                                                                                          |
    | [recursive](#check_certificate_recursive) | false         | Recurse into directories given via file=/path=.                                                          |
    | password                                  |               | Password for PKCS#12 (.pfx/.p12) files.                                                                  |
    | ca                                        |               | CA bundle to evaluate the 'trusted' keyword against (defaults to the system trust store).                |
    | store                                     |               | Windows certificate store to enumerate (e.g. My, Root, CA). Windows only.                                |
    | [location](#check_certificate_location)   | LocalMachine  | Windows store location: LocalMachine or CurrentUser. Windows only.                                       |
    | [w](#check_certificate_w)                 | 30            | Short form of warning: -w N is the same as warning="expires_in < N" and replaces the default warning.    |
    | [c](#check_certificate_c)                 | 10            | Short form of critical: -c N is the same as critical="expires_in < N" and replaces the default critical. |



    <h5 id="check_certificate_recursive">recursive:</h5>

    Recurse into directories given via file=/path=.

    *Default Value:* `false`

    <h5 id="check_certificate_location">location:</h5>

    Windows store location: LocalMachine or CurrentUser. Windows only.

    *Default Value:* `LocalMachine`

    <h5 id="check_certificate_w">w:</h5>

    Short form of warning: -w N is the same as warning="expires_in < N" and replaces the default warning.
    Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
    A number without a unit is in days; d and w are accepted as units (14d, 2w).

    *Default Value:* `30`

    <h5 id="check_certificate_c">c:</h5>

    Short form of critical: -c N is the same as critical="expires_in < N" and replaces the default critical.
    Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
    A number without a unit is in days; d and w are accepted as units (14d, 2w).

    *Default Value:* `10`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                            | Default Value                                      |
    |-------------------------------------------------------------------------------------------------------------------|----------------------------------------------------|
    | <a id="check_certificate_filter"></a>[filter](../common-options.md#filter)                                        |                                                    |
    | <a id="check_certificate_warning"></a>[warning](../common-options.md#warning)                                     | expires_in < 30                                    |
    | <a id="check_certificate_warn"></a>[warn](../common-options.md#warn)                                              |                                                    |
    | <a id="check_certificate_critical"></a>[critical](../common-options.md#critical)                                  | expires_in < 10                                    |
    | <a id="check_certificate_crit"></a>[crit](../common-options.md#crit)                                              |                                                    |
    | <a id="check_certificate_ok"></a>[ok](../common-options.md#ok)                                                    |                                                    |
    | <a id="check_certificate_debug"></a>[debug](../common-options.md#debug)                                           | false                                              |
    | <a id="check_certificate_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                              |
    | <a id="check_certificate_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                            |
    | <a id="check_certificate_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                    |
    | <a id="check_certificate_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                              |
    | <a id="check_certificate_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                  |
    | <a id="check_certificate_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                         |
    | <a id="check_certificate_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): all %(count) certificate(s) are ok      |
    | <a id="check_certificate_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No certificates found                              |
    | <a id="check_certificate_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${subject} expires in ${expires_in}d (${valid_to}) |
    | <a id="check_certificate_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${subject}                                         |
    | <a id="check_certificate_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                              |
    | <a id="check_certificate_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                    |
    | <a id="check_certificate_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                    |
    | <a id="check_certificate_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                 |
    | <a id="check_certificate_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                    |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_certificate_filter_keys"></a>
#### Filter keywords

=== "Windows"

    | Option              | Description                                                                                                                         |
    |---------------------|-------------------------------------------------------------------------------------------------------------------------------------|
    | expired             | True if the certificate has already expired                                                                                         |
    | expires_in          | Whole days until the certificate expires (negative if already expired)                                                              |
    | expires_in_days     | Alias for expires_in                                                                                                                |
    | expires_in_sec      | Seconds until the certificate expires (negative if already expired)                                                                 |
    | issuer              | Certificate issuer distinguished name                                                                                               |
    | key_size            | Public key size in bits                                                                                                             |
    | key_type            | Public key type (RSA, EC, DSA, ...)                                                                                                 |
    | not_after           | The not-after / expiry date                                                                                                         |
    | not_before          | The not-before date                                                                                                                 |
    | not_yet_valid       | True if the certificate is not yet valid (not-before is in the future)                                                              |
    | self_signed         | True if the certificate is self-signed                                                                                              |
    | serial              | Certificate serial number (hex)                                                                                                     |
    | signature_algorithm | Signature algorithm (e.g. sha256WithRSAEncryption)                                                                                  |
    | source              | Where the certificate was read from (file path or store)                                                                            |
    | store               | The store/source type (file or a Windows store name)                                                                                |
    | subject             | Certificate subject (e.g. /CN=host.example.com)                                                                                     |
    | thumbprint          | SHA-1 fingerprint (lower-case hex)                                                                                                  |
    | trusted             | True if the certificate chains to a trusted CA (system store or ca=; time validity is ignored — use expired/not_yet_valid for that) |
    | valid_from          | Not-before date (UTC)                                                                                                               |
    | valid_to            | Not-after / expiry date (UTC)                                                                                                       |
    | weak_key            | True if the key is weak (RSA/DSA < 2048 bits, or EC < 256 bits)                                                                     |
    | weak_signature      | True if signed with a weak algorithm (MD5 or SHA-1)                                                                                 |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

=== "Linux"

    | Option              | Description                                                                                                                         |
    |---------------------|-------------------------------------------------------------------------------------------------------------------------------------|
    | expired             | True if the certificate has already expired                                                                                         |
    | expires_in          | Whole days until the certificate expires (negative if already expired); takes d and w, e.g. expires_in < 2w                         |
    | expires_in_days     | Alias for expires_in                                                                                                                |
    | expires_in_sec      | Seconds until the certificate expires (negative if already expired); takes durations, e.g. expires_in_sec < 12h                     |
    | issuer              | Certificate issuer distinguished name                                                                                               |
    | key_size            | Public key size in bits                                                                                                             |
    | key_type            | Public key type (RSA, EC, DSA, ...)                                                                                                 |
    | not_after           | The not-after / expiry date                                                                                                         |
    | not_before          | The not-before date                                                                                                                 |
    | not_yet_valid       | True if the certificate is not yet valid (not-before is in the future)                                                              |
    | self_signed         | True if the certificate is self-signed                                                                                              |
    | serial              | Certificate serial number (hex)                                                                                                     |
    | signature_algorithm | Signature algorithm (e.g. sha256WithRSAEncryption)                                                                                  |
    | source              | Where the certificate was read from (file path or store)                                                                            |
    | store               | The store/source type (file or a Windows store name)                                                                                |
    | subject             | Certificate subject (e.g. /CN=host.example.com)                                                                                     |
    | thumbprint          | SHA-1 fingerprint (lower-case hex)                                                                                                  |
    | trusted             | True if the certificate chains to a trusted CA (system store or ca=; time validity is ignored — use expired/not_yet_valid for that) |
    | valid_from          | Not-before date (UTC)                                                                                                               |
    | valid_to            | Not-after / expiry date (UTC)                                                                                                       |
    | weak_key            | True if the key is weak (RSA/DSA < 2048 bits, or EC < 256 bits)                                                                     |
    | weak_signature      | True if signed with a weak algorithm (MD5 or SHA-1)                                                                                 |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_defender

*Available on Windows only.*

Check Microsoft Defender status: signature/scan age, real-time and tamper protection, engine/signature versions. Windows only.

#### About `check_defender`

`check_defender` reports Microsoft Defender's own health, read from
`MSFT_MpComputerStatus` (WMI namespace `root\Microsoft\Windows\Defender`).
Where `check_antivirus` reads Security Center's coarse "any AV registered /
enabled / up-to-date" bits for *whatever* product is installed, this exposes the
Defender-specific depth operators actually threshold on the very common
Defender-only estate: how old the definitions are, when the machine last
scanned, and whether real-time and tamper protection are on.

All keywords are reported on a single aggregate row.

Defaults: **WARNING** when `signature_age > 3`, **CRITICAL** when
`enabled = 0 or realtime_enabled = 0 or signature_age > 7`. A negative
(unknown / never) age never trips a threshold, so `full_scan_age` / `quick_scan_age`
are informational unless you add your own thresholds.

**Not-the-active-AV contract:** when a third-party antivirus has taken over,
Defender's status class is unavailable. The check then returns **UNKNOWN** with
an explanatory message (via the empty state) rather than a hard error — so it is
safe to deploy fleet-wide and only alerts where Defender is actually the
protecting product.

**Jump to section:**

* [Sample Commands](#check_defender_samples)
* [Data sources and privileges](#check_defender_sources)
* [Command-line Arguments](#check_defender_options)
* [Filter keywords](#check_defender_filter_keys)


<a id="check_defender_samples"></a>
#### Sample Commands

**Default check (healthy Defender):**

```
check_defender
OK: Defender enabled=1 realtime=1 tamper=0 sig_age=0d sig=1.455.84.0 engine=1.1.26060.3008
```

**Alert only on protection state, ignore signature age:**

```
check_defender "warning=none" "critical=enabled = 0 or realtime_enabled = 0"
OK: Defender enabled=1 realtime=1 tamper=0 sig_age=0d sig=1.455.84.0 engine=1.1.26060.3008
```

**Require tamper protection to be on:**

```
check_defender "critical=tamper_protection = 0"
CRITICAL: Defender enabled=1 realtime=1 tamper=0 sig_age=0d sig=1.455.84.0 engine=1.1.26060.3008
```

**Tighten the signature-age thresholds (warn at 1 day, critical at 3):**

```
check_defender "warning=signature_age > 1" "critical=signature_age > 3"
WARNING: Defender enabled=1 realtime=1 tamper=1 sig_age=2d sig=1.455.60.0 engine=1.1.26060.3008
```

**Also alert if no quick scan has run in the last week:**

```
check_defender "warning=signature_age > 3 or quick_scan_age > 7"
OK: Defender enabled=1 realtime=1 tamper=1 sig_age=0d sig=1.455.84.0 engine=1.1.26060.3008
```

**Custom output listing scan ages and versions:**

```
check_defender "top-syntax=%(status): %(list)" "detail-syntax=sig=%(signature_age)d quick=%(quick_scan_age)d full=%(full_scan_age)d engine=%(engine_version)"
OK: sig=0d quick=6d full=-1d engine=1.1.26060.3008
```

**Where a third-party antivirus is the active product (Defender status unavailable):**

```
check_defender
UNKNOWN: Microsoft Defender status unavailable (not installed or another antivirus is active)
```

**Over NRPE against a remote host:**

```
check_nscp_client --host 192.168.56.103 --command check_defender --argument "warning=signature_age > 2"
OK: Defender enabled=1 realtime=1 tamper=1 sig_age=0d sig=1.455.84.0 engine=1.1.26060.3008
```



<a id="check_defender_sources"></a>
#### Data sources and privileges

| Platform | Source                                                        | Provides                                                                                                            | Privilege        | Requires                                                        | Notes  |
|----------|---------------------------------------------------------------|---------------------------------------------------------------------------------------------------------------------|------------------|-----------------------------------------------------------------|--------|
| Windows  | WMI `root\Microsoft\Windows\Defender` `MSFT_MpComputerStatus` | all keywords (enabled, realtime_enabled, tamper_protection, signature/scan ages, engine/signature/product versions) | *not determined* | Microsoft Defender Antivirus installed and the active antivirus | note 1 |

1. Read with `SELECT *`; a property missing on an older Defender build reads as 0, -1 (ages) or empty instead of failing the row. *Without it:* Any WMI error yields no row, so the check returns its empty state (UNKNOWN by default): "Microsoft Defender status unavailable (not installed or another antivirus is active)" - also when the cause is something else, such as access denied

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_defender_options"></a>
#### Command-line Arguments

=== "Windows"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                         | Default Value                                                                                                                                                    |
    |----------------------------------------------------------------------------------------------------------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | <a id="check_defender_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                                                                                                  |
    | <a id="check_defender_warning"></a>[warning](../common-options.md#warning)                                     | signature_age > 3                                                                                                                                                |
    | <a id="check_defender_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                                                                                  |
    | <a id="check_defender_critical"></a>[critical](../common-options.md#critical)                                  | enabled = 0 or realtime_enabled = 0 or signature_age > 7                                                                                                         |
    | <a id="check_defender_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                                                                                  |
    | <a id="check_defender_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                                                                                  |
    | <a id="check_defender_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                                                                                            |
    | <a id="check_defender_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                                                                                            |
    | <a id="check_defender_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                                                                                                          |
    | <a id="check_defender_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                                                                                  |
    | <a id="check_defender_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                                                                                            |
    | <a id="check_defender_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                                                                                |
    | <a id="check_defender_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                                                                                               |
    | <a id="check_defender_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): Microsoft Defender healthy (signature age ${signature_age}d)                                                                                          |
    | <a id="check_defender_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): Microsoft Defender status unavailable (not installed or another antivirus is active)                                                                  |
    | <a id="check_defender_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | Defender enabled=${enabled} realtime=${realtime_enabled} tamper=${tamper_protection} sig_age=${signature_age}d sig=${signature_version} engine=${engine_version} |
    | <a id="check_defender_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | defender                                                                                                                                                         |
    | <a id="check_defender_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                                                                                  |
    | <a id="check_defender_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                                                                                  |
    | <a id="check_defender_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                                                                               |
    | <a id="check_defender_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                                                                                  |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"



    | Option                 | Default Value | Description                                                                                                                                                                            |
    |------------------------|---------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | [w](#check_defender_w) | 3             | Short form of warning: -w N is the same as warning="signature_age > N" and replaces the default warning.                                                                               |
    | [c](#check_defender_c) | 7             | Short form of critical: -c N is the same as critical="enabled = 0 or realtime_enabled = 0 or signature_age > N": the default critical with its bound moved, the other conditions stay. |



    <h5 id="check_defender_w">w:</h5>

    Short form of warning: -w N is the same as warning="signature_age > N" and replaces the default warning.
    Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
    A number without a unit is in days; d and w are accepted as units (14d, 2w).

    *Default Value:* `3`

    <h5 id="check_defender_c">c:</h5>

    Short form of critical: -c N is the same as critical="enabled = 0 or realtime_enabled = 0 or signature_age > N": the default critical with its bound moved, the other conditions stay.
    Takes a number or a range in the format of the monitoring plugins (10: is below 10, ~:10 is above 10, 10:20 is outside 10 to 20 and @10:20 is inside it); anything else is used as an expression as it is.
    A number without a unit is in days; d and w are accepted as units (14d, 2w).

    *Default Value:* `7`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                         | Default Value                                                                                                                                                    |
    |----------------------------------------------------------------------------------------------------------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | <a id="check_defender_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                                                                                                  |
    | <a id="check_defender_warning"></a>[warning](../common-options.md#warning)                                     | signature_age > 3                                                                                                                                                |
    | <a id="check_defender_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                                                                                  |
    | <a id="check_defender_critical"></a>[critical](../common-options.md#critical)                                  | enabled = 0 or realtime_enabled = 0 or signature_age > 7                                                                                                         |
    | <a id="check_defender_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                                                                                  |
    | <a id="check_defender_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                                                                                  |
    | <a id="check_defender_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                                                                                            |
    | <a id="check_defender_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                                                                                            |
    | <a id="check_defender_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                                                                                                          |
    | <a id="check_defender_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                                                                                  |
    | <a id="check_defender_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                                                                                            |
    | <a id="check_defender_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                                                                                |
    | <a id="check_defender_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                                                                                               |
    | <a id="check_defender_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): Microsoft Defender healthy (signature age ${signature_age}d)                                                                                          |
    | <a id="check_defender_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): Microsoft Defender status unavailable (not installed or another antivirus is active)                                                                  |
    | <a id="check_defender_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | Defender enabled=${enabled} realtime=${realtime_enabled} tamper=${tamper_protection} sig_age=${signature_age}d sig=${signature_version} engine=${engine_version} |
    | <a id="check_defender_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | defender                                                                                                                                                         |
    | <a id="check_defender_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                                                                                            |
    | <a id="check_defender_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                                                                                  |
    | <a id="check_defender_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                                                                                  |
    | <a id="check_defender_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                                                                               |
    | <a id="check_defender_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                                                                                  |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_defender_filter_keys"></a>
#### Filter keywords

| Option            | Description                                          |
|-------------------|------------------------------------------------------|
| enabled           | True if Defender antivirus/service is enabled        |
| engine_version    | Defender anti-malware engine version                 |
| full_scan_age     | Days since the last full scan (-1 if never/unknown)  |
| product_version   | Defender platform/product version                    |
| quick_scan_age    | Days since the last quick scan (-1 if never/unknown) |
| realtime_enabled  | True if real-time protection is on                   |
| signature_age     | Antivirus signature age in days (-1 if unknown)      |
| signature_version | Antivirus signature (definition) version             |
| tamper_protection | True if tamper protection is on                      |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_file_security

*Available on Windows only.*

=== "Windows"

    Check the owner and DACL of files, folders or service binaries; alerts on world-writable paths and unexpected owners. Windows only.

    #### About `check_file_security`

    `check_file_security` inspects the owner, the group and the permissions of
    files, folders and service binaries, and alerts when something can be written by
    someone who should not be able to: a world-writable data directory, a service
    binary whose owner has changed, a folder that inherits `Everyone: Modify` from
    its parent, a configuration file somebody left at mode `0666`.

    It works on Windows and on Unix. What is read differs — a security descriptor
    on one, mode bits and a POSIX ACL on the other — but both are turned into the
    same list of access entries and judged by the same rules, so the keywords, the
    options and the default thresholds are the same on every platform.

    Options:

    | Option | Repeatable | Meaning |
    |---|---|---|
    | `path` (or `file`) | yes | File or directory to inspect. |
    | `service` | yes | Service whose binary is inspected: a Windows service, or a systemd unit. |
    | `expected-owner` | yes | An acceptable owner. When omitted the owner is only reported. |
    | `expected-group` | yes | An acceptable group. When omitted the group is only reported. |
    | `allow-write` | yes | A trustee allowed to hold write access, in addition to the always-allowed ones. |
    | `max-depth` | no | Also inspect what is inside a directory, this many levels down. Default `0`: only the paths given. |

    Which paths a caller may name is decided by `file access` in
    `[/settings/security]`: any path by default, or only those the configuration
    allows — see [Restricting what a check may read](../../concepts/check-access.md#check_file_security).

    At least one `path` or `service` is required; without either the check reports
    UNKNOWN rather than a silent OK.

    Default thresholds: **critical** when
    `exists = 0 or readable = 0 or owner_expected = 0 or group_expected = 0 or world_writable = 1`
    and **warning** when `unexpected_write = 1`. Reading permissions requires the
    agent to be allowed to, which is why an unreadable path is treated as a finding
    instead of a pass.

    #### On Windows

    Owner, group and DACL are read with `GetNamedSecurityInfo`; the ACL is then
    walked entry by entry (`GetAce`) so that **inherited** entries are judged exactly
    like the ones set on the object itself — inheritance is how most of these
    problems arrive. Trustees are resolved with `LookupAccountSid`. With `service=`
    the image path is first read from the service control manager, so the check
    follows the binary the service actually runs.

    A trustee counts as having write access when its allow entry carries any of
    `FILE_WRITE_DATA`, `FILE_APPEND_DATA`, `DELETE`, `FILE_DELETE_CHILD`,
    `WRITE_DAC`, `WRITE_OWNER`, `GENERIC_WRITE` or `GENERIC_ALL`. The harmless
    `FILE_WRITE_EA`/`FILE_WRITE_ATTRIBUTES` bits, which Windows hands out widely, do
    not count on their own. A deny entry covering the same bits cancels the grant.
    Audit entries (the SACL) say nothing about who may write and are not read.

    These trustees are always allowed to write: `NT AUTHORITY\SYSTEM`,
    `BUILTIN\Administrators`, `NT SERVICE\TrustedInstaller` and `CREATOR OWNER`.
    Write access held by `Everyone`, `Authenticated Users`, `BUILTIN\Users`,
    `BUILTIN\Guests`, `BUILTIN\Power Users` or `ANONYMOUS LOGON` makes the path
    **world writable**; any other trustee outside the allow-list is simply
    unexpected. All matching is done on the SID first, so it works on a localized
    Windows where these groups have translated names. `expected-owner`,
    `expected-group` and `allow-write` take a SID, `DOMAIN\name` or the bare name.

    `dacl` summarises each entry's rights as letters. `sddl` is the raw form: the
    owner, the group and every entry with its exact access mask, in the notation
    `icacls` and `Get-Acl` use — the keyword to compare against when a path must
    carry one specific descriptor and nothing else.

    #### On Unix

    Owner, group, mode bits, size and timestamps come from `stat(2)`; a symbolic
    link you name is followed, so the verdict is about what it leads to. The three
    permission classes become three entries — `user:<owner>`, `group:<group>` and
    `other` — and the write bit of each is what counts as write access.

    On Linux a **POSIX ACL** is read as well (`setfacl`/`getfacl`), because mode
    bits alone can understate who has access: a file at `0640` can still grant a
    named user write. Named users and groups are added as entries of their own with
    the ACL mask already applied, so what is shown is what the kernel grants, and
    `has_acl` is true for such a path. On a directory the *default* ACL — what
    every file created inside starts out with — is reported as `default:user:…`,
    `default:group:…` and `default:other` entries and judged like the rest. Other
    Unix systems report the mode bits only.

    `root` (uid 0) and the `root` group (gid 0) are always allowed to write. A
    write bit on `other` makes the path **world writable**. Any other user or group
    with write access is unexpected until it is allowed:

    Names are compared exactly as written: `deploy` and `Deploy` are two accounts
    on Unix (Windows names are matched without regard to case).

    - `expected-owner` takes a user name or a numeric uid, `expected-group` a group
      name or a gid. Naming the owner as expected also accepts the owner's own write
      bit — whoever owns a file can change its mode anyway — but nobody else's.
    - `allow-write` takes a name (`www-data`, matching a user or a group of that
      name), `user:www-data` or `group:www-data` to say which, `uid:33` or `gid:33`,
      or `other` for a path that is meant to be open to everyone, such as a spool
      directory.

    A world-writable directory with the sticky bit (`/tmp`, mode `1777`) is still
    world writable and CRITICAL by default; `sticky` is there to tell the two
    apart, e.g. `critical=world_writable = 1 and sticky = 0`.

    `mode` holds the permission bits as four octal digits (`0644`, `4755`), for
    when "nobody unexpected can write" is not strict enough and a path must have
    one exact mode: `critical=mode != '0600'`. `setuid`, `setgid` and `sticky`
    expose the special bits on their own.

    With `service=` the check looks the unit up the way systemd does (`/etc`, then
    `/run`, then `/usr/local/lib`, `/usr/lib` and `/lib`, drop-ins included, an
    instance such as `getty@tty1` through its template) and inspects the program
    of **every** `ExecStart=` — a oneshot unit may run several, and each becomes a
    row of its own. `.service` is implied unless the name already ends in a unit
    type, so `snap.lxd.daemon` is found as `snap.lxd.daemon.service`.

    A program named without a path (`ExecStart=python3 app.py`) is looked up where
    systemd looks: `/usr/local/sbin`, `/usr/local/bin`, `/usr/sbin`, `/usr/bin`,
    `/sbin`, `/bin`. Three things are reported as an error on the service, and are
    CRITICAL by default, instead of being guessed at: a program that holds a
    specifier or a variable only systemd can expand (`%h/bin/app`, `${BIN}`), a
    unit that is **masked** (the vendor copy it hides is not inspected in its
    place), and a unit with no `ExecStart=` at all. For the first, name the real
    binary with `path=`.

    #### File metadata and directory trees

    `size`, `written`, `access`, `creation` and `age` report the size and the
    timestamps of each path next to its permissions. `creation` is the creation time
    on Windows and the last inode change (owner, mode or link count) on Unix, the
    same meaning it has in `check_files`. Dates compare like they do there:
    `warning=written > -1d` is "changed within the last day".

    `max-depth=1` adds the direct children of a directory to the paths inspected,
    `max-depth=2` their children too, and so on. Every entry is judged on its own
    and counted in `${count}`; symbolic links inside the tree are not followed. A
    directory that cannot be listed is reported as unreadable rather than skipped.
    One call inspects at most 10000 paths; a tree larger than that is refused with
    an UNKNOWN that says so, rather than judged on the part that fit. Name a
    narrower path or a lower depth.
    The default top syntax lists every path, which a deep tree makes long — use
    `${problem_list}` to show only what is wrong.

=== "Linux"

    Check owner, group and permissions of files, folders or service binaries (Windows DACLs; Unix mode bits and POSIX ACLs); alerts on world-writable paths and unexpected owners.

    #### About `check_file_security`

    `check_file_security` inspects the owner, the group and the permissions of
    files, folders and service binaries, and alerts when something can be written by
    someone who should not be able to: a world-writable data directory, a service
    binary whose owner has changed, a folder that inherits `Everyone: Modify` from
    its parent, a configuration file somebody left at mode `0666`.

    It works on Windows and on Unix. What is read differs — a security descriptor
    on one, mode bits and a POSIX ACL on the other — but both are turned into the
    same list of access entries and judged by the same rules, so the keywords, the
    options and the default thresholds are the same on every platform.

    Options:

    | Option | Repeatable | Meaning |
    |---|---|---|
    | `path` (or `file`) | yes | File or directory to inspect. |
    | `service` | yes | Service whose binary is inspected: a Windows service, or a systemd unit. |
    | `expected-owner` | yes | An acceptable owner. When omitted the owner is only reported. |
    | `expected-group` | yes | An acceptable group. When omitted the group is only reported. |
    | `allow-write` | yes | A trustee allowed to hold write access, in addition to the always-allowed ones. |
    | `max-depth` | no | Also inspect what is inside a directory, this many levels down. Default `0`: only the paths given. |

    Which paths a caller may name is decided by `file access` in
    `[/settings/security]`: any path by default, or only those the configuration
    allows — see [Restricting what a check may read](../../concepts/check-access.md#check_file_security).

    At least one `path` or `service` is required; without either the check reports
    UNKNOWN rather than a silent OK.

    Default thresholds: **critical** when
    `exists = 0 or readable = 0 or owner_expected = 0 or group_expected = 0 or world_writable = 1`
    and **warning** when `unexpected_write = 1`. Reading permissions requires the
    agent to be allowed to, which is why an unreadable path is treated as a finding
    instead of a pass.

    #### On Windows

    Owner, group and DACL are read with `GetNamedSecurityInfo`; the ACL is then
    walked entry by entry (`GetAce`) so that **inherited** entries are judged exactly
    like the ones set on the object itself — inheritance is how most of these
    problems arrive. Trustees are resolved with `LookupAccountSid`. With `service=`
    the image path is first read from the service control manager, so the check
    follows the binary the service actually runs.

    A trustee counts as having write access when its allow entry carries any of
    `FILE_WRITE_DATA`, `FILE_APPEND_DATA`, `DELETE`, `FILE_DELETE_CHILD`,
    `WRITE_DAC`, `WRITE_OWNER`, `GENERIC_WRITE` or `GENERIC_ALL`. The harmless
    `FILE_WRITE_EA`/`FILE_WRITE_ATTRIBUTES` bits, which Windows hands out widely, do
    not count on their own. A deny entry covering the same bits cancels the grant.
    Audit entries (the SACL) say nothing about who may write and are not read.

    These trustees are always allowed to write: `NT AUTHORITY\SYSTEM`,
    `BUILTIN\Administrators`, `NT SERVICE\TrustedInstaller` and `CREATOR OWNER`.
    Write access held by `Everyone`, `Authenticated Users`, `BUILTIN\Users`,
    `BUILTIN\Guests`, `BUILTIN\Power Users` or `ANONYMOUS LOGON` makes the path
    **world writable**; any other trustee outside the allow-list is simply
    unexpected. All matching is done on the SID first, so it works on a localized
    Windows where these groups have translated names. `expected-owner`,
    `expected-group` and `allow-write` take a SID, `DOMAIN\name` or the bare name.

    `dacl` summarises each entry's rights as letters. `sddl` is the raw form: the
    owner, the group and every entry with its exact access mask, in the notation
    `icacls` and `Get-Acl` use — the keyword to compare against when a path must
    carry one specific descriptor and nothing else.

    #### On Unix

    Owner, group, mode bits, size and timestamps come from `stat(2)`; a symbolic
    link you name is followed, so the verdict is about what it leads to. The three
    permission classes become three entries — `user:<owner>`, `group:<group>` and
    `other` — and the write bit of each is what counts as write access.

    On Linux a **POSIX ACL** is read as well (`setfacl`/`getfacl`), because mode
    bits alone can understate who has access: a file at `0640` can still grant a
    named user write. Named users and groups are added as entries of their own with
    the ACL mask already applied, so what is shown is what the kernel grants, and
    `has_acl` is true for such a path. On a directory the *default* ACL — what
    every file created inside starts out with — is reported as `default:user:…`,
    `default:group:…` and `default:other` entries and judged like the rest. Other
    Unix systems report the mode bits only.

    `root` (uid 0) and the `root` group (gid 0) are always allowed to write. A
    write bit on `other` makes the path **world writable**. Any other user or group
    with write access is unexpected until it is allowed:

    Names are compared exactly as written: `deploy` and `Deploy` are two accounts
    on Unix (Windows names are matched without regard to case).

    - `expected-owner` takes a user name or a numeric uid, `expected-group` a group
      name or a gid. Naming the owner as expected also accepts the owner's own write
      bit — whoever owns a file can change its mode anyway — but nobody else's.
    - `allow-write` takes a name (`www-data`, matching a user or a group of that
      name), `user:www-data` or `group:www-data` to say which, `uid:33` or `gid:33`,
      or `other` for a path that is meant to be open to everyone, such as a spool
      directory.

    A world-writable directory with the sticky bit (`/tmp`, mode `1777`) is still
    world writable and CRITICAL by default; `sticky` is there to tell the two
    apart, e.g. `critical=world_writable = 1 and sticky = 0`.

    `mode` holds the permission bits as four octal digits (`0644`, `4755`), for
    when "nobody unexpected can write" is not strict enough and a path must have
    one exact mode: `critical=mode != '0600'`. `setuid`, `setgid` and `sticky`
    expose the special bits on their own.

    With `service=` the check looks the unit up the way systemd does (`/etc`, then
    `/run`, then `/usr/local/lib`, `/usr/lib` and `/lib`, drop-ins included, an
    instance such as `getty@tty1` through its template) and inspects the program
    of **every** `ExecStart=` — a oneshot unit may run several, and each becomes a
    row of its own. `.service` is implied unless the name already ends in a unit
    type, so `snap.lxd.daemon` is found as `snap.lxd.daemon.service`.

    A program named without a path (`ExecStart=python3 app.py`) is looked up where
    systemd looks: `/usr/local/sbin`, `/usr/local/bin`, `/usr/sbin`, `/usr/bin`,
    `/sbin`, `/bin`. Three things are reported as an error on the service, and are
    CRITICAL by default, instead of being guessed at: a program that holds a
    specifier or a variable only systemd can expand (`%h/bin/app`, `${BIN}`), a
    unit that is **masked** (the vendor copy it hides is not inspected in its
    place), and a unit with no `ExecStart=` at all. For the first, name the real
    binary with `path=`.

    #### File metadata and directory trees

    `size`, `written`, `access`, `creation` and `age` report the size and the
    timestamps of each path next to its permissions. `creation` is the creation time
    on Windows and the last inode change (owner, mode or link count) on Unix, the
    same meaning it has in `check_files`. Dates compare like they do there:
    `warning=written > -1d` is "changed within the last day".

    `max-depth=1` adds the direct children of a directory to the paths inspected,
    `max-depth=2` their children too, and so on. Every entry is judged on its own
    and counted in `${count}`; symbolic links inside the tree are not followed. A
    directory that cannot be listed is reported as unreadable rather than skipped.
    One call inspects at most 10000 paths; a tree larger than that is refused with
    an UNKNOWN that says so, rather than judged on the part that fit. Name a
    narrower path or a lower depth.
    The default top syntax lists every path, which a deep tree makes long — use
    `${problem_list}` to show only what is wrong.

**Jump to section:**

* [Sample Commands](#check_file_security_samples)
* [Data sources and privileges](#check_file_security_sources)
* [Command-line Arguments](#check_file_security_options)
* [Filter keywords](#check_file_security_filter_keys)


<a id="check_file_security_samples"></a>
#### Sample Commands

**Check that a data directory is not world-writable (Windows)**

The default is critical when the path is missing or unreadable, when its owner is
not on the expected list or when an untrusted group can write it.

```
check_file_security "path=C:\Program Files\NSClient++"
L        cli OK: C:\Program Files\NSClient++: owner NT AUTHORITY\SYSTEM, no unexpected write access
```

```
check_file_security "path=C:\ProgramData\app-data"
L        cli CRITICAL: C:\ProgramData\app-data: world writable by Everyone
```

**Check several paths at once**

```
check_file_security "path=C:\Windows\System32" "path=C:\Windows"
L        cli OK: C:\Windows\System32: owner NT SERVICE\TrustedInstaller, no unexpected write access, C:\Windows: owner NT SERVICE\TrustedInstaller, no unexpected write access
```

The default top syntax lists every path. A top syntax without `${list}` gives a
summary instead — and while everything is fine the built-in OK summary is used:

```
check_file_security "path=C:\Windows\System32" "path=C:\Windows" "top-syntax=${status}: ${problem_count} of ${count} path(s) have a problem"
L        cli OK: all 2 path(s) have the expected owner and no unexpected write access
```

```
check_file_security "path=C:\Windows" "path=C:\ProgramData\app-data" "top-syntax=${status}: ${problem_count} of ${count} path(s) have a problem"
L        cli CRITICAL: 1 of 2 path(s) have a problem
```

**Check the binary a service runs**

The image path is read from the service configuration, so a service whose binary
was replaced or moved is caught as well.

```
check_file_security service=EventLog "top-syntax=${status}: ${list}" "detail-syntax=${service} (${path}): ${state}"
L        cli OK: EventLog (C:\Windows\System32\svchost.exe): owner NT SERVICE\TrustedInstaller, no unexpected write access
```

```
check_file_security service=NoSuchService
L        cli CRITICAL: NoSuchService: Service not found: NoSuchService
```

**Require a specific owner**

```
check_file_security "path=C:\Windows\System32\spoolsv.exe" "expected-owner=NT SERVICE\TrustedInstaller"
L        cli OK: C:\Windows\System32\spoolsv.exe: owner NT SERVICE\TrustedInstaller, no unexpected write access
```

```
check_file_security "path=C:\Windows\System32\spoolsv.exe" "expected-owner=NT AUTHORITY\SYSTEM"
L        cli CRITICAL: C:\Windows\System32\spoolsv.exe: unexpected owner NT SERVICE\TrustedInstaller
```

**Allow a trustee that is supposed to have write access**

Allow-list entries are matched by SID, by `DOMAIN\name` or by the bare name.
SIDs are the safe choice on a localized Windows, where `Everyone` and
`BUILTIN\Users` carry translated names.

```
check_file_security "path=C:\ProgramData\app-data" "allow-write=DOMAIN\backup-svc" allow-write=S-1-1-0
L        cli OK: C:\ProgramData\app-data: owner BUILTIN\Administrators, no unexpected write access
```

**Show the whole access control list**

Deny entries are prefixed with `!` and inherited entries with `~`.

```
check_file_security "path=C:\ProgramData\app-data" "top-syntax=${status}: ${list}" "detail-syntax=${path}: ${state} [${dacl}]"
L        cli CRITICAL: C:\ProgramData\app-data: world writable by Everyone, WS01\bob [Everyone(RWXD), ~NT AUTHORITY\SYSTEM(F), ~BUILTIN\Administrators(F), ~WS01\bob(F)]
```

**Report who can write without alerting**

```
check_file_security "path=C:\Windows\System32" warning=none critical=none "top-syntax=${status}: ${list}" "detail-syntax=owner=${owner} writable=${writable} aces=${ace_count}"
L        cli OK: owner=NT SERVICE\TrustedInstaller writable=NT SERVICE\TrustedInstaller, NT AUTHORITY\SYSTEM, BUILTIN\Administrators, CREATOR OWNER aces=13
```

**Check owner, group and permissions (Unix)**

A path is summed up the way `ls -l` shows it. `root` and the `root` group may
write; anybody else holding a write bit is a finding.

```
check_file_security path=/etc/passwd
L        cli OK: /etc/passwd: owner root:root mode 0644, no unexpected write access
```

```
check_file_security path=/etc/myapp/conf.d/extra.conf
L        cli CRITICAL: /etc/myapp/conf.d/extra.conf: world writable by other
```

**Require a specific owner and group (Unix)**

Names and numeric ids both work.

```
check_file_security path=/etc/shadow expected-owner=root expected-group=shadow
L        cli OK: /etc/shadow: owner root:shadow mode 0640, no unexpected write access
```

```
check_file_security path=/etc/shadow expected-group=root
L        cli CRITICAL: /etc/shadow: unexpected group shadow
```

A directory owned by a service account is writable by that account, which is
only a warning until the account is named as the expected owner:

```
check_file_security path=/var/lib/myapp
L        cli WARNING: /var/lib/myapp: writable by user:www-data
```

```
check_file_security path=/var/lib/myapp expected-owner=www-data
L        cli OK: /var/lib/myapp: owner www-data:www-data mode 0750, no unexpected write access
```

**Require an exact mode (Unix)**

```
check_file_security path=/etc/myapp/app.key "critical=mode != '0600'"
L        cli OK: /etc/myapp/app.key: owner root:root mode 0600, no unexpected write access
```

```
check_file_security path=/etc/myapp/app.conf "critical=mode != '0600'" "detail-syntax=${path}: mode ${mode}"
L        cli CRITICAL: /etc/myapp/app.conf: mode 0644
```

**Find set-user-ID programs among a list of paths (Unix)**

```
check_file_security path=/usr/bin/passwd path=/usr/bin/ls warning=none "critical=setuid = 1" "detail-syntax=${path} (${mode})" "top-syntax=${status}: ${problem_list}"
L        cli CRITICAL: /usr/bin/passwd (4755)
```

**Find what a POSIX ACL grants behind the mode bits (Linux)**

After `setfacl -m u:ubuntu:rw` the mode only shows a group write bit; the entry
list names who actually got it.

```
check_file_security path=/etc/myapp/acl.conf "detail-syntax=${path}: ${state} [${dacl}]"
L        cli WARNING: /etc/myapp/acl.conf: writable by user:ubuntu [user:root(rw-), user:ubuntu(rw-), group:root(r--), other(---)]
```

```
check_file_security path=/etc/myapp/acl.conf allow-write=uid:1000
L        cli OK: /etc/myapp/acl.conf: owner root:root mode 0660, no unexpected write access
```

**Accept a directory that is meant to be open**

```
check_file_security path=/tmp
L        cli CRITICAL: /tmp: world writable by other
```

```
check_file_security path=/tmp allow-write=other
L        cli OK: /tmp: owner root:root mode 1777, no unexpected write access
```

**Check everything inside a directory**

`max-depth` adds the contents of a directory, that many levels down. Listing
only the problems keeps the line short however large the tree is.

```
check_file_security path=/etc/myapp max-depth=2 expected-owner=root "top-syntax=${status}: ${problem_count} of ${count} path(s) have a problem: ${problem_list}"
L        cli CRITICAL: 1 of 5 path(s) have a problem: /etc/myapp/conf.d/extra.conf: world writable by other
```

**Check the program a systemd unit runs**

```
check_file_security service=apt-daily "detail-syntax=${service} (${path}): ${state}"
L        cli OK: apt-daily (/usr/lib/apt/apt.systemd.daily): owner root:root mode 0755, no unexpected write access
```

**Report size and timestamps next to the permissions**

```
check_file_security path=/etc/passwd warning=none critical=none "detail-syntax=${owner}:${group} ${mode} ${size} bytes, written ${written} [${dacl}]" "top-syntax=${status}: ${list}"
L        cli OK: root:root 0644 3333 bytes, written 2026-11-16 18:50:16 [user:root(rw-), group:root(r--), other(r--)]
```

Alert when a file that should never change was written recently:

```
check_file_security path=/etc/passwd "warning=written > -30d" "detail-syntax=${path} written ${written}"
L        cli WARNING: /etc/passwd written 2026-11-16 18:50:16
```



<a id="check_file_security_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                                                                                                                                                                             | Provides                                                                                                                                                                                   | Privilege        | Notes   |
|----------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|------------------|---------|
| Windows  | `GetFileAttributesExW`                                                                                                                                                                                                                             | exists, is_dir, size, written, access, creation, age                                                                                                                                       | *not determined* | note 1  |
| Windows  | `GetNamedSecurityInfoW` (owner, primary group and DACL), walked entry by entry with `GetAce`; `ConvertSecurityDescriptorToStringSecurityDescriptorW` for the SDDL                                                                                  | readable, owner, owner_sid, group, group_sid, sddl and every write-access keyword                                                                                                          | conditional      | note 2  |
| Windows  | `LookupAccountSidW`                                                                                                                                                                                                                                | owner, group and trustee names                                                                                                                                                             | *not determined* | note 3  |
| Windows  | Service Control Manager (`OpenServiceW` with `SERVICE_QUERY_CONFIG`, `QueryServiceConfigW`)                                                                                                                                                        | the image path inspected for `service=`                                                                                                                                                    | *not determined* | note 4  |
| Windows  | Directory listing (`boost::filesystem::directory_iterator`), only with `max-depth` &gt; 0                                                                                                                                                          | the paths inside a directory that are inspected as rows of their own                                                                                                                       | conditional      | note 5  |
| Linux    | `stat(2)` on the path (follows a symbolic link the caller names)                                                                                                                                                                                   | exists, is_dir, owner_sid (uid), group_sid (gid), mode, setuid, setgid, sticky, size, written, access, creation (inode change time), age, and the owner / group / other permission classes | conditional      | note 6  |
| Linux    | `getxattr(2)` on the `system.posix_acl_access` attribute, and on `system.posix_acl_default` for a directory (read directly, not through libacl)                                                                                                    | has_acl, and the named user / named group / default ACL entries (mask applied) judged by the write-access keywords and rendered in dacl                                                    | conditional      | note 7  |
| Linux    | `getpwuid_r` / `getgrgid_r` (the passwd and group databases through NSS)                                                                                                                                                                           | owner, group and the user / group names in dacl                                                                                                                                            | none             | note 8  |
| Linux    | systemd unit files: `<unit>` and its `<unit>.d/*.conf` drop-ins in `/etc/systemd/system`, `/run/systemd/system`, `/usr/local/lib/systemd/system`, `/usr/lib/systemd/system` and `/lib/systemd/system` (a template `name@.service` for an instance) | the program of every `ExecStart=`, each inspected as a row of its own for `service=`                                                                                                       | *not determined* | note 9  |
| Linux    | Directory listing (`boost::filesystem::directory_iterator`), only with `max-depth` &gt; 0                                                                                                                                                          | the paths inside a directory that are inspected as rows of their own                                                                                                                       | conditional      | note 10 |
| macOS    | `stat(2)` on the path (follows a symbolic link the caller names)                                                                                                                                                                                   | exists, is_dir, owner_sid (uid), group_sid (gid), mode, setuid, setgid, sticky, size, written, access, creation (inode change time), age, and the owner / group / other permission classes | conditional      | note 11 |
| macOS    | `getpwuid_r` / `getgrgid_r` (the user and group databases)                                                                                                                                                                                         | owner, group and the user / group names in dacl                                                                                                                                            | none             | note 8  |
| macOS    | Directory listing (`boost::filesystem::directory_iterator`), only with `max-depth` &gt; 0                                                                                                                                                          | the paths inside a directory that are inspected as rows of their own                                                                                                                       | conditional      | note 10 |

1. *Without it:* A path that is not found gets exists = 0; any other failure (a denied parent directory, a dead network path) also gets exists = 0 and readable = 0 with the system error in `error`
2. The agent account must be allowed to read each path's security descriptor (and reach the path); LocalSystem can on local system paths, but a DACL or share that excludes the agent account makes the path unreadable. *Without it:* The row gets readable = 0 (or exists = 0) with the system error in `error`, which the default critical threshold reports
3. *Without it:* The SID string is used instead (orphaned or unresolvable SID)
4. *Without it:* The row is kept with the error ("Service not found: &lt;name&gt;", "Failed to open service ...") instead of being dropped
5. The agent account must be allowed to list each directory in the tree. Symbolic links inside the tree are skipped. One call inspects at most 10000 paths; a larger tree is refused (UNKNOWN) rather than cut short. *Without it:* The directory that could not be listed gets readable = 0 with "cannot list directory: ..." in `error`, so what went unchecked is reported rather than passed
6. The agent account must be able to search (execute permission on) every directory leading to the path; read permission on the path itself is not needed. The packaged agent runs as the unprivileged nsclient user, so a path below a directory such as a 0700 root-owned one cannot be inspected. *Without it:* A missing path gets exists = 0; any other failure (EACCES on a parent directory, a stale mount) also gets exists = 0 and readable = 0 with the system error (e.g. "Permission denied") in `error`, which the default critical threshold reports
7. Reached through the same path lookup as `stat(2)`, so the same condition applies. No libacl is needed at build or run time. *Without it:* No ACL on the path, or a file system without POSIX ACL support (ENODATA, ENOTSUP, ENOSYS), leaves the mode bits as the whole answer. Any other failure, or a value that is not a version 2 ACL, gets readable = 0 with "Failed to read the POSIX ACL: ..." in `error` rather than a verdict on the mode bits alone
8. *Without it:* The numeric uid or gid is used instead
9. The files are parsed directly; systemctl and a running systemd are not needed. User units are not searched. A program named without a path is looked up in `/usr/local/sbin`, `/usr/local/bin`, `/usr/sbin`, `/usr/bin`, `/sbin` and `/bin`, the list systemd itself uses. *Without it:* The row is kept with the error ("Service not found: &lt;name&gt;", "Service &lt;name&gt; is masked", "Service &lt;name&gt; has no ExecStart command", or a program that is not on the search path or holds a specifier or variable only systemd can expand) instead of being dropped
10. The agent account needs read and search permission on each directory in the tree. Symbolic links inside the tree are skipped. One call inspects at most 10000 paths; a larger tree is refused (UNKNOWN) rather than cut short. *Without it:* The directory that could not be listed gets readable = 0 with "cannot list directory: ..." in `error`, so what went unchecked is reported rather than passed
11. The agent account must be able to search (execute permission on) every directory leading to the path; read permission on the path itself is not needed. Extended (NFSv4-style) ACLs are not read on macOS: has_acl is always 0 and only the mode bits are judged. *Without it:* A missing path gets exists = 0; any other failure (EACCES on a parent directory, a stale mount) also gets exists = 0 and readable = 0 with the system error (e.g. "Permission denied") in `error`, which the default critical threshold reports

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_file_security_options"></a>
#### Command-line Arguments

=== "Windows"

    <a id="check_file_security_path"></a>
    <a id="check_file_security_file"></a>
    <a id="check_file_security_service"></a>
    <a id="check_file_security_expected-owner"></a>
    <a id="check_file_security_allow-write"></a>






    | Option         | Default Value | Description                                                                                                                                                      |
    |----------------|---------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | path           |               | File or directory to inspect (repeatable).                                                                                                                       |
    | file           |               | Alias for path (repeatable).                                                                                                                                     |
    | service        |               | Windows service whose binary is inspected (repeatable); the image path is read from the service configuration.                                                   |
    | expected-owner |               | An acceptable owner (repeatable), matched against the SID, 'DOMAIN\name' or the bare name. Any other owner is CRITICAL. When omitted the owner is only reported. |
    | allow-write    |               | A trustee allowed to hold write access (repeatable), in addition to SYSTEM, Administrators, TrustedInstaller and CREATOR OWNER.                                  |




    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                              | Default Value                                                                          |
    |---------------------------------------------------------------------------------------------------------------------|----------------------------------------------------------------------------------------|
    | <a id="check_file_security_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                        |
    | <a id="check_file_security_warning"></a>[warning](../common-options.md#warning)                                     | unexpected_write = 1                                                                   |
    | <a id="check_file_security_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                        |
    | <a id="check_file_security_critical"></a>[critical](../common-options.md#critical)                                  | exists = 0 or readable = 0 or owner_expected = 0 or world_writable = 1                 |
    | <a id="check_file_security_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                        |
    | <a id="check_file_security_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                        |
    | <a id="check_file_security_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                  |
    | <a id="check_file_security_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                  |
    | <a id="check_file_security_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                                |
    | <a id="check_file_security_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                        |
    | <a id="check_file_security_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                  |
    | <a id="check_file_security_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                      |
    | <a id="check_file_security_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                     |
    | <a id="check_file_security_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): all %(count) path(s) have the expected owner and no unexpected write access |
    | <a id="check_file_security_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No paths checked                                                            |
    | <a id="check_file_security_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${path}: ${state}                                                                      |
    | <a id="check_file_security_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${path}                                                                                |
    | <a id="check_file_security_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                        |
    | <a id="check_file_security_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                        |
    | <a id="check_file_security_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                     |
    | <a id="check_file_security_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                        |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    <a id="check_file_security_path"></a>
    <a id="check_file_security_file"></a>
    <a id="check_file_security_service"></a>
    <a id="check_file_security_expected-owner"></a>
    <a id="check_file_security_expected-group"></a>
    <a id="check_file_security_allow-write"></a>








    | Option                                      | Default Value | Description                                                                                                                                                                                                                                                                                           |
    |---------------------------------------------|---------------|-------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | path                                        |               | File or directory to inspect (repeatable).                                                                                                                                                                                                                                                            |
    | file                                        |               | Alias for path (repeatable).                                                                                                                                                                                                                                                                          |
    | service                                     |               | Service whose binary is inspected (repeatable): the image path of a Windows service, the program of every ExecStart= of a systemd unit.                                                                                                                                                               |
    | expected-owner                              |               | An acceptable owner (repeatable), matched against the SID, 'DOMAIN\name' or the bare name on Windows and against the user name or the numeric uid on Unix. Any other owner is CRITICAL. When omitted the owner is only reported.                                                                      |
    | expected-group                              |               | An acceptable group (repeatable), matched like expected-owner: the group name or the numeric gid on Unix. Any other group is CRITICAL. When omitted the group is only reported.                                                                                                                       |
    | allow-write                                 |               | A trustee allowed to hold write access (repeatable). Windows: in addition to SYSTEM, Administrators, TrustedInstaller and CREATOR OWNER. Unix: in addition to root, the root group and an owner named with expected-owner; written as a name, 'user:name', 'group:name', 'uid:N', 'gid:N' or 'other'. |
    | [max-depth](#check_file_security_max-depth) | 0             | Also inspect what is inside a directory, this many levels down (1 = its direct children). 0, the default, inspects only the paths given. Symbolic links inside the tree are not followed. One call inspects at most 10000 paths; a tree larger than that is refused, not cut short.                   |



    <h5 id="check_file_security_max-depth">max-depth:</h5>

    Also inspect what is inside a directory, this many levels down (1 = its direct children). 0, the default, inspects only the paths given. Symbolic links inside the tree are not followed. One call inspects at most 10000 paths; a tree larger than that is refused, not cut short.

    *Default Value:* `0`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                              | Default Value                                                                                |
    |---------------------------------------------------------------------------------------------------------------------|----------------------------------------------------------------------------------------------|
    | <a id="check_file_security_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                              |
    | <a id="check_file_security_warning"></a>[warning](../common-options.md#warning)                                     | unexpected_write = 1                                                                         |
    | <a id="check_file_security_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                              |
    | <a id="check_file_security_critical"></a>[critical](../common-options.md#critical)                                  | exists = 0 or readable = 0 or owner_expected = 0 or group_expected = 0 or world_writable = 1 |
    | <a id="check_file_security_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                              |
    | <a id="check_file_security_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                              |
    | <a id="check_file_security_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                        |
    | <a id="check_file_security_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                        |
    | <a id="check_file_security_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                                                                      |
    | <a id="check_file_security_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                              |
    | <a id="check_file_security_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                        |
    | <a id="check_file_security_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                            |
    | <a id="check_file_security_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                           |
    | <a id="check_file_security_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): all %(count) path(s) have the expected owner and no unexpected write access       |
    | <a id="check_file_security_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No paths checked                                                                  |
    | <a id="check_file_security_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${path}: ${state}                                                                            |
    | <a id="check_file_security_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${path}                                                                                      |
    | <a id="check_file_security_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                        |
    | <a id="check_file_security_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                              |
    | <a id="check_file_security_c"></a>[c](../common-options.md#c)                                                       |                                                                                              |
    | <a id="check_file_security_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                              |
    | <a id="check_file_security_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                           |
    | <a id="check_file_security_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                              |
    | <a id="check_file_security_w"></a>[w](../common-options.md#w)                                                       |                                                                                              |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_file_security_filter_keys"></a>
#### Filter keywords

=== "Windows"

    | Option           | Description                                                                                                                                                                                              |
    |------------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | ace_count        | Number of explicit entries in the DACL                                                                                                                                                                   |
    | dacl             | The DACL rendered as 'trustee(rights)'; deny entries are prefixed with '!' and inherited ones with '~'; rights are F (full) or a subset of R (read), W (write), X (execute), D (delete), P (permissions) |
    | error            | Why the security descriptor could not be read (empty when it could)                                                                                                                                      |
    | exists           | True when the path exists                                                                                                                                                                                |
    | is_dir           | True when the path is a directory                                                                                                                                                                        |
    | owner            | Owner as 'DOMAIN\name' (the SID when it cannot be resolved)                                                                                                                                              |
    | owner_expected   | True when the owner is on the expected-owner list (or no list was given)                                                                                                                                 |
    | owner_sid        | Owner SID                                                                                                                                                                                                |
    | path             | The inspected file or directory                                                                                                                                                                          |
    | readable         | True when the security descriptor could be read                                                                                                                                                          |
    | service          | Service the path was resolved from (empty for a path= entry)                                                                                                                                             |
    | state            | One-line verdict: missing, unreadable, unexpected owner, world writable or ok                                                                                                                            |
    | unexpected       | The trustees with write access that are not allow-listed                                                                                                                                                 |
    | unexpected_write | True when a trustee outside the allow-list holds write access                                                                                                                                            |
    | world_writable   | True when Everyone, Users, Authenticated Users, Guests, Power Users or Anonymous Logon holds write access                                                                                                |
    | writable         | Comma separated trustees holding write access                                                                                                                                                            |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

=== "Linux"

    | Option           | Description                                                                                                                                                                                                                                                                                                                                        |
    |------------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | access           | When the path was last accessed                                                                                                                                                                                                                                                                                                                    |
    | ace_count        | Number of access entries: the DACL entries on Windows, the permission classes plus any POSIX ACL entries on Unix                                                                                                                                                                                                                                   |
    | age              | Seconds since the path was last written to                                                                                                                                                                                                                                                                                                         |
    | creation         | When the path was created on Windows; when its inode (owner, mode, links) last changed on Unix                                                                                                                                                                                                                                                     |
    | dacl             | The access list rendered as 'trustee(rights)'. Windows: deny entries are prefixed with '!' and inherited ones with '~'; rights are F (full) or a subset of R (read), W (write), X (execute), D (delete), P (permissions). Unix: 'user:name(rwx)', 'group:name(r-x)' and 'other(r--)', POSIX ACL entries included with the ACL mask already applied |
    | error            | Why the path or its permissions could not be read (empty when they could)                                                                                                                                                                                                                                                                          |
    | exists           | True when the path exists                                                                                                                                                                                                                                                                                                                          |
    | group            | Owning group on Unix (the gid when it has no name); the primary group of the security descriptor on Windows                                                                                                                                                                                                                                        |
    | group_expected   | True when the group is on the expected-group list (or no list was given)                                                                                                                                                                                                                                                                           |
    | group_sid        | Group SID on Windows, the numeric gid on Unix                                                                                                                                                                                                                                                                                                      |
    | has_acl          | True when a Unix path carries a POSIX ACL in addition to its mode bits (always false on Windows)                                                                                                                                                                                                                                                   |
    | is_dir           | True when the path is a directory                                                                                                                                                                                                                                                                                                                  |
    | mode             | Unix permission bits as four octal digits, e.g. '0644' or '4755' (empty on Windows, see sddl)                                                                                                                                                                                                                                                      |
    | owner            | Owner: 'DOMAIN\name' on Windows (the SID when it cannot be resolved), the user name on Unix (the uid when it has none)                                                                                                                                                                                                                             |
    | owner_expected   | True when the owner is on the expected-owner list (or no list was given)                                                                                                                                                                                                                                                                           |
    | owner_sid        | Owner SID on Windows, the numeric uid on Unix                                                                                                                                                                                                                                                                                                      |
    | path             | The inspected file or directory                                                                                                                                                                                                                                                                                                                    |
    | readable         | True when the owner and the access list could be read                                                                                                                                                                                                                                                                                              |
    | sddl             | Windows security descriptor (owner, group and DACL with its raw access masks) in SDDL form (empty on Unix, see mode)                                                                                                                                                                                                                               |
    | service          | Service the path was resolved from (empty for a path= entry)                                                                                                                                                                                                                                                                                       |
    | setgid           | True when the Unix set-group-ID bit is set (always false on Windows)                                                                                                                                                                                                                                                                               |
    | setuid           | True when the Unix set-user-ID bit is set (always false on Windows)                                                                                                                                                                                                                                                                                |
    | size             | Size in bytes                                                                                                                                                                                                                                                                                                                                      |
    | state            | One-line verdict: missing, unreadable, unexpected owner or group, world writable or ok                                                                                                                                                                                                                                                             |
    | sticky           | True when the Unix sticky bit is set, as on /tmp (always false on Windows)                                                                                                                                                                                                                                                                         |
    | unexpected       | The trustees with write access that are not allow-listed                                                                                                                                                                                                                                                                                           |
    | unexpected_write | True when a trustee outside the allow-list holds write access                                                                                                                                                                                                                                                                                      |
    | world_writable   | True when everybody can write: Everyone, Users, Authenticated Users, Guests, Power Users or Anonymous Logon on Windows, the 'other' permission class on Unix                                                                                                                                                                                       |
    | writable         | Comma separated trustees holding write access                                                                                                                                                                                                                                                                                                      |
    | written          | When the path was last written to                                                                                                                                                                                                                                                                                                                  |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_firewall

*Available on Windows only.*

Check the Windows firewall profile (Domain/Private/Public) enabled state. Windows only.

#### About `check_firewall`

`check_firewall` reports the **effective** state of the **Windows firewall
profiles** (Domain, Private, Public) — what Windows actually enforces. It reads
the local store through the `INetFwPolicy2` COM interface (no WMI needed) and
then overlays any Group Policy resultant values (the ones the policy engine
writes under `HKLM\SOFTWARE\Policies\Microsoft\WindowsFirewall`): a setting
enforced through group policy wins over the local setting, exactly as the
firewall service applies it. Both the modern per-profile policy keys and the
legacy `StandardProfile` key (written by the pre-Vista "Protect all network
connections" ADMX policy, still honoured and applying to both Private and
Public) are read; when both are present the modern values win as a whole.
This matches
`Get-NetFirewallProfile -PolicyStore ActiveStore` — note that plain
`Get-NetFirewallProfile` (and `INetFwPolicy2` alone) shows only the local,
pre-policy configuration.

Each profile is reported as one row.

Default threshold: **critical** if any profile has `enabled = 0`.

`active` reflects which profile(s) Network Location Awareness currently
applies (`INetFwPolicy2::CurrentProfileTypes`). More than one profile can be
active when several networks are connected; with **no** connected network
Windows reports the Public profile as active. Its main use is catching a
machine silently dropping from `Domain`/`Private` to `Public` after a
router/adapter change — firewall rules scoped to the domain or private
profile stop applying and services start getting blocked. This is opt-in via
a `warn`/`crit` expression (see the samples) since being on the public
profile is perfectly normal for e.g. laptops.

This check is **Windows only**. It models Windows' fixed three-profile firewall,
which does not map onto Linux firewalls (firewalld zones, ufw, nftables/iptables
default policies); on non-Windows platforms it returns UNKNOWN with a clear
message rather than pretending to check something equivalent.

**Jump to section:**

* [Sample Commands](#check_firewall_samples)
* [Data sources and privileges](#check_firewall_sources)
* [Command-line Arguments](#check_firewall_options)
* [Filter keywords](#check_firewall_filter_keys)


<a id="check_firewall_samples"></a>
#### Sample Commands

**Check that all Windows firewall profiles are enabled (Windows only)**

By default the check is critical if any of the three profiles (Domain, Private,
Public) has its firewall disabled.

```
check_firewall
L        cli OK: all 3 firewall profile(s) enabled
```

```
check_firewall
L        cli CRITICAL: Public=0
```

**Only require a specific profile to be enabled**

```
check_firewall "filter=profile = 'Domain'" crit=enabled=0
L        cli OK: all 1 firewall profile(s) enabled
```

**Warn when the machine is on the Public profile**

Network Location Awareness can silently re-categorise a network to *public*
after a router or connection change; rules scoped to the domain/private
profiles then stop applying and services get blocked. Warn on that (opt-in —
on e.g. laptops the public profile is normal):

```
check_firewall "warn=active = 1 and profile = 'Public'" "detail-syntax=${profile} profile is active"
L        cli WARNING: Public profile is active
```

The `active` flags are also available for display and perfdata:

```
check_firewall "detail-syntax=${profile}: enabled=${enabled} active=${active}" top-syntax=${list}
L        cli OK: Domain: enabled=1 active=0, Private: enabled=1 active=0, Public: enabled=1 active=1
```

**Show the default inbound/outbound actions**

```
check_firewall "detail-syntax=${profile}: enabled=${enabled} in=${inbound} out=${outbound}" top-syntax=${list}
L        cli OK: Domain: enabled=1 in=block out=allow, Private: enabled=1 in=block out=allow, Public: enabled=1 in=block out=allow
```

**Show whether the settings are enforced through group policy**

The reported state is always the *effective* one: when the firewall is
configured through group policy (local or AD), the enforced values are shown
and `policy` reads `group policy` for that profile; on an unmanaged machine it
reads `local`:

```
check_firewall "detail-syntax=${profile}: ${enabled} (${policy})" "top-syntax=${status}: ${list}"
L        cli OK: Domain: 1 (local), Private: 1 (local), Public: 1 (local)
```

**On non-Windows platforms**

`check_firewall` models the Windows three-profile firewall and is not
implemented on Linux (whose firewalld/ufw/nftables model differs):

```
check_firewall
L        cli UNKNOWN: check_firewall is not supported on this platform (Windows-only; the Linux firewall model differs)
```



<a id="check_firewall_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                             | Provides                                                                                                            | Privilege        | Notes  |
|----------|----------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------------------|------------------|--------|
| Windows  | Windows Firewall COM `INetFwPolicy2`                                                               | enabled, inbound, outbound (local store) and active (`CurrentProfileTypes`) per profile                             | *not determined* | note 1 |
| Windows  | Registry `HKLM\SOFTWARE\Policies\Microsoft\WindowsFirewall\<Profile>Profile` and `StandardProfile` | Group Policy values (`EnableFirewall`, `DefaultInboundAction`, `DefaultOutboundAction`) overlaid on the local store | none             | note 2 |

1. *Without it:* The check returns UNKNOWN: "Failed to access the Windows firewall policy (INetFwPolicy2)"
2. The policy keys under HKLM are readable by every local user. `StandardProfile` (legacy ADMX) applies to Private and Public. *Without it:* A missing key or value means not configured by policy; the local store value stands

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_firewall_options"></a>
#### Command-line Arguments

=== "Windows"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                         | Default Value                                       |
    |----------------------------------------------------------------------------------------------------------------|-----------------------------------------------------|
    | <a id="check_firewall_filter"></a>[filter](../common-options.md#filter)                                        |                                                     |
    | <a id="check_firewall_warning"></a>[warning](../common-options.md#warning)                                     |                                                     |
    | <a id="check_firewall_warn"></a>[warn](../common-options.md#warn)                                              |                                                     |
    | <a id="check_firewall_critical"></a>[critical](../common-options.md#critical)                                  | enabled = 0                                         |
    | <a id="check_firewall_crit"></a>[crit](../common-options.md#crit)                                              |                                                     |
    | <a id="check_firewall_ok"></a>[ok](../common-options.md#ok)                                                    |                                                     |
    | <a id="check_firewall_debug"></a>[debug](../common-options.md#debug)                                           | false                                               |
    | <a id="check_firewall_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                               |
    | <a id="check_firewall_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                             |
    | <a id="check_firewall_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                     |
    | <a id="check_firewall_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                               |
    | <a id="check_firewall_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                   |
    | <a id="check_firewall_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                          |
    | <a id="check_firewall_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): all %(count) firewall profile(s) enabled |
    | <a id="check_firewall_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No firewall profiles found                          |
    | <a id="check_firewall_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${profile}=${enabled}                               |
    | <a id="check_firewall_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${profile}                                          |
    | <a id="check_firewall_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                     |
    | <a id="check_firewall_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                     |
    | <a id="check_firewall_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                  |
    | <a id="check_firewall_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                     |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                         | Default Value                                       |
    |----------------------------------------------------------------------------------------------------------------|-----------------------------------------------------|
    | <a id="check_firewall_filter"></a>[filter](../common-options.md#filter)                                        |                                                     |
    | <a id="check_firewall_warning"></a>[warning](../common-options.md#warning)                                     |                                                     |
    | <a id="check_firewall_warn"></a>[warn](../common-options.md#warn)                                              |                                                     |
    | <a id="check_firewall_critical"></a>[critical](../common-options.md#critical)                                  | enabled = 0                                         |
    | <a id="check_firewall_crit"></a>[crit](../common-options.md#crit)                                              |                                                     |
    | <a id="check_firewall_ok"></a>[ok](../common-options.md#ok)                                                    |                                                     |
    | <a id="check_firewall_debug"></a>[debug](../common-options.md#debug)                                           | false                                               |
    | <a id="check_firewall_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                               |
    | <a id="check_firewall_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                             |
    | <a id="check_firewall_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                     |
    | <a id="check_firewall_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                               |
    | <a id="check_firewall_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                   |
    | <a id="check_firewall_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                          |
    | <a id="check_firewall_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): all %(count) firewall profile(s) enabled |
    | <a id="check_firewall_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No firewall profiles found                          |
    | <a id="check_firewall_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${profile}=${enabled}                               |
    | <a id="check_firewall_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${profile}                                          |
    | <a id="check_firewall_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                               |
    | <a id="check_firewall_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                     |
    | <a id="check_firewall_c"></a>[c](../common-options.md#c)                                                       |                                                     |
    | <a id="check_firewall_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                     |
    | <a id="check_firewall_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                  |
    | <a id="check_firewall_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                     |
    | <a id="check_firewall_w"></a>[w](../common-options.md#w)                                                       |                                                     |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_firewall_filter_keys"></a>
#### Filter keywords

| Option   | Description                                                                                                                                    |
|----------|------------------------------------------------------------------------------------------------------------------------------------------------|
| active   | True if the profile is currently applied to a connected network (e.g. NLA re-categorising a network to public makes the Public profile active) |
| enabled  | True if the profile's firewall is enabled                                                                                                      |
| inbound  | Default inbound action (allow/block)                                                                                                           |
| outbound | Default outbound action (allow/block)                                                                                                          |
| policy   | Where the profile's settings come from; 'group policy' if any of the reported settings is enforced through group policy, otherwise 'local'     |
| profile  | Firewall profile name (Domain, Private or Public)                                                                                              |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_firewall_rules

*Available on Windows only.*

Check individual Windows firewall rules: assert that specific rules exist and are enabled, and find inbound allow rules that restrict neither address nor port. Windows only.

#### About `check_firewall_rules`

`check_firewall_rules` reports the Windows firewall **rules** — one row per rule
— where [`check_firewall`](#check_firewall) reports only whether each profile is
switched on. It answers the two questions the profile check cannot: is the rule
I depend on still there and enabled, and is there an inbound allow rule that
restricts nothing.

Rules are read through `INetFwPolicy2::Rules`, the same store
`Get-NetFirewallRule` uses, in a single pass across all profiles. No WMI needed.

Options:

| Option | Repeatable | Meaning |
|---|---|---|
| `expect` | yes | A rule that must exist and be enabled, matched on the exact name, case insensitively. |

Windows leaves a scope field empty where the firewall UI shows "Any"; the check
normalises those to `*`, so `local_ports = '*'` matches every unrestricted rule
rather than only some of them.

**Asserting a rule exists.** `expect=` fails whether the rule was deleted or
merely switched off, and says which: *"no rule with this name"* versus *"the rule
exists but is disabled"*. Windows allows several rules to share a name (commonly
one per profile); one **enabled** copy satisfies the expectation, which is how
the firewall itself behaves. Rule names are localized — on a Swedish machine the
RDP rule is `Fjärrskrivbord - användarläge (TCP-In)` — so take the names from the
machine you are checking rather than from an English reference.

**The any-any rule.** `any_any` is deliberately restricted to *inbound allow*
rules: outbound traffic is unrestricted by default on Windows, and a wide
*block* is the opposite of a finding. It is offered as a keyword, not imposed as
a threshold, because a normal Windows client legitimately has a hundred of them
(every packaged app gets one) — alerting by default would be noise. On a curated
server rule set, `filter=any_any = 1` with a `count` threshold is a good bound.

Default thresholds: **critical** when `present = 0`, which only fires when
`expect=` is used; nothing else alerts on its own. The default top syntax lists
only the *problem* rules, because a normal host has several hundred rules and
listing them all would be unreadable; `count` perfdata carries how many rules
matched the filter. empty-state is **OK**. **Windows only.**

**Jump to section:**

* [Sample Commands](#check_firewall_rules_samples)
* [Data sources and privileges](#check_firewall_rules_sources)
* [Command-line Arguments](#check_firewall_rules_options)
* [Filter keywords](#check_firewall_rules_filter_keys)


<a id="check_firewall_rules_samples"></a>
#### Sample Commands

**Check that the rules you depend on are in effect (Windows)**

Without `expect=` the check just inventories the rule set; the default critical
only fires for an expected rule that is not in effect.

```
check_firewall_rules
L        cli OK: 631 rule(s) checked, all as expected|'count'=631;0;0
```

```
check_firewall_rules "expect=Remote Desktop - User Mode (TCP-In)"
L        cli OK: 631 rule(s) checked, all as expected|'count'=631;0;0
```

A rule that was deleted and one that was merely switched off both fail, with
different wording so you know which fix is needed:

```
check_firewall_rules "expect=NSCP no such rule zzz" "expect=Distributed Transaction Coordinator (TCP-in)"
L        cli CRITICAL: NSCP no such rule zzz: not in effect: no rule with this name, Distributed Transaction Coordinator (TCP-in): not in effect: the rule exists but is disabled|'count'=633;0;0
```

Rule names are **localized**: on a Swedish machine the RDP rule above is
`Fjärrskrivbord - användarläge (TCP-In)`. Take the names from the machine you
are checking (`Get-NetFirewallRule | Select DisplayName`), or match on `group`
instead.

**Find inbound allow rules that restrict neither address nor port**

`any_any` is offered as a keyword rather than a default threshold — a normal
Windows client has a hundred of them (every packaged app rule), so alerting on
them out of the box would be pure noise. On a server, where the rule set is
curated, it is a useful thing to bound.

```
check_firewall_rules "filter=any_any = 1" "top-syntax=${count} unrestricted inbound allow rule(s)" "ok-syntax=${count} unrestricted inbound allow rule(s)"
L        cli 120 unrestricted inbound allow rule(s)|'count'=120;0;0
```

To bound how many there may be, threshold on `count` — and give the check a
summary top syntax while you are at it, or the alert will list every rule that
matched the filter:

```
check_firewall_rules "filter=any_any = 1" "warning=count > 5" "top-syntax=${status}: ${count} unrestricted inbound allow rule(s)"
L        cli WARNING: 120 unrestricted inbound allow rule(s)|'count'=120;5;0
```

**Alert on any inbound allow rule that reaches a sensitive port**

```
check_firewall_rules "critical=enabled = 1 and direction = 'in' and action = 'allow' and local_ports like '3389'"
L        cli CRITICAL: Open RDP to the world: in allow tcp port 3389 (unrestricted), all
```

**Inventory what a rule actually does**

An unrestricted address or port field reads `*`, matching what the firewall UI
shows as "Any".

```
check_firewall_rules "filter=name = 'File and Printer Sharing (SMB-In)'" "top-syntax=${list}" "ok-syntax=${list}" "detail-syntax=${name}: ${direction}/${action} proto=${protocol} lports=${local_ports} remote=${remote_addresses} profiles=${profiles}"
L        cli File and Printer Sharing (SMB-In): in/allow proto=tcp lports=445 remote=* profiles=domain,private
```

**Count only what is switched on**

```
check_firewall_rules "filter=enabled = 1" "top-syntax=${count} enabled rules" "ok-syntax=${count} enabled rules"
L        cli 416 enabled rules|'count'=416;0;0
```

**On non-Windows platforms**

```
check_firewall_rules
L        cli UNKNOWN: check_firewall_rules is not supported on this platform (Windows firewall rules only)
```



<a id="check_firewall_rules_sources"></a>
#### Data sources and privileges

| Platform | Source                                                     | Provides                                                                                                                            | Privilege        | Notes  |
|----------|------------------------------------------------------------|-------------------------------------------------------------------------------------------------------------------------------------|------------------|--------|
| Windows  | Windows Firewall COM `INetFwPolicy2::Rules` (`INetFwRule`) | every keyword (name, group, direction, action, enabled, protocol, ports, addresses, application, service, profiles, edge traversal) | *not determined* | note 1 |

1. One pass over the rules of all profiles, the same store `Get-NetFirewallRule` reads. *Without it:* The check returns UNKNOWN: "Failed to access the Windows firewall policy (INetFwPolicy2)", "Failed to read the Windows firewall rule set (INetFwPolicy2::Rules)" or "Failed to enumerate the Windows firewall rules"

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_firewall_rules_options"></a>
#### Command-line Arguments

=== "Windows"

    <a id="check_firewall_rules_expect"></a>


    | Option | Default Value | Description                                                                                                                                                                                                                                                                                        |
    |--------|---------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | expect |               | A rule that must exist and be enabled (repeatable), matched on the exact rule name, case insensitively. The check is CRITICAL when no enabled rule answers for the name - whether it was deleted or merely switched off. Rule names are localized, so take them from the machine you are checking. |




    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                               | Default Value                                        |
    |----------------------------------------------------------------------------------------------------------------------|------------------------------------------------------|
    | <a id="check_firewall_rules_filter"></a>[filter](../common-options.md#filter)                                        |                                                      |
    | <a id="check_firewall_rules_warning"></a>[warning](../common-options.md#warning)                                     |                                                      |
    | <a id="check_firewall_rules_warn"></a>[warn](../common-options.md#warn)                                              |                                                      |
    | <a id="check_firewall_rules_critical"></a>[critical](../common-options.md#critical)                                  | present = 0                                          |
    | <a id="check_firewall_rules_crit"></a>[crit](../common-options.md#crit)                                              |                                                      |
    | <a id="check_firewall_rules_ok"></a>[ok](../common-options.md#ok)                                                    |                                                      |
    | <a id="check_firewall_rules_debug"></a>[debug](../common-options.md#debug)                                           | false                                                |
    | <a id="check_firewall_rules_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                |
    | <a id="check_firewall_rules_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                   |
    | <a id="check_firewall_rules_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                      |
    | <a id="check_firewall_rules_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                |
    | <a id="check_firewall_rules_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                    |
    | <a id="check_firewall_rules_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                           |
    | <a id="check_firewall_rules_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(count) rule(s) checked, all as expected |
    | <a id="check_firewall_rules_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No firewall rules matched                 |
    | <a id="check_firewall_rules_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}: ${state}                                    |
    | <a id="check_firewall_rules_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                              |
    | <a id="check_firewall_rules_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                      |
    | <a id="check_firewall_rules_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                      |
    | <a id="check_firewall_rules_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                   |
    | <a id="check_firewall_rules_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                      |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    <a id="check_firewall_rules_expect"></a>


    | Option | Default Value | Description                                                                                                                                                                                                                                                                                        |
    |--------|---------------|----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | expect |               | A rule that must exist and be enabled (repeatable), matched on the exact rule name, case insensitively. The check is CRITICAL when no enabled rule answers for the name - whether it was deleted or merely switched off. Rule names are localized, so take them from the machine you are checking. |




    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                               | Default Value                                        |
    |----------------------------------------------------------------------------------------------------------------------|------------------------------------------------------|
    | <a id="check_firewall_rules_filter"></a>[filter](../common-options.md#filter)                                        |                                                      |
    | <a id="check_firewall_rules_warning"></a>[warning](../common-options.md#warning)                                     |                                                      |
    | <a id="check_firewall_rules_warn"></a>[warn](../common-options.md#warn)                                              |                                                      |
    | <a id="check_firewall_rules_critical"></a>[critical](../common-options.md#critical)                                  | present = 0                                          |
    | <a id="check_firewall_rules_crit"></a>[crit](../common-options.md#crit)                                              |                                                      |
    | <a id="check_firewall_rules_ok"></a>[ok](../common-options.md#ok)                                                    |                                                      |
    | <a id="check_firewall_rules_debug"></a>[debug](../common-options.md#debug)                                           | false                                                |
    | <a id="check_firewall_rules_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                |
    | <a id="check_firewall_rules_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                   |
    | <a id="check_firewall_rules_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                      |
    | <a id="check_firewall_rules_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                |
    | <a id="check_firewall_rules_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                    |
    | <a id="check_firewall_rules_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${problem_list}                           |
    | <a id="check_firewall_rules_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): %(count) rule(s) checked, all as expected |
    | <a id="check_firewall_rules_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No firewall rules matched                 |
    | <a id="check_firewall_rules_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name}: ${state}                                    |
    | <a id="check_firewall_rules_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                              |
    | <a id="check_firewall_rules_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                |
    | <a id="check_firewall_rules_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                      |
    | <a id="check_firewall_rules_c"></a>[c](../common-options.md#c)                                                       |                                                      |
    | <a id="check_firewall_rules_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                      |
    | <a id="check_firewall_rules_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                   |
    | <a id="check_firewall_rules_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                      |
    | <a id="check_firewall_rules_w"></a>[w](../common-options.md#w)                                                       |                                                      |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_firewall_rules_filter_keys"></a>
#### Filter keywords

| Option           | Description                                                                                                     |
|------------------|-----------------------------------------------------------------------------------------------------------------|
| action           | What the rule does with matching traffic: allow or block                                                        |
| any_any          | True for an enabled inbound allow rule that restricts neither the remote address nor the local port             |
| any_port         | True when the rule covers any local port                                                                        |
| any_remote       | True when the rule accepts traffic from any remote address                                                      |
| application      | Program the rule is bound to (empty when it is not program specific)                                            |
| description      | Rule description                                                                                                |
| direction        | Direction the rule applies to: in or out                                                                        |
| edge_traversal   | True when the rule accepts traffic that has traversed a NAT device                                              |
| enabled          | True when the rule is switched on                                                                               |
| expected         | True when the rule matched one of the expect= names                                                             |
| group            | Rule group, e.g. 'Remote Desktop'; often a resource reference like '@FirewallAPI.dll,-28752' for built-in rules |
| local_addresses  | Local addresses the rule covers ('*' for any)                                                                   |
| local_ports      | Local ports the rule covers ('*' for any)                                                                       |
| name             | Rule name as it appears in the firewall (localized on a localized Windows)                                      |
| present          | True for a real rule; false for an expect= name that no enabled rule satisfies (that is the default critical)   |
| profiles         | Profiles the rule applies to: all, or a comma separated subset of domain, private and public                    |
| protocol         | Protocol: tcp, udp, icmpv4, icmpv6, any, or the raw protocol number (e.g. 41 for IPv6)                          |
| remote_addresses | Remote addresses the rule accepts traffic from ('*' for any)                                                    |
| remote_ports     | Remote ports the rule covers ('*' for any)                                                                      |
| service          | Service the rule is bound to (empty when it is not service specific)                                            |
| state            | One line summary of what the rule does, or why an expected rule is not in effect                                |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_group_members

*Available on Windows only.*

=== "Windows"

    Check local group membership (default Administrators) and alert on members not on an expected allow-list. Windows only.

    #### About `check_group_members`

    `check_group_members` reports the membership of a **local group** (default
    `Administrators`) via `NetLocalGroupGetMembers`, and — given an expected
    allow-list — alerts on **membership drift**: any member that is not on the list.
    This is the standard "who is in the local Administrators group, and did that
    change?" check.

    The check reports one row per member.

    Options:

    | Option      | Description                                                                                 |
    |-------------|---------------------------------------------------------------------------------------------|
    | `group`     | Local group to inspect (default `Administrators`; on Linux the first of `sudo`, `wheel`)     |
    | `expected`  | An allowed member (repeatable), matched against `DOMAIN\name` or the bare name               |

    Default: **CRITICAL** on drift (`expected = 0`). When no `expected=` list is
    given, every member is treated as expected, so the check simply **lists** the
    group's members and is OK. empty-state is **OK**; a group that does not exist is
    reported as an error.

    `expected=` entries match case-insensitively against either the full
    `DOMAIN\name` (e.g. `BUILTIN\Administrators`, `MYPC\localadmin`) or just the
    name (`Administrator`, `Domain Admins`).

    #### On Linux

    On Linux the group is looked up in **`/etc/group`** (the local files only; a
    group that exists only in a directory through NSS is "not found"). Its members
    are the users listed in that entry **plus the accounts in `/etc/passwd` whose
    primary group it is** — membership `getent group` does not show, and an easy
    place to hide an administrator. A user in both places is reported once. Both
    files are world-readable, so no privilege is needed.

    Every line of `/etc/group` that grants the membership is read, as the system
    itself does at logon: a group repeated on a second line, and a line with
    another name but the same GID, both add their members. A line for the group
    that cannot be parsed (too many or too few fields, non-numeric GID) is an
    error rather than a "not found", and the default does not skip past a damaged
    `sudo` line to `wheel`. So is a `/etc/passwd` line that cannot be parsed,
    since it may be an account whose primary group this is.

    Without `group=`, the check inspects the first of **`sudo`** (Debian, Ubuntu)
    and **`wheel`** (RHEL, Fedora, SUSE) that exists; a host with neither returns
    UNKNOWN asking for `group=`. An explicit `group=` that does not exist is an
    error, as on Windows.

    Each member's `member` and `name` are the bare user name and `domain` is empty.
    `sid` is the numeric UID, and `type` is `user` for an account in `/etc/passwd`
    or `unknown` for a listed name that is not one (a directory user, or a stale
    entry left behind by a deleted account). Linux user names are case-sensitive,
    so `expected=` entries match **exactly** there: `expected=root` does not excuse
    a look-alike `Root` account.

    macOS keeps its groups in Directory Services and reports "not supported".

=== "Linux"

    Check local group membership (default Administrators on Windows, sudo or wheel on Linux) and alert on members not on an expected allow-list.

    #### About `check_group_members`

    `check_group_members` reports the membership of a **local group** (default
    `Administrators`) via `NetLocalGroupGetMembers`, and — given an expected
    allow-list — alerts on **membership drift**: any member that is not on the list.
    This is the standard "who is in the local Administrators group, and did that
    change?" check.

    The check reports one row per member.

    Options:

    | Option      | Description                                                                                 |
    |-------------|---------------------------------------------------------------------------------------------|
    | `group`     | Local group to inspect (default `Administrators`; on Linux the first of `sudo`, `wheel`)     |
    | `expected`  | An allowed member (repeatable), matched against `DOMAIN\name` or the bare name               |

    Default: **CRITICAL** on drift (`expected = 0`). When no `expected=` list is
    given, every member is treated as expected, so the check simply **lists** the
    group's members and is OK. empty-state is **OK**; a group that does not exist is
    reported as an error.

    `expected=` entries match case-insensitively against either the full
    `DOMAIN\name` (e.g. `BUILTIN\Administrators`, `MYPC\localadmin`) or just the
    name (`Administrator`, `Domain Admins`).

    #### On Linux

    On Linux the group is looked up in **`/etc/group`** (the local files only; a
    group that exists only in a directory through NSS is "not found"). Its members
    are the users listed in that entry **plus the accounts in `/etc/passwd` whose
    primary group it is** — membership `getent group` does not show, and an easy
    place to hide an administrator. A user in both places is reported once. Both
    files are world-readable, so no privilege is needed.

    Every line of `/etc/group` that grants the membership is read, as the system
    itself does at logon: a group repeated on a second line, and a line with
    another name but the same GID, both add their members. A line for the group
    that cannot be parsed (too many or too few fields, non-numeric GID) is an
    error rather than a "not found", and the default does not skip past a damaged
    `sudo` line to `wheel`. So is a `/etc/passwd` line that cannot be parsed,
    since it may be an account whose primary group this is.

    Without `group=`, the check inspects the first of **`sudo`** (Debian, Ubuntu)
    and **`wheel`** (RHEL, Fedora, SUSE) that exists; a host with neither returns
    UNKNOWN asking for `group=`. An explicit `group=` that does not exist is an
    error, as on Windows.

    Each member's `member` and `name` are the bare user name and `domain` is empty.
    `sid` is the numeric UID, and `type` is `user` for an account in `/etc/passwd`
    or `unknown` for a listed name that is not one (a directory user, or a stale
    entry left behind by a deleted account). Linux user names are case-sensitive,
    so `expected=` entries match **exactly** there: `expected=root` does not excuse
    a look-alike `Root` account.

    macOS keeps its groups in Directory Services and reports "not supported".

**Jump to section:**

* [Sample Commands](#check_group_members_samples)
* [Data sources and privileges](#check_group_members_sources)
* [Command-line Arguments](#check_group_members_options)
* [Filter keywords](#check_group_members_filter_keys)


<a id="check_group_members_samples"></a>
#### Sample Commands

**List the local Administrators group (no allow-list → just enumerate):**

```
check_group_members
OK: MYPC\Administrator (user), MYPC\localadmin (user), PRICER\Domain Admins (group)
```

**Alert if the Administrators group contains anyone unexpected (drift detection):**

```
check_group_members expected=Administrator "expected=Domain Admins" expected=localadmin
OK: All 3 member(s) are on the expected list.
```

**Drift detected — an unexpected member is present:**

```
check_group_members expected=Administrator "expected=Domain Admins"
CRITICAL: MYPC\intern (user)
```

**Check a different group:**

```
check_group_members group="Remote Desktop Users" expected=helpdesk
OK: All 1 member(s) are on the expected list.
```

**Alert if a group should have no direct user members (only groups):**

```
check_group_members group=Administrators "crit=type = 'user'"
OK: All 2 member(s) are on the expected list.
```

**List members with their type and SID:**

```
check_group_members "top-syntax=%(status): %(list)" "detail-syntax=%(member) [%(type)] %(sid)"
OK: MYPC\Administrator [user] S-1-5-21-...-500, PRICER\Domain Admins [group] S-1-5-21-...-512
```

**A group that does not exist is reported as an error:**

```
check_group_members group=NoSuchGroup
UNKNOWN: Local group not found: NoSuchGroup
```

**Over NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_group_members --argument "expected=Administrator" --argument "expected=Domain Admins"
OK: All 2 member(s) are on the expected list.
```

**Linux: list the default administrators group (`sudo` here)**

```
check_group_members
OK: ubuntu (user)|'ubuntu_expected'=1;;0 'count'=1
```

**Linux: drift detection — names match exactly**

```
check_group_members expected=ubuntu
OK: ubuntu (user)|'ubuntu_expected'=1;;0 'count'=1
```

```
check_group_members expected=Ubuntu
CRITICAL: ubuntu (user)|'ubuntu_expected'=0;;0 'count'=1
```

**Linux: primary-group members count**

`root` is listed in the `root` group through its primary gid alone (its
`/etc/group` member list is empty):

```
check_group_members group=root "top-syntax=%(status): %(list)" "detail-syntax=%(member) [%(type)] uid=%(sid)"
OK: root [user] uid=0|'root_expected'=1;;0 'count'=1
```

**Linux: a group that does not exist (UNKNOWN)**

```
check_group_members group=NSCP_NoSuchGroup_zzz
Local group not found: NSCP_NoSuchGroup_zzz
```



<a id="check_group_members_sources"></a>
#### Data sources and privileges

| Platform | Source                              | Provides                                                                                        | Privilege | Notes  |
|----------|-------------------------------------|-------------------------------------------------------------------------------------------------|-----------|--------|
| Windows  | `NetLocalGroupGetMembers` (level 2) | member (DOMAIN\name), domain, name, type (SID usage) and sid                                    | none      | note 1 |
| Linux    | /etc/group and /etc/passwd          | listed members of the group plus the accounts whose primary group it is; sid is the numeric UID | none      | note 2 |

1. Any authenticated user may read local group membership on a workstation or member server; on a domain controller access follows the directory ACLs. The default group= is the English name `Administrators`, so a localized Windows (e.g. Swedish `Administratörer`) needs group= set explicitly. *Without it:* UNKNOWN "Local group not found: &lt;group&gt;", or "Failed to read members of local group '&lt;group&gt;' (status N)"
2. Both files are world-readable. Local files only; a group known only through NSS is "not found". Without group= the first of sudo and wheel that exists is used. *Without it:* UNKNOWN when the group does not exist, when neither default group exists ("pass group=&lt;name&gt;"), or when a relevant line cannot be parsed

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_group_members_options"></a>
#### Command-line Arguments

=== "Windows"

    <a id="check_group_members_group"></a>
    <a id="check_group_members_expected"></a>



    | Option   | Default Value | Description                                                                                                                                                            |
    |----------|---------------|------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | group    |               | Local group to inspect (default: Administrators)                                                                                                                       |
    | expected |               | An allowed member (repeatable), matched against 'DOMAIN\name' or the bare name. Any member NOT on this list is CRITICAL. When omitted, all members are listed instead. |




    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                              | Default Value                                               |
    |---------------------------------------------------------------------------------------------------------------------|-------------------------------------------------------------|
    | <a id="check_group_members_filter"></a>[filter](../common-options.md#filter)                                        |                                                             |
    | <a id="check_group_members_warning"></a>[warning](../common-options.md#warning)                                     |                                                             |
    | <a id="check_group_members_warn"></a>[warn](../common-options.md#warn)                                              |                                                             |
    | <a id="check_group_members_critical"></a>[critical](../common-options.md#critical)                                  | expected = 0                                                |
    | <a id="check_group_members_crit"></a>[crit](../common-options.md#crit)                                              |                                                             |
    | <a id="check_group_members_ok"></a>[ok](../common-options.md#ok)                                                    |                                                             |
    | <a id="check_group_members_debug"></a>[debug](../common-options.md#debug)                                           | false                                                       |
    | <a id="check_group_members_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                       |
    | <a id="check_group_members_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                          |
    | <a id="check_group_members_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                             |
    | <a id="check_group_members_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                       |
    | <a id="check_group_members_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                           |
    | <a id="check_group_members_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                          |
    | <a id="check_group_members_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) member(s) are on the expected list. |
    | <a id="check_group_members_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): Group is empty                                   |
    | <a id="check_group_members_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${member} (${type})                                         |
    | <a id="check_group_members_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${member}                                                   |
    | <a id="check_group_members_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                             |
    | <a id="check_group_members_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                             |
    | <a id="check_group_members_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                          |
    | <a id="check_group_members_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                             |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    <a id="check_group_members_group"></a>
    <a id="check_group_members_expected"></a>



    | Option   | Default Value | Description                                                                                                                                                                                                              |
    |----------|---------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | group    |               | Local group to inspect (default: Administrators on Windows; on Linux the first of sudo and wheel that exists)                                                                                                            |
    | expected |               | An allowed member (repeatable), matched against 'DOMAIN\name' or the bare name (case-insensitively on Windows, exactly on Linux). Any member NOT on this list is CRITICAL. When omitted, all members are listed instead. |




    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                              | Default Value                                               |
    |---------------------------------------------------------------------------------------------------------------------|-------------------------------------------------------------|
    | <a id="check_group_members_filter"></a>[filter](../common-options.md#filter)                                        |                                                             |
    | <a id="check_group_members_warning"></a>[warning](../common-options.md#warning)                                     |                                                             |
    | <a id="check_group_members_warn"></a>[warn](../common-options.md#warn)                                              |                                                             |
    | <a id="check_group_members_critical"></a>[critical](../common-options.md#critical)                                  | expected = 0                                                |
    | <a id="check_group_members_crit"></a>[crit](../common-options.md#crit)                                              |                                                             |
    | <a id="check_group_members_ok"></a>[ok](../common-options.md#ok)                                                    |                                                             |
    | <a id="check_group_members_debug"></a>[debug](../common-options.md#debug)                                           | false                                                       |
    | <a id="check_group_members_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                       |
    | <a id="check_group_members_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                          |
    | <a id="check_group_members_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                             |
    | <a id="check_group_members_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                       |
    | <a id="check_group_members_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                           |
    | <a id="check_group_members_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                          |
    | <a id="check_group_members_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) member(s) are on the expected list. |
    | <a id="check_group_members_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): Group is empty                                   |
    | <a id="check_group_members_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${member} (${type})                                         |
    | <a id="check_group_members_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${member}                                                   |
    | <a id="check_group_members_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                       |
    | <a id="check_group_members_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                             |
    | <a id="check_group_members_c"></a>[c](../common-options.md#c)                                                       |                                                             |
    | <a id="check_group_members_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                             |
    | <a id="check_group_members_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                          |
    | <a id="check_group_members_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                             |
    | <a id="check_group_members_w"></a>[w](../common-options.md#w)                                                       |                                                             |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_group_members_filter_keys"></a>
#### Filter keywords

=== "Windows"

    | Option   | Description                                                              |
    |----------|--------------------------------------------------------------------------|
    | domain   | Member domain component (BUILTIN, machine, AD domain, ...)               |
    | expected | True if the member is on the expected= allow-list (or no list was given) |
    | group    | The local group being checked                                            |
    | member   | Member as 'DOMAIN\name'                                                  |
    | name     | Member name component                                                    |
    | sid      | Member SID                                                               |
    | type     | Member type: user, group, wellknown, alias, deleted, unknown             |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

=== "Linux"

    | Option   | Description                                                                                                                                                                                      |
    |----------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | domain   | Member domain component (BUILTIN, machine, AD domain, ...); empty on Linux                                                                                                                       |
    | expected | True if the member is on the expected= allow-list (or no list was given)                                                                                                                         |
    | group    | The local group being checked                                                                                                                                                                    |
    | member   | Member as 'DOMAIN\name' (Windows) or the bare user name (Linux)                                                                                                                                  |
    | name     | Member name component                                                                                                                                                                            |
    | sid      | Member SID; on Linux the numeric UID, empty for a listed name with no /etc/passwd entry                                                                                                          |
    | type     | Member type: user, group, wellknown, alias, deleted, unknown. On Linux 'user' for an account in /etc/passwd and 'unknown' for a listed name that is not one (a directory user, or a stale entry) |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_local_accounts

*Available on Windows only.*

=== "Windows"

    Check local user account hygiene: enabled/disabled, locked, password-required/expires, built-in admin/guest. Windows only.

    #### About `check_local_accounts`

    `check_local_accounts` reports **local user account hygiene** — the findings
    security baselines care about — from `Win32_UserAccount` (`LocalAccount=TRUE`).
    It produces one row per local account so you can express your own policy with
    filter expressions.

    Defaults: **WARNING** if the built-in Guest account is enabled
    (`enabled = 1 and is_builtin_guest = 1`), **CRITICAL** if an enabled account
    requires no password (`enabled = 1 and password_required = 0`). Both are
    low-false-positive on a hardened host. empty-state is **OK**.

    Build stricter policies from the keywords, e.g. a password that never expires on
    an enabled account (`enabled = 1 and password_expires = 0`), the built-in
    Administrator being enabled (`is_builtin_admin = 1 and enabled = 1`), or
    locked-out accounts (`locked = 1`). `LocalAccount=TRUE` scopes the query to the
    local SAM, so domain accounts are never enumerated.

    #### On Linux

    On Linux the accounts are the entries of **`/etc/passwd`** — the local files
    only. Accounts that exist only in a directory (LDAP, sssd, winbind through NSS)
    are not enumerated, just as `LocalAccount=TRUE` leaves domain accounts out on
    Windows. Each entry is joined with its **`/etc/shadow`** entry for the password
    and expiry state. The Windows keywords keep their meaning:

    - `name` is the login name; `sid` is the numeric UID (Linux has no SIDs).
    - `disabled` is 1 when the account has **expired**: the expiry date in
      `/etc/shadow` is today or earlier, or the password expired longer ago than
      the inactivity period allows (maximum age plus inactive days since the last
      change). PAM then refuses every logon, SSH keys included, which is what a
      disabled Windows account means. `enabled` is its inverse.
    - `locked` is 1 when the password field starts with `!` (`passwd -l`,
      `usermod -L`, or an account whose password was never set). A locked password
      stops password logons only; an SSH key still works, so a locked account stays
      `enabled`.
    - `password_required` is 0 **only for an empty password field** — an account
      anyone can log on to without a password, in `/etc/shadow` or directly in
      `/etc/passwd`. The `*` and `!` fields of the dozens of system accounts on a
      stock Debian or RHEL host match no password at all, so they count as
      required and the default critical (`enabled = 1 and password_required = 0`)
      does not fire on them.
    - `password_expires` is 1 when a maximum password age below 99999 days is set.
    - `is_builtin_admin` is root (UID 0 named `root`). There is no built-in guest
      account, so `is_builtin_guest` is always 0 and the default warning never
      fires on Linux.

    Linux adds `uid`, `gid`, `home` and `shell`; `interactive` (0 for the
    `nologin`, `false`, `true`, `sync`, `shutdown` and `halt` shells, so
    `interactive = 1` keeps the accounts someone can actually log on to);
    `is_extra_uid0` for a UID 0 account other than root — a second superuser;
    `password_state` (`set` for any crypt hash, `empty`, `locked`, `none` for
    `*`-style fields, or `unknown`); and `password_changed` / `password_age` from the last-change date
    in `/etc/shadow` (day resolution; `unknown` when it is not recorded or a change
    is forced at next logon). These are `unknown` (or empty) on Windows. The check
    never reads out or prints a password hash: only its classification is kept.

    #### When `/etc/shadow` cannot be read

    `/etc/shadow` is readable only by root (and, on Debian, the `shadow` group),
    and the packaged agent runs as the unprivileged `nsclient` user. Rather than
    pass the default thresholds on values it could not see, the check then returns
    **UNKNOWN**: `Cannot read /etc/shadow: Permission denied - password and expiry
    state is unknown; ...`. Either give the agent read access (on Debian, add
    `nsclient` to the `shadow` group; on RHEL the file is mode 0000, so only root
    can read it) or pass `allow-unreadable-shadow` to accept the gap. With it, the
    shadow-derived keywords (`enabled`, `disabled`, `locked`, `password_required`,
    `password_expires`, `password_state`, `password_changed`, `password_age`) are
    `unknown`, while the `/etc/passwd` keywords (`uid`, `shell`, `interactive`,
    `is_extra_uid0`, ...) still work. An account whose password field is in
    `/etc/passwd` itself rather than `x` (or `##name` / `*NP*`, which defer to
    shadow as well) needs no shadow access at all.

    No comparison on an `unknown` value is true: `password_required = 0`,
    `password_required != 1` and `password_required < 1` all stay false. The
    filter has only true and false, though, so a **negated** rule turns that
    around: `crit=not password_required = 1` does match an unknown account. Write
    thresholds on these keywords as positive comparisons.

    #### When the files do not add up

    The check reads the files the way the system does, and says so when it
    cannot, instead of answering for whatever is left:

    - A `/etc/passwd` line needs only its first four fields, so `toor::0:0` is
      listed (and is a passwordless second root). A line that still cannot be
      parsed makes the check **UNKNOWN**, naming the line number: it may be an
      account the system honours.
    - A shadowed account with **no entry in `/etc/shadow`, or one that cannot be
      parsed**, has a password state nobody read. The check returns **UNKNOWN**
      (`No entry for account 'bob' in /etc/shadow - password and expiry state is
      unknown; ...`) just as for an unreadable file, and `allow-unreadable-shadow`
      accepts that gap too. `pwck` reports and repairs both.

    macOS keeps its accounts in Directory Services and reports "not supported".

=== "Linux"

    Check local user account hygiene: enabled/disabled, locked, password-required/expires, built-in admin/guest (Windows local SAM; Linux /etc/passwd and /etc/shadow).

    #### About `check_local_accounts`

    `check_local_accounts` reports **local user account hygiene** — the findings
    security baselines care about — from `Win32_UserAccount` (`LocalAccount=TRUE`).
    It produces one row per local account so you can express your own policy with
    filter expressions.

    Defaults: **WARNING** if the built-in Guest account is enabled
    (`enabled = 1 and is_builtin_guest = 1`), **CRITICAL** if an enabled account
    requires no password (`enabled = 1 and password_required = 0`). Both are
    low-false-positive on a hardened host. empty-state is **OK**.

    Build stricter policies from the keywords, e.g. a password that never expires on
    an enabled account (`enabled = 1 and password_expires = 0`), the built-in
    Administrator being enabled (`is_builtin_admin = 1 and enabled = 1`), or
    locked-out accounts (`locked = 1`). `LocalAccount=TRUE` scopes the query to the
    local SAM, so domain accounts are never enumerated.

    #### On Linux

    On Linux the accounts are the entries of **`/etc/passwd`** — the local files
    only. Accounts that exist only in a directory (LDAP, sssd, winbind through NSS)
    are not enumerated, just as `LocalAccount=TRUE` leaves domain accounts out on
    Windows. Each entry is joined with its **`/etc/shadow`** entry for the password
    and expiry state. The Windows keywords keep their meaning:

    - `name` is the login name; `sid` is the numeric UID (Linux has no SIDs).
    - `disabled` is 1 when the account has **expired**: the expiry date in
      `/etc/shadow` is today or earlier, or the password expired longer ago than
      the inactivity period allows (maximum age plus inactive days since the last
      change). PAM then refuses every logon, SSH keys included, which is what a
      disabled Windows account means. `enabled` is its inverse.
    - `locked` is 1 when the password field starts with `!` (`passwd -l`,
      `usermod -L`, or an account whose password was never set). A locked password
      stops password logons only; an SSH key still works, so a locked account stays
      `enabled`.
    - `password_required` is 0 **only for an empty password field** — an account
      anyone can log on to without a password, in `/etc/shadow` or directly in
      `/etc/passwd`. The `*` and `!` fields of the dozens of system accounts on a
      stock Debian or RHEL host match no password at all, so they count as
      required and the default critical (`enabled = 1 and password_required = 0`)
      does not fire on them.
    - `password_expires` is 1 when a maximum password age below 99999 days is set.
    - `is_builtin_admin` is root (UID 0 named `root`). There is no built-in guest
      account, so `is_builtin_guest` is always 0 and the default warning never
      fires on Linux.

    Linux adds `uid`, `gid`, `home` and `shell`; `interactive` (0 for the
    `nologin`, `false`, `true`, `sync`, `shutdown` and `halt` shells, so
    `interactive = 1` keeps the accounts someone can actually log on to);
    `is_extra_uid0` for a UID 0 account other than root — a second superuser;
    `password_state` (`set` for any crypt hash, `empty`, `locked`, `none` for
    `*`-style fields, or `unknown`); and `password_changed` / `password_age` from the last-change date
    in `/etc/shadow` (day resolution; `unknown` when it is not recorded or a change
    is forced at next logon). These are `unknown` (or empty) on Windows. The check
    never reads out or prints a password hash: only its classification is kept.

    #### When `/etc/shadow` cannot be read

    `/etc/shadow` is readable only by root (and, on Debian, the `shadow` group),
    and the packaged agent runs as the unprivileged `nsclient` user. Rather than
    pass the default thresholds on values it could not see, the check then returns
    **UNKNOWN**: `Cannot read /etc/shadow: Permission denied - password and expiry
    state is unknown; ...`. Either give the agent read access (on Debian, add
    `nsclient` to the `shadow` group; on RHEL the file is mode 0000, so only root
    can read it) or pass `allow-unreadable-shadow` to accept the gap. With it, the
    shadow-derived keywords (`enabled`, `disabled`, `locked`, `password_required`,
    `password_expires`, `password_state`, `password_changed`, `password_age`) are
    `unknown`, while the `/etc/passwd` keywords (`uid`, `shell`, `interactive`,
    `is_extra_uid0`, ...) still work. An account whose password field is in
    `/etc/passwd` itself rather than `x` (or `##name` / `*NP*`, which defer to
    shadow as well) needs no shadow access at all.

    No comparison on an `unknown` value is true: `password_required = 0`,
    `password_required != 1` and `password_required < 1` all stay false. The
    filter has only true and false, though, so a **negated** rule turns that
    around: `crit=not password_required = 1` does match an unknown account. Write
    thresholds on these keywords as positive comparisons.

    #### When the files do not add up

    The check reads the files the way the system does, and says so when it
    cannot, instead of answering for whatever is left:

    - A `/etc/passwd` line needs only its first four fields, so `toor::0:0` is
      listed (and is a passwordless second root). A line that still cannot be
      parsed makes the check **UNKNOWN**, naming the line number: it may be an
      account the system honours.
    - A shadowed account with **no entry in `/etc/shadow`, or one that cannot be
      parsed**, has a password state nobody read. The check returns **UNKNOWN**
      (`No entry for account 'bob' in /etc/shadow - password and expiry state is
      unknown; ...`) just as for an unreadable file, and `allow-unreadable-shadow`
      accepts that gap too. `pwck` reports and repairs both.

    macOS keeps its accounts in Directory Services and reports "not supported".

**Jump to section:**

* [Sample Commands](#check_local_accounts_samples)
* [Data sources and privileges](#check_local_accounts_sources)
* [Command-line Arguments](#check_local_accounts_options)
* [Filter keywords](#check_local_accounts_filter_keys)


<a id="check_local_accounts_samples"></a>
#### Sample Commands

**Default hygiene check:**

```
check_local_accounts
OK: All 5 local account(s) ok.
```

**A finding — an enabled account with no password required (default CRITICAL):**

```
check_local_accounts
CRITICAL: kiosk (enabled=1, pw_req=0, pw_exp=0, locked=0)
```

**Alert if the built-in Administrator account is enabled (hardening baseline):**

```
check_local_accounts "crit=is_builtin_admin = 1 and enabled = 1"
OK: All 5 local account(s) ok.
```

**Alert on enabled accounts whose password never expires:**

```
check_local_accounts "warn=enabled = 1 and password_expires = 0"
WARNING: svc_backup (enabled=1, pw_req=1, pw_exp=0, locked=0)
```

**Report locked-out accounts:**

```
check_local_accounts "filter=locked = 1" "warn=count > 0" "empty-state=ok"
OK: No local accounts found
```

**List every local account with its flags:**

```
check_local_accounts "warn=none" "crit=none" "top-syntax=%(status): %(list)" "detail-syntax=%(name) enabled=%(enabled) pw_req=%(password_required) pw_exp=%(password_expires)"
OK: Administrator enabled=0 pw_req=1 pw_exp=0, Guest enabled=0 pw_req=0 pw_exp=0, ...
```

**Over NRPE:**

```
check_nscp_client --host 192.168.56.103 --command check_local_accounts --argument "crit=enabled = 1 and password_required = 0"
OK: All 5 local account(s) ok.
```

**Linux: the accounts that can log on interactively**

The default thresholds apply; the system accounts with `nologin` shells and
`*` / `!` password fields are filtered out here, and would be OK anyway:

```
check_local_accounts "filter=interactive = 1"
OK: root (enabled=1, pw_req=1, pw_exp=0, locked=0), claude (enabled=1, pw_req=1, pw_exp=0, locked=1), ubuntu (enabled=1, pw_req=1, pw_exp=0, locked=1), postgres (enabled=1, pw_req=1, pw_exp=0, locked=1)|'root_enabled'=1;1;1 'root_is_builtin_guest'=0;1 'root_password_required'=1;;0 'claude_enabled'=1;1;1 'claude_is_builtin_guest'=0;1 'claude_password_required'=1;;0 'ubuntu_enabled'=1;1;1 'ubuntu_is_builtin_guest'=0;1 'ubuntu_password_required'=1;;0 'postgres_enabled'=1;1;1 'postgres_is_builtin_guest'=0;1 'postgres_password_required'=1;;0 'count'=4
```

**Linux: inventory with the POSIX keywords**

```
check_local_accounts "filter=interactive = 1" "top-syntax=%(status): %(list)" "detail-syntax=%(name) uid=%(uid) shell=%(shell) pw=%(password_state)" "crit=none" "warn=none"
OK: root uid=0 shell=/bin/bash pw=none, claude uid=999 shell=/bin/bash pw=locked, ubuntu uid=1000 shell=/bin/bash pw=locked, postgres uid=102 shell=/bin/bash pw=locked|'count'=4
```

**Linux: a second superuser (UID 0 other than root)**

```
check_local_accounts "crit=is_extra_uid0 = 1" "filter=uid = 0"
OK: root (enabled=1, pw_req=1, pw_exp=0, locked=0)|'root_enabled'=1;1 'root_is_builtin_guest'=0;1 'root_is_extra_uid0'=0;;1 'count'=1
```

**Linux: password age**

`password_age` takes durations; `password_state = 'set'` limits the rule to
accounts that actually have a password:

```
check_local_accounts "filter=interactive = 1" "warn=password_state = 'set' and password_age > 90d" "crit=password_state = 'empty'"
OK: root (enabled=1, pw_req=1, pw_exp=0, locked=0), claude (enabled=1, pw_req=1, pw_exp=0, locked=1), ubuntu (enabled=1, pw_req=1, pw_exp=0, locked=1), postgres (enabled=1, pw_req=1, pw_exp=0, locked=1)|'root_password_age'=382842s;7776000 'claude_password_age'=382842s;7776000 'ubuntu_password_age'=382842s;7776000 'postgres_password_age'=382842s;7776000 'count'=4
```

**Linux: the agent cannot read `/etc/shadow`**

Run as an unprivileged user, the default check refuses to report OK on
password state it could not see (UNKNOWN):

```
check_local_accounts
Cannot read /etc/shadow: Permission denied - password and expiry state is unknown; run the agent with read access to it or pass allow-unreadable-shadow
```

Accepting the gap keeps the `/etc/passwd` keywords usable; the shadow-derived
ones render `unknown`:

```
check_local_accounts allow-unreadable-shadow=true "filter=uid = 0 or interactive = 1"
OK: root (enabled=unknown, pw_req=unknown, pw_exp=unknown, locked=unknown), claude (enabled=unknown, pw_req=unknown, pw_exp=unknown, locked=unknown), ubuntu (enabled=unknown, pw_req=unknown, pw_exp=unknown, locked=unknown), postgres (enabled=unknown, pw_req=unknown, pw_exp=unknown, locked=unknown)|'root_is_builtin_guest'=0;1 'claude_is_builtin_guest'=0;1 'ubuntu_is_builtin_guest'=0;1 'postgres_is_builtin_guest'=0;1 'count'=4
```



<a id="check_local_accounts_sources"></a>
#### Data sources and privileges

| Platform | Source                                                     | Provides                                                                                                                                           | Privilege        | Notes  |
|----------|------------------------------------------------------------|----------------------------------------------------------------------------------------------------------------------------------------------------|------------------|--------|
| Windows  | WMI `root\CIMV2` `Win32_UserAccount` (`LocalAccount=TRUE`) | name, sid (and the RID-based built-in admin/guest flags), disabled, locked, password_expires, password_required                                    | *not determined* | note 1 |
| Linux    | /etc/passwd                                                | name, sid / uid, gid, home, shell, interactive, is_builtin_admin, is_extra_uid0, and the password state of accounts whose hash is in passwd itself | none             | note 2 |
| Linux    | /etc/shadow                                                | password_state, enabled / disabled, locked, password_required, password_expires, password_changed, password_age                                    | elevated         | note 3 |

1. Local SAM accounts only; domain accounts are not enumerated. An unreadable flag defaults to 0, and password_required to 1, so it never fakes a passwordless finding. *Without it:* The check returns UNKNOWN: "Failed to query local user accounts: ..."
2. Local files only; accounts known only through NSS (LDAP, sssd, winbind) are not enumerated. *Without it:* An unreadable file, or any line that cannot be parsed, makes the check UNKNOWN (naming the line numbers)
3. Readable by root only (mode 0000 on RHEL); on Debian membership of the shadow group (root:shadow 0640) also suffices. The packaged agent runs as the unprivileged nsclient user. Hashes are classified, never kept or printed. *Without it:* UNKNOWN "Cannot read /etc/shadow: Permission denied - password and expiry state is unknown; ...". With allow-unreadable-shadow=true the accounts are reported with the shadow-derived keywords unknown.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_local_accounts_options"></a>
#### Command-line Arguments

=== "Windows"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                               | Default Value                                                                                           |
    |----------------------------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------|
    | <a id="check_local_accounts_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                                         |
    | <a id="check_local_accounts_warning"></a>[warning](../common-options.md#warning)                                     | enabled = 1 and is_builtin_guest = 1                                                                    |
    | <a id="check_local_accounts_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                         |
    | <a id="check_local_accounts_critical"></a>[critical](../common-options.md#critical)                                  | enabled = 1 and password_required = 0                                                                   |
    | <a id="check_local_accounts_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                         |
    | <a id="check_local_accounts_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                         |
    | <a id="check_local_accounts_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                                   |
    | <a id="check_local_accounts_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                                   |
    | <a id="check_local_accounts_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                                                                      |
    | <a id="check_local_accounts_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                         |
    | <a id="check_local_accounts_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                                   |
    | <a id="check_local_accounts_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                       |
    | <a id="check_local_accounts_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                                      |
    | <a id="check_local_accounts_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) local account(s) ok.                                                            |
    | <a id="check_local_accounts_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No local accounts found                                                                      |
    | <a id="check_local_accounts_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name} (enabled=${enabled}, pw_req=${password_required}, pw_exp=${password_expires}, locked=${locked}) |
    | <a id="check_local_accounts_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                                                                                 |
    | <a id="check_local_accounts_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                         |
    | <a id="check_local_accounts_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                         |
    | <a id="check_local_accounts_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                      |
    | <a id="check_local_accounts_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                         |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"


    | Option                                                                   | Default Value | Description                                                                                                                                                                                                                                                                                                                                                                                                                                                     |
    |--------------------------------------------------------------------------|---------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | [allow-unreadable-shadow](#check_local_accounts_allow-unreadable-shadow) | false         | Linux: report the accounts even when /etc/shadow cannot be read (the agent is not root) or has no usable entry for an account. The password and expiry keywords (enabled, disabled, locked, password_required, password_expires, password_*) of those accounts are then 'unknown' and no comparison on them is true - so a negated rule (not password_required = 1) does match them. Without it, such an account makes the check UNKNOWN. No effect on Windows. |



    <h5 id="check_local_accounts_allow-unreadable-shadow">allow-unreadable-shadow:</h5>

    Linux: report the accounts even when /etc/shadow cannot be read (the agent is not root) or has no usable entry for an account. The password and expiry keywords (enabled, disabled, locked, password_required, password_expires, password_*) of those accounts are then 'unknown' and no comparison on them is true - so a negated rule (not password_required = 1) does match them. Without it, such an account makes the check UNKNOWN. No effect on Windows.

    *Default Value:* `false`


    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                               | Default Value                                                                                           |
    |----------------------------------------------------------------------------------------------------------------------|---------------------------------------------------------------------------------------------------------|
    | <a id="check_local_accounts_filter"></a>[filter](../common-options.md#filter)                                        |                                                                                                         |
    | <a id="check_local_accounts_warning"></a>[warning](../common-options.md#warning)                                     | enabled = 1 and is_builtin_guest = 1                                                                    |
    | <a id="check_local_accounts_warn"></a>[warn](../common-options.md#warn)                                              |                                                                                                         |
    | <a id="check_local_accounts_critical"></a>[critical](../common-options.md#critical)                                  | enabled = 1 and password_required = 0                                                                   |
    | <a id="check_local_accounts_crit"></a>[crit](../common-options.md#crit)                                              |                                                                                                         |
    | <a id="check_local_accounts_ok"></a>[ok](../common-options.md#ok)                                                    |                                                                                                         |
    | <a id="check_local_accounts_debug"></a>[debug](../common-options.md#debug)                                           | false                                                                                                   |
    | <a id="check_local_accounts_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                                                                   |
    | <a id="check_local_accounts_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                                                                                      |
    | <a id="check_local_accounts_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                                                                         |
    | <a id="check_local_accounts_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                                                                   |
    | <a id="check_local_accounts_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                                                                       |
    | <a id="check_local_accounts_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                                                                      |
    | <a id="check_local_accounts_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | %(status): All %(count) local account(s) ok.                                                            |
    | <a id="check_local_accounts_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | %(status): No local accounts found                                                                      |
    | <a id="check_local_accounts_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${name} (enabled=${enabled}, pw_req=${password_required}, pw_exp=${password_expires}, locked=${locked}) |
    | <a id="check_local_accounts_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${name}                                                                                                 |
    | <a id="check_local_accounts_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                                                                   |
    | <a id="check_local_accounts_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                                                                         |
    | <a id="check_local_accounts_c"></a>[c](../common-options.md#c)                                                       |                                                                                                         |
    | <a id="check_local_accounts_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                                                                         |
    | <a id="check_local_accounts_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                                                                      |
    | <a id="check_local_accounts_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                                                                         |
    | <a id="check_local_accounts_w"></a>[w](../common-options.md#w)                                                       |                                                                                                         |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_local_accounts_filter_keys"></a>
#### Filter keywords

=== "Windows"

    | Option            | Description                                                      |
    |-------------------|------------------------------------------------------------------|
    | disabled          | True if the account is disabled                                  |
    | enabled           | True if the account is enabled (convenience inverse of disabled) |
    | is_builtin_admin  | True for the built-in Administrator account (RID 500)            |
    | is_builtin_guest  | True for the built-in Guest account (RID 501)                    |
    | locked            | True if the account is locked out                                |
    | name              | Account name                                                     |
    | password_expires  | True if the password is set to expire                            |
    | password_required | True if a password is required to log on                         |
    | sid               | Account SID                                                      |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

=== "Linux"

    | Option            | Description                                                                                                                                                                                                                                                     |
    |-------------------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | disabled          | True if the account is disabled (Linux: the account expiry date in /etc/shadow has passed, or the password expired longer ago than its inactivity period allows)                                                                                                |
    | enabled           | True if the account is enabled (convenience inverse of disabled)                                                                                                                                                                                                |
    | gid               | Primary group id (Linux; 'unknown' on Windows)                                                                                                                                                                                                                  |
    | home              | Home directory (Linux; empty on Windows)                                                                                                                                                                                                                        |
    | interactive       | True if the login shell can run an interactive session, i.e. is not nologin, false, true, sync, shutdown or halt (Linux; 'unknown' on Windows)                                                                                                                  |
    | is_builtin_admin  | True for the built-in administrator: RID 500 on Windows, root (UID 0) on Linux                                                                                                                                                                                  |
    | is_builtin_guest  | True for the built-in Guest account (RID 501); always false on Linux                                                                                                                                                                                            |
    | is_extra_uid0     | True for a UID 0 account other than root, i.e. a second superuser (Linux)                                                                                                                                                                                       |
    | locked            | True if the account is locked out (Linux: the password is locked, its field starts with '!' - which also covers accounts whose password was never set)                                                                                                          |
    | name              | Account name                                                                                                                                                                                                                                                    |
    | password_age      | Seconds since the password was last changed (Linux); threshold with durations, e.g. password_age > 90d                                                                                                                                                          |
    | password_changed  | When the password was last changed, as epoch seconds (Linux, day resolution); compare with a relative date such as password_changed < -90d. 'unknown' when not recorded, when a change is forced at next logon, or on Windows                                   |
    | password_expires  | True if the password is set to expire (Linux: a maximum password age below 99999 days)                                                                                                                                                                          |
    | password_required | True if a password is required to log on (Linux: false only for an empty password field; '*' and '!' accounts cannot log on with a password at all, so they count as required)                                                                                  |
    | password_state    | What the password field allows (Linux): set (a password hash), empty (no password: passwordless logon), locked (starts with '!'), none ('*' or another value no password matches), unknown (/etc/shadow unreadable, or no usable entry in it). Empty on Windows |
    | shell             | Login shell (Linux; empty on Windows)                                                                                                                                                                                                                           |
    | sid               | Account SID (Windows); the numeric UID on Linux, which has no SIDs                                                                                                                                                                                              |
    | uid               | Numeric user id (Linux; 'unknown' on Windows)                                                                                                                                                                                                                   |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_nla

*Available on Windows only.*

Check the Network Location Awareness profile (public/private/domain) per network. Windows only.

#### About `check_nla`

`check_nla` reports the **Network Location Awareness** profile of each network
the machine knows about (the same classification Windows uses to pick a firewall
profile), via the COM `INetworkListManager` interface. It is a security-posture
check: confirm a domain-joined machine is on the `domain` category and not
accidentally treating a network as `private`/`public`.

There is no default threshold — assert the expected posture, e.g.
`crit=connected = 1 and category != 'domain'`. **Windows only**; on other
platforms it returns UNKNOWN with a clear message (Linux has no equivalent
network-profile concept).

**Jump to section:**

* [Sample Commands](#check_nla_samples)
* [Data sources and privileges](#check_nla_sources)
* [Command-line Arguments](#check_nla_options)
* [Filter keywords](#check_nla_filter_keys)


<a id="check_nla_samples"></a>
#### Sample Commands

**Assert the active network is the domain profile (Windows)**

`check_nla` reports each network's Location Awareness category. There is no
default threshold — assert the posture you expect:

```
check_nla "crit=connected = 1 and category != 'domain'" "detail-syntax=${network}=${category}"
L        cli OK: all networks ok
```

**Alert if any connected network is classified Public**

```
check_nla "crit=connected = 1 and category = 'public'"
L        cli CRITICAL: Wi-Fi=public
```

**List every known network and its category**

```
check_nla "top-syntax=${list}" "detail-syntax=${network}: ${category} (connected=${connected})"
L        cli OK: Corp.example.com: domain (connected=1), Café-WiFi: public (connected=0)
```

**On non-Windows platforms**

```
check_nla
L        cli UNKNOWN: check_nla is not supported on this platform (Windows Network Location Awareness only)
```



<a id="check_nla_sources"></a>
#### Data sources and privileges

| Platform | Source                                                         | Provides                                                               | Privilege        | Notes  |
|----------|----------------------------------------------------------------|------------------------------------------------------------------------|------------------|--------|
| Windows  | Network List Manager COM `INetworkListManager` (`GetNetworks`) | network name, category (public / private / domain) and connected state | *not determined* | note 1 |

1. *Without it:* The check returns UNKNOWN: "Failed to access the Network List Manager (INetworkListManager)"

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_nla_options"></a>
#### Command-line Arguments

=== "Windows"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                    | Default Value              |
    |-----------------------------------------------------------------------------------------------------------|----------------------------|
    | <a id="check_nla_filter"></a>[filter](../common-options.md#filter)                                        |                            |
    | <a id="check_nla_warning"></a>[warning](../common-options.md#warning)                                     |                            |
    | <a id="check_nla_warn"></a>[warn](../common-options.md#warn)                                              |                            |
    | <a id="check_nla_critical"></a>[critical](../common-options.md#critical)                                  |                            |
    | <a id="check_nla_crit"></a>[crit](../common-options.md#crit)                                              |                            |
    | <a id="check_nla_ok"></a>[ok](../common-options.md#ok)                                                    |                            |
    | <a id="check_nla_debug"></a>[debug](../common-options.md#debug)                                           | false                      |
    | <a id="check_nla_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                      |
    | <a id="check_nla_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                         |
    | <a id="check_nla_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                            |
    | <a id="check_nla_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                      |
    | <a id="check_nla_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                          |
    | <a id="check_nla_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}         |
    | <a id="check_nla_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | ${status}: all networks ok |
    | <a id="check_nla_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No networks found          |
    | <a id="check_nla_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${network}=${category}     |
    | <a id="check_nla_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${network}                 |
    | <a id="check_nla_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                            |
    | <a id="check_nla_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                            |
    | <a id="check_nla_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                         |
    | <a id="check_nla_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                            |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                    | Default Value              |
    |-----------------------------------------------------------------------------------------------------------|----------------------------|
    | <a id="check_nla_filter"></a>[filter](../common-options.md#filter)                                        |                            |
    | <a id="check_nla_warning"></a>[warning](../common-options.md#warning)                                     |                            |
    | <a id="check_nla_warn"></a>[warn](../common-options.md#warn)                                              |                            |
    | <a id="check_nla_critical"></a>[critical](../common-options.md#critical)                                  |                            |
    | <a id="check_nla_crit"></a>[crit](../common-options.md#crit)                                              |                            |
    | <a id="check_nla_ok"></a>[ok](../common-options.md#ok)                                                    |                            |
    | <a id="check_nla_debug"></a>[debug](../common-options.md#debug)                                           | false                      |
    | <a id="check_nla_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                      |
    | <a id="check_nla_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                         |
    | <a id="check_nla_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                            |
    | <a id="check_nla_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                      |
    | <a id="check_nla_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                          |
    | <a id="check_nla_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}         |
    | <a id="check_nla_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | ${status}: all networks ok |
    | <a id="check_nla_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No networks found          |
    | <a id="check_nla_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${network}=${category}     |
    | <a id="check_nla_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${network}                 |
    | <a id="check_nla_show-query"></a>[show-query](../common-options.md#show-query)                            | false                      |
    | <a id="check_nla_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                            |
    | <a id="check_nla_c"></a>[c](../common-options.md#c)                                                       |                            |
    | <a id="check_nla_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                            |
    | <a id="check_nla_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                         |
    | <a id="check_nla_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                            |
    | <a id="check_nla_w"></a>[w](../common-options.md#w)                                                       |                            |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_nla_filter_keys"></a>
#### Filter keywords

| Option    | Description                                 |
|-----------|---------------------------------------------|
| category  | Network category: public, private or domain |
| connected | True if the network is currently connected  |
| network   | Network name                                |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_secureboot

*Available on Windows only.*

=== "Windows"

    Check whether UEFI Secure Boot is enabled. Windows only.

    #### About `check_secureboot`

    `check_secureboot` reports whether **UEFI Secure Boot** is enabled, read from the
    registry value
    `HKLM\SYSTEM\CurrentControlSet\Control\SecureBoot\State\UEFISecureBootEnabled`
    (the same source `Confirm-SecureBootUEFI` uses). It returns a single result.

    Default threshold: **critical** if `enabled = 0`. On legacy-BIOS machines the
    value is absent, so both `enabled` and `supported` are 0 — use `supported` to
    tell "off" apart from "not applicable" on mixed fleets.

    #### On Linux

    On Linux the check reads the UEFI global variable
    `SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c` from efivarfs
    (`/sys/firmware/efi/efivars`; the file is 4 attribute bytes followed by the
    value byte), falling back to the older `/sys/firmware/efi/vars/.../data`
    interface. Both are world-readable, so the agent needs no privilege. The same
    row comes back as on Windows:

    - **No `/sys/firmware/efi`** — the host did not boot through UEFI: a legacy
      BIOS boot, `supported=0 enabled=0`, exactly as on Windows. A container that
      masks `/sys/firmware` (Docker does by default) looks the same; run the agent
      on the host to see the firmware.
    - **The variable is present** — `supported=1`, `enabled=1` when its value is 1
      and `enabled=0` when it is 0.
    - **EFI variables are readable but there is no `SecureBoot` variable** —
      UEFI firmware without Secure Boot support: `supported=0 enabled=0`.
    - **The variables cannot be read** (efivarfs is not mounted on
      `/sys/firmware/efi/efivars`, a permission or I/O error) **or the variable is
      not a Secure Boot state** (truncated, longer than its one byte, or a value
      other than 0 and 1) — the check returns **UNKNOWN** with the reason and the
      file it read, rather than reporting a guessed "disabled".

    `setup_mode` reports the `SetupMode` variable: 1 when no Platform Key is
    enrolled, so Secure Boot is not enforced and keys can be enrolled without
    authentication. It is `unknown` on Windows (not read there), on legacy BIOS
    boots and when the firmware does not expose it or exposes something that is
    not a 0/1 byte, and `unknown` never satisfies
    a numeric threshold.

    macOS has no UEFI variable interface and reports "not supported".

=== "Linux"

    Check whether UEFI Secure Boot is enabled (Windows registry; Linux UEFI variables under /sys/firmware/efi).

    #### About `check_secureboot`

    `check_secureboot` reports whether **UEFI Secure Boot** is enabled, read from the
    registry value
    `HKLM\SYSTEM\CurrentControlSet\Control\SecureBoot\State\UEFISecureBootEnabled`
    (the same source `Confirm-SecureBootUEFI` uses). It returns a single result.

    Default threshold: **critical** if `enabled = 0`. On legacy-BIOS machines the
    value is absent, so both `enabled` and `supported` are 0 — use `supported` to
    tell "off" apart from "not applicable" on mixed fleets.

    #### On Linux

    On Linux the check reads the UEFI global variable
    `SecureBoot-8be4df61-93ca-11d2-aa0d-00e098032b8c` from efivarfs
    (`/sys/firmware/efi/efivars`; the file is 4 attribute bytes followed by the
    value byte), falling back to the older `/sys/firmware/efi/vars/.../data`
    interface. Both are world-readable, so the agent needs no privilege. The same
    row comes back as on Windows:

    - **No `/sys/firmware/efi`** — the host did not boot through UEFI: a legacy
      BIOS boot, `supported=0 enabled=0`, exactly as on Windows. A container that
      masks `/sys/firmware` (Docker does by default) looks the same; run the agent
      on the host to see the firmware.
    - **The variable is present** — `supported=1`, `enabled=1` when its value is 1
      and `enabled=0` when it is 0.
    - **EFI variables are readable but there is no `SecureBoot` variable** —
      UEFI firmware without Secure Boot support: `supported=0 enabled=0`.
    - **The variables cannot be read** (efivarfs is not mounted on
      `/sys/firmware/efi/efivars`, a permission or I/O error) **or the variable is
      not a Secure Boot state** (truncated, longer than its one byte, or a value
      other than 0 and 1) — the check returns **UNKNOWN** with the reason and the
      file it read, rather than reporting a guessed "disabled".

    `setup_mode` reports the `SetupMode` variable: 1 when no Platform Key is
    enrolled, so Secure Boot is not enforced and keys can be enrolled without
    authentication. It is `unknown` on Windows (not read there), on legacy BIOS
    boots and when the firmware does not expose it or exposes something that is
    not a 0/1 byte, and `unknown` never satisfies
    a numeric threshold.

    macOS has no UEFI variable interface and reports "not supported".

**Jump to section:**

* [Sample Commands](#check_secureboot_samples)
* [Data sources and privileges](#check_secureboot_sources)
* [Command-line Arguments](#check_secureboot_options)
* [Filter keywords](#check_secureboot_filter_keys)


<a id="check_secureboot_samples"></a>
#### Sample Commands

**Check that UEFI Secure Boot is enabled (Windows)**

The default is critical if Secure Boot is not enabled.

```
check_secureboot
L        cli OK: secure boot is enabled
```

```
check_secureboot
L        cli CRITICAL: secure boot enabled=0 supported=1
```

**Distinguish "disabled" from "not supported" (legacy BIOS)**

`supported` is 0 when the platform does not expose a Secure Boot state (legacy
BIOS boot). Treat that as WARNING rather than CRITICAL if you monitor mixed
fleets:

```
check_secureboot "warn=supported = 0" "crit=supported = 1 and enabled = 0"
L        cli WARNING: secure boot enabled=0 supported=0
```

**Linux: a legacy BIOS boot (or a container without `/sys/firmware`)**

With no `/sys/firmware/efi` the host has no Secure Boot to enable, so the
default critical trips; exempt it with `supported`, as on Windows:

```
check_secureboot
CRITICAL: secure boot enabled=0 supported=0|'secureboot_enabled'=0;;0
```

```
check_secureboot "warn=supported = 0" "crit=supported = 1 and enabled = 0"
WARNING: secure boot enabled=0 supported=0|'secureboot_enabled'=0;;0 'secureboot_supported'=0;0;1
```

**Linux: alert on firmware left in Setup Mode**

`setup_mode` is read from the UEFI `SetupMode` variable; it is `unknown` where
it cannot be known (here a BIOS boot, and always on Windows):

```
check_secureboot "crit=setup_mode = 1" "detail-syntax=enabled=${enabled} supported=${supported} setup_mode=${setup_mode}"
OK: enabled=0 supported=0 setup_mode=unknown
```

**On macOS**

There is no Darwin reader yet: the check returns UNKNOWN with
`check_secureboot is not supported on this platform (Windows and Linux UEFI only)`.



<a id="check_secureboot_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                                                                                                          | Provides                       | Privilege        | Requires                                                                                     | Notes  |
|----------|-----------------------------------------------------------------------------------------------------------------------------------------------------------------|--------------------------------|------------------|----------------------------------------------------------------------------------------------|--------|
| Windows  | Registry `HKLM\SYSTEM\CurrentControlSet\Control\SecureBoot\State` `UEFISecureBootEnabled`                                                                       | supported, enabled             | *not determined* |                                                                                              | note 1 |
| Linux    | UEFI variables `SecureBoot` and `SetupMode` in efivarfs (`/sys/firmware/efi/efivars`), falling back to legacy sysfs `/sys/firmware/efi/vars/<name>-<guid>/data` | supported, enabled, setup_mode | none             | efivarfs mounted on /sys/firmware/efi/efivars (or the legacy sysfs interface) on a UEFI boot | note 2 |

1. setup_mode is not read on Windows and stays unknown. *Without it:* A missing or non-DWORD value is read as legacy BIOS: supported = 0, enabled = 0
2. These two variables are world-readable. A container that masks /sys/firmware sees no UEFI and reports a legacy BIOS boot. *Without it:* No /sys/firmware/efi: supported = 0, enabled = 0 (legacy BIOS). An empty efivars directory, a read error or a malformed variable: UNKNOWN naming the file and the reason, never a guessed "disabled"

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_secureboot_options"></a>
#### Command-line Arguments

=== "Windows"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                           | Default Value                                         |
    |------------------------------------------------------------------------------------------------------------------|-------------------------------------------------------|
    | <a id="check_secureboot_filter"></a>[filter](../common-options.md#filter)                                        |                                                       |
    | <a id="check_secureboot_warning"></a>[warning](../common-options.md#warning)                                     |                                                       |
    | <a id="check_secureboot_warn"></a>[warn](../common-options.md#warn)                                              |                                                       |
    | <a id="check_secureboot_critical"></a>[critical](../common-options.md#critical)                                  | enabled = 0                                           |
    | <a id="check_secureboot_crit"></a>[crit](../common-options.md#crit)                                              |                                                       |
    | <a id="check_secureboot_ok"></a>[ok](../common-options.md#ok)                                                    |                                                       |
    | <a id="check_secureboot_debug"></a>[debug](../common-options.md#debug)                                           | false                                                 |
    | <a id="check_secureboot_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                 |
    | <a id="check_secureboot_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                               |
    | <a id="check_secureboot_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                       |
    | <a id="check_secureboot_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                 |
    | <a id="check_secureboot_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                     |
    | <a id="check_secureboot_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                    |
    | <a id="check_secureboot_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | ${status}: secure boot is enabled                     |
    | <a id="check_secureboot_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No Secure Boot state                                  |
    | <a id="check_secureboot_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | secure boot enabled=${enabled} supported=${supported} |
    | <a id="check_secureboot_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | secureboot                                            |
    | <a id="check_secureboot_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                       |
    | <a id="check_secureboot_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                       |
    | <a id="check_secureboot_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                    |
    | <a id="check_secureboot_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                       |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                           | Default Value                                         |
    |------------------------------------------------------------------------------------------------------------------|-------------------------------------------------------|
    | <a id="check_secureboot_filter"></a>[filter](../common-options.md#filter)                                        |                                                       |
    | <a id="check_secureboot_warning"></a>[warning](../common-options.md#warning)                                     |                                                       |
    | <a id="check_secureboot_warn"></a>[warn](../common-options.md#warn)                                              |                                                       |
    | <a id="check_secureboot_critical"></a>[critical](../common-options.md#critical)                                  | enabled = 0                                           |
    | <a id="check_secureboot_crit"></a>[crit](../common-options.md#crit)                                              |                                                       |
    | <a id="check_secureboot_ok"></a>[ok](../common-options.md#ok)                                                    |                                                       |
    | <a id="check_secureboot_debug"></a>[debug](../common-options.md#debug)                                           | false                                                 |
    | <a id="check_secureboot_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                                 |
    | <a id="check_secureboot_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | unknown                                               |
    | <a id="check_secureboot_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                       |
    | <a id="check_secureboot_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                                 |
    | <a id="check_secureboot_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                                     |
    | <a id="check_secureboot_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${list}                                    |
    | <a id="check_secureboot_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | ${status}: secure boot is enabled                     |
    | <a id="check_secureboot_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No Secure Boot state                                  |
    | <a id="check_secureboot_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | secure boot enabled=${enabled} supported=${supported} |
    | <a id="check_secureboot_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | secureboot                                            |
    | <a id="check_secureboot_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                                 |
    | <a id="check_secureboot_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                       |
    | <a id="check_secureboot_c"></a>[c](../common-options.md#c)                                                       |                                                       |
    | <a id="check_secureboot_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                       |
    | <a id="check_secureboot_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                                    |
    | <a id="check_secureboot_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                       |
    | <a id="check_secureboot_w"></a>[w](../common-options.md#w)                                                       |                                                       |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_secureboot_filter_keys"></a>
#### Filter keywords

=== "Windows"

    | Option    | Description                                                                         |
    |-----------|-------------------------------------------------------------------------------------|
    | enabled   | True if UEFI Secure Boot is enabled                                                 |
    | supported | True if the platform reports a Secure Boot state (UEFI); false on legacy BIOS boots |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

=== "Linux"

    | Option     | Description                                                                                                                                                                                                                                            |
    |------------|--------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------------|
    | enabled    | True if UEFI Secure Boot is enabled                                                                                                                                                                                                                    |
    | setup_mode | True if the UEFI firmware is in Setup Mode (no Platform Key enrolled: Secure Boot is not enforced and keys can be enrolled without authentication). Read on Linux; 'unknown' on Windows, on legacy BIOS boots and when the firmware does not expose it |
    | supported  | True if the platform reports a Secure Boot state (UEFI); false on legacy BIOS boots                                                                                                                                                                    |

    This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

### check_users

Check the count and detail of logged-on / RDP sessions (Windows and Linux).

#### About `check_users`

`check_users` reports the interactive logon sessions on the host — count and
per-session detail. It works on **both platforms**:

* **Windows** — via the Remote Desktop Services (WTS) API, so it distinguishes
  console from RDP and active from disconnected sessions (no WMI needed).
* **Linux** — via the utmp database (the same source as `who`); network logins
  (ssh) carry the remote host in `client`.

The built-in `count` summary variable holds the number of matching sessions.

There is **no default threshold** — this is a count/inventory check, so supply
your own, e.g. `crit=count > 10` or `crit=session_state = 'disconnected'`.
Sessions with no user (services, the RDP listener) are not counted.

**Jump to section:**

* [Sample Commands](#check_users_samples)
* [Data sources and privileges](#check_users_sources)
* [Command-line Arguments](#check_users_options)
* [Filter keywords](#check_users_filter_keys)


<a id="check_users_samples"></a>
#### Sample Commands

**Count the logged-on users**

```
check_users
L        cli OK: 2 user(s) logged on: mickem, root
```

**Alert when too many sessions are open**

`count` is a built-in summary variable.

```
check_users "warn=count > 5" "crit=count > 10"
L        cli OK: 2 user(s) logged on: mickem, root
```

**Alert on any interactive session (e.g. a locked-down server)**

```
check_users "crit=count > 0"
L        cli CRITICAL: 2 user(s) logged on: mickem, root
```

**Only count RDP / remote sessions**

```
check_users "filter=session_type = 'rdp'" "crit=count > 0"
```

On Linux, network logins (ssh) have `session_type = 'remote'`:

```
check_users "filter=session_type = 'remote'" "detail-syntax=${user}@${client}" "top-syntax=${list}"
L        cli OK: mickem@10.0.0.5
```

**Alert on a disconnected-but-open RDP session (Windows)**

```
check_users "crit=session_state = 'disconnected'" "detail-syntax=${user} (${session_state})"
```



<a id="check_users_sources"></a>
#### Data sources and privileges

| Platform | Source                                                                               | Provides                                                                                     | Privilege        | Notes  |
|----------|--------------------------------------------------------------------------------------|----------------------------------------------------------------------------------------------|------------------|--------|
| Windows  | Remote Desktop Services API (`WTSEnumerateSessionsW`, `WTSQuerySessionInformationW`) | user, client, session_state, and session_type from the client protocol (console / rdp / ica) | *not determined* | note 1 |
| Linux    | utmp database via `getutxent()` (`/var/run/utmp`, the source of `who`)               | user and client (remote host); every entry is active, console or remote                      | none             | note 2 |
| macOS    | utmpx database via `getutxent()` (the source of `who`)                               | user and client (remote host); every entry is active, console or remote                      | *not determined* | note 3 |

1. Sessions without a user name (services, the RDP listener) are skipped. *Without it:* The check returns UNKNOWN: "Failed to enumerate terminal sessions (WTSEnumerateSessions)"
2. Only `USER_PROCESS` entries are counted. The utmp file is world-readable.
3. Same reader as Linux (`check_users_unix.cpp`); only `USER_PROCESS` entries are counted.

*Privilege* is what the account the NSClient++ agent runs as needs, not the caller of the check: *elevated* means Administrator or LocalSystem on Windows and root on Linux and macOS. *Not determined* means nobody has worked it out yet - not that none is needed. See also [all checks by privilege](../data-sources.md).


<a id="check_users_options"></a>
#### Command-line Arguments

=== "Windows"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                      | Default Value                                  |
    |-------------------------------------------------------------------------------------------------------------|------------------------------------------------|
    | <a id="check_users_filter"></a>[filter](../common-options.md#filter)                                        |                                                |
    | <a id="check_users_warning"></a>[warning](../common-options.md#warning)                                     |                                                |
    | <a id="check_users_warn"></a>[warn](../common-options.md#warn)                                              |                                                |
    | <a id="check_users_critical"></a>[critical](../common-options.md#critical)                                  |                                                |
    | <a id="check_users_crit"></a>[crit](../common-options.md#crit)                                              |                                                |
    | <a id="check_users_ok"></a>[ok](../common-options.md#ok)                                                    |                                                |
    | <a id="check_users_debug"></a>[debug](../common-options.md#debug)                                           | false                                          |
    | <a id="check_users_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                          |
    | <a id="check_users_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                             |
    | <a id="check_users_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                |
    | <a id="check_users_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                          |
    | <a id="check_users_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                              |
    | <a id="check_users_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${count} user(s) logged on: ${list} |
    | <a id="check_users_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | ${status}: ${count} user(s) logged on          |
    | <a id="check_users_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No users logged on                             |
    | <a id="check_users_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${user}                                        |
    | <a id="check_users_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${user}                                        |
    | <a id="check_users_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                |
    | <a id="check_users_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                |
    | <a id="check_users_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                             |
    | <a id="check_users_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.

=== "Linux"

    **Common options:**

    These options are shared by all filter based commands and are described on the [common options](../common-options.md#common-options) page; the default values below are specific to this command.


    | Option                                                                                                      | Default Value                                  |
    |-------------------------------------------------------------------------------------------------------------|------------------------------------------------|
    | <a id="check_users_filter"></a>[filter](../common-options.md#filter)                                        |                                                |
    | <a id="check_users_warning"></a>[warning](../common-options.md#warning)                                     |                                                |
    | <a id="check_users_warn"></a>[warn](../common-options.md#warn)                                              |                                                |
    | <a id="check_users_critical"></a>[critical](../common-options.md#critical)                                  |                                                |
    | <a id="check_users_crit"></a>[crit](../common-options.md#crit)                                              |                                                |
    | <a id="check_users_ok"></a>[ok](../common-options.md#ok)                                                    |                                                |
    | <a id="check_users_debug"></a>[debug](../common-options.md#debug)                                           | false                                          |
    | <a id="check_users_show-all"></a>[show-all](../common-options.md#show-all)                                  | false                                          |
    | <a id="check_users_empty-state"></a>[empty-state](../common-options.md#empty-state)                         | ok                                             |
    | <a id="check_users_perf-config"></a>[perf-config](../common-options.md#perf-config)                         |                                                |
    | <a id="check_users_escape-html"></a>[escape-html](../common-options.md#escape-html)                         | false                                          |
    | <a id="check_users_list-separator"></a>[list-separator](../common-options.md#list-separator)                | ,                                              |
    | <a id="check_users_top-syntax"></a>[top-syntax](../common-options.md#top-syntax)                            | ${status}: ${count} user(s) logged on: ${list} |
    | <a id="check_users_ok-syntax"></a>[ok-syntax](../common-options.md#ok-syntax)                               | ${status}: ${count} user(s) logged on          |
    | <a id="check_users_empty-syntax"></a>[empty-syntax](../common-options.md#empty-syntax)                      | No users logged on                             |
    | <a id="check_users_detail-syntax"></a>[detail-syntax](../common-options.md#detail-syntax)                   | ${user}                                        |
    | <a id="check_users_perf-syntax"></a>[perf-syntax](../common-options.md#perf-syntax)                         | ${user}                                        |
    | <a id="check_users_show-query"></a>[show-query](../common-options.md#show-query)                            | false                                          |
    | <a id="check_users_byte-unit"></a>[byte-unit](../common-options.md#byte-unit)                               |                                                |
    | <a id="check_users_c"></a>[c](../common-options.md#c)                                                       |                                                |
    | <a id="check_users_decimal-separator"></a>[decimal-separator](../common-options.md#decimal-separator)       |                                                |
    | <a id="check_users_decimals"></a>[decimals](../common-options.md#decimals)                                  | -1                                             |
    | <a id="check_users_thousands-separator"></a>[thousands-separator](../common-options.md#thousands-separator) |                                                |
    | <a id="check_users_w"></a>[w](../common-options.md#w)                                                       |                                                |


    This command also accepts the standard [help options](../common-options.md#standard-options): help, help-pb, show-default, help-short.


<a id="check_users_filter_keys"></a>
#### Filter keywords

| Option        | Description                                                                          |
|---------------|--------------------------------------------------------------------------------------|
| client        | Client name (Windows) or remote host (Linux); empty for the local console            |
| session_state | Session state: active, disconnected, connected, ... (Linux logins are always active) |
| session_type  | Session type: console, rdp, remote, ica, ...                                         |
| user          | The account name of the logged-on user                                               |

This command also supports the [common filter keywords](../common-options.md#common-filter-keywords): count, total, ok_count, warn_count, crit_count, problem_count, list, ok_list, warn_list, crit_list, problem_list, detail_list, sep, status.

## Configuration

| Path / Section                                | Description      |
|-----------------------------------------------|------------------|
| [/settings/security](#/settings/security)     |                  |
| [/settings/security/files](#predefined-paths) | PREDEFINED PATHS |


### /settings/security <a id="/settings/security"></a>

*Available on Linux only.*




| Key                              | Default Value | Description      |
|----------------------------------|---------------|------------------|
| [allowed files](#allowed-paths)  |               | ALLOWED PATHS    |
| [file access](#file-access-mode) | any           | FILE ACCESS MODE |


```ini
# 
[/settings/security]
file access=any
```

#### ALLOWED PATHS <a id="/settings/security/allowed files"></a>

Comma separated list of paths check_file_security may inspect when 'file access' is set to allowed.
An entry naming a directory (or a path which does not exist yet) allows it and everything beneath it at any depth; an entry naming an existing file is that single file; an entry containing * or ? is a wildcard matched against the whole path, where * and ? do not cross a directory separator and ** does. Paths are resolved (\`..\` is flattened and symbolic links and junctions are followed) before they are matched, so a link planted inside an allowed directory does not widen it.


| Key            | Description                               |
|----------------|-------------------------------------------|
| Path:          | [/settings/security](#/settings/security) |
| Key:           | allowed files                             |
| Default value: | _N/A_                                     |


**Sample:**

```
[/settings/security]
# ALLOWED PATHS
allowed files=
```

#### FILE ACCESS MODE <a id="/settings/security/file access"></a>

Which paths a caller may ask check_file_security to inspect: any (the default - any path the caller names), allowed (only paths matching 'allowed files') or predefined (only names defined in the [/settings/security/files] section).
The check does not return file contents, but it reports the owner, permissions, size and timestamps of a path and, with max-depth, lists whole directory trees, so on a host where callers may pass arguments (NRPE with 'allow arguments', or the REST API) this decides how much of the filesystem the check can describe. A restricted mode covers service= as well: the program a service runs has to be allowed like any other path. check_certificate is not affected. See the 'Restricting what a check may read' section of the documentation.


| Key            | Description                               |
|----------------|-------------------------------------------|
| Path:          | [/settings/security](#/settings/security) |
| Key:           | file access                               |
| Default value: | `any`                                     |


**Sample:**

```
[/settings/security]
# FILE ACCESS MODE
file access=any
```

### PREDEFINED PATHS <a id="/settings/security/files"></a>

*Available on Linux only.*


Files and folders check_file_security may inspect by name, as <name> = <path>.
A name defined here can be used as path=<name> (or file=<name>) in any access mode, and is the only thing accepted when 'file access' is set to predefined.



```ini
# Files and folders check_file_security may inspect by name, as <name> = <path>.
[/settings/security/files]
```
