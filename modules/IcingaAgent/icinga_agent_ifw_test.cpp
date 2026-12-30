// SPDX-FileCopyrightText: 2004-2026 Michael Medin
// SPDX-License-Identifier: Apache-2.0 OR GPL-2.0-only

#include "icinga_agent_ifw.hpp"

#include <gtest/gtest.h>

#include "icinga_agent_execute.hpp"

namespace json = boost::json;
using namespace icinga_agent;

namespace {
typedef std::list<std::string> args;

translated_command plugin(const std::string &command, const char *macros) {
  const boost::optional<translated_command> t = translate_ifw_plugin(command, json::parse(macros).as_object());
  EXPECT_TRUE(static_cast<bool>(t)) << command;
  return t ? t.value() : translated_command();
}

std::string refusal(const std::string &command, const char *macros) {
  try {
    translate_ifw_plugin(command, json::parse(macros).as_object());
  } catch (const translation_error &e) {
    return e.what();
  }
  return "";
}
}  // namespace

TEST(IfwPlugins, RecognisedByName) {
  EXPECT_TRUE(is_ifw_plugin("Invoke-IcingaCheckCPU"));
  EXPECT_TRUE(is_ifw_plugin("invoke-icingacheckcpu"));
  EXPECT_TRUE(is_ifw_plugin("Invoke-IcingaCheckSomethingNew"));
  EXPECT_FALSE(is_ifw_plugin("check_cpu"));
  EXPECT_FALSE(is_ifw_plugin("disk-windows"));
  EXPECT_FALSE(is_ifw_plugin(""));
}

// As the plugins' own Icinga configuration sends them ("PowerShell Base"):
// the macros the command line uses, with the switches' defaults.
TEST(IfwPlugins, ParametersFromTheMacros) {
  const ifw_parameters p = read_ifw_parameters("invoke-icingacheckcpu", json::parse(R"({
      "ifw_api_command": "invoke-icingacheckcpu",
      "IcingaPowerShellBase_String_ExecutionPolicy": "ByPass",
      "IcingaCheckCPU_Object_Warning": "80",
      "IcingaCheckCPU_Object_Critical": 90,
      "IcingaCheckCPU_String_Core": "",
      "IcingaCheckCPU_Array_SocketFilter": [],
      "IcingaCheckCPU_Switchparameter_OverallOnly": true,
      "IcingaCheckCPU_Switchparameter_NoPerfData": false,
      "IcingaCheckMemory_Object_Warning": "1"
    })").as_object());
  // Empty values and switches that are off are not parameters, and neither
  // is anything that belongs to another plugin or to the base command.
  ASSERT_EQ(p.size(), 3u);
  EXPECT_EQ(p.at("warning").values, (std::vector<std::string>{"80"}));
  EXPECT_EQ(p.at("critical").values, (std::vector<std::string>{"90"}));
  EXPECT_TRUE(p.at("overallonly").is_switch);
}

// As "ifw-api" sends them: the parameters by name, with their values.
TEST(IfwPlugins, ParametersFromIfwApiArguments) {
  const ifw_parameters p = read_ifw_parameters("invoke-icingacheckcpu", json::parse(R"({
      "ifw_api_command": "invoke-icingacheckcpu",
      "ifw_api_arguments": {
        "Warning": {"value": "$my_warn$"},
        "-Critical": {"value": "$my_crit$"},
        "Core": {"value": "$unset$"},
        "OverallOnly": {"set_if": "$only$"},
        "NoPerfData": {"set_if": "$off$"},
        "SocketFilter": {"value": "$sockets$"}
      },
      "my_warn": "80", "my_crit": "90", "only": true, "off": false, "sockets": ["0", "1"],
      "IcingaCheckCPU_String_Core": "3"
    })").as_object());
  // The names in ifw_api_arguments decide, whatever the macros are called;
  // the Icinga<Plugin>_ macros beside them are not read a second time.
  ASSERT_EQ(p.size(), 4u);
  EXPECT_EQ(p.at("warning").values, (std::vector<std::string>{"80"}));
  EXPECT_EQ(p.at("critical").values, (std::vector<std::string>{"90"}));
  EXPECT_TRUE(p.at("overallonly").is_switch);
  EXPECT_EQ(p.at("socketfilter").values, (std::vector<std::string>{"0", "1"}));
}

