// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include <gtest/gtest.h>

#ifdef WIN32

#include <list>
#include <string>
#include <vector>
#include <win/wmi/wmi_query.hpp>

// Test fixture for WMI tests that require COM initialization
class WmiQueryTest : public ::testing::Test {
 protected:
  static void SetUpTestSuite() {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    com_initialized_ = SUCCEEDED(hr) || hr == S_FALSE;  // S_FALSE means already initialized
    const HRESULT hRes = CoInitializeSecurity(NULL, -1, NULL, NULL, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, NULL, EOAC_NONE, NULL);
    if (FAILED(hRes)) {
      // print error
    }
  }

  static void TearDownTestSuite() {
    if (com_initialized_) {
      CoUninitialize();
    }
  }

  static bool com_initialized_;
};

bool WmiQueryTest::com_initialized_ = false;

// ============================================================================
// ComError tests
// ============================================================================

TEST(ComErrorTest, GetWMIErrorAccessDenied) {
  const std::wstring error = wmi_impl::ComError::getWMIError(WBEM_E_ACCESS_DENIED);
  EXPECT_FALSE(error.empty());
  EXPECT_EQ(error, L"The current user does not have permission to view the result set.");
}

TEST(ComErrorTest, GetWMIErrorFailed) {
  const std::wstring error = wmi_impl::ComError::getWMIError(WBEM_E_FAILED);
  EXPECT_FALSE(error.empty());
  EXPECT_EQ(error, L"This indicates other unspecified errors.");
}

TEST(ComErrorTest, GetWMIErrorInvalidParameter) {
  const std::wstring error = wmi_impl::ComError::getWMIError(WBEM_E_INVALID_PARAMETER);
  EXPECT_EQ(error, L"An invalid parameter was specified.");
}

TEST(ComErrorTest, GetWMIErrorInvalidQuery) {
  const std::wstring error = wmi_impl::ComError::getWMIError(WBEM_E_INVALID_QUERY);
  EXPECT_EQ(error, L"The query was not syntactically valid.");
}

TEST(ComErrorTest, GetWMIErrorInvalidQueryType) {
  const std::wstring error = wmi_impl::ComError::getWMIError(WBEM_E_INVALID_QUERY_TYPE);
  EXPECT_EQ(error, L"The requested query language is not supported.");
}

TEST(ComErrorTest, GetWMIErrorOutOfMemory) {
  const std::wstring error = wmi_impl::ComError::getWMIError(WBEM_E_OUT_OF_MEMORY);
  EXPECT_EQ(error, L"There was not enough memory to complete the operation.");
}

TEST(ComErrorTest, GetWMIErrorShuttingDown) {
  const std::wstring error = wmi_impl::ComError::getWMIError(WBEM_E_SHUTTING_DOWN);
  EXPECT_EQ(error, L"Windows Management service was stopped and restarted. A new call to ConnectServer is required.");
}

TEST(ComErrorTest, GetWMIErrorTransportFailure) {
  const std::wstring error = wmi_impl::ComError::getWMIError(WBEM_E_TRANSPORT_FAILURE);
  EXPECT_EQ(error, L"This indicates the failure of the remote procedure call (RPC) link between the current process and Windows Management.");
}

TEST(ComErrorTest, GetWMIErrorNotFound) {
  const std::wstring error = wmi_impl::ComError::getWMIError(WBEM_E_NOT_FOUND);
  EXPECT_EQ(error, L"The query specifies a class that does not exist.");
}

TEST(ComErrorTest, GetWMIErrorUnknown) {
  const std::wstring error = wmi_impl::ComError::getWMIError(0x12345678);
  EXPECT_EQ(error, L"Unknown error.");
}

TEST(ComErrorTest, GetWMIErrorSuccess) {
  const std::wstring error = wmi_impl::ComError::getWMIError(S_OK);
  EXPECT_EQ(error, L"");
}

