from module_json import load_module_json, command_aliases
from optparse import OptionParser
from jinja2 import Environment
import hashlib
import re
import os
DEF_TEMPLATE = """
LIBRARY	{{module.name}}

EXPORTS
	NSModuleHelperInit
	NSLoadModuleEx
{% if module.on_start %}
	NSStartModule
{% endif %}
{% if module.prepare_shutdown %}
	NSPrepareShutdown
{% endif %}
	NSUnloadModule
	NSGetModuleName
	NSGetModuleDescription
	NSGetModuleVersion
	NSGetModuleFlags
	NSGetModuleCategory
	NSHasCommandHandler
	NSHasMessageHandler
	NSHandleMessage
	NSHandleCommand
	NSDeleteBuffer
{% if module.channels %}
	NSHasNotificationHandler
	NSHandleNotification
{% endif %}
{% if module.cli %}
	NSCommandLineExec
{% endif %}
{% if module.metrics == "produce" or module.metrics == "both" %}
	NSFetchMetrics
{% endif %}
{% if module.metrics == "consume" or module.metrics == "both" %}
	NSSubmitMetrics
{% endif %}
{% if module.facts %}
	NSFetchFacts
{% endif %}
{% if module.diagnostics == "produce" %}
	NSFetchDiagnostics
{% endif %}
{% if module.discovery %}
	NSFetchDiscovery
{% endif %}
{% if module.events %}
	NSOnEvent
{% endif %}
"""

RC_TEMPLATE = """
#include <version.hpp>

/////////////////////////////////////////////////////////////////////// 
// 
// Version
// 

1 VERSIONINFO
 FILEVERSION PRODUCTVER
 PRODUCTVERSION PRODUCTVER
 FILEFLAGSMASK 0x3fL
#ifdef _DEBUG
 FILEFLAGS 0x1L
#else
 FILEFLAGS 0x0L
#endif
 FILEOS 0x40004L
 FILETYPE 0x2L
 FILESUBTYPE 0x0L
BEGIN
    BLOCK "StringFileInfo"
    BEGIN
        BLOCK "040904B0"
        BEGIN
            VALUE "CompanyName", "MySolutions Nordic (Michael Medin)\\0"
            VALUE "FileDescription", "{{module.description|rcstring}}\\0"
            VALUE "FileVersion", STRPRODUCTVER "\\0"
            VALUE "InternalName", "{{module.name}}\\0"
            VALUE "LegalCopyright", "Copyright (C) 2014 - Michael Medin\\0"
            VALUE "OriginalFilename", "{{module.name|upper}}.DLL\\0"
            VALUE "ProductName", "NSClient++ Module: {{module.name}}\\0"
            VALUE "ProductVersion", STRPRODUCTVER "\\0"
        END
    END
    BLOCK "VarFileInfo"
    BEGIN
        VALUE "Translation", 0x409, 1200
    END
END
"""

