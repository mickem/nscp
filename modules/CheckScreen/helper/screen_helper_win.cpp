// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// nscp-screen-helper.exe: the part of CheckScreen that runs inside the
// console session, as the user logged in there.
//
// It captures, reduces each region to a signature, lists the windows and
// exits. It holds no state, reads no settings, has no network code and no
// input-injection code: it only observes. Its answer goes to standard
// output in the format helper_protocol.hpp defines, and the agent treats it
// as untrusted input.
//
// A GUI-subsystem executable, so starting it never flashes a console window
// on the screen it is looking at; standard output is the pipe the agent
// hands it.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdint>
#include <exception>
#include <map>
#include <string>
#include <vector>

#include "../helper_protocol.hpp"
#include "../screen_region.hpp"
#include "../screen_signature.hpp"

using check_screen::pixel_rect;
using check_screen::signature;
namespace protocol = check_screen::protocol;

namespace {

// A region bigger than this many pixels is refused rather than allocated
// (an 8K monitor is 33 million).
const unsigned long long kMaxPixels = 64ULL * 1024ULL * 1024ULL;
// Window titles are cut here; the protocol refuses fields past 8192 bytes.
const int kMaxTitleChars = 1024;

std::string to_utf8(const std::wstring &w) {
  if (w.empty()) return std::string();
  const int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
  if (len <= 0) return std::string();
  std::string out(static_cast<std::size_t>(len), '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), &out[0], len, nullptr, nullptr);
  return out;
}

std::wstring to_wide(const std::string &s) {
  if (s.empty()) return std::wstring();
  const int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
  if (len <= 0) return std::wstring();
  std::wstring out(static_cast<std::size_t>(len), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &out[0], len);
  return out;
}

std::string last_error_text(const DWORD code) {
  wchar_t *buffer = nullptr;
  const DWORD len = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, 0,
                                   reinterpret_cast<LPWSTR>(&buffer), 0, nullptr);
  std::wstring text = len > 0 && buffer != nullptr ? std::wstring(buffer, len) : std::wstring();
  if (buffer != nullptr) LocalFree(buffer);
  while (!text.empty() && (text[text.size() - 1] == L'\n' || text[text.size() - 1] == L'\r' || text[text.size() - 1] == L' ')) text.erase(text.size() - 1);
  std::string out = to_utf8(text);
  char num[32];
  wsprintfA(num, "%lu", code);
  return out.empty() ? std::string("error ") + num : out + " (" + num + ")";
}

void write_out(const std::string &text) {
  const HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
  if (h == nullptr || h == INVALID_HANDLE_VALUE) return;
  const char *p = text.data();
  std::size_t left = text.size();
  while (left > 0) {
    const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(left, 1u << 20));
    DWORD written = 0;
    if (!WriteFile(h, p, chunk, &written, nullptr) || written == 0) return;
    p += written;
    left -= written;
  }
}

// Physical pixels: without this, Windows scales a DPI-unaware process's
// view of the screen and the captured coordinates stop matching what is on
// the glass. Per-monitor v2 where Windows has it (10 1703+), else system
// awareness (Vista+). Resolved at run time so the helper still starts on
// systems older than either.
void make_dpi_aware() {
  const HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (user32 == nullptr) return;
  typedef BOOL(WINAPI * set_context_fn)(HANDLE);
  const set_context_fn set_context = reinterpret_cast<set_context_fn>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
  if (set_context != nullptr && set_context(reinterpret_cast<HANDLE>(static_cast<INT_PTR>(-4)))) return;
  typedef BOOL(WINAPI * set_aware_fn)();
  const set_aware_fn set_aware = reinterpret_cast<set_aware_fn>(GetProcAddress(user32, "SetProcessDPIAware"));
  if (set_aware != nullptr) set_aware();
}

struct monitor {
  HMONITOR handle = nullptr;
  RECT rect = {0, 0, 0, 0};
  bool primary = false;
};

BOOL CALLBACK collect_monitor(HMONITOR handle, HDC, LPRECT, LPARAM param) {
  std::vector<monitor> *list = reinterpret_cast<std::vector<monitor> *>(param);
  MONITORINFO info;
  ZeroMemory(&info, sizeof(info));
  info.cbSize = sizeof(info);
  if (GetMonitorInfoW(handle, &info)) {
    monitor m;
    m.handle = handle;
    m.rect = info.rcMonitor;
    m.primary = (info.dwFlags & MONITORINFOF_PRIMARY) != 0;
    list->push_back(m);
  }
  return list->size() < protocol::kMaxMonitors ? TRUE : FALSE;
}

// Monitor 0 is the primary; the others follow in the order Windows
// enumerates them.
std::vector<monitor> list_monitors() {
  std::vector<monitor> list;
  EnumDisplayMonitors(nullptr, nullptr, collect_monitor, reinterpret_cast<LPARAM>(&list));
  std::stable_partition(list.begin(), list.end(), [](const monitor &m) { return m.primary; });
  return list;
}