// ============================================================================
// wmi_exception tests
// ============================================================================

TEST(WmiExceptionTest, ConstructorWithMessage) {
  const wmi_impl::wmi_exception ex(E_FAIL, "Test error message");
  EXPECT_NE(std::string(ex.what()).find("Test error message"), std::string::npos);
}

TEST(WmiExceptionTest, ConstructorWithSuccessCode) {
  const wmi_impl::wmi_exception ex(S_OK, "Success error");
  EXPECT_NE(std::string(ex.what()).find("Success error"), std::string::npos);
}

TEST(WmiExceptionTest, GetCode) {
  const wmi_impl::wmi_exception ex(WBEM_E_INVALID_QUERY, "Invalid query");
  EXPECT_EQ(ex.get_code(), WBEM_E_INVALID_QUERY);
}

TEST(WmiExceptionTest, ReasonContainsMessage) {
  const wmi_impl::wmi_exception ex(E_ACCESSDENIED, "Access denied error");
  std::string reason = ex.reason();
  EXPECT_NE(reason.find("Access denied error"), std::string::npos);
}

TEST(WmiExceptionTest, WhatEqualsReason) {
  const wmi_impl::wmi_exception ex(E_FAIL, "Test message");
  EXPECT_EQ(std::string(ex.what()), ex.reason());
}

TEST(WmiExceptionTest, InheritsFromStdException) {
  const wmi_impl::wmi_exception ex(E_FAIL, "Test");
  const std::exception* base_ptr = &ex;
  EXPECT_NE(base_ptr->what(), nullptr);
}

// ============================================================================
// wmi_service tests
// ============================================================================

TEST(WmiServiceTest, ConstructorInitializesFields) {
  const wmi_impl::wmi_service svc("root\\cimv2", "user", "pass");
  EXPECT_EQ(svc.ns, "root\\cimv2");
  EXPECT_EQ(svc.username, "user");
  EXPECT_EQ(svc.password, "pass");
  EXPECT_FALSE(svc.is_initialized);
}

TEST(WmiServiceTest, ConstructorWithEmptyCredentials) {
  const wmi_impl::wmi_service svc("root\\cimv2", "", "");
  EXPECT_EQ(svc.ns, "root\\cimv2");
  EXPECT_TRUE(svc.username.empty());
  EXPECT_TRUE(svc.password.empty());
  EXPECT_FALSE(svc.is_initialized);
}

// ============================================================================
// query tests
// ============================================================================

TEST(QueryTest, ConstructorInitializesFields) {
  const wmi_impl::query q("SELECT * FROM Win32_Process", "root\\cimv2", "", "");
  EXPECT_EQ(q.wql_query, "SELECT * FROM Win32_Process");
  EXPECT_TRUE(q.columns.empty());
}

TEST(QueryTest, ConstructorWithCredentials) {
  const wmi_impl::query q("SELECT Name FROM Win32_Service", "root\\cimv2", "admin", "password123");
  EXPECT_EQ(q.wql_query, "SELECT Name FROM Win32_Service");
}

// ============================================================================
// instances tests
// ============================================================================

TEST(InstancesTest, ConstructorInitializesFields) {
  const wmi_impl::instances inst("Win32_Process", "root\\cimv2", "", "");
  EXPECT_EQ(inst.super_class, "Win32_Process");
  EXPECT_TRUE(inst.columns.empty());
}

// ============================================================================
// classes tests
// ============================================================================

TEST(ClassesTest, ConstructorInitializesFields) {
  const wmi_impl::classes cls("Win32_Process", "root\\cimv2", "", "");
  EXPECT_EQ(cls.super_class, "Win32_Process");
  EXPECT_TRUE(cls.columns.empty());
}

// ============================================================================
// row tests
// ============================================================================

TEST(RowTest, ConstructorStoresColumns) {
  const std::list<std::string> columns = {"Name", "ProcessId", "Status"};
  const wmi_impl::row r(columns);
  EXPECT_EQ(r.columns.size(), 3);
}