TEST(IfwPlugins, Cpu) {
  // Every core and the system by default: the filter that keeps only the
  // total is lifted.
  translated_command t = plugin("Invoke-IcingaCheckCPU", R"({"IcingaCheckCPU_Object_Warning":"80","IcingaCheckCPU_Object_Critical":"90%"})");
  EXPECT_EQ(t.query, "check_cpu");
  EXPECT_EQ(t.arguments, (args{"filter=none", "w=~:80", "c=~:90"}));
  EXPECT_FALSE(t.fixed_arguments);

  t = plugin("invoke-icingacheckcpu", R"({"IcingaCheckCPU_Switchparameter_OverallOnly":true,"IcingaCheckCPU_Object_Critical":"95",
                                          "IcingaCheckCPU_String_ThresholdInterval":"5m","IcingaCheckCPU_Int32_Verbosity":2,
                                          "IcingaCheckCPU_Switchparameter_NoPerfData":true,"IcingaCheckCPU_Switchparameter_Limit100Percent":true})");
  EXPECT_EQ(t.arguments, (args{"time=5m", "w=none", "c=~:95"}));

  t = plugin("invoke-icingacheckcpu", R"({"IcingaCheckCPU_String_Core":"_Total","IcingaCheckCPU_Object_Warning":"10:90"})");
  EXPECT_EQ(t.arguments, (args{"w=10:90", "c=none"}));
  t = plugin("invoke-icingacheckcpu", R"({"IcingaCheckCPU_String_Core":"3"})");
  EXPECT_EQ(t.arguments, (args{"filter=core = 'core 3'", "w=none", "c=none"}));

  EXPECT_NE(refusal("invoke-icingacheckcpu", R"({"IcingaCheckCPU_Array_SocketFilter":["0"]})").find("-socketfilter"), std::string::npos);
  EXPECT_NE(refusal("invoke-icingacheckcpu", R"({"IcingaCheckCPU_String_Core":"all"})").find("-Core"), std::string::npos);
  EXPECT_NE(refusal("invoke-icingacheckcpu", R"({"IcingaCheckCPU_Object_Warning":"5GB"})").find("-Warning"), std::string::npos);
}

TEST(IfwPlugins, Memory) {
  // The plugin compares the memory in use; the query's short form bounds the
  // free memory, so these are expressions.
  translated_command t = plugin("invoke-icingacheckmemory", R"({"IcingaCheckMemory_Object_Warning":"80%","IcingaCheckMemory_Object_Critical":"12GB"})");
  EXPECT_EQ(t.query, "check_memory");
  EXPECT_EQ(t.arguments, (args{"type=physical", "warning=used > 80%", "critical=used > 12000000000b"}));
  t = plugin("invoke-icingacheckmemory", R"({"IcingaCheckMemory_Array_ExcludePageFile":["C:\\pagefile.sys"]})");
  EXPECT_EQ(t.arguments, (args{"type=physical", "warning=none", "critical=none"}));

  // A page file threshold is a second measurement the query does not make.
  const std::string why = refusal("invoke-icingacheckmemory", R"({"IcingaCheckMemory_Object_PageFileWarning":"80%","IcingaCheckMemory_Object_MemoryPagesSecCritical":100})");
  EXPECT_NE(why.find("-memorypagesseccritical"), std::string::npos) << why;
  EXPECT_NE(why.find("-pagefilewarning"), std::string::npos) << why;
}