CPP_TEMPLATE = """#include "module.hpp"
#ifdef WIN32
#define WIN32_LEAN_AND_MEAN		// Exclude rarely-used stuff from Windows headers
#include <windows.h>
#endif
{%if module.managed %}
#include <managed/convert.hpp>
using namespace Google::Protobuf;
{% else %}
#include <nscapi/nscapi_helper_singleton.hpp>
#include <nscapi/nscapi_plugin_impl.hpp>
#include <nscapi/nscapi_plugin_wrapper.hpp>
#include <nscapi/protobuf/functions_status.hpp>
#include <nscapi/protobuf/functions_response.hpp>
#include <nscapi/protobuf/functions_query.hpp>
#include <nscapi/protobuf/functions_submit.hpp>
#include <nscapi/protobuf/functions_exec.hpp>
#include <nscapi/protobuf/functions_convert.hpp>
#include <nscapi/protobuf/functions_perfdata.hpp>
#include <nscapi/protobuf/functions_copy.hpp>
#include <nscapi/protobuf/nagios.hpp>
#include <nscapi/protobuf/command.hpp>
{% if module.metrics %}
#include <nscapi/protobuf/metrics.hpp>
{% endif %}
{% if module.facts %}
#include <nscapi/nscapi_facts_helper.hpp>
{% endif %}
{% if module.diagnostics == "produce" %}
#include <nscapi/nscapi_diagnostics_helper.hpp>
{% endif %}
{% if module.discovery %}
#include <nscapi/nscapi_discovery_helper.hpp>
{% endif %}
{% if module.cli == "verbs" %}
#include <nscapi/nscapi_core_helper.hpp>
{% endif %}
{%if module.log_handler %}
#include <nscapi/protobuf/log.hpp>
{% endif %}

#include <nscapi/command_proxy.hpp>
#include <nscapi/command_client.hpp>
namespace ch = nscapi::command_helper;
{% endif %}

#include <str/utf8.hpp>

/**
 * New version of the load call.
 * Start the background collector thread and let it run until unloadModule() is called.
 * @return true
 */
bool {{module.name}}Module::loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode) {
	try {
		if (mode == NSCAPI::reloadStart) {
{% if module.reload %}
			return impl_->loadModuleEx(alias, mode);
{% else %}
{% if module.loaders == "both" or module.loaders == "unload" %}
			if (impl_) {
				impl_->unloadModule();
			}
{% endif %}
			mode = NSCAPI::normalStart;
{% endif %}
		} else {
			if (impl_) {
				unloadModule();
			}
			impl_.reset(new {{module.name}});
			impl_->set_id(get_id());
{%if options.hasRegisterCommand %}
			registerCommands();
{% endif %}
{% if module.cli == "verbs" %}
			registerCli();
{% endif %}
		}
{% if module.loaders == "both" or module.loaders == "load" %}
		return impl_->loadModuleEx(alias, mode);
{% else %}
		return true;
{% endif %}
{%if module.managed %}
	} catch (System::Exception ^e) {
		NSC_LOG_ERROR("Failed to load CheckPowershell: " + to_nstring(e->Message));
		return false;
{% endif %}
	} catch (std::exception &e) {
		NSC_LOG_ERROR_EXR("Failed to load {{module.name}}: ", e);
		return false;
	} catch (...) {
		NSC_LOG_ERROR_EX("Failed to load {{module.name}}: ");
		return false;
	}
}

{% if module.on_start %}
/**
 * Called after all plugins have been loaded.
 * @return true
 */
bool {{module.name}}Module::startModule() {
	try {
		return impl_->startModule();
{%if module.managed %}
	} catch (System::Exception ^e) {
		NSC_LOG_ERROR("Failed to load CheckPowershell: " + to_nstring(e->Message));
		return false;
{% endif %}
	} catch (std::exception &e) {
		NSC_LOG_ERROR_EXR("Failed to load {{module.name}}: ", e);
		return false;
	} catch (...) {
		NSC_LOG_ERROR_EX("Failed to load {{module.name}}: ");
		return false;
	}
}

{% endif %}
{% if module.prepare_shutdown %}
/**
 * Called once per plugin before any plugin is unloaded so that long running
 * work (background threads, listeners) can be drained while peer plugins
 * are still alive.
 */
bool {{module.name}}Module::prepareShutdown() {
	try {
		if (impl_) {
			impl_->prepareShutdown();
		}
		return true;
	} catch (std::exception &e) {
		NSC_LOG_ERROR_EXR("Failed to prepare shutdown of {{module.name}}: ", e);
		return false;
	} catch (...) {
		NSC_LOG_ERROR_EX("Failed to prepare shutdown of {{module.name}}: ");
		return false;
	}
}

{% endif %}
bool {{module.name}}Module::unloadModule() {
	bool ret = false;
	if (impl_) {
{% if module.loaders == "both" or module.loaders == "unload" %}
		ret = impl_->unloadModule();
{% else %}
		ret = true;
{% endif %}
	}
	impl_.reset();
	return ret;
}

{% if module.commands or module.command_fallback%}
/**
 * Main command parser and delegator.
 *
 * @param char_command The command name (string)
 * @param request The request packet
 * @param response The response packet
 * @return status code
 */
NSCAPI::nagiosReturn {{module.name}}Module::handleRAWCommand(const std::string &request, std::string &response) {
{%if module.managed %}
	PB::Commands::QueryResponseMessage^ response_message = gcnew PB::Commands::QueryResponseMessage();
{% else %}
	PB::Commands::QueryResponseMessage response_message;
{% endif %}
	try {
{%if module.managed %}
		PB::Commands::QueryRequestMessage^ request_message = PB::Commands::QueryRequestMessage::Parser->ParseFrom(to_pbd(request));
{% else %}
		PB::Commands::QueryRequestMessage request_message;
		request_message.ParseFromString(request);
		nscapi::protobuf::functions::make_return_header(response_message.mutable_header(), request_message.header());

		if (!impl_) {
			return NSCAPI::cmd_return_codes::returnIgnored;
		}
{% endif %}
{% if module.command_fallback_raw %}
				impl_->query_fallback(request_message, response_message);
{% else %}
{%if module.managed %}
		for (int i=0;i<request_message->Payload->Count;i++) {
			PB::Commands::QueryRequestMessage::Types::Request^ request_payload = request_message->Payload[i];
{% else %}
		for (int i=0;i<request_message.payload_size();i++) {
			PB::Commands::QueryRequestMessage::Request request_payload = request_message.payload(i);
{% endif %}
			if (!impl_) {
				return NSCAPI::cmd_return_codes::returnIgnored;
{% for cmd in module.commands %}
{% set cmd_name = cmd.name +"_" if cmd.name == module.name else cmd.name %}
{% if cmd.no_mapping %}
{% elif cmd.raw_mapping %}
			} else if (request_payload.command() == "{{cmd.name|lower}}") {
				impl_->{{cmd_name}}("{{cmd.name|lower}}", request_message, &response_message);
				nscapi::protobuf::functions::make_valid_utf8(response_message);
				response_message.SerializeToString(&response);
				return NSCAPI::cmd_return_codes::isSuccess;
{% elif cmd.nagios %}
			} else if (request_payload.command() == "{{cmd.name|lower}}") {
				std::string msg, perf;
				std::list<std::string> args;
				for (int i=0;i<request_payload.arguments_size();i++) {
					args.push_back(request_payload.arguments(i));
				}
				NSCAPI::nagiosReturn ret = impl_->{{cmd_name}}(request_payload.target(), boost::algorithm::to_lower_copy(request_payload.command()), args, msg, perf);
				PB::Commands::QueryResponseMessage::Response *response_payload = response_message.add_payload();
				response_payload->set_command(request_payload.command());
				response_payload->set_message(msg);
				response_payload->set_result(nscapi::protobuf::functions::nagios_status_to_gpb(ret));
				if (!perf.empty())
					nscapi::protobuf::functions::parse_performance_data(response_payload, perf);
{% elif cmd.request %}
			} else if (request_payload.command() == "{{cmd.name|lower}}") {
				PB::Commands::QueryResponseMessage::Response *response_payload = response_message.add_payload();
				response_payload->set_command(request_payload.command());
				impl_->{{cmd_name}}(request_payload, response_payload, request_message);
{% elif cmd.legacy %}
			} else if (request_payload.command() == "{{cmd.name|lower}}") {
				std::string msg, perf;
				std::list<std::string> args;
				for (int i=0;i<request_payload.arguments_size();i++) {
					args.push_back(request_payload.arguments(i));
				}
				NSCAPI::nagiosReturn ret = impl_->{{cmd_name}}(request_payload.target(), boost::algorithm::to_lower_copy(request_payload.command()), args, msg, perf);
				PB::Commands::QueryResponseMessage::Response *response_payload = response_message.add_payload();
				response_payload->set_command(request_payload.command());
				response_payload->set_message(msg);
				response_payload->set_result(nscapi::protobuf::functions::nagios_status_to_gpb(ret));
				if (!perf.empty())
					nscapi::protobuf::functions::parse_performance_data(response_payload, perf);
{% else %}
			} else if (request_payload.command() == "{{cmd.name|lower}}") {
				PB::Commands::QueryResponseMessage::Response *response_payload = response_message.add_payload();
				response_payload->set_command(request_payload.command());
				impl_->{{cmd_name}}(request_payload, response_payload);
{% endif %}
{% endfor %}
{% if module.command_fallback %}
			} else {
{%if module.managed %}
				PB::Commands::QueryResponseMessage::Types::Response^ query_builder = gcnew PB::Commands::QueryResponseMessage::Types::Response();
				query_builder->Command = request_payload->Command;
				impl_->query_fallback(request_payload, query_builder, request_message);
				response_message->Payload->Add(query_builder);
{% else %}
				PB::Commands::QueryResponseMessage::Response *response_payload = response_message.add_payload();
				response_payload->set_command(request_payload.command());
				impl_->query_fallback(request_payload, response_payload, request_message);
{% endif %}
{% endif %}
			}
		}
{% endif %}
{%if module.managed %}
	} catch (System::Exception ^e) {
        response_message->Payload->Clear();
		PB::Commands::QueryResponseMessage::Types::Response^ query_builder = gcnew PB::Commands::QueryResponseMessage::Types::Response();
		query_builder->Result = PB::Common::ResultCode::Unknown;
		response_message->Payload->Add(query_builder);
	} catch (const std::exception &e) {
        response_message->Payload->Clear();
		PB::Commands::QueryResponseMessage::Types::Response^ query_builder = gcnew PB::Commands::QueryResponseMessage::Types::Response();
		query_builder->Result = PB::Common::ResultCode::Unknown;
		response_message->Payload->Add(query_builder);
	} catch (...) {
        response_message->Payload->Clear();
		PB::Commands::QueryResponseMessage::Types::Response^ query_builder = gcnew PB::Commands::QueryResponseMessage::Types::Response();
		query_builder->Result = PB::Common::ResultCode::Unknown;
		response_message->Payload->Add(query_builder);
	}
	response = to_nstring(MessageExtensions::ToByteArray(response_message));
	return NSCAPI::cmd_return_codes::isSuccess;
{% else %}
	} catch (const std::exception &e) {
        response_message.clear_payload();
        ::PB::Commands::QueryResponseMessage::Response *payload = response_message.add_payload();
        payload->set_command("");
        payload->set_result(PB::Common::ResultCode::UNKNOWN);
        payload->add_lines()->set_message(std::string("Failed to process command : ") + utf8::utf8_from_native(e.what()));
	} catch (...) {
        response_message.clear_payload();
        ::PB::Commands::QueryResponseMessage::Response *payload = response_message.add_payload();
        payload->set_command("");
        payload->set_result(PB::Common::ResultCode::UNKNOWN);
        payload->add_lines()->set_message("Failed to process command ");
	}
    nscapi::protobuf::functions::make_valid_utf8(response_message);
    response_message.SerializeToString(&response);
    return NSCAPI::cmd_return_codes::isSuccess;
{% endif %}
}

{%if options.hasRegisterCommand %}
void {{module.name}}Module::registerCommands() {
	ch::command_registry registry(nscapi::command_proxy::create(get_id(), get_core()));
	registry.command()
{% for cmd in module.commands %}
{% if cmd.alias and cmd.alias|length == 1 %}
        (
            "{{cmd.name}}", "{{cmd.alias[0]}}",
            "{{cmd.description}}"
{% if "query" in cmd.types %}
            "\\n\\n"
            "The {{cmd.name}} command is a query based command which means it has a filter where you can use a filter expression with filter keywords to define which rows are relevant to the check.\\n"
            "The filter is written using the filter query language and in it you can use various filter keywords to define the filtering logic.\\n"
            "The filter keywords can also be used to create the bound expressions for the warning and critical which defines when a check returns warning or critical."
{% endif %}
            , {% if cmd.experimental %}ch::stability::experimental{% else %}ch::stability::stable{% endif %}
        )
{% else %}
        (
            "{{cmd.name}}",
            "{{cmd.description}}"
{% if "query" in cmd.types %}
            "\\n\\n"
            "The {{cmd.name}} command is a query based command which means it has a filter where you can use a filter expression with filter keywords to define which rows are relevant to the check.\\n"
            "The filter is written using the filter query language and in it you can use various filter keywords to define the filtering logic.\\n"
            "The filter keywords can also be used to create the bound expressions for the warning and critical which defines when a check returns warning or critical."
{% endif %}
            , {% if cmd.experimental %}ch::stability::experimental{% else %}ch::stability::stable{% endif %}
        )
{% endif %}
{% endfor %}
		;
/*
	registry.add_metadata(_T("check_cpu"))
		(_T("guide"), _T("http://nsclient.org/nscp/wiki/doc/usage/nagios/nsca"))
		;
*/
	registry.register_all();
}
{% endif %}
{% else %}
{%if options.hasRegisterCommand %}
void {{module.name}}Module::registerCommands() {}
{% endif %}
{% endif %}

{%if module.log_handler %}
void {{module.name}}Module::handleMessageRAW(std::string data) {
	try {
		PB::Log::LogEntry message;
		message.ParseFromString(data);
		if (!impl_) {
			return;
		} else {
			for (int i=0;i<message.entry_size();i++) {
				impl_->handleLogMessage(message.entry(i));
			}
		}
	} catch (const std::exception &) {
		// Ignored since loggers cant log
	} catch (...) {
		// Ignored since loggers cant log
	}
}
{% endif %}

{% if module.channels %}
NSCAPI::nagiosReturn {{module.name}}Module::handleRAWNotification(const char* char_channel, const std::string &request, std::string &response) {
	const std::string channel = char_channel;
    PB::Commands::SubmitResponseMessage response_message;
	try {
{% if module.channels == "raw" %}
		if (!impl_) {
			return NSCAPI::cmd_return_codes::returnIgnored;
		}
		PB::Commands::SubmitRequestMessage request_message;
		request_message.ParseFromString(request);
		nscapi::protobuf::functions::make_return_header(response_message.mutable_header(), request_message.header());
		impl_->handleNotification(channel, request_message, &response_message);
{% else %}
		PB::Commands::SubmitRequestMessage request_message;
		request_message.ParseFromString(request);
		nscapi::protobuf::functions::make_return_header(response_message.mutable_header(), request_message.header());

		for (int i=0;i<request_message.payload_size();i++) {
			PB::Commands::QueryResponseMessage::Response request_payload = request_message.payload(i);
			if (!impl_) {
				return NSCAPI::cmd_return_codes::returnIgnored;
			} else {
				PB::Commands::SubmitResponseMessage::Response *response_payload = response_message.add_payload();
				response_payload->set_command(request_payload.command());
				impl_->handleNotification(channel, request_payload, response_payload, request_message);
			}
		}
{% endif %}
	} catch (const std::exception &e) {
        PB::Commands::SubmitResponseMessage::Response *payload = response_message.add_payload();
        payload->set_command("");
        payload->mutable_result()->set_message(std::string("Failed to process submission on ") + channel + ": " + utf8::utf8_from_native(e.what()));
        payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
	} catch (...) {
        PB::Commands::SubmitResponseMessage::Response *payload = response_message.add_payload();
        payload->set_command("");
        payload->mutable_result()->set_message(std::string("Failed to process submission on ") + channel);
        payload->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
	}
    nscapi::protobuf::functions::make_valid_utf8(response_message);
    response_message.SerializeToString(&response);
    return NSCAPI::cmd_return_codes::isSuccess;
}
{% endif %}

{%if module.cli == "legacy" %}
NSCAPI::nagiosReturn {{module.name}}Module::commandRAWLineExec(int target_mode, const std::string &request, std::string &response) {
	try {
		PB::Commands::ExecuteRequestMessage request_message;
		PB::Commands::ExecuteResponseMessage response_message;
		request_message.ParseFromString(request);
		nscapi::protobuf::functions::make_return_header(response_message.mutable_header(), request_message.header());

		bool found = false;
		for (int i=0;i<request_message.payload_size();i++) {
			const PB::Commands::ExecuteRequestMessage::Request &request_payload = request_message.payload(i);
			if (!impl_) {
				nscapi::protobuf::functions::create_simple_exec_response_unknown("", std::string("Internal error"), response);
				return NSCAPI::cmd_return_codes::isSuccess;
			} else {
				PB::Commands::ExecuteResponseMessage::Response *response_payload = response_message.add_payload();
				response_payload->set_command(request_payload.command());
				std::string output;
				std::list<std::string> args;
				for (int j=0;j<request_payload.arguments_size();++j)
					args.push_back(request_payload.arguments(j));
				int ret = impl_->commandLineExec(target_mode, request_payload.command(), args, output);
				if (ret != NSCAPI::cmd_return_codes::returnIgnored) {
					found = true;
					response_payload->set_result(nscapi::protobuf::functions::nagios_status_to_gpb(ret));
					response_payload->set_message(output);
				}
			}
		}
		if (found) {
			nscapi::protobuf::functions::make_valid_utf8(response_message);
			response_message.SerializeToString(&response);
			return NSCAPI::cmd_return_codes::isSuccess;
		}
		return NSCAPI::cmd_return_codes::returnIgnored;
	} catch (const std::exception &e) {
		nscapi::protobuf::functions::create_simple_exec_response_unknown("", std::string("Failed to process command: ") + utf8::utf8_from_native(e.what()), response);
		return NSCAPI::cmd_return_codes::isSuccess;
	} catch (...) {
		nscapi::protobuf::functions::create_simple_exec_response_unknown("", "Failed to process command", response);
		return NSCAPI::cmd_return_codes::isSuccess;
	}
}
{% elif module.cli == "pass-through" %}
NSCAPI::nagiosReturn {{module.name}}Module::commandRAWLineExec(int target_mode, const std::string &request, std::string &response) {
	return impl_->commandLineExec(target_mode, request, response);
}
{% elif module.cli == "raw" %}
NSCAPI::nagiosReturn {{module.name}}Module::commandRAWLineExec(int target_mode, const std::string &request, std::string &response) {
	try {
		PB::Commands::ExecuteRequestMessage request_message;
		PB::Commands::ExecuteResponseMessage response_message;
		request_message.ParseFromString(request);
		if (!impl_->commandLineExec(target_mode, request_message, response_message))
			return NSCAPI::cmd_return_codes::returnIgnored;
		nscapi::protobuf::functions::make_valid_utf8(response_message);
		response_message.SerializeToString(&response);
		return NSCAPI::cmd_return_codes::isSuccess;
	} catch (const std::exception &e) {
		nscapi::protobuf::functions::create_simple_exec_response_unknown("", std::string("Failed to process command: ") + utf8::utf8_from_native(e.what()), response);
		return NSCAPI::cmd_return_codes::isSuccess;
	} catch (...) {
		nscapi::protobuf::functions::create_simple_exec_response_unknown("", "Failed to process command", response);
		return NSCAPI::cmd_return_codes::isSuccess;
	}
}
{% elif module.cli == "verbs" %}
// The module commands module.json declares under "cli". Registered with the
// core, which then resolves the verb, answers `help` and an unknown verb from
// these declarations, and calls in here with the verb in `command`.
void {{module.name}}Module::registerCli() {
	nscapi::core_helper helper(get_core(), get_id());
{% for verb in module.cli_verbs %}
	helper.register_exec_command("{{verb.name|cstring}}", "{{verb.description|cstring}}");
{% endfor %}
}
NSCAPI::nagiosReturn {{module.name}}Module::commandRAWLineExec(int target_mode, const std::string &request, std::string &response) {
	try {
		PB::Commands::ExecuteRequestMessage request_message;
		PB::Commands::ExecuteResponseMessage response_message;
		request_message.ParseFromString(request);
		nscapi::protobuf::functions::make_return_header(response_message.mutable_header(), request_message.header());
		if (!impl_) return NSCAPI::cmd_return_codes::returnIgnored;

		bool found = false;
		for (int i=0;i<request_message.payload_size();i++) {
			PB::Commands::ExecuteRequestMessage::Request request_payload = request_message.payload(i);
			// A core that does not resolve the verb hands it over as the first
			// argument of a request aimed at this module.
			if (request_payload.command().empty() && target_mode == NSCAPI::target_module && request_payload.arguments_size() > 0) {
				request_payload.set_command(request_payload.arguments(0));
				request_payload.mutable_arguments()->erase(request_payload.mutable_arguments()->begin());
			}
			const std::string verb = request_payload.command();
			// Only a declared verb reaches the module: anything else is "not
			// for this module", never a call the module has to defend against.
			static const char *const declared[] = {
{% for verb in module.cli_verbs %}
				"{{verb.name|cstring}}",
{% endfor %}
			};
			bool is_declared = false;
			for (const char *name : declared) {
				if (verb == name) is_declared = true;
			}
			if (!is_declared) continue;
			found = true;
			PB::Commands::ExecuteResponseMessage::Response *response_payload = response_message.add_payload();
			response_payload->set_id(request_payload.id());
			response_payload->set_command(verb);
			try {
{% for verb in module.cli_verbs %}
				if (verb == "{{verb.name|cstring}}") impl_->{{verb.method}}(request_payload, response_payload);
{% endfor %}
			} catch (const std::exception &e) {
				nscapi::protobuf::functions::set_response_bad(*response_payload, "Failed to run " + verb + ": " + utf8::utf8_from_native(e.what()));
			} catch (...) {
				nscapi::protobuf::functions::set_response_bad(*response_payload, "Failed to run " + verb);
			}
		}
		if (!found) return NSCAPI::cmd_return_codes::returnIgnored;
		nscapi::protobuf::functions::make_valid_utf8(response_message);
		response_message.SerializeToString(&response);
		return NSCAPI::cmd_return_codes::isSuccess;
	} catch (const std::exception &e) {
		nscapi::protobuf::functions::create_simple_exec_response_unknown("", std::string("Failed to process command: ") + utf8::utf8_from_native(e.what()), response);
		return NSCAPI::cmd_return_codes::isSuccess;
	} catch (...) {
		nscapi::protobuf::functions::create_simple_exec_response_unknown("", "Failed to process command", response);
		return NSCAPI::cmd_return_codes::isSuccess;
	}
}
{% elif module.cli %}
NSCAPI::nagiosReturn {{module.name}}Module::commandRAWLineExec(int target_mode, const std::string &request, std::string &response) {
	try {
		PB::Commands::ExecuteRequestMessage request_message;
		PB::Commands::ExecuteResponseMessage response_message;
		request_message.ParseFromString(request);
		nscapi::protobuf::functions::make_return_header(response_message.mutable_header(), request_message.header());

		bool found = false;
		for (int i=0;i<request_message.payload_size();i++) {
			PB::Commands::ExecuteRequestMessage::Request request_payload = request_message.payload(i);
			if (!impl_) {
				return NSCAPI::cmd_return_codes::returnIgnored;
			} else {
				PB::Commands::ExecuteResponseMessage::Response *response_payload = response_message.add_payload();
				response_payload->set_command(request_payload.command());
				if (!impl_->commandLineExec(target_mode, request_payload, response_payload, request_message)) {
					// TODO: remove payloads here!
				} else {
					found = true;
				}
			}
		}
		if (found) {
			nscapi::protobuf::functions::make_valid_utf8(response_message);
			response_message.SerializeToString(&response);
			return NSCAPI::cmd_return_codes::isSuccess;
		}
		return NSCAPI::cmd_return_codes::returnIgnored;
	} catch (const std::exception &e) {
		nscapi::protobuf::functions::create_simple_exec_response_unknown("", std::string("Failed to process command: ") + utf8::utf8_from_native(e.what()), response);
		return NSCAPI::cmd_return_codes::isSuccess;
	} catch (...) {
		nscapi::protobuf::functions::create_simple_exec_response_unknown("", "Failed to process command", response);
		return NSCAPI::cmd_return_codes::isSuccess;
	}
}
{% endif %}


{% if module.metrics == "produce" or module.metrics == "both" %}
int {{module.name}}Module::fetchMetrics(std::string &reply) {
	PB::Metrics::MetricsMessage response_message;
	PB::Metrics::MetricsMessage::Response *response = response_message.add_payload();
	try {
		impl_->fetchMetrics(response);
		response->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_OK);
	} catch (const std::exception &e) {
		response->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
		response->mutable_result()->set_message(utf8::utf8_from_native(e.what()));
	} catch (...) {
		response->mutable_result()->set_code(PB::Common::Result_StatusCodeType_STATUS_ERROR);
		response->mutable_result()->set_message("Unknown exception");
	}
	response_message.SerializeToString(&reply);
	return NSCAPI::api_return_codes::isSuccess;
}
{% endif %}
{% if module.facts %}
int {{module.name}}Module::fetchFacts(const std::string &request_buffer, std::string &response_buffer) {
	const nscapi::facts::request request(request_buffer);
	nscapi::facts::response response;
	try {
		impl_->fetchFacts(request, response);
	} catch (const std::exception &e) {
		// A failed round, not an empty one: the core keeps the sets it has
		// rather than reading silence as "no longer produced".
		response.failed(std::string("Failed to collect facts: ") + utf8::utf8_from_native(e.what()));
	} catch (...) {
		response.failed("Failed to collect facts");
	}
	response_buffer = response.serialize();
	return NSCAPI::api_return_codes::isSuccess;
}
{% endif %}
{% if module.diagnostics == "produce" %}
namespace {
// Every string in a section is a protobuf string, which must be valid UTF-8:
// one stray byte in a process name would otherwise fail the whole serialise
// and cost every section this module produces.
void make_valid_diagnostics(PB::Diagnostics::DiagnosticsMessage &message) {
	for (PB::Diagnostics::Section &s : *message.mutable_sections()) {
		s.set_name(utf8::make_valid(s.name()));
		s.set_description(utf8::make_valid(s.description()));
		s.set_error(utf8::make_valid(s.error()));
		for (PB::Diagnostics::Column &c : *s.mutable_columns()) {
			c.set_name(utf8::make_valid(c.name()));
			c.set_unit(utf8::make_valid(c.unit()));
			c.set_description(utf8::make_valid(c.description()));
		}
		for (PB::Diagnostics::Row &r : *s.mutable_rows()) {
			for (PB::Diagnostics::Cell &cell : *r.mutable_cells()) {
				if (cell.value_case() == PB::Diagnostics::Cell::kS) cell.set_s(utf8::make_valid(cell.s()));
			}
		}
	}
	message.set_error(utf8::make_valid(message.error()));
}
}  // namespace

int {{module.name}}Module::fetchDiagnostics(std::string &reply) {
	PB::Diagnostics::DiagnosticsMessage response_message;
	try {
		if (impl_) impl_->fetchDiagnostics(&response_message);
	} catch (const std::exception &e) {
		// The whole fetch failed: the core reports each section this module
		// returned last time with this error, rather than reading silence as
		// "no longer produced".
		response_message.Clear();
		response_message.set_error(std::string("Failed to collect diagnostics: ") + utf8::utf8_from_native(e.what()));
	} catch (...) {
		response_message.Clear();
		response_message.set_error("Failed to collect diagnostics");
	}
	make_valid_diagnostics(response_message);
	response_message.SerializeToString(&reply);
	return NSCAPI::api_return_codes::isSuccess;
}
{% endif %}
{% if module.discovery %}
int {{module.name}}Module::fetchDiscovery(const std::string &request_buffer, std::string &response_buffer) {
	const nscapi::discovery::request request(request_buffer);
	nscapi::discovery::response response;
	if (request.is_list()) {
		// Answered from module.json, so what the module says it answers and
		// what it will run cannot drift apart.
{% for probe in module.discovery %}
		response.probe("{{probe.name|cstring}}", "{{probe.kind|cstring}}", "{{probe.description|cstring}}");
{% endfor %}
		response_buffer = response.serialize("");
		return NSCAPI::api_return_codes::isSuccess;
	}
	// Only a declared probe reaches the module: an undeclared name is "not
	// found", never a call the module has to defend against.
	static const char *const declared[] = {
{% for probe in module.discovery %}
		"{{probe.name|cstring}}",
{% endfor %}
	};
	bool is_declared = false;
	for (const char *name : declared) {
		if (request.probe() == name) is_declared = true;
	}
	if (!is_declared) {
		response.not_found();
	} else if (!impl_) {
		response.failed("The module is not loaded");
	} else {
		try {
			impl_->fetchDiscovery(request, response);
		} catch (const std::exception &e) {
			response.failed(std::string("Probe failed: ") + utf8::utf8_from_native(e.what()));
		} catch (...) {
			response.failed("Probe failed");
		}
	}
	response_buffer = response.serialize(request.probe());
	return NSCAPI::api_return_codes::isSuccess;
}
{% endif %}
{% if module.metrics == "consume" or module.metrics == "both" %}
int {{module.name}}Module::submitMetrics(const std::string &request) {
	PB::Metrics::MetricsMessage metrics_message;
	metrics_message.ParseFromString(request);
	try {
		impl_->submitMetrics(metrics_message);
		return NSCAPI::api_return_codes::isSuccess;
	} catch (const std::exception &e) {
		NSC_LOG_ERROR_EXR("Failed to submit metrics: ", e);
		return NSCAPI::api_return_codes::hasFailed;
	} catch (...) {
		NSC_LOG_ERROR("Failed to submit metrics");
		return NSCAPI::api_return_codes::hasFailed;
	}
}
{% endif %}

{% if module.events %}
NSCAPI::nagiosReturn {{module.name}}Module::onRAWEvent(const std::string &request) {
	try {
		if (!impl_) {
            NSC_LOG_ERROR("Failed to process event");
			return NSCAPI::cmd_return_codes::returnIgnored;
		}
		PB::Commands::EventMessage request_message;
		request_message.ParseFromString(request);
		impl_->onEvent(request_message, request);
		return NSCAPI::cmd_return_codes::isSuccess;
	} catch (const std::exception &e) {
		NSC_LOG_ERROR_EXR("Failed to process event: ", e);
		return NSCAPI::cmd_return_codes::isSuccess;
	} catch (...) {
		NSC_LOG_ERROR("Failed to process event");
		return NSCAPI::cmd_return_codes::isSuccess;
	}
}
{% endif %}

{% if module.managed %}
#pragma managed(push, off)
BOOL APIENTRY DllMain(HANDLE hModule, DWORD  ul_reason_for_call, LPVOID lpReserved) {
	return TRUE;
}
#pragma managed(pop)
{% else %}
#ifdef _WIN32
	BOOL APIENTRY DllMain(HANDLE, DWORD, LPVOID) { return TRUE; }
#endif
{% endif %}
	nscapi::helper_singleton* nscapi::plugin_singleton = new nscapi::helper_singleton();
	typedef {{module.name}}Module plugin_impl_class;
	static nscapi::plugin_instance_data<plugin_impl_class> plugin_instance{};
	extern int NSModuleHelperInit(unsigned int, nscapi::core_api::lpNSAPILoader f) {
		return nscapi::basic_wrapper_static<plugin_impl_class>::NSModuleHelperInit(f); 
	}
	extern int NSLoadModuleEx(unsigned int id, char* alias, int mode) {
		if (mode == NSCAPI::normalStart || mode == NSCAPI::dontStart) {
			nscapi::basic_wrapper_static<plugin_impl_class>::set_alias("{{module.alias}}", alias);
		}
		nscapi::basic_wrapper<plugin_impl_class> wrapper(plugin_instance.create(id));
		return wrapper.NSLoadModuleEx(id, alias, mode);
	}
	extern int NSLoadModule() {
		return nscapi::basic_wrapper_static<plugin_impl_class>::NSLoadModule();
	}
{%if module.on_start %}
	extern int NSStartModule(unsigned int id) {
		nscapi::on_start_wrapper<plugin_impl_class> wrapper(plugin_instance.get(id));
		return wrapper.NSStartModule();
	}
{% endif %}
{%if module.prepare_shutdown %}
	extern int NSPrepareShutdown(unsigned int id) {
		nscapi::prepare_shutdown_wrapper<plugin_impl_class> wrapper(plugin_instance.get(id));
		return wrapper.NSPrepareShutdown();
	}
{% endif %}
	extern int NSGetModuleName(char* buf, int buflen) {
		return nscapi::basic_wrapper_static<plugin_impl_class>::NSGetModuleName(buf, buflen);
	}
	extern int NSGetModuleDescription(char* buf, int buflen) {
		return nscapi::basic_wrapper_static<plugin_impl_class>::NSGetModuleDescription(buf, buflen);
	}
	extern int NSGetModuleVersion(int *major, int *minor, int *revision) {
		return nscapi::basic_wrapper_static<plugin_impl_class>::NSGetModuleVersion(major, minor, revision);
	}
	extern int NSGetModuleFlags(int *flags) {
		return nscapi::basic_wrapper_static<plugin_impl_class>::NSGetModuleFlags(flags);
	}
	extern int NSGetModuleCategory(char* buf, int buflen) {
		return nscapi::basic_wrapper_static<plugin_impl_class>::NSGetModuleCategory(buf, buflen);
	}
	extern int NSUnloadModule(unsigned int id) {
		int ret;
		{
			nscapi::basic_wrapper<plugin_impl_class> wrapper(plugin_instance.get(id));
			ret = wrapper.NSUnloadModule();
		}
		plugin_instance.erase(id);
		return ret;
	}
	extern void NSDeleteBuffer(char**buffer) {
		nscapi::basic_wrapper_static<plugin_impl_class>::NSDeleteBuffer(buffer); 
	}
{%if module.log_handler %}
extern void NSHandleMessage(unsigned int id, const char* request_buffer, unsigned int request_buffer_len) {
	nscapi::message_wrapper<plugin_impl_class> wrapper(plugin_instance.get(id));
	return wrapper.NSHandleMessage(request_buffer, request_buffer_len);
}
extern NSCAPI::boolReturn NSHasMessageHandler(unsigned int id) {
	nscapi::message_wrapper<plugin_impl_class> wrapper(plugin_instance.create(id));
	return wrapper.NSHasMessageHandler();
}
{% else %}
extern void NSHandleMessage(unsigned int, const char*, unsigned int) {}
extern NSCAPI::boolReturn NSHasMessageHandler(unsigned int) { return NSCAPI::bool_return::isfalse; }
{% endif %}
{% if module.commands or module.command_fallback%}
extern NSCAPI::nagiosReturn NSHandleCommand(unsigned int id, const char* request_buffer, const unsigned int request_buffer_len, char** reply_buffer, unsigned int *reply_buffer_len) {
	nscapi::command_wrapper<plugin_impl_class> wrapper(plugin_instance.get(id));
	return wrapper.NSHandleCommand(request_buffer, request_buffer_len, reply_buffer, reply_buffer_len); 
}
extern NSCAPI::boolReturn NSHasCommandHandler(unsigned int id) {
	nscapi::command_wrapper<plugin_impl_class> wrapper(plugin_instance.create(id));
	return wrapper.NSHasCommandHandler(); 
}
{% else %}
extern NSCAPI::nagiosReturn NSHandleCommand(unsigned int, const char*, const unsigned int, char**, unsigned int*) {  return NSCAPI::cmd_return_codes::returnIgnored; }
extern NSCAPI::boolReturn NSHasCommandHandler(unsigned int) { return NSCAPI::api_return_codes::hasFailed; }
{% endif %}
{% if module.cli %}
extern int NSCommandLineExec(unsigned int id, const int target_mode, char *request_buffer, unsigned int request_len, char **response_buffer, unsigned int *response_len) {
	nscapi::cliexec_wrapper<plugin_impl_class> wrapper(plugin_instance.get(id));
	return wrapper.NSCommandLineExec(target_mode, request_buffer, request_len, response_buffer, response_len); 
}
{% endif %}
{% if module.channels %}
extern int NSHandleNotification(unsigned int id, const char* channel, const char* buffer, unsigned int buffer_len, char** response_buffer, unsigned int *response_buffer_len) {
	nscapi::submission_wrapper<plugin_impl_class> wrapper(plugin_instance.get(id));
	return wrapper.NSHandleNotification(channel, buffer, buffer_len, response_buffer, response_buffer_len); 
}
extern NSCAPI::boolReturn NSHasNotificationHandler(unsigned int id) {
	nscapi::submission_wrapper<plugin_impl_class> wrapper(plugin_instance.create(id));
	return wrapper.NSHasNotificationHandler(); 
}
{% endif %}
{% if module.metrics == "produce" or module.metrics == "both" %}
extern int NSFetchMetrics(unsigned int plugin_id, char** response_buffer, unsigned int *response_buffer_len) {
	nscapi::metrics_wrapper<plugin_impl_class> wrapper(plugin_instance.get(plugin_id));
	return wrapper.NSFetchMetrics(response_buffer, response_buffer_len); 
}
{% endif %}
{% if module.metrics == "consume" or module.metrics == "both" %}
extern int NSSubmitMetrics(unsigned int plugin_id, const char* buffer, const unsigned int buffer_len) {
	nscapi::metrics_wrapper<plugin_impl_class> wrapper(plugin_instance.get(plugin_id));
	return wrapper.NSSubmitMetrics(buffer, buffer_len); 
}
{% endif %}
{% if module.facts %}
extern int NSFetchFacts(unsigned int plugin_id, const char* request_buffer, const unsigned int request_buffer_len, char** response_buffer, unsigned int *response_buffer_len) {
	nscapi::facts_wrapper<plugin_impl_class> wrapper(plugin_instance.get(plugin_id));
	return wrapper.NSFetchFacts(request_buffer, request_buffer_len, response_buffer, response_buffer_len); 
}
{% endif %}
{% if module.discovery %}
extern int NSFetchDiscovery(unsigned int plugin_id, const char* request_buffer, const unsigned int request_buffer_len, char** response_buffer, unsigned int *response_buffer_len) {
	nscapi::discovery_wrapper<plugin_impl_class> wrapper(plugin_instance.get(plugin_id));
	return wrapper.NSFetchDiscovery(request_buffer, request_buffer_len, response_buffer, response_buffer_len);
}
{% endif %}
{% if module.diagnostics == "produce" %}
extern int NSFetchDiagnostics(unsigned int plugin_id, char** response_buffer, unsigned int *response_buffer_len) {
	nscapi::diagnostics_wrapper<plugin_impl_class> wrapper(plugin_instance.get(plugin_id));
	return wrapper.NSFetchDiagnostics(response_buffer, response_buffer_len);
}
{% endif %}
{% if module.events %}
extern int NSOnEvent(unsigned int id, const char* buffer, unsigned int buffer_len) {
	nscapi::event_wrapper<plugin_impl_class> wrapper(plugin_instance.get(id));
	return wrapper.NSOnEvent(buffer, buffer_len); 
}
{% endif %}
"""