TEST(RowTest, ConstructorWithEmptyColumns) {
  const std::list<std::string> columns;
  const wmi_impl::row r(columns);
  EXPECT_TRUE(r.columns.empty());
}

// ============================================================================
// row_enumerator tests
// ============================================================================

TEST(RowEnumeratorTest, ConstructorStoresColumns) {
  const std::list<std::string> columns = {"Col1", "Col2"};
  const wmi_impl::row_enumerator re(columns);
  EXPECT_EQ(re.row_instance.columns.size(), 2);
}

// ============================================================================
// Integration tests (require actual WMI connection)
// ============================================================================

TEST_F(WmiQueryTest, QueryExecuteBasicQuery) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::query q("SELECT Name FROM Win32_ComputerSystem", "root\\cimv2", "", "");
    const auto columns = q.get_columns();
    EXPECT_FALSE(columns.empty());

    auto enumerator = q.execute();
    EXPECT_TRUE(enumerator.has_next());
    auto& row = enumerator.get_next();
    const std::string name = row.get_string("Name");
    EXPECT_FALSE(name.empty());
  } catch (const wmi_impl::wmi_exception& ex) {
    // WMI access might be restricted in test environment
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

TEST_F(WmiQueryTest, QueryExecuteWithMultipleRows) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::query q("SELECT Name, ProcessId FROM Win32_Process", "root\\cimv2", "", "");
    auto enumerator = q.execute();

    int count = 0;
    while (enumerator.has_next()) {
      (void)enumerator.get_next();
      // Just verify we can iterate - don't assert on specific values
      count++;
      if (count > 5) break;  // Don't iterate through all processes
    }
    EXPECT_GT(count, 0);
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

TEST_F(WmiQueryTest, QueryGetColumns) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::query q("SELECT Name, ProcessId FROM Win32_Process", "root\\cimv2", "", "");
    const auto columns = q.get_columns();
    EXPECT_FALSE(columns.empty());

    // Should contain at least Name and ProcessId
    bool has_name = false;
    bool has_process_id = false;
    for (const auto& col : columns) {
      if (col == "Name") has_name = true;
      if (col == "ProcessId") has_process_id = true;
    }
    EXPECT_TRUE(has_name);
    EXPECT_TRUE(has_process_id);
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

TEST_F(WmiQueryTest, QueryInvalidQueryThrows) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  wmi_impl::query q("INVALID QUERY SYNTAX", "root\\cimv2", "", "");
  EXPECT_THROW(q.execute(), wmi_impl::wmi_exception);
}

TEST_F(WmiQueryTest, QueryInvalidNamespaceThrows) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  wmi_impl::query q("SELECT * FROM Win32_Process", "root\\invalid_namespace_12345", "", "");
  EXPECT_THROW(q.execute(), wmi_impl::wmi_exception);
}

TEST_F(WmiQueryTest, RowGetInt) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::query q("SELECT ProcessId FROM Win32_Process", "root\\cimv2", "", "");
    auto enumerator = q.execute();

    if (enumerator.has_next()) {
      auto& row = enumerator.get_next();
      const long long pid = row.get_int("ProcessId");
      EXPECT_GE(pid, 0);
    }
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

TEST_F(WmiQueryTest, RowGetIntOptReturnsValue) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::query q("SELECT ProcessId FROM Win32_Process", "root\\cimv2", "", "");
    auto enumerator = q.execute();

    if (enumerator.has_next()) {
      auto& row = enumerator.get_next();
      const boost::optional<long long> pid = row.get_int_opt("ProcessId");
      ASSERT_TRUE(pid);
      EXPECT_GE(pid.value(), 0);
    }
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