TEST(IfwPlugins, PartitionSpace) {
  // Free space: what the query's own short form bounds.
  translated_command t = plugin("invoke-icingacheckpartitionspace", R"({
      "IcingaCheckPartitionSpace_Object_Warning":"20%:","IcingaCheckPartitionSpace_Object_Critical":"5GB:",
      "IcingaCheckPartitionSpace_Array_Include":["C:","d","E:\\"],"IcingaCheckPartitionSpace_Array_Exclude":["'F:'"],
      "IcingaCheckPartitionSpace_Array_RequiredPartition":["C:"]})");
  EXPECT_EQ(t.query, "check_drivesize");
  EXPECT_EQ(t.arguments, (args{"drive=C:", "drive=D:", "drive=E:", "exclude=F:", "require=C:", "w=20%:", "c=5000000000b:"}));

  // The same plugin on the space in use, by its switch or by its other name.
  t = plugin("invoke-icingacheckpartitionspace", R"({"IcingaCheckPartitionSpace_Switchparameter_CheckUsedSpace":true,
      "IcingaCheckPartitionSpace_Object_Warning":"80%"})");
  EXPECT_EQ(t.arguments, (args{"filter=mounted = 1 and type = 'fixed'", "warning=used > 80%", "critical=none"}));
  // Only fixed disks, as the plugin: no CD-ROM, no network drive. An exclude
  // or a required partition does not name what to check, so the filter stays.
  t = plugin("invoke-icingacheckpartitionspace", R"({"IcingaCheckPartitionSpace_Array_Exclude":["E:"],
      "IcingaCheckPartitionSpace_Array_RequiredPartition":["C:"],"IcingaCheckPartitionSpace_Object_Critical":"10%:"})");
  EXPECT_EQ(t.arguments, (args{"filter=mounted = 1 and type = 'fixed'", "exclude=E:", "require=C:", "w=none", "c=10%:"}));
  t = plugin("Invoke-IcingaCheckUsedPartitionSpace", R"({"IcingaCheckUsedPartitionSpace_Object_Warning":"80%",
      "IcingaCheckUsedPartitionSpace_Object_Critical":"90%","IcingaCheckUsedPartitionSpace_Array_Include":["Data Volume"],
      "IcingaCheckUsedPartitionSpace_Switchparameter_IgnoreEmptyChecks":true})");
  EXPECT_EQ(t.arguments, (args{"drive=Data Volume", "warning=used > 80%", "critical=used > 90%", "empty-state=ok"}));
}

// A switch given as a value in ifw_api_arguments is set by what the value
// says, not by being there.
TEST(IfwPlugins, SwitchGivenAsAValue) {
  const char *const off = R"({"ifw_api_arguments":{"CheckUsedSpace":{"value":"$x$"},"Warning":{"value":"$w$"}},"x":false,"w":"20%:"})";
  translated_command t = plugin("invoke-icingacheckpartitionspace", off);
  EXPECT_EQ(t.arguments, (args{"filter=mounted = 1 and type = 'fixed'", "w=20%:", "c=none"}));
  const char *const on = R"({"ifw_api_arguments":{"CheckUsedSpace":{"value":"$x$"},"Warning":{"value":"$w$"}},"x":true,"w":"80%"})";
  t = plugin("invoke-icingacheckpartitionspace", on);
  EXPECT_EQ(t.arguments, (args{"filter=mounted = 1 and type = 'fixed'", "warning=used > 80%", "critical=none"}));
}

TEST(IfwPlugins, Uptime) {
  translated_command t = plugin("invoke-icingacheckuptime", R"({"IcingaCheckUptime_String_Warning":"30d","IcingaCheckUptime_String_Critical":"15m:"})");
  EXPECT_EQ(t.query, "check_uptime");
  EXPECT_EQ(t.arguments, (args{"w=~:2592000", "c=900:"}));
  t = plugin("invoke-icingacheckuptime", "{}");
  EXPECT_EQ(t.arguments, (args{"w=none", "c=none"}));
}