HPP_TEMPLATE = """#pragma once
#include <memory>

#include <nscapi/nscapi_plugin_wrapper.hpp>

extern "C" int NSModuleHelperInit(unsigned int id, nscapi::core_api::lpNSAPILoader f);
{%if module.on_start %}
extern "C" int NSStartModule(unsigned int plugin_id);
{% endif %}
{%if module.prepare_shutdown %}
extern "C" int NSPrepareShutdown(unsigned int plugin_id);
{% endif %}
extern "C" int NSLoadModule();
extern "C" int NSLoadModuleEx(unsigned int plugin_id, char* alias, int mode);
extern "C" void NSDeleteBuffer(char**buffer);
extern "C" int NSGetModuleName(char* buf, int buflen);
extern "C" int NSGetModuleDescription(char* buf, int buflen);
extern "C" int NSGetModuleVersion(int *major, int *minor, int *revision);
extern "C" int NSGetModuleFlags(int *flags);
extern "C" int NSGetModuleCategory(char* buf, int buflen);
extern "C" NSCAPI::boolReturn NSHasCommandHandler(unsigned int plugin_id);
extern "C" NSCAPI::boolReturn NSHasMessageHandler(unsigned int plugin_id);
extern "C" void NSHandleMessage(unsigned int plugin_id, const char* data, unsigned int len);
extern "C" NSCAPI::nagiosReturn NSHandleCommand(unsigned int plugin_id, const char* request_buffer, const unsigned int request_buffer_len, char** reply_buffer, unsigned int *reply_buffer_len);
extern "C" int NSUnloadModule(unsigned int plugin_id);
{%if module.cli %}
extern "C" int NSCommandLineExec(unsigned int plugin_id, const int target_mode, char *request_buffer, unsigned int request_len, char **response_buffer, unsigned int *response_len);
{% endif %}
{% if module.channels %}
extern "C" int NSHasNotificationHandler(unsigned int plugin_id);
extern "C" int NSHandleNotification(unsigned int plugin_id, const char* channel, const char* buffer, unsigned int buffer_len, char** response_buffer, unsigned int *response_buffer_len);
{% endif %}
{% if module.metrics == "produce" or module.metrics == "both" %}
extern "C" int NSFetchMetrics(unsigned int plugin_id, char** response_buffer, unsigned int *response_buffer_len);
{% endif %}
{% if module.metrics == "consume" or module.metrics == "both" %}
extern "C" int NSSubmitMetrics(unsigned int plugin_id, const char* buffer, const unsigned int buffer_len);
{% endif %}
{% if module.facts %}
extern "C" int NSFetchFacts(unsigned int plugin_id, const char* request_buffer, const unsigned int request_buffer_len, char** response_buffer, unsigned int *response_buffer_len);
{% endif %}
{% if module.diagnostics == "produce" %}
extern "C" int NSFetchDiagnostics(unsigned int plugin_id, char** response_buffer, unsigned int *response_buffer_len);
{% endif %}
{% if module.discovery %}
extern "C" int NSFetchDiscovery(unsigned int plugin_id, const char* request_buffer, const unsigned int request_buffer_len, char** response_buffer, unsigned int *response_buffer_len);
{% endif %}
{% if module.events %}
extern "C" int NSOnEvent(unsigned int plugin_id, const char* buffer, unsigned int buffer_len);
{% endif %}


#include "{{options.source}}/{{module.name}}.h"

class {{module.name}}Module : public {{options.moduleBaseclass}} {

public:
	std::shared_ptr<{{module.name}}> impl_;

	{{module.name}}Module() {}
	~{{module.name}}Module() {}

	// Module calls
	/**
	 * Load module
	 * @return True if we loaded successfully.
	 */
	bool loadModuleEx(std::string alias, NSCAPI::moduleLoadMode mode);
{% if module.on_start %}
	bool startModule();
{% endif %}
{% if module.prepare_shutdown %}
	bool prepareShutdown();
{% endif %}
	bool unloadModule();

	/**
	 * Return the module name.
	 * @return The module name
	 */
	static std::string getModuleName() {
		return "{{module.name}}";
	}
	/**
	* Module version
	* @return module version
	*/
	static nscapi::module_version getModuleVersion() {
		nscapi::module_version version = {0, 3, 0 };
		return version;
	}
	static std::string getModuleDescription() {
		return "{{module.description|cstring}}";
	}
	/**
	* Module flags (NSCAPI::module_flags), declared in module.json.
	* @return the flags describing this module
	*/
	static int getModuleFlags() {
		return {% if module.experimental %}NSCAPI::module_flags::experimental{% else %}NSCAPI::module_flags::none{% endif %};
	}
	/**
	* What kind of module this is (module.json "category"): check, database,
	* container, server, client, script, scheduling or tool.
	* @return the category, empty when the module declares none
	*/
	static std::string getModuleCategory() {
		return "{{module.category|cstring}}";
	}

{% if module.commands or module.command_fallback%}
	bool hasCommandHandler() { return true; }
{% else %}
	bool hasCommandHandler() { return false; }
{% endif %}
	NSCAPI::nagiosReturn handleRAWCommand(const std::string &request, std::string &response);

/* Add the following to {{module.name}}

{% if module.commands or module.command_fallback%}
{% for cmd in module.commands %}
{% set cmd_name = cmd.name +"_" if cmd.name == module.name else cmd.name %}
{% if cmd.raw_mapping %}
	void {{cmd_name}}(const std::string &command, const PB::Commands::QueryRequestMessage &request, PB::Commands::QueryResponseMessage *response);
{% elif cmd.nagios %}
	NSCAPI::nagiosReturn {{cmd_name}}(const std::string &target, const std::string &command, std::list<std::string> &arguments, std::string &msg, std::string &perf);
{% elif cmd.no_mapping %}
{% else %}
	void {{cmd_name}}(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response);
{% endif %}{% endfor %}{% if module.command_fallback%}	void query_fallback(const PB::Commands::QueryRequestMessage::Request &request, PB::Commands::QueryResponseMessage::Response *response, const PB::Commands::QueryRequestMessage &request_message);
{% endif %}
{% endif %}
*/
{%if module.log_handler %}
	bool hasMessageHandler() { return true; }
	void handleMessageRAW(std::string data);
	/*
	Add the following to {{module.name}}
	void handleLogMessage(const PB::Log::LogEntry::Entry &message);
	*/
{% endif %}
{% if module.channels %}
	bool hasNotificationHandler() { return true; };
	NSCAPI::nagiosReturn handleRAWNotification(const char* char_command, const std::string &request, std::string &response);
	/*
	Add the following to {{module.name}}
{% if module.channels == "raw" %}
	void handleNotification(const std::string &channel, const PB::Commands::SubmitRequestMessage &request_message, PB::Commands::SubmitResponseMessage *response_message);
{% else %}
	void handleNotification(const std::wstring channel, const PB::Commands::QueryResponseMessage::Response &request, PB::Commands::SubmitResponseMessage::Response *response, const PB::Commands::SubmitRequestMessage &request_message);
{% endif %}
	*/
{% endif %}

{%if module.cli %}
	NSCAPI::nagiosReturn commandRAWLineExec(int target_mode, const std::string &request, std::string &response);
	/*
	Add the following to {{module.name}}
{%if module.cli == "legacy" %}
	NSCAPI::nagiosReturn commandLineExec(const std::string &command, const std::list<std::string> &arguments, std::string &result);
{% elif module.cli == "verbs" %}
	One method per verb under "cli" in module.json, called with the verb in
	request.command() and only the verb's own arguments in request.arguments():
{% for verb in module.cli_verbs %}
	void {{verb.method}}(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response);
{% endfor %}
{% else %}
	bool commandLineExec(const PB::Commands::ExecuteRequestMessage::Request &request, PB::Commands::ExecuteResponseMessage::Response *response, const PB::Commands::ExecuteRequestMessage &request_message);
{% endif %}
	*/
{% endif %}
{% if module.metrics == "produce" or module.metrics == "both" %}
	int fetchMetrics(std::string &reply);
	/*
	void fetchMetrics(PB::Metrics::MetricsMessage::Response *response);
	*/
{% endif %}
{% if module.metrics == "consume" or module.metrics == "both" %}
	int submitMetrics(const std::string &reply);
	/*
	void submitMetrics(const PB::MetricsMetricsMessage::Response &response);
	*/
{% endif %}
{% if module.facts %}
	int fetchFacts(const std::string &request, std::string &response);
	/*
	void fetchFacts(const nscapi::facts::request &request, nscapi::facts::response &response);
	*/
{% endif %}
{% if module.diagnostics == "produce" %}
	int fetchDiagnostics(std::string &reply);
	/*
	Add the following to {{module.name}} - cheap: copy what the module already
	holds, never query, walk or wait (nscapi/nscapi_diagnostics_helper.hpp):
	void fetchDiagnostics(PB::Diagnostics::DiagnosticsMessage *response);
	*/
{% endif %}
{% if module.discovery %}
	int fetchDiscovery(const std::string &request, std::string &response);
	/*
	Add the following to {{module.name}} - called only for a probe module.json
	declares (nscapi/nscapi_discovery_helper.hpp):
	void fetchDiscovery(const nscapi::discovery::request &request, nscapi::discovery::response &response);
	*/
{% endif %}
	// exposed functions
{%if options.hasRegisterCommand %}
	void registerCommands();
{% endif %}
{% if module.cli == "verbs" %}
	void registerCli();
{% endif %}
{% if module.events %}
	NSCAPI::nagiosReturn onRAWEvent(const std::string &request);
	/*
	Add the following to {{module.name}}
	void onEvent(const PB::Commands::EventMessage &request_message, const std::string &buffer);
	*/
{% endif %}
    
};
"""