// A NULL WMI value must read as "no value", not throw away the row (#1391).
// SpawnInstance gives a deterministic NULL: every property of a freshly
// spawned instance is VT_NULL until assigned.
TEST_F(WmiQueryTest, NullValueIsNoneForGetIntOptAndThrowsForGetInt) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::wmi_service svc("root\\cimv2", "", "");
    CComPtr<IWbemClassObject> cls;
    HRESULT hr = svc.get()->GetObject(CComBSTR(L"Win32_Processor"), 0, nullptr, &cls, nullptr);
    if (FAILED(hr)) {
      GTEST_SKIP() << "Failed to fetch the Win32_Processor class object";
    }

    const std::list<std::string> columns;
    wmi_impl::row row(columns);
    ASSERT_TRUE(SUCCEEDED(cls->SpawnInstance(0, &row.row_obj)));

    EXPECT_FALSE(row.get_int_opt("LoadPercentage"));
    EXPECT_THROW(row.get_int("LoadPercentage"), wmi_impl::wmi_exception);
    // get_string keeps its long-standing NULL contract.
    EXPECT_EQ(row.get_string("LoadPercentage"), "<NULL>");
    // A property that does not exist is still an error, not a none: typos in
    // mandatory column names must keep surfacing loudly.
    EXPECT_THROW(row.get_int_opt("NonExistentColumn12345"), wmi_impl::wmi_exception);
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

// A uint32 past 2^31, as a busy performance counter has it. The row is this
// process's own copy, so the value can be put there.
TEST_F(WmiQueryTest, CounterIsReadAsUnsigned) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  wmi_impl::query q("SELECT NumberOfProcesses FROM Win32_OperatingSystem", "root\\cimv2", "", "");
  wmi_impl::row_enumerator rows = q.execute();
  ASSERT_TRUE(rows.has_next());
  const wmi_impl::row& r = rows.get_next();
  EXPECT_EQ(r.get_int("NumberOfProcesses"), r.get_counter("NumberOfProcesses"));

  CComVariant value(static_cast<long>(-1294967296));
  const CComBSTR name(L"NumberOfProcesses");
  CComPtr<IWbemClassObject> object = r.row_obj;
  ASSERT_TRUE(SUCCEEDED(object->Put(name, 0, &value, 0)));
  EXPECT_EQ(r.get_int("NumberOfProcesses"), -1294967296LL);
  EXPECT_EQ(r.get_counter("NumberOfProcesses"), 3000000000LL);
  EXPECT_TRUE(r.is_32_bit("NumberOfProcesses"));
}

TEST_F(WmiQueryTest, RowToString) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::query q("SELECT Name FROM Win32_ComputerSystem", "root\\cimv2", "", "");
    q.get_columns();  // Initialize columns
    auto enumerator = q.execute();

    if (enumerator.has_next()) {
      auto& row = enumerator.get_next();
      const std::string str = row.to_string();
      EXPECT_FALSE(str.empty());
    }
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

TEST_F(WmiQueryTest, InstancesGet) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::instances inst("Win32_ComputerSystem", "root\\cimv2", "", "");
    auto enumerator = inst.get();

    EXPECT_TRUE(enumerator.has_next());
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

TEST_F(WmiQueryTest, ClassesGet) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::classes cls("", "root\\cimv2", "", "");
    auto enumerator = cls.get();

    // Should have at least one class in root\cimv2
    EXPECT_TRUE(enumerator.has_next());
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

TEST_F(WmiQueryTest, RowGetStringNonExistentColumn) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::query q("SELECT Name FROM Win32_ComputerSystem", "root\\cimv2", "", "");
    auto enumerator = q.execute();

    if (enumerator.has_next()) {
      auto& row = enumerator.get_next();
      EXPECT_THROW(row.get_string("NonExistentColumn12345"), wmi_impl::wmi_exception);
    }
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