TEST(IfwPlugins, Service) {
  translated_command t = plugin("invoke-icingacheckservice", R"({"IcingaCheckService_Array_Service":["Spooler","W32Time"],
      "IcingaCheckService_Array_Exclude":["sppsvc"]})");
  EXPECT_EQ(t.query, "check_service");
  EXPECT_EQ(t.arguments, (args{"exclude=sppsvc", "service=Spooler", "service=W32Time", "warning=none", "critical=state != 'running'",
                               "top-syntax=${status}: ${problem_list}"}));

  t = plugin("invoke-icingacheckservice", R"({"IcingaCheckService_Array_Service":["Fax"],"IcingaCheckService_String_Status":"Stopped",
      "IcingaCheckService_String_OverrideNotOk":"Warning","IcingaCheckService_Array_FilterStartupType":["Automatic","Manual"]})");
  EXPECT_EQ(t.arguments, (args{"service=Fax", "filter=start_type in ('auto', 'delayed', 'auto_trigger', 'delayed_trigger', 'demand')", "warning=state != 'stopped'", "critical=none",
                               "top-syntax=${status}: ${problem_list}"}));

  // Without a service: every automatic service, the query's own default.
  t = plugin("invoke-icingacheckservice", R"({"IcingaCheckService_Switchparameter_MitigateUnknown":true})");
  EXPECT_EQ(t.arguments, (args{"top-syntax=${status}: ${problem_list}"}));
  // ...with the plugin's excludes, and the same summary as with a service.
  t = plugin("invoke-icingacheckservice", R"({"IcingaCheckService_Array_Exclude":["cloudbase-init","sppsvc"]})");
  EXPECT_EQ(t.arguments, (args{"exclude=cloudbase-init", "exclude=sppsvc", "top-syntax=${status}: ${problem_list}"}));

  // The plugin's own defaults, spelled out, are still the defaults.
  t = plugin("invoke-icingacheckservice", R"({"IcingaCheckService_String_Status":"Running","IcingaCheckService_Array_FilterStartupType":["Automatic"],
      "IcingaCheckService_String_OverrideNotOk":"Critical"})");
  EXPECT_EQ(t.arguments, (args{"top-syntax=${status}: ${problem_list}"}));
  EXPECT_NE(refusal("invoke-icingacheckservice", R"({"IcingaCheckService_Array_FilterStartupType":["Manual"]})").find("need -Service"), std::string::npos);
  EXPECT_NE(refusal("invoke-icingacheckservice", R"({"IcingaCheckService_String_Status":"Stopped"})").find("need -Service"), std::string::npos);
  EXPECT_NE(refusal("invoke-icingacheckservice", R"({"IcingaCheckService_Array_Service":["x"],"IcingaCheckService_String_Status":"Asleep"})").find("-Status"),
            std::string::npos);
  EXPECT_NE(refusal("invoke-icingacheckservice", R"({"IcingaCheckService_Array_Service":["x"],"IcingaCheckService_String_OverrideNotFound":"Ok"})")
                .find("-overridenotfound"),
            std::string::npos);
}

TEST(IfwPlugins, ProcessCount) {
  translated_command t = plugin("invoke-icingacheckprocesscount", R"({"IcingaCheckProcessCount_Object_Warning":"300","IcingaCheckProcessCount_Object_Critical":"50:"})");
  EXPECT_EQ(t.query, "check_process");
  EXPECT_EQ(t.arguments, (args{"process=*", "warning=count > 300", "critical=count < 50", "top-syntax=${status}: ${count} processes",
                               "ok-syntax=${status}: ${count} processes"}));
  EXPECT_NE(refusal("invoke-icingacheckprocesscount", R"({"IcingaCheckProcessCount_Array_Process":["powershell"]})").find("-Process"), std::string::npos);
}

