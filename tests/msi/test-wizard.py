"""Installs, changes, repairs and removes NSClient++ through the wizard.

test-install.py covers silent installs. The wizard takes other paths through
the same package: its pages run the custom actions which a silent install runs
from the execute sequence, and Change, Repair and Remove show none of those
pages. Repair once rewrote every program file as a settings file that way.
"""
from argparse import ArgumentParser
from ctypes import WinDLL, byref, c_uint, create_unicode_buffer
from glob import glob
from hashlib import sha256
from os import environ, makedirs, path, walk
from subprocess import run

from helpers import ensure_uninstalled, install, print_install_log, read_and_remove_bom
from wizard import Wizard, WizardError

parser = ArgumentParser(description="Run NSClient++ installer wizard tests.")
parser.add_argument('--path', '-p', help='Path to the installer MSI files', default='installers/installer-NSCP')
args = parser.parse_args()

msi_files = glob(path.join(args.path, '*.msi'))
if not msi_files:
    print(f"! No MSI files found in {args.path}", flush=True)
    exit(1)
msi_file = path.abspath(msi_files[0])
target_folder = path.join('c:\\', 'Program Files (x86)' if 'Win32' in msi_file else 'Program Files', 'NSClient++')
print(f"* Using MSI file: {msi_file}", flush=True)

ALLOWED_HOST = '192.0.2.17'


def check(condition, message):
    if not condition:
        raise WizardError(message)


def service_state():
    """RUNNING, STOPPED, ... or None when the service is not installed."""
    result = run(['sc.exe', 'query', 'nscp'], capture_output=True, text=True)
    for line in result.stdout.splitlines():
        if 'STATE' in line:
            return line.split()[3]
    return None


def snapshot():
    """What the installer put there, by content. The agent writes the rest."""
    files = {}
    for root, dirs, names in walk(target_folder):
        if root == target_folder:
            dirs[:] = [name for name in dirs if name in ('modules', 'scripts', 'web', 'licenses')]
        for name in names:
            file = path.join(root, name)
            with open(file, 'rb') as f:
                files[path.relpath(file, target_folder)] = sha256(f.read()).hexdigest()
    return files


def check_untouched(before):
    after = snapshot()
    damaged = sorted(name for name in before if after.get(name) != before[name])
    check(not damaged, f"{len(damaged)} files changed or are gone: {', '.join(damaged[:10])}")
    check(service_state() == 'RUNNING', f"the service is {service_state()}")
    print(f"- All {len(before)} files are as they were and the service is running.", flush=True)


def sequence_of(action):
    """Where the package runs `action`, or None if it does not have it."""
    msi = WinDLL('msi')
    database, view, record = c_uint(), c_uint(), c_uint()
    check(msi.MsiOpenDatabaseW(msi_file, None, byref(database)) == 0, "cannot open the package")
    try:
        query = f"SELECT `Sequence` FROM `InstallExecuteSequence` WHERE `Action`='{action}'"
        check(msi.MsiDatabaseOpenViewW(database, query, byref(view)) == 0, "cannot query the package")
        check(msi.MsiViewExecute(view, 0) == 0, "cannot query the package")
        if msi.MsiViewFetch(view, byref(record)) != 0:
            return None
        return msi.MsiRecordGetInteger(record, 1)
    finally:
        for handle in (record, view, database):
            if handle.value:
                msi.MsiCloseHandle(handle)


def test_runtime_check_order():
    # A machine without the Visual C++ runtime is what Remove failed on, and
    # the CI runners have one. REMOVE is not ALL for the wizard's Remove until
    # InstallValidate has run, so the order is what has to hold.
    runtime_check = sequence_of('VCRuntimeMissing')
    if runtime_check is None:
        print("- This package has no runtime check.", flush=True)
        return
    check(sequence_of('InstallValidate') < sequence_of('DetectVCRedist') < runtime_check,
          "the Visual C++ runtime check runs before InstallValidate")