commands = []
command_fallback = False
command_fallback_raw = False
module = None
cli = False
# The module commands declared under "cli": {"add-user": "description", ...}.
# The new form of "command line exec", which stays for modules not converted.
cli_verbs = []
log_handler = False
channels = False
on_start = False
prepare_shutdown = False
metrics = False
# Fact sets this module can produce: {"os": "description", ...}, declared in
# module.json the same way commands are. Presence generates the NSFetchFacts
# glue; the ids are what the module's own `facts` settings subsection and
# `nscp test`'s facts verb speak about.
facts = {}
events = False
# "produce": the module hands the core diagnostics sections (small tables, see
# nscapi/nscapi_diagnostics_helper.hpp) through NSFetchDiagnostics, the way
# "metrics": "produce" hands it metrics. The glue calls
# fetchDiagnostics(PB::Diagnostics::DiagnosticsMessage*) on the module class,
# and the link fails when the class does not implement it.
diagnostics = False
# Discovery probes this module answers (nscapi/nscapi_discovery_helper.hpp):
# {"pdh.counters": {"kind": "detail", "description": "..."}}, or the shorthand
# {"pdh.counters": "description"} for a detail probe. Presence generates the
# NSFetchDiscovery glue, which answers LIST from this declaration and passes
# only a declared probe on to fetchDiscovery() on the module class.
discovery = []
# The two layers a probe can belong to: what the host has, and what a loaded
# module sees through its own settings.
PROBE_KINDS = ('presence', 'detail')