TEST_F(WmiQueryTest, WmiServiceGet) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  try {
    wmi_impl::wmi_service svc("root\\cimv2", "", "");
    auto& service = svc.get();
    EXPECT_TRUE(svc.is_initialized);
    EXPECT_NE(service.p, nullptr);

    // Calling get() again should return cached service
    auto& service2 = svc.get();
    EXPECT_EQ(service.p, service2.p);
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

TEST_F(WmiQueryTest, WmiServiceInvalidNamespace) {
  if (!com_initialized_) {
    GTEST_SKIP() << "COM not initialized";
  }

  wmi_impl::wmi_service svc("root\\nonexistent_namespace_xyz", "", "");
  EXPECT_THROW(svc.get(), wmi_impl::wmi_exception);
}

// ============================================================================
// Abortable enumeration (query::execute(HANDLE) / row_enumerator::has_next)
// ============================================================================
//
// The WMI side is stood in for by a fake IEnumWbemClassObject that answers
// Next() from a scripted list of HRESULTs, so the poll/abort logic is exercised
// deterministically without a stalled provider.

namespace {

class fake_enumerator final : public IEnumWbemClassObject {
  LONG refs_;
  std::vector<HRESULT> script_;
  size_t index_;

 public:
  int next_calls;

  explicit fake_enumerator(std::vector<HRESULT> script) : refs_(1), script_(std::move(script)), index_(0), next_calls(0) {}
  LONG refs() const { return refs_; }

  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
    if (ppv == nullptr) return E_POINTER;
    if (riid == IID_IUnknown || riid == IID_IEnumWbemClassObject) {
      *ppv = static_cast<IEnumWbemClassObject*>(this);
      AddRef();
      return S_OK;
    }
    *ppv = nullptr;
    return E_NOINTERFACE;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&refs_)); }
  // The test owns the object (it outlives the enumerator under test) so the
  // count is only tracked, never used to delete.
  ULONG STDMETHODCALLTYPE Release() override { return static_cast<ULONG>(InterlockedDecrement(&refs_)); }

  HRESULT STDMETHODCALLTYPE Reset() override { return WBEM_S_NO_ERROR; }
  HRESULT STDMETHODCALLTYPE Next(long, ULONG, IWbemClassObject** objects, ULONG* returned) override {
    ++next_calls;
    if (objects != nullptr) *objects = nullptr;
    if (returned != nullptr) *returned = 0;
    if (index_ >= script_.size()) return WBEM_S_FALSE;
    return script_[index_++];
  }
  HRESULT STDMETHODCALLTYPE NextAsync(ULONG, IWbemObjectSink*) override { return WBEM_E_NOT_SUPPORTED; }
  HRESULT STDMETHODCALLTYPE Clone(IEnumWbemClassObject**) override { return WBEM_E_NOT_SUPPORTED; }
  HRESULT STDMETHODCALLTYPE Skip(long, ULONG) override { return WBEM_E_NOT_SUPPORTED; }
};

struct manual_event {
  HANDLE h;
  manual_event() : h(CreateEvent(nullptr, TRUE, FALSE, nullptr)) {}
  ~manual_event() {
    if (h != nullptr) CloseHandle(h);
  }
  manual_event(const manual_event&) = delete;
  manual_event& operator=(const manual_event&) = delete;
};

const std::list<std::string> no_columns;

}  // namespace

TEST(WmiAbortTest, has_next_keeps_polling_while_abort_is_not_signalled) {
  manual_event abort;
  ASSERT_NE(abort.h, nullptr);
  // Two provider timeouts, then "no more rows": the enumeration must ride out
  // the timeouts and end normally.
  fake_enumerator fake({WBEM_S_TIMEDOUT, WBEM_S_TIMEDOUT, WBEM_S_FALSE});

  wmi_impl::row_enumerator rows(no_columns, abort.h);
  rows.enumerator_obj = &fake;
  EXPECT_FALSE(rows.has_next());
  EXPECT_EQ(fake.next_calls, 3);
}