TEST(IfwPlugins, Users) {
  translated_command t = plugin("invoke-icingacheckusers", R"({"IcingaCheckUsers_Object_Warning":"8","IcingaCheckUsers_Object_Critical":"15",
      "IcingaCheckUsers_Array_Username":[],"IcingaCheckUsers_Switchparameter_NoPerfData":false,"IcingaCheckUsers_Int_Verbosity":0})");
  EXPECT_EQ(t.query, "check_users");
  EXPECT_EQ(t.arguments, (args{"warning=count > 8", "critical=count > 15", "empty-state=ignored"}));

  // One user: that user's sessions, and "1:" alerts when there is none.
  t = plugin("invoke-icingacheckusers", R"({"IcingaCheckUsers_Array_Username":["'backup'"],"IcingaCheckUsers_Object_Critical":"1:"})");
  EXPECT_EQ(t.arguments, (args{"filter=user regexp '(?i)backup'", "warning=none", "critical=count < 1", "empty-state=ignored"}));

  // The plugin finds "backup" under -Username Backup, so the case is not part
  // of the match, and what an expression would read as its own stands for
  // itself.
  t = plugin("invoke-icingacheckusers", R"({"IcingaCheckUsers_Array_Username":["Backup"]})");
  EXPECT_EQ(t.arguments.front(), "filter=user regexp '(?i)Backup'");
  t = plugin("invoke-icingacheckusers", R"({"IcingaCheckUsers_Array_Username":["svc.sql-01$"]})");
  EXPECT_EQ(t.arguments.front(), "filter=user regexp '(?i)svc[.]sql[-]01[$]'");

  // Several are each held against the thresholds, which one count cannot say.
  EXPECT_NE(refusal("invoke-icingacheckusers", R"({"IcingaCheckUsers_Array_Username":["a","b"]})").find("-Username"), std::string::npos);
  EXPECT_NE(refusal("invoke-icingacheckusers", R"({"IcingaCheckUsers_Array_Username":["o'brien"]})").find("-Username"), std::string::npos);
  EXPECT_NE(refusal("invoke-icingacheckusers", R"({"IcingaCheckUsers_Array_Username":["CORP\\backup"]})").find("without a domain"), std::string::npos);
}

TEST(IfwPlugins, OnlyTheTranslatedOnes) {
  EXPECT_FALSE(translate_ifw_plugin("Invoke-IcingaCheckEventlog", json::object()));
  EXPECT_FALSE(translate_ifw_plugin("check_cpu", json::object()));
  EXPECT_EQ(ifw_translations().size(), 8u);
}

// Through parse_execute_command, in both shapes a master sends.
TEST(IfwPlugins, InAnExecuteCommand) {
  const translation_config config;
  // "PowerShell Base": the command's own name, ifw_api_command in lower case.
  query_request req = parse_execute_command(json::parse(R"({"command_type":"check_command","command":"Invoke-IcingaCheckCPU","host":"h","service":"cpu",
      "macros":{"ifw_api_command":"invoke-icingacheckcpu","IcingaPowerShellBase_String_ExecutionPolicy":"ByPass",
                "IcingaCheckCPU_Object_Warning":"80","IcingaCheckCPU_Switchparameter_OverallOnly":true}})"), config);
  EXPECT_TRUE(req.error.empty()) << req.error;
  EXPECT_EQ(req.query, "check_cpu");
  EXPECT_EQ(req.arguments, (args{"w=~:80", "c=none"}));

  // "ifw-api", under a name of the user's own.
  req = parse_execute_command(json::parse(R"({"command_type":"check_command","command":"my-cpu","host":"h",
      "macros":{"ifw_api_command":"Invoke-IcingaCheckCPU","ifw_api_arguments":{"Warning":{"value":"$w$"},"OverallOnly":{"set_if":"$o$"}},"w":"80","o":true}})"),
                              config);
  EXPECT_TRUE(req.error.empty()) << req.error;
  EXPECT_EQ(req.query, "check_cpu");
  EXPECT_EQ(req.arguments, (args{"w=~:80", "c=none"}));

  // A parameter without a counterpart is an error on the check.
  req = parse_execute_command(json::parse(R"({"command_type":"check_command","command":"Invoke-IcingaCheckCPU","host":"h",
      "macros":{"ifw_api_command":"invoke-icingacheckcpu","IcingaCheckCPU_Array_SocketFilter":["1"]}})"), config);
  EXPECT_NE(req.error.find("Cannot translate the Icinga for Windows plugin 'Invoke-IcingaCheckCPU'"), std::string::npos) << req.error;
  EXPECT_NE(req.error.find("-socketfilter"), std::string::npos) << req.error;

  // A plugin without a translation is passed on as before: the agent has no
  // such query and says so.
  req = parse_execute_command(json::parse(R"({"command_type":"check_command","command":"Invoke-IcingaCheckEventlog","host":"h",
      "macros":{"ifw_api_command":"invoke-icingacheckeventlog"}})"), config);
  EXPECT_TRUE(req.error.empty());
  EXPECT_EQ(req.query, "invoke-icingacheckeventlog");
}

TEST(IfwPlugins, AliasesLocalQueriesAndTheSwitch) {
  const char *const call = R"({"command_type":"check_command","command":"Invoke-IcingaCheckCPU","host":"h",
      "macros":{"ifw_api_command":"invoke-icingacheckcpu","IcingaCheckCPU_Object_Warning":"80"}})";

  // An alias under the command's name answers it instead.
  translation_config aliased;
  aliased.aliases["Invoke-IcingaCheckCPU"] = command_alias{"check_cpu", {"time=1m", "warning=load > $IcingaCheckCPU_Object_Warning$"}};
  query_request req = parse_execute_command(json::parse(call), aliased);
  EXPECT_EQ(req.query, "check_cpu");
  EXPECT_EQ(req.arguments, (args{"time=1m", "warning=load > 80"}));

  // So does a query the agent already has under the plugin's name.
  translation_config local;
  local.is_local_query = [](const std::string &name) { return name == "invoke-icingacheckcpu"; };
  req = parse_execute_command(json::parse(call), local);
  EXPECT_EQ(req.query, "invoke-icingacheckcpu");

  // And with the built-in translations off the plugin is passed on untouched.
  translation_config off;
  off.builtin = false;
  req = parse_execute_command(json::parse(call), off);
  EXPECT_EQ(req.query, "invoke-icingacheckcpu");
  EXPECT_TRUE(req.arguments.empty());
}