# The kinds a module can declare itself as (module.json "category"); keep in
# step with web/src/modules/groups.ts and docs/hooks/reference_nav.py.
MODULE_CATEGORIES = ('check', 'database', 'container', 'server', 'client', 'script', 'scheduling', 'tool')


class Module:
	name = ''
	title = ''
	description = ''
	alias = ''
	version = None
	loaders = "both"
	managed = False
	experimental = False
	category = ''

	def __init__(self, data):
		if data['name']:
			self.name = data['name']
		if 'alias' in data and data['alias']:
			self.alias = data['alias']
		if data['description']:
			self.description = data['description']
		if data['title']:
			self.title = data['title']
		if 'managed' in data and data['managed']:
			self.managed = data['managed']
		# "experimental": the module is usable but its commands/options may
		# still change; the core reports it and the CLI, web UI and reference
		# documentation render it as a marker.
		if 'experimental' in data and data['experimental']:
			self.experimental = True
		# "category": what kind of module this is, for grouping it in the web
		# UI's module list and the reference documentation.
		if 'category' in data and data['category']:
			if data['category'] not in MODULE_CATEGORIES:
				raise Exception('Invalid category "%s" in module.json: use one of %s' % (data['category'], ', '.join(MODULE_CATEGORIES)))
			self.category = data['category']
		if data['version']:
			if data['version'] == 'auto':
				self.version = None
			else:
				self.version = data['version']
		else:
			self.version = None
		if 'load' in data:
			self.loaders = data['load']
		else:
			self.loaders = "both"
		if 'reload' in data:
			self.reload = data['reload']
		else:
			self.reload = False

	def __repr__(self):
		return self.name