pixel_rect to_pixel_rect(const RECT &r) {
  pixel_rect p;
  p.left = r.left;
  p.top = r.top;
  p.width = r.right - r.left;
  p.height = r.bottom - r.top;
  return p;
}

// Copy a rectangle of the virtual desktop into a top-down 32-bit BGRX
// buffer. GDI BitBlt: simple, and on every Windows version the project
// builds for. Hardware overlays and protected video can come back black.
bool capture_bgra(const pixel_rect &r, std::vector<std::uint8_t> &pixels, std::string &error) {
  if (r.width <= 0 || r.height <= 0) {
    error = "empty capture area";
    return false;
  }
  if (static_cast<unsigned long long>(r.width) * static_cast<unsigned long long>(r.height) > kMaxPixels) {
    error = "capture area is too large";
    return false;
  }
  const HDC screen = GetDC(nullptr);
  if (screen == nullptr) {
    error = "cannot open the screen: " + last_error_text(GetLastError());
    return false;
  }
  bool ok = false;
  const HDC mem = CreateCompatibleDC(screen);
  if (mem == nullptr) {
    error = "cannot create a drawing context: " + last_error_text(GetLastError());
  } else {
    BITMAPINFO bi;
    ZeroMemory(&bi, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = r.width;
    bi.bmiHeader.biHeight = -r.height;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void *bits = nullptr;
    const HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp == nullptr || bits == nullptr) {
      error = "cannot allocate the capture bitmap: " + last_error_text(GetLastError());
    } else {
      const HGDIOBJ old = SelectObject(mem, bmp);
      // CAPTUREBLT includes layered (translucent, always-on-top) windows,
      // which is where a toast or an error overlay usually lives.
      if (BitBlt(mem, 0, 0, r.width, r.height, screen, r.left, r.top, SRCCOPY | CAPTUREBLT)) {
        GdiFlush();
        const std::size_t size = static_cast<std::size_t>(r.width) * static_cast<std::size_t>(r.height) * 4;
        const std::uint8_t *src = static_cast<const std::uint8_t *>(bits);
        pixels.assign(src, src + size);
        ok = true;
      } else {
        error = "screen capture failed: " + last_error_text(GetLastError());
      }
      SelectObject(mem, old);
      DeleteObject(bmp);
    }
    DeleteDC(mem);
  }
  ReleaseDC(nullptr, screen);
  return ok;
}

bool find_monitor(const std::vector<monitor> &monitors, const int index, monitor &out, std::string &error) {
  if (index < 0 || index >= static_cast<int>(monitors.size())) {
    char text[96];
    wsprintfA(text, "monitor %d does not exist (%d connected, the first is 0)", index, static_cast<int>(monitors.size()));
    error = text;
    return false;
  }
  out = monitors[static_cast<std::size_t>(index)];
  return true;
}

protocol::region_result capture_region(const protocol::region_request &req, const std::vector<monitor> &monitors) {
  protocol::region_result res;
  res.name = req.name;
  monitor m;
  if (!find_monitor(monitors, req.monitor, m, res.error)) return res;
  const pixel_rect r = check_screen::place(req.area, to_pixel_rect(m.rect));
  std::vector<std::uint8_t> pixels;
  if (!capture_bgra(r, pixels, res.error)) return res;
  res.sig = check_screen::downscale_bgra(pixels.data(), static_cast<int>(r.width), static_cast<int>(r.height), static_cast<int>(r.width) * 4);
  res.width = r.width;
  res.height = r.height;
  res.ok = true;
  return res;
}

// The input desktop's name: "Default" normally, "Winlogon" on the lock
// screen and for a UAC prompt on the secure desktop. A normal user may not
// open the secure desktop at all; that refusal is itself the answer.
std::string input_desktop() {
  const HDESK desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS);
  if (desk == nullptr) return GetLastError() == ERROR_ACCESS_DENIED ? "Winlogon" : "";
  wchar_t name[256] = {0};
  DWORD needed = 0;
  std::string out;
  if (GetUserObjectInformationW(desk, UOI_NAME, name, sizeof(name) - sizeof(wchar_t), &needed)) out = to_utf8(name);
  CloseDesktop(desk);
  return out;
}

typedef HRESULT(WINAPI *dwm_attr_fn)(HWND, DWORD, PVOID, DWORD);
typedef BOOL(WINAPI *hung_fn)(HWND);
typedef BOOL(WINAPI *image_name_fn)(HANDLE, DWORD, LPWSTR, PDWORD);