def test_install():
    with Wizard(msi_file, 'log.txt') as wizard:
        wizard.click('Next')
        wizard.expect('Select Monitoring Tool')
        wizard.click('Next')
        wizard.expect('Choose Setup Type')
        wizard.click('Typical')
        wizard.expect('Modules to load:')
        wizard.fill(0, ALLOWED_HOST)
        wizard.click('Next')
        wizard.expect('Ready to install')
        wizard.click('Back')
        wizard.expect('Modules to load:')
        wizard.click('Next')
        wizard.expect('Ready to install')
        wizard.click('Install')
        wizard.finish('Completed the')
    config = read_and_remove_bom(path.join(target_folder, 'nsclient.ini'))
    check(f'allowed hosts = {ALLOWED_HOST}' in config, "the allowed host is not in nsclient.ini")
    check(service_state() == 'RUNNING', f"the service is {service_state()}")


def change():
    with Wizard(msi_file, 'log.txt') as wizard:
        wizard.click('Next')
        wizard.expect('Change, repair, or remove')
        wizard.click('Change')
        wizard.expect('Custom Setup')
        wizard.click('Next')
        wizard.expect('Ready to change')
        wizard.click('Change')
        wizard.finish('Completed the')


def repair():
    with Wizard(msi_file, 'log.txt') as wizard:
        wizard.click('Next')
        wizard.expect('Change, repair, or remove')
        wizard.click('Repair')
        wizard.expect('Ready to repair')
        wizard.click('Repair')
        wizard.finish('Completed the')


def test_change():
    before = snapshot()
    change()
    check_untouched(before)


def test_repair():
    before = snapshot()
    repair()
    check_untouched(before)


def test_remove():
    with Wizard(msi_file, 'log.txt') as wizard:
        wizard.click('Next')
        wizard.expect('Change, repair, or remove')
        wizard.click('Remove')
        wizard.expect('Ready to remove')
        wizard.click('Remove')
        wizard.finish('Completed the')
    check(not path.exists(path.join(target_folder, 'nscp.exe')), "nscp.exe is still there")
    check(service_state() is None, f"the service is still installed ({service_state()})")


def test_modern_layout():
    # The shared folder holds no program files here, so the wizard reported
    # success while it emptied what is in there: keys, certificates, the
    # operator's scripts and the identity of a host enrolled with a fleet server.
    install(msi_file, target_folder, ["msiexec.exe", "/i", "$MSI-FILE", "/qn", "/l*", "log.txt", "LAYOUT=modern"])
    shared_folder = path.join(environ.get('ProgramData', r'c:\ProgramData'), 'NSClient++')
    planted = {
        path.join(shared_folder, 'security', 'operator.pem'): '-----BEGIN CERTIFICATE-----\nMIIBszCCAVmg==\n-----END CERTIFICATE-----\n',
        path.join(shared_folder, 'security', 'operator.json'): '{"cert_pem": "MIIBszCCAVmg==", "server_url": "https://fleet.test"}',
        path.join(shared_folder, 'scripts', 'operator.bat'): '@echo OK\n',
    }
    for file, content in planted.items():
        makedirs(path.dirname(file), exist_ok=True)
        with open(file, 'w') as f:
            f.write(content)
    before = snapshot()
    for step in (change, repair):
        step()
        for file, content in planted.items():
            with open(file, errors='replace') as f:
                check(f.read() == content, f"{step.__name__} rewrote {file}")
        check_untouched(before)
        print(f"- {step.__name__} left the shared folder alone.", flush=True)


ensure_uninstalled(msi_file, target_folder)
# In order: each one works on what the one before it left installed, up to
# test_remove, which leaves nothing.
for test in (test_runtime_check_order, test_install, test_change, test_repair, test_remove, test_modern_layout):
    print(f"\nTesting {test.__name__}", flush=True)
    try:
        test()
    except WizardError as e:
        print(f"! {test.__name__}: {e}", flush=True)
        if test is not test_runtime_check_order:
            print_install_log()
        exit(1)
    print(f"- PASS {test.__name__}", flush=True)
ensure_uninstalled(msi_file, target_folder)
print("\n- All wizard tests passed.", flush=True)