class Command:
	name = ''
	description = ''
	alias = []
	legacy = False
	request = False
	no_mapping = False
	raw_mapping = False
	nagios = False
	experimental = False

	def __init__(self, name, description, types = [], alias = []):
		self.name = name
		self.description = description
		self.alias = alias
		self.types = types
		self.legacy = False
		self.request = False
		self.no_mapping = False
		self.raw_mapping = False
		self.nagios = False
		self.experimental = False

	def __repr__(self):
		if self.alias:
			return '%s (%s)'%(self.name, self.alias)
		return '%s'%self.name

def parse_commands(data):
	global commands, command_fallback, command_fallback_raw
	if data:
		for key, value in data.items():
			desc = ''
			alias = []
			legacy = False
			request = False
			no_mapping = False
			raw_mapping = False
			nagios = False
			experimental = False
			types = ""
			if key == "fallback" and value:
				command_fallback = True
			if key == "fallback" and value == 'raw':
				command_fallback = True
				command_fallback_raw = True
			if type(value) is dict:
				if 'desc' in value:
					desc = value['desc']
				elif 'description' in value:
					desc = value['description']
				if 'type' in value:
					types = value['type']
				if 'legacy' in value and value['legacy']:
					legacy = True
				if 'request' in value and value['request']:
					request = True
				if 'nagios' in value and value['nagios']:
					nagios = True
				if 'experimental' in value and value['experimental']:
					experimental = True
				if 'mapping' in value:
					if value['mapping'] == 'nagios':
						nagios = True
					elif value['mapping'] == 'raw':
						raw_mapping = True
					elif not value['mapping']:
						no_mapping = True
				alias = command_aliases(value)
			else:
				desc = value
			if not key == "fallback":
				cmd = Command(key, desc, types.split(","), alias)
				if legacy:
					cmd.legacy = True
				if nagios:
					cmd.nagios = True
				if request:
					cmd.request = True
				if no_mapping:
					cmd.no_mapping = True
				if raw_mapping:
					cmd.raw_mapping = True
				if experimental:
					cmd.experimental = True
				commands.append(cmd)