struct window_context {
  std::vector<protocol::window_info> *out = nullptr;
  const std::vector<monitor> *monitors = nullptr;
  HWND foreground = nullptr;
  dwm_attr_fn dwm_attr = nullptr;
  hung_fn is_hung = nullptr;
  image_name_fn image_name = nullptr;
  std::map<DWORD, std::string> process_names;
};

// Windows 8+ keeps suspended store apps and windows on other virtual
// desktops "cloaked": visible by their style, not on the screen.
bool is_cloaked(const window_context &ctx, HWND hwnd) {
  if (ctx.dwm_attr == nullptr) return false;
  DWORD cloaked = 0;
  const DWORD kDwmwaCloaked = 14;
  return SUCCEEDED(ctx.dwm_attr(hwnd, kDwmwaCloaked, &cloaked, sizeof(cloaked))) && cloaked != 0;
}

std::string process_name(window_context &ctx, const DWORD pid) {
  const auto it = ctx.process_names.find(pid);
  if (it != ctx.process_names.end()) return it->second;
  std::string name;
  if (ctx.image_name != nullptr) {
    const DWORD kQueryLimitedInformation = 0x1000;
    const HANDLE process = OpenProcess(kQueryLimitedInformation, FALSE, pid);
    if (process != nullptr) {
      wchar_t path[MAX_PATH * 2] = {0};
      DWORD len = MAX_PATH * 2;
      if (ctx.image_name(process, 0, path, &len)) {
        std::wstring full(path, len);
        const std::wstring::size_type slash = full.find_last_of(L"\\/");
        name = to_utf8(slash == std::wstring::npos ? full : full.substr(slash + 1));
      }
      CloseHandle(process);
    }
  }
  ctx.process_names[pid] = name;
  return name;
}

BOOL CALLBACK collect_window(HWND hwnd, LPARAM param) {
  window_context &ctx = *reinterpret_cast<window_context *>(param);
  if (ctx.out->size() >= protocol::kMaxWindows) return FALSE;
  if (!IsWindowVisible(hwnd)) return TRUE;
  const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
  // Tool windows are palettes and helpers, not something the screen shows
  // as an application.
  if ((ex_style & WS_EX_TOOLWINDOW) != 0) return TRUE;
  if (is_cloaked(ctx, hwnd)) return TRUE;
  RECT rect;
  if (!GetWindowRect(hwnd, &rect) || rect.right <= rect.left || rect.bottom <= rect.top) return TRUE;

  protocol::window_info w;
  // GetWindowText does not send a message to a window of another process,
  // so a hung window cannot hang the helper here.
  std::vector<wchar_t> title(static_cast<std::size_t>(kMaxTitleChars) + 1, L'\0');
  const int title_len = GetWindowTextW(hwnd, &title[0], kMaxTitleChars + 1);
  if (title_len > 0) w.title = to_utf8(std::wstring(&title[0], static_cast<std::size_t>(title_len)));
  wchar_t cls[257] = {0};
  const int cls_len = GetClassNameW(hwnd, cls, 256);
  if (cls_len > 0) w.window_class = to_utf8(std::wstring(cls, static_cast<std::size_t>(cls_len)));
  DWORD pid = 0;
  GetWindowThreadProcessId(hwnd, &pid);
  w.pid = pid;
  w.process = process_name(ctx, pid);
  w.foreground = hwnd == ctx.foreground;
  w.dialog = w.window_class == "#32770";
  w.hung = ctx.is_hung != nullptr && ctx.is_hung(hwnd) != FALSE;
  w.topmost = (ex_style & WS_EX_TOPMOST) != 0;
  const HMONITOR hmon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL);
  for (std::size_t i = 0; i < ctx.monitors->size(); ++i) {
    const monitor &m = (*ctx.monitors)[i];
    if (m.handle != hmon) continue;
    w.monitor = static_cast<int>(i);
    w.fullscreen = rect.left <= m.rect.left && rect.top <= m.rect.top && rect.right >= m.rect.right && rect.bottom >= m.rect.bottom;
    break;
  }
  ctx.out->push_back(w);
  return TRUE;
}