TEST(WmiAbortTest, has_next_throws_wmi_aborted_and_releases_enumerator_once_signalled) {
  manual_event abort;
  ASSERT_NE(abort.h, nullptr);
  // A provider that never answers: the only way out is the abort event.
  fake_enumerator fake({WBEM_S_TIMEDOUT, WBEM_S_TIMEDOUT, WBEM_S_TIMEDOUT, WBEM_S_TIMEDOUT});

  wmi_impl::row_enumerator rows(no_columns, abort.h);
  rows.enumerator_obj = &fake;
  const LONG refs_while_held = fake.refs();
  SetEvent(abort.h);
  EXPECT_THROW(rows.has_next(), wmi_impl::wmi_aborted);
  // Exactly one poll: the abort is noticed on the first timeout.
  EXPECT_EQ(fake.next_calls, 1);
  // Released: that is what cancels the outstanding semisynchronous operation.
  EXPECT_EQ(rows.enumerator_obj.p, nullptr);
  EXPECT_EQ(fake.refs(), refs_while_held - 1);
}

TEST(WmiAbortTest, wmi_aborted_is_not_a_wmi_exception) {
  // Collectors catch wmi_exception to decide "provider broken, disable"; an
  // abort must fly past those handlers.
  wmi_impl::wmi_aborted aborted;
  EXPECT_EQ(dynamic_cast<wmi_impl::wmi_exception*>(&aborted), nullptr);
  EXPECT_NE(dynamic_cast<std::exception*>(&aborted), nullptr);
  // ... but it is the portable stop marker, which is what a cross-platform
  // collector loop catches.
  EXPECT_NE(dynamic_cast<threads::stop_requested*>(&aborted), nullptr);
  EXPECT_STREQ(aborted.what(), "WMI query aborted");
}

TEST(WmiAbortTest, has_next_without_abort_event_is_unchanged) {
  fake_enumerator fake({WBEM_S_FALSE});
  wmi_impl::row_enumerator rows(no_columns);
  rows.enumerator_obj = &fake;
  EXPECT_FALSE(rows.has_next());
  EXPECT_EQ(fake.next_calls, 1);
}

TEST(WmiAbortTest, execute_with_signalled_abort_throws_before_connecting) {
  manual_event abort;
  ASSERT_NE(abort.h, nullptr);
  SetEvent(abort.h);
  // No COM initialisation in this test: if execute() reached ConnectServer it
  // would fail with a wmi_exception, not wmi_aborted.
  wmi_impl::query q("select Name from Win32_Processor", "root\\cimv2", "", "");
  EXPECT_THROW(q.execute(abort.h), wmi_impl::wmi_aborted);
  EXPECT_FALSE(q.instance.is_initialized);
}

// Live check that the semisynchronous path actually delivers rows for the
// class family the collectors care about: the cooked PerfFormattedData
// classes need the provider to take two samples, which is where a
// semisynchronous enumeration differs most from a blocking one.
TEST_F(WmiQueryTest, abortable_execute_delivers_perf_formatted_rows) {
  if (!com_initialized_) GTEST_SKIP() << "COM not initialized";
  manual_event abort;
  ASSERT_NE(abort.h, nullptr);
  wmi_impl::query q("select Name, DiskReadBytesPersec from Win32_PerfFormattedData_PerfDisk_PhysicalDisk", "root\\cimv2", "", "");
  try {
    const DWORD started = GetTickCount();
    wmi_impl::row_enumerator rows = q.execute(abort.h);
    int count = 0;
    while (rows.has_next()) {
      EXPECT_FALSE(rows.get_next().get_string("Name").empty());
      ++count;
    }
    const DWORD elapsed = GetTickCount() - started;
    EXPECT_GT(count, 0) << "no rows from the semisynchronous enumeration";
    EXPECT_LT(elapsed, 30000u) << "semisynchronous enumeration took " << elapsed << " ms";
  } catch (const wmi_impl::wmi_exception& ex) {
    GTEST_SKIP() << "WMI access failed: " << ex.what();
  }
}

#endif  // WIN32