class Probe:
	def __init__(self, name, kind, description):
		self.name = name
		self.kind = kind
		self.description = description


def parse_discovery(data):
	probes = []
	for name, value in (data or {}).items():
		if not re.match(r'^[a-z][a-z0-9_]*(\.[a-z][a-z0-9_]*)+$', name):
			raise Exception('Invalid discovery probe name "%s" in module.json: use dotted lower case, e.g. pdh.counters' % name)
		kind = 'detail'
		description = ''
		if type(value) is dict:
			kind = value.get('kind', 'detail')
			description = value.get('description', '')
		elif value:
			description = value
		if kind not in PROBE_KINDS:
			raise Exception('Invalid kind "%s" for discovery probe "%s" in module.json: use one of %s' % (kind, name, ', '.join(PROBE_KINDS)))
		probes.append(Probe(name, kind, description))
	return probes


class Verb:
	def __init__(self, name, description):
		self.name = name
		self.description = description
		# The method the verb is dispatched to. Prefixed, so a verb can be
		# named after a C++ keyword (delete) or after one of the module's checks.
		self.method = 'cli_' + name.replace('-', '_')


def parse_cli(data):
	verbs = []
	for name, value in (data or {}).items():
		if not re.match(r'^[a-z][a-z0-9]*(-[a-z0-9]+)*$', name):
			raise Exception('Invalid command name "%s" under "cli" in module.json: use lower case words joined by dashes, e.g. add-user' % name)
		if name == 'help':
			raise Exception('"help" under "cli" in module.json is answered by the core from the descriptions: remove it')
		description = ''
		if type(value) is dict:
			description = value.get('description', '')
		elif value:
			description = value
		verbs.append(Verb(name, description))
	return verbs