std::vector<protocol::window_info> list_windows(const std::vector<monitor> &monitors) {
  std::vector<protocol::window_info> out;
  window_context ctx;
  ctx.out = &out;
  ctx.monitors = &monitors;
  ctx.foreground = GetForegroundWindow();
  const HMODULE user32 = GetModuleHandleW(L"user32.dll");
  if (user32 != nullptr) ctx.is_hung = reinterpret_cast<hung_fn>(GetProcAddress(user32, "IsHungAppWindow"));
  const HMODULE kernel32 = GetModuleHandleW(L"kernel32.dll");
  if (kernel32 != nullptr) ctx.image_name = reinterpret_cast<image_name_fn>(GetProcAddress(kernel32, "QueryFullProcessImageNameW"));
  // From System32 only: never a dwmapi.dll that happens to sit in the
  // working directory. LOAD_LIBRARY_SEARCH_SYSTEM32 is unknown before
  // Windows 8 without KB2533623; there the plain system path is used.
  HMODULE dwmapi = LoadLibraryExW(L"dwmapi.dll", nullptr, 0x00000800 /* LOAD_LIBRARY_SEARCH_SYSTEM32 */);
  if (dwmapi == nullptr) {
    wchar_t system[MAX_PATH] = {0};
    const UINT len = GetSystemDirectoryW(system, MAX_PATH);
    if (len > 0 && len < MAX_PATH) dwmapi = LoadLibraryW((std::wstring(system) + L"\\dwmapi.dll").c_str());
  }
  if (dwmapi != nullptr) ctx.dwm_attr = reinterpret_cast<dwm_attr_fn>(GetProcAddress(dwmapi, "DwmGetWindowAttribute"));
  EnumWindows(collect_window, reinterpret_cast<LPARAM>(&ctx));
  if (dwmapi != nullptr) FreeLibrary(dwmapi);
  return out;
}

bool write_bmp(const std::string &path, const pixel_rect &r, const std::vector<std::uint8_t> &pixels, std::string &error) {
  BITMAPFILEHEADER file;
  BITMAPINFOHEADER info;
  ZeroMemory(&file, sizeof(file));
  ZeroMemory(&info, sizeof(info));
  const DWORD data_size = static_cast<DWORD>(pixels.size());
  file.bfType = 0x4D42;  // "BM"
  file.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
  file.bfSize = file.bfOffBits + data_size;
  info.biSize = sizeof(BITMAPINFOHEADER);
  info.biWidth = r.width;
  info.biHeight = -r.height;  // top-down, as captured
  info.biPlanes = 1;
  info.biBitCount = 32;
  info.biCompression = BI_RGB;
  info.biSizeImage = data_size;
  const HANDLE h = CreateFileW(to_wide(path).c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) {
    error = "cannot create " + path + ": " + last_error_text(GetLastError());
    return false;
  }
  DWORD written = 0;
  const bool ok = WriteFile(h, &file, sizeof(file), &written, nullptr) && written == sizeof(file) && WriteFile(h, &info, sizeof(info), &written, nullptr) &&
                  written == sizeof(info) && WriteFile(h, pixels.data(), data_size, &written, nullptr) && written == data_size;
  if (!ok) error = "cannot write " + path + ": " + last_error_text(GetLastError());
  CloseHandle(h);
  return ok;
}

void fill_common(protocol::helper_output &out, const std::vector<monitor> &monitors) {
  DWORD session = 0;
  if (ProcessIdToSessionId(GetCurrentProcessId(), &session)) out.session = session;
  out.desktop = input_desktop();
  for (std::size_t i = 0; i < monitors.size(); ++i) {
    protocol::monitor_info m;
    m.index = static_cast<int>(i);
    m.rect = to_pixel_rect(monitors[i].rect);
    m.primary = monitors[i].primary;
    out.monitors.push_back(m);
  }
}

std::string run(const std::vector<std::string> &args) {
  protocol::capture_request capture;
  protocol::snapshot_request snapshot;
  bool is_snapshot = false;
  std::string error;
  if (!protocol::parse_args(args, capture, snapshot, is_snapshot, error)) return protocol::render_failure(error);

  make_dpi_aware();
  const std::vector<monitor> monitors = list_monitors();
  protocol::helper_output out;
  fill_common(out, monitors);

  if (is_snapshot) {
    monitor m;
    if (!find_monitor(monitors, snapshot.monitor, m, error)) return protocol::render_failure(error);
    const pixel_rect r = snapshot.has_area ? check_screen::place(snapshot.area, to_pixel_rect(m.rect)) : to_pixel_rect(m.rect);
    std::vector<std::uint8_t> pixels;
    if (!capture_bgra(r, pixels, error)) return protocol::render_failure(error);
    if (!write_bmp(snapshot.path, r, pixels, error)) return protocol::render_failure(error);
    out.snapshot = snapshot.path;
    return protocol::render_output(out);
  }

  for (const protocol::region_request &req : capture.regions) out.regions.push_back(capture_region(req, monitors));
  if (capture.windows) out.windows = list_windows(monitors);
  return protocol::render_output(out);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
  // Nothing is loaded from the working directory (the agent's install
  // folder, or wherever `nscp screen` was typed).
  SetDllDirectoryW(L"");
  std::string text;
  try {
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::string> args;
    for (int i = 1; argv != nullptr && i < argc; ++i) args.push_back(to_utf8(argv[i]));
    if (argv != nullptr) LocalFree(argv);
    text = run(args);
  } catch (const std::exception &e) {
    text = protocol::render_failure(std::string("capture helper failed: ") + e.what());
  } catch (...) {
    text = protocol::render_failure("capture helper failed");
  }
  write_out(text);
  return 0;
}
