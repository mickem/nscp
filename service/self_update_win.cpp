// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

// The Windows side of the self update: is there an MSI install to upgrade, is
// the downloaded installer signed by whoever signed us, and starting msiexec
// so that it outlives the process it is about to replace.

#include <windows.h>

// After windows.h
#include <msi.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

#include <boost/filesystem.hpp>
#include <list>
#include <process/argv_quote.hpp>
#include <str/utf8.hpp>
#include <str/xtos.hpp>
#include <string>
#include <vector>
#include <win/acl.hpp>

#include "self_updater.hpp"

namespace self_update {
namespace platform {

namespace {

// The UpgradeCode every NSClient++ MSI is built with, whatever the
// architecture (App.UpgradeCode in installers/installer-NSCP/CMakeLists.txt).
const wchar_t *const upgrade_code = L"{0B36E3B7-0042-452D-B376-57E0C07ADDBB}";

std::string last_error(const char *what, const DWORD code) { return std::string(what) + " failed (" + str::xtos(code) + ")"; }

std::string join(const std::list<std::string> &errors) {
  std::string out;
  for (const std::string &e : errors) out += (out.empty() ? "" : "; ") + e;
  return out;
}

// Verify the Authenticode signature of `file` against the machine's trust
// store and return the subject of the certificate that signed it.
//
// No revocation check: it needs the CA's CRL or OCSP responder, which a
// monitored server behind a firewall often cannot reach, and a check that
// fails closed there would mean no host of that kind ever updates. The
// SHA-256 from the release metadata is checked before this is.
bool signer_of(const std::wstring &file, std::wstring &subject, std::string &error) {
  WINTRUST_FILE_INFO info;
  ZeroMemory(&info, sizeof(info));
  info.cbStruct = sizeof(info);
  info.pcwszFilePath = file.c_str();

  WINTRUST_DATA data;
  ZeroMemory(&data, sizeof(data));
  data.cbStruct = sizeof(data);
  data.dwUIChoice = WTD_UI_NONE;
  data.fdwRevocationChecks = WTD_REVOKE_NONE;
  data.dwUnionChoice = WTD_CHOICE_FILE;
  data.pFile = &info;
  data.dwStateAction = WTD_STATEACTION_VERIFY;
  data.dwProvFlags = WTD_REVOCATION_CHECK_NONE;

  GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
  const LONG status = WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
  bool ok = false;
  if (status != ERROR_SUCCESS) {
    error = status == TRUST_E_NOSIGNATURE ? std::string("the file is not signed")
                                          : "the signature is not valid (0x" + str::ihextos(static_cast<unsigned int>(status)) + ")";
  } else {
    // The signer of the chain that was just verified, not one read out of
    // the file a second time.
    CRYPT_PROVIDER_DATA *provider = WTHelperProvDataFromStateData(data.hWVTStateData);
    CRYPT_PROVIDER_SGNR *signer = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : NULL;
    CRYPT_PROVIDER_CERT *certificate = signer ? WTHelperGetProvCertFromChain(signer, 0) : NULL;
    if (certificate && certificate->pCert) {
      const DWORD length = CertNameToStrW(X509_ASN_ENCODING, &certificate->pCert->pCertInfo->Subject, CERT_X500_NAME_STR, NULL, 0);
      if (length > 1) {
        std::vector<wchar_t> buffer(length);
        CertNameToStrW(X509_ASN_ENCODING, &certificate->pCert->pCertInfo->Subject, CERT_X500_NAME_STR, &buffer[0], length);
        subject = std::wstring(&buffer[0]);
        ok = !subject.empty();
      }
    }
    if (!ok) error = "the signer of the file cannot be read";
  }
  data.dwStateAction = WTD_STATEACTION_CLOSE;
  WinVerifyTrust(static_cast<HWND>(INVALID_HANDLE_VALUE), &action, &data);
  return ok;
}

}  // namespace

bool supported() { return true; }

bool elevated() {
  SID_IDENTIFIER_AUTHORITY authority = SECURITY_NT_AUTHORITY;
  PSID administrators = NULL;
  if (!AllocateAndInitializeSid(&authority, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &administrators)) return false;
  // False for an administrator whose token is filtered by UAC, which is the
  // answer wanted: that process cannot install either.
  BOOL member = FALSE;
  if (!CheckTokenMembership(NULL, administrators, &member)) member = FALSE;
  FreeSid(administrators);
  return member != FALSE;
}

bool installed_by_msi() {
  wchar_t product[39];
  return MsiEnumRelatedProductsW(upgrade_code, 0, 0, product) == ERROR_SUCCESS;
}

bool protect_folder(const std::string &folder, std::string &error) {
  try {
    boost::filesystem::create_directories(folder);
  } catch (const std::exception &e) {
    error = utf8::utf8_from_native(e.what());
    return false;
  }
  std::list<std::string> errors;
  if (nsclient::windows_acl::is_reparse_point(folder, errors)) {
    error = "it is a junction or a link, not a folder";
    return false;
  }
  // The folder is not secret, but nobody else may write to it: the installer
  // in it is run as SYSTEM.
  if (!nsclient::windows_acl::protect_directory(folder, errors)) {
    error = errors.empty() ? std::string("it cannot be restricted to SYSTEM and Administrators") : join(errors);
    return false;
  }
  return true;
}

bool verify_publisher(const std::string &file, std::string &publisher, std::string &error) {
  std::wstring theirs;
  if (!signer_of(utf8::cvt<std::wstring>(file), theirs, error)) return false;
  publisher = utf8::cvt<std::string>(theirs);

  wchar_t self[MAX_PATH + 1];
  const DWORD length = GetModuleFileNameW(NULL, self, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) {
    error = last_error("GetModuleFileName", GetLastError());
    return false;
  }
  std::wstring ours;
  std::string own_error;
  if (!signer_of(std::wstring(self, length), ours, own_error)) {
    // Nothing to compare with. A build of one's own is the usual reason, and
    // [/settings/update] require signature = false is the answer for it.
    error = "the running nscp.exe has no valid signature to compare with (" + own_error + ")";
    return false;
  }
  if (ours != theirs) {
    error = "it is signed by '" + publisher + "', the running nscp.exe by '" + utf8::cvt<std::string>(ours) + "'";
    return false;
  }
  return true;
}

bool start_installer(const std::vector<std::string> &arguments, std::string &error) {
  // msiexec from the system directory by its full path, never off the PATH.
  wchar_t system[MAX_PATH + 1];
  const UINT length = GetSystemDirectoryW(system, MAX_PATH);
  if (length == 0 || length >= MAX_PATH) {
    error = last_error("GetSystemDirectory", GetLastError());
    return false;
  }
  const std::wstring directory(system, length);
  const std::wstring msiexec = directory + L"\\msiexec.exe";

  std::vector<std::string> argv;
  argv.push_back(utf8::cvt<std::string>(msiexec));
  argv.insert(argv.end(), arguments.begin(), arguments.end());
  std::wstring command_line = process::build_command_line_w(argv);
  // CreateProcessW may write to the buffer.
  std::vector<wchar_t> buffer(command_line.begin(), command_line.end());
  buffer.push_back(L'\0');

  STARTUPINFOW startup;
  ZeroMemory(&startup, sizeof(startup));
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION process;
  ZeroMemory(&process, sizeof(process));

  // Detached, in a group of its own and holding none of our handles: nothing
  // that happens to this process - the installer stopping the service is the
  // plan - reaches the installer. Out of the job too, where there is one and
  // it allows that; a job that does not gets the plain attempt.
  const DWORD flags = DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP;
  BOOL created = CreateProcessW(msiexec.c_str(), &buffer[0], NULL, NULL, FALSE, flags | CREATE_BREAKAWAY_FROM_JOB, NULL, directory.c_str(), &startup, &process);
  if (!created && GetLastError() == ERROR_ACCESS_DENIED) {
    created = CreateProcessW(msiexec.c_str(), &buffer[0], NULL, NULL, FALSE, flags, NULL, directory.c_str(), &startup, &process);
  }
  if (!created) {
    error = last_error("CreateProcess", GetLastError());
    return false;
  }
  CloseHandle(process.hThread);
  CloseHandle(process.hProcess);
  return true;
}

}  // namespace platform
}  // namespace self_update