def parse_module(data):
	global module
	if data:
		module = Module(data)

parser = OptionParser()
parser.add_option("-s", "--source", help="source FILE to read json data from", metavar="FILE")
parser.add_option("-t", "--target", help="target FOLDER folder to write output to", metavar="FOLDER")
(options, args) = parser.parse_args()

data = load_module_json(options.source)
for key, value in data.items():
	if key == "module":
		parse_module(value)
	elif key == "commands":
		parse_commands(value)
	elif key == "command line exec":
		if value == "legacy":
			cli = "legacy"
		elif value == 'raw' or value == 'pass-through':
			cli = value
		elif value:
			cli = True
	elif key == "cli":
		cli_verbs = parse_cli(value)
	elif key == "channels" and ( value == 'raw' or value == 'pass-through' ):
		channels = value
	elif key == "channels":
		channels = True
	elif key == "log messages":
		if value:
			log_handler = True
	elif key == "metrics":
		metrics = value
	elif key == "facts":
		facts = value
	elif key == "diagnostics":
		diagnostics = value
	elif key == "discovery":
		discovery = parse_discovery(value)
	elif key == "events":
		events = value
	elif key == "on_start":
		on_start = True
	elif key == "prepare_shutdown":
		prepare_shutdown = bool(value) if value is not None else True
	else:
		print('* TODO: %s'%key)

def render_template(hash, template, filename):
	data = template.render(hash).encode('utf8')
	
	path = os.path.dirname(filename)
	if not os.path.exists(path):
		os.makedirs(path)

	if os.path.exists(filename):
		m1 = hashlib.sha256()
		m1.update(data)
		sha1 = m1.digest()
		with open(filename, 'rb') as f:
			m2 = hashlib.sha256()
			m2.update(f.read())
			sha2 = m2.digest()
		if sha1 == sha2:
			return False

	f = open(filename,"wb")
	f.write(data)
	f.close()
	return True

def escape_cstring(str):
	return str.replace('"', '\\"')

def escape_rcstring(str):
	return str.replace('"', '')

if cli_verbs:
	if cli:
		raise Exception('module.json declares both "cli" and "command line exec": a module answers one or the other')
	cli = "verbs"
module.commands = commands
module.cli = cli
module.cli_verbs = cli_verbs
module.channels = channels
module.metrics = metrics
module.facts = facts
module.diagnostics = diagnostics
module.discovery = discovery
module.log_handler = log_handler
module.command_fallback = command_fallback
module.command_fallback_raw = command_fallback_raw
module.events = events
module.on_start = on_start
module.prepare_shutdown = prepare_shutdown

env = Environment(extensions=["jinja2.ext.do",])
env.filters['cstring'] = escape_cstring
env.filters['rcstring'] = escape_rcstring


options.moduleBaseclass = 'nscapi::impl::simple_plugin'
options.hasRegisterCommand = len(module.commands) > 0
if module.managed:
	options.moduleBaseclass = 'nscapi::impl::thin_plugin'

data = {'module': module, 'options': options}

changed = []
for template, name in ((HPP_TEMPLATE, 'module.hpp'), (CPP_TEMPLATE, 'module.cpp'),
                       (DEF_TEMPLATE, 'module.def'), (RC_TEMPLATE, 'module.rc')):
	if render_template(data, env.from_string(template), '%s/%s'%(options.target, name)):
		changed.append(name)
if changed:
	print(f'Wrote: {", ".join(changed)} in {options.target}')
