"""Drives the installer's wizard: finds its window, reads the page, clicks.

Plain Win32 calls, so it needs nothing beyond Python - but it does need a
desktop to show the wizard on, and an elevated process to install from.
"""
import ctypes
import subprocess
import time
from ctypes import wintypes

user32 = ctypes.WinDLL('user32', use_last_error=True)
ENUM_PROC = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
user32.EnumWindows.argtypes = [ENUM_PROC, wintypes.LPARAM]
user32.EnumChildWindows.argtypes = [wintypes.HWND, ENUM_PROC, wintypes.LPARAM]
user32.GetClassNameW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
user32.IsWindowVisible.argtypes = [wintypes.HWND]
user32.IsWindowEnabled.argtypes = [wintypes.HWND]
user32.PostMessageW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, wintypes.LPARAM]
# SMTO_ABORTIFHUNG: a wizard which stopped answering must not hang the test.
user32.SendMessageTimeoutW.argtypes = [wintypes.HWND, wintypes.UINT, wintypes.WPARAM, ctypes.c_void_p,
                                       wintypes.UINT, wintypes.UINT, ctypes.POINTER(ctypes.c_size_t)]
WM_SETTEXT, WM_GETTEXT, BM_CLICK, SMTO_ABORTIFHUNG = 0x000C, 0x000D, 0x00F5, 0x0002


class WizardError(Exception):
    pass


def _class_name(window):
    buffer = ctypes.create_unicode_buffer(256)
    user32.GetClassNameW(window, buffer, 256)
    return buffer.value


def _send(window, message, wparam, lparam):
    result = ctypes.c_size_t()
    user32.SendMessageTimeoutW(window, message, wparam, lparam, SMTO_ABORTIFHUNG, 5000, ctypes.byref(result))


def _text(window):
    buffer = ctypes.create_unicode_buffer(4096)
    _send(window, WM_GETTEXT, 4096, buffer)
    return buffer.value.strip()


def _children(window):
    found = []
    user32.EnumChildWindows(window, ENUM_PROC(lambda child, _: found.append(child) or True), 0)
    return [child for child in found if user32.IsWindowVisible(child)]


class Wizard:
    """One run of `msiexec /i` with its full user interface."""

    def __init__(self, msi_file, log_file):
        self.process = subprocess.Popen(f'msiexec.exe /i "{msi_file}" /l*v "{log_file}"')

    def __enter__(self):
        # Opening the package and preparing the first page can take a while.
        try:
            self.expect('Welcome to the', 120)
        except WizardError:
            self.__exit__()
            raise
        return self

    def __exit__(self, *_):
        # Only this run's own client; the installation itself is the service's.
        if self.process.poll() is None:
            self.process.kill()
            self.process.wait()

    def _dialog(self):
        found = []

        def visit(window, _):
            owner = wintypes.DWORD()
            user32.GetWindowThreadProcessId(window, ctypes.byref(owner))
            if owner.value == self.process.pid and user32.IsWindowVisible(window) \
                    and _class_name(window) == 'MsiDialogCloseClass':
                found.append(window)
            return True

        # Topmost first, so a message box comes before the page it covers.
        user32.EnumWindows(ENUM_PROC(visit), 0)
        return found[0] if found else None

    def page(self):
        """The visible texts of the current page (field contents left out)."""
        dialog = self._dialog()
        if not dialog:
            return []
        return [text for child in _children(dialog) if 'Edit' not in _class_name(child)
                for text in [_text(child)] if text]

    def _button(self, label):
        dialog = self._dialog()
        for child in _children(dialog) if dialog else []:
            if 'Button' in _class_name(child) and user32.IsWindowEnabled(child) \
                    and _text(child).replace('&', '') == label:
                return child
        return None

    def expect(self, text, timeout=30):
        """Wait for a page which shows `text`."""
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            page = self.page()
            if any(text in line for line in page):
                print(f"- Page: {text}", flush=True)
                return
            if any('currently in use' in line for line in page):
                # The running service. OK takes the default, to stop it and
                # start it again. Gone before the next look, or asked again.
                self.click('OK')
                time.sleep(2)
                continue
            if 'OK' in page:
                # An error message: no page has an OK button.
                raise WizardError(f"expected a page with '{text}', but got a message: {page}")
            if self.process.poll() is not None:
                raise WizardError(f"the wizard exited ({self.process.returncode}) before showing '{text}'")
            time.sleep(0.2)
        raise WizardError(f"expected a page with '{text}', but it shows: {self.page()}")

    def click(self, label, timeout=10):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            button = self._button(label)
            if button:
                print(f"- Click: {label}", flush=True)
                user32.PostMessageW(button, BM_CLICK, 0, 0)
                return
            time.sleep(0.2)
        raise WizardError(f"no button '{label}' to click on: {self.page()}")

    def fill(self, index, value):
        """Set the `index`th edit field on the page."""
        fields = [child for child in _children(self._dialog()) if 'Edit' in _class_name(child)]
        _send(fields[index], WM_SETTEXT, 0, ctypes.create_unicode_buffer(value))

    def finish(self, text, timeout=120):
        """Wait for the last page, close it and check the exit code."""
        self.expect(text, timeout)
        self.click('Finish')
        code = self.process.wait(30)
        if code != 0:
            raise WizardError(f"the wizard exited with {code}")
