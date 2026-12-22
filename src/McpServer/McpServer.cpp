#include "McpServer.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

using nlohmann::json;

namespace
{
int64_t nowMs()
{
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

std::string varTypeToShort(Variable::Type type)
{
	switch (type)
	{
		case Variable::Type::U8: return "u8";
		case Variable::Type::I8: return "i8";
		case Variable::Type::U16: return "u16";
		case Variable::Type::I16: return "i16";
		case Variable::Type::U32: return "u32";
		case Variable::Type::I32: return "i32";
		case Variable::Type::F32: return "f32";
		default: return "unknown";
	}
}

bool shortToVarType(const std::string& name, Variable::Type& type)
{
	if (name == "u8" || name == "uint8_t") { type = Variable::Type::U8; return true; }
	if (name == "i8" || name == "int8_t") { type = Variable::Type::I8; return true; }
	if (name == "u16" || name == "uint16_t") { type = Variable::Type::U16; return true; }
	if (name == "i16" || name == "int16_t") { type = Variable::Type::I16; return true; }
	if (name == "u32" || name == "uint32_t") { type = Variable::Type::U32; return true; }
	if (name == "i32" || name == "int32_t") { type = Variable::Type::I32; return true; }
	if (name == "f32" || name == "float") { type = Variable::Type::F32; return true; }
	return false;
}

Plot::Type plotTypeFromString(const std::string& type)
{
	if (type == "bar") return Plot::Type::BAR;
	if (type == "table") return Plot::Type::TABLE;
	if (type == "xy") return Plot::Type::XY;
	return Plot::Type::CURVE;
}

std::string plotTypeToString(Plot::Type type)
{
	switch (type)
	{
		case Plot::Type::BAR: return "bar";
		case Plot::Type::TABLE: return "table";
		case Plot::Type::XY: return "xy";
		default: return "curve";
	}
}

std::string jsonDump(const json& j)
{
	return j.dump();
}
} // namespace

McpServer::McpServer(PlotHandler* plotHandler, PlotGroupHandler* plotGroupHandler, VariableHandler* variableHandler,
					 ViewerDataHandler* viewerDataHandler, std::mutex* mtx, spdlog::logger* logger)
	: plotHandler(plotHandler), plotGroupHandler(plotGroupHandler), variableHandler(variableHandler),
	  viewerDataHandler(viewerDataHandler), mtx(mtx), logger(logger)
{
}

McpServer::~McpServer()
{
	stop();
#ifdef _WIN32
	WSACleanup();
#endif
}

void McpServer::setProjectInfo(const std::string& projectPath, const std::string& elfPath)
{
	std::lock_guard<std::mutex> lock(infoMtx_);
	projectPath_ = projectPath;
	elfPath_ = elfPath;
}

void McpServer::setProjectPath(const std::string& projectPath)
{
	std::lock_guard<std::mutex> lock(infoMtx_);
	projectPath_ = projectPath;
}

void McpServer::setElfPath(const std::string& elfPath)
{
	std::lock_guard<std::mutex> lock(infoMtx_);
	elfPath_ = elfPath;
}

bool McpServer::isAgentConnected() const
{
	return lastRequestMs_.load() > 0 && (nowMs() - lastRequestMs_.load()) < 5000;
}

bool McpServer::start(uint32_t preferredPort)
{
	if (running_.load())
		return true;

#ifdef _WIN32
	WSADATA wsaData;
	if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0)
		return false;
#endif

	const uint32_t startPort = preferredPort ? preferredPort : 8765;
	for (uint32_t candidate = startPort; candidate < startPort + 100 && candidate <= 65535; candidate++)
	{
#ifdef _WIN32
		SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
		if (s == INVALID_SOCKET)
			continue;
#else
		int s = socket(AF_INET, SOCK_STREAM, 0);
		if (s < 0)
			continue;
#endif
		int reuse = 1;
		setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));

		sockaddr_in addr{};
		addr.sin_family = AF_INET;
		addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		addr.sin_port = htons(static_cast<u_short>(candidate));

		if (bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0)
		{
#ifdef _WIN32
			closesocket(s);
#else
			close(s);
#endif
			continue;
		}
		if (listen(s, 8) != 0)
		{
#ifdef _WIN32
			closesocket(s);
#else
			close(s);
#endif
			continue;
		}

		listenSocket_.store(static_cast<uintptr_t>(s));
		port_.store(candidate);
		running_.store(true);
		lastRequestMs_.store(0);
		acceptThread_ = std::thread(&McpServer::acceptLoop, this);
		if (logger)
			logger->info("MCP server listening on port {}", candidate);
		return true;
	}
	return false;
}

void McpServer::stop()
{
	if (!running_.load() && !acceptThread_.joinable())
		return;
	running_.store(false);
#ifdef _WIN32
	const auto sock = listenSocket_.exchange(0);
	if (sock)
		closesocket(static_cast<SOCKET>(sock));
#endif
	if (acceptThread_.joinable())
		acceptThread_.join();
	port_.store(0);
}

void McpServer::acceptLoop()
{
#ifdef _WIN32
	SOCKET listenSock = static_cast<SOCKET>(listenSocket_.load());
	while (running_.load())
	{
		fd_set readSet;
		FD_ZERO(&readSet);
		FD_SET(listenSock, &readSet);
		timeval tv{};
		tv.tv_sec = 0;
		tv.tv_usec = 200000;
		const int ready = select(0, &readSet, nullptr, nullptr, &tv);
		if (!running_.load())
			break;
		if (ready <= 0)
			continue;

		sockaddr_in clientAddr{};
		int clientLen = sizeof(clientAddr);
		SOCKET client = accept(listenSock, reinterpret_cast<sockaddr*>(&clientAddr), &clientLen);
		if (client == INVALID_SOCKET)
			continue;

		DWORD timeout = 1000;
		setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout), sizeof(timeout));

		std::string request;
		char buffer[4096];
		size_t headerEnd = std::string::npos;
		size_t contentLength = 0;
		bool headerParsed = false;
		std::string body;

		while (true)
		{
			int bytes = recv(client, buffer, sizeof(buffer), 0);
			if (bytes <= 0)
				break;
			request.append(buffer, bytes);
			if (!headerParsed)
			{
				headerEnd = request.find("\r\n\r\n");
				if (headerEnd != std::string::npos)
				{
					headerParsed = true;
					const std::string headers = request.substr(0, headerEnd);
					std::string lower = headers;
					std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c)
								   { return static_cast<char>(std::tolower(c)); });
					const size_t pos = lower.find("content-length:");
					if (pos != std::string::npos)
					{
						const size_t lineEnd = lower.find("\r\n", pos);
						const std::string value = lower.substr(pos + 15, lineEnd == std::string::npos ? std::string::npos : lineEnd - pos - 15);
						try
						{
							contentLength = static_cast<size_t>(std::stoul(value));
						}
						catch (...)
						{
							contentLength = 0;
						}
					}
					body = request.substr(headerEnd + 4);
				}
			}
			if (headerParsed)
			{
				body = request.substr(headerEnd + 4);
				if (body.size() >= contentLength)
					break;
			}
			if (!headerParsed && request.size() > 1024 * 1024)
				break;
			if (request.size() > 8 * 1024 * 1024)
				break;
		}

		if (headerParsed)
		{
			const std::string requestLine = request.substr(0, request.find("\r\n"));
			const bool isPost = requestLine.rfind("POST ", 0) == 0;
			bool isNotification = false;
			std::string responseBody;
			std::string statusLine = "HTTP/1.1 200 OK\r\n";
			if (isPost)
			{
				lastRequestMs_.store(nowMs());
				responseBody = handleRpc(body, isNotification);
				if (isNotification)
				{
					statusLine = "HTTP/1.1 202 Accepted\r\n";
					responseBody.clear();
				}
			}
			else
			{
				statusLine = "HTTP/1.1 200 OK\r\n";
				responseBody = "{\"name\":\"GS32Scope MCP Server\",\"endpoint\":\"/mcp\",\"transport\":\"http\"}";
			}

			std::ostringstream response;
			response << statusLine;
			response << "Content-Type: application/json\r\n";
			response << "Content-Length: " << responseBody.size() << "\r\n";
			response << "Connection: close\r\n\r\n";
			response << responseBody;
			const std::string data = response.str();
			send(client, data.c_str(), static_cast<int>(data.size()), 0);
		}
		closesocket(client);
	}
#else
	(void)listenSocket_;
#endif
}

std::string McpServer::getStatusState() const
{
	if (viewerDataHandler->getState() == DataHandlerBase::State::RUN)
		return viewerDataHandler->isWaitingForTrigger() ? "WAITING_FOR_TRIGGER" : "RUN";
	return "STOP";
}

std::string McpServer::handleRpc(const std::string& requestBody, bool& isNotification)
{
	isNotification = false;
	json response;
	json id = nullptr;
	try
	{
		json request = json::parse(requestBody);
		id = request.contains("id") ? request["id"] : json(nullptr);
		const std::string method = request.value("method", "");
		if (method.rfind("notifications/", 0) == 0)
		{
			isNotification = true;
			return "";
		}

		if (method == "initialize")
		{
			std::string protocolVersion = "2024-11-05";
			if (request.contains("params") && request["params"].is_object())
				protocolVersion = request["params"].value("protocolVersion", protocolVersion);
			response = {
				{"jsonrpc", "2.0"},
				{"id", id},
				{"result", {
					{"protocolVersion", protocolVersion},
					{"capabilities", {{"tools", json::object()}}},
					{"serverInfo", {{"name", "GS32Scope"}, {"version", "1.2.0"}}}
				}}
			};
		}
		else if (method == "ping")
		{
			response = {{"jsonrpc", "2.0"}, {"id", id}, {"result", json::object()}};
		}
		else if (method == "tools/list")
		{
			response = {{"jsonrpc", "2.0"}, {"id", id}, {"result", {{"tools", json::parse(buildToolList())}}}};
		}
		else if (method == "tools/call")
		{
			const json params = request.value("params", json::object());
			const std::string toolName = params.value("name", "");
			json args = params.value("arguments", json::object());
			if (!args.is_object())
				args = json::object();
			bool isError = false;
			std::string text;
			try
			{
				text = dispatchTool(toolName, args, isError);
			}
			catch (const std::exception& ex)
			{
				text = ex.what();
				isError = true;
			}
			response = {
				{"jsonrpc", "2.0"},
				{"id", id},
				{"result", {
					{"content", json::array({{{"type", "text"}, {"text", text}}})},
					{"isError", isError}
				}}
			};
		}
		else
		{
			response = {
				{"jsonrpc", "2.0"},
				{"id", id},
				{"error", {{"code", -32601}, {"message", "Method not found"}}}
			};
		}
	}
	catch (const std::exception& ex)
	{
		response = {
			{"jsonrpc", "2.0"},
			{"id", id},
			{"error", {{"code", -32700}, {"message", ex.what()}}}
		};
	}
	return response.dump();
}

std::string McpServer::buildToolList() const
{
	json tools = json::array();
	auto addTool = [&](const std::string& name, const std::string& description, json properties = json::object(), json required = json::array())
	{
		tools.push_back({
			{"name", name},
			{"description", description},
			{"inputSchema", {
				{"type", "object"},
				{"properties", properties},
				{"required", required}
			}}
		});
	};

	addTool("get_instance_info", "Return project/ELF information and state of this GS32Scope instance.");
	addTool("get_acquisition_state", "Return current acquisition state, trigger state, sampling settings and memory usage.");
	addTool("start_acquisition", "Start data acquisition. single=1 captures one window and stops.",
			{{"single", {{"type", "integer"}, {"description", "1 = single shot, 0 = continuous"}}}});
	addTool("stop_acquisition", "Stop data acquisition.");
	addTool("list_variables", "List imported variables with address, type and current value.");
	addTool("get_variable_value", "Get current sampled values. Pass name or variables array.",
			{{"name", {{"type", "string"}}}, {"variables", {{"type", "array"}}}});
	addTool("set_variable_value", "Write a value to a variable on the target.",
			{{"name", {{"type", "string"}}}, {"value", {{"type", "number"}}}}, json::array({"name", "value"}));
	addTool("get_variable_stats", "Compute min/max/mean/stddev statistics for a variable.",
			{{"name", {{"type", "string"}}}, {"last_s", {{"type", "number"}}}});
	addTool("get_curve_data", "Return sampled time/value data or the array snapshot's index/value pairs.",
			{{"name", {{"type", "string"}}}, {"max_points", {{"type", "integer"}}}, {"last_s", {{"type", "number"}}}}, json::array({"name"}));
	addTool("list_groups", "List sampling groups, active group and plots.");
	addTool("list_plots", "List plots in a group or in the active group.", {{"group", {{"type", "string"}}}});
	addTool("set_active_group", "Set the active sampling group.", {{"name", {{"type", "string"}}}}, json::array({"name"}));
	addTool("add_plot", "Add a curve/bar/table/xy plot to a group.",
			{{"group", {{"type", "string"}}}, {"name", {{"type", "string"}}}, {"type", {{"type", "string"}}}}, json::array({"name"}));
	addTool("delete_plot", "Delete a plot from a group.", {{"group", {{"type", "string"}}}, {"name", {{"type", "string"}}}}, json::array({"name"}));
	addTool("configure_plot", "Configure plot options: table highlight/secondary write/address column, XY connect points, sampling rate limit, axes and cursors.",
			{{"group", {{"type", "string"}}}, {"name", {{"type", "string"}}}, {"connect_points", {{"type", "integer"}}},
			 {"secondary_write_enabled", {{"type", "integer"}}}, {"address_column_enabled", {{"type", "integer"}}},
			 {"highlight_enabled", {{"type", "integer"}}}, {"highlight_condition", {{"type", "integer"}}},
			 {"highlight_threshold", {{"type", "number"}}}, {"sampling_rate_limit", {{"type", "integer"}}},
			 {"x_auto_follow", {{"type", "integer"}}}, {"x_auto_fit", {{"type", "integer"}}},
			 {"x_show_label", {{"type", "integer"}}},
			 {"cursor_mode", {{"type", "integer"}}}, {"snap_to_sample", {{"type", "integer"}}},
			 {"y_auto_fit", {{"type", "integer"}}}, {"y_manual_limits", {{"type", "integer"}}},
			 {"y_manual_min", {{"type", "number"}}}, {"y_manual_max", {{"type", "number"}}}}, json::array({"name"}));
	addTool("add_variable_to_plot", "Add one or more variables to a plot.",
			{{"group", {{"type", "string"}}}, {"plot", {{"type", "string"}}}, {"variable", {{"type", "string"}}}, {"variables", {{"type", "array"}}}}, json::array({"plot"}));
	addTool("add_variable", "Create one or more variables.",
			{{"name", {{"type", "string"}}}, {"type", {{"type", "string"}}}, {"variables", {{"type", "array"}}}});
	addTool("remove_variable", "Delete a variable by name.", {{"name", {{"type", "string"}}}}, json::array({"name"}));
	addTool("configure_variable", "Configure variable properties: write enabled/limits, shift/mask, interpretation, custom enum labels.",
			{{"name", {{"type", "string"}}}, {"tracked_name", {{"type", "string"}}}, {"write_enabled", {{"type", "integer"}}},
			 {"write_limits_enabled", {{"type", "integer"}}}, {"write_min", {{"type", "number"}}}, {"write_max", {{"type", "number"}}},
			 {"shift", {{"type", "integer"}}}, {"mask", {{"type", "integer"}}}, {"interpretation", {{"type", "string"}}},
			 {"fractional_bits", {{"type", "integer"}}}, {"base", {{"type", "number"}}}, {"enum_labels", {{"type", "array"}}}},
			json::array({"name"}));
	addTool("set_trigger", "Configure the trigger of a sampling group.",
			{{"group", {{"type", "string"}}}, {"enabled", {{"type", "integer"}}}, {"source", {{"type", "string"}}},
			 {"type", {{"type", "string"}}}, {"edge", {{"type", "string"}}}, {"level", {{"type", "number"}}},
			 {"hysteresis", {{"type", "number"}}}, {"upper", {{"type", "number"}}}, {"lower", {{"type", "number"}}},
			 {"position_percent", {{"type", "number"}}}, {"holdoff_ms", {{"type", "number"}}}});
	addTool("set_sampling", "Configure sample frequency, viewport width, and high-speed recorder mode.",
			{{"sample_frequency_hz", {{"type", "integer"}}}, {"viewport_width_ms", {{"type", "number"}}},
			 {"recorder_enabled", {{"type", "integer"}, {"description", "1 = enable high-speed recorder, 0 = normal polling"}}}});
	addTool("detect_recorder", "Detect on-target high-speed recorder driver and return its version, timebase, buffer size, max variables, and float trigger support.");
	addTool("set_logging", "Enable/disable CSV logging and set log directory.",
			{{"enabled", {{"type", "integer"}}}, {"log_dir", {{"type", "string"}}}});
	return jsonDump(tools);
}

std::string McpServer::dispatchTool(const std::string& name, const json& args, bool& isError)
{
	auto requireVar = [&](const std::string& varName) -> std::shared_ptr<Variable>
	{
		if (!variableHandler->contains(varName))
			throw std::runtime_error("Variable '" + varName + "' does not exist");
		return variableHandler->getVariable(varName);
	};

	auto findSeriesPlot = [&](const std::string& varName) -> std::shared_ptr<Plot>
	{
		std::shared_ptr<Plot> best;
		int bestRank = 99;
		for (auto plot : *plotHandler)
		{
			if (!plot->getSeriesMap().contains(varName))
				continue;
			int rank = 3;
			switch (plot->getType())
			{
				case Plot::Type::CURVE: rank = 0; break;
				case Plot::Type::TABLE: rank = 1; break;
				case Plot::Type::BAR: rank = 2; break;
				case Plot::Type::XY: rank = 3; break;
			}
			if (!best || rank < bestRank)
			{
				best = plot;
				bestRank = rank;
			}
		}
		return best;
	};

	isError = false;

	if (name == "get_instance_info")
	{
		std::lock_guard<std::mutex> lock(infoMtx_);
		json result = {
			{"name", "GS32Scope"},
			{"version", "1.2.0"},
			{"projectPath", projectPath_},
			{"elfPath", elfPath_},
			{"state", getStatusState()},
			{"mcpPort", port_.load()}
		};
		return jsonDump(result);
	}
	if (name == "get_acquisition_state")
	{
		json result = {
			{"state", getStatusState()},
			{"waiting_for_trigger", viewerDataHandler->isWaitingForTrigger()},
			{"trigger_count", viewerDataHandler->getTriggerCount()},
			{"sample_rate_hz", viewerDataHandler->getEffectiveSamplingFrequencyHz()},
			{"average_sampling_hz", viewerDataHandler->getAverageSamplingFrequency()},
			{"viewport_width_ms", viewerDataHandler->getEffectiveViewportWidthMs()},
			{"memory_used_bytes", viewerDataHandler->getSampleMemoryUsedBytes()},
			{"memory_limit_bytes", viewerDataHandler->getSampleMemoryLimitBytes()},
			{"active_group", plotGroupHandler->getActiveGroup()->getName()},
			{"recorder_enabled", viewerDataHandler->getSettings().recorderEnabled},
			{"frame_capture", viewerDataHandler->isFrameCaptureActive()},
			{"frame_count", viewerDataHandler->getFrameCount()},
			{"frame_period_ns", viewerDataHandler->getFramePeriodNs()}
		};
		double triggerTime = 0.0;
		const auto error = viewerDataHandler->getLastReaderError();
		if (!error.empty())
			result["error"] = error;
		if (viewerDataHandler->getLastTriggerTime(triggerTime))
			result["last_trigger_time_s"] = triggerTime;
		return jsonDump(result);
	}
	if (name == "start_acquisition")
	{
		if (viewerDataHandler->getState() == DataHandlerBase::State::STOP)
		{
			plotHandler->eraseAllPlotData();
			viewerDataHandler->setSingleShot(args.value("single", 0) != 0);
			viewerDataHandler->setState(DataHandlerBase::State::RUN);
		}
		const auto state = getStatusState();
		const auto error = viewerDataHandler->getLastReaderError();
		if (state == "STOP" && !error.empty())
			return jsonDump({{"started", false}, {"state", state}, {"error", error}});
		return jsonDump({{"started", true}, {"state", state}});
	}
	if (name == "stop_acquisition")
	{
		viewerDataHandler->setState(DataHandlerBase::State::STOP);
		return jsonDump({{"stopped", true}});
	}
	if (name == "list_variables")
	{
		json vars = json::array();
		std::lock_guard<std::mutex> lock(*mtx);
		for (auto var : *variableHandler)
		{
			vars.push_back({
				{"name", var->getName()},
				{"address", var->getAddress()},
				{"type", varTypeToShort(var->getType())},
				{"value", var->getValue()},
				{"is_found", var->getIsFound()},
				{"array_length", var->getArrayLength()},
				{"is_sampled", var->getIsCurrentlySampled()},
				{"write_enabled", var->getWriteEnabled()}
			});
		}
		return jsonDump(vars);
	}
	if (name == "get_variable_value")
	{
		auto describe = [&](const std::string& varName)
		{
			json item = {{"name", varName}};
			if (!variableHandler->contains(varName))
			{
				item["ok"] = false;
				item["error"] = "not found";
				return item;
			}
			auto var = variableHandler->getVariable(varName);
			item["ok"] = true;
			item["value"] = var->getValue();
			item["is_found"] = var->getIsFound();
			item["is_sampled"] = var->getIsCurrentlySampled();
			item["type"] = varTypeToShort(var->getType());
			return item;
		};
		if (args.contains("variables") && args["variables"].is_array())
		{
			json result = json::array();
			for (const auto& n : args["variables"])
				result.push_back(describe(n.get<std::string>()));
			return jsonDump(result);
		}
		if (args.contains("name"))
			return jsonDump(describe(args["name"].get<std::string>()));
		throw std::runtime_error("'name' or 'variables' is required");
	}
	if (name == "set_variable_value")
	{
		const std::string varName = args.value("name", "");
		if (varName.empty())
			throw std::runtime_error("'name' must not be empty");
		auto var = requireVar(varName);
		const double value = args.value("value", 0.0);
		const bool written = viewerDataHandler->writeSeriesValue(*var, value);
		return jsonDump({{"name", varName}, {"value", value}, {"written", written},
						 {"error", written ? "" : var->getWriteRejectionReason(value)}});
	}
	if (name == "get_variable_stats" || name == "get_curve_data")
	{
		const std::string varName = args.value("name", "");
		if (varName.empty())
			throw std::runtime_error("'name' must not be empty");
		auto var = requireVar(varName);
		auto plot = findSeriesPlot(varName);
		if (!plot)
			throw std::runtime_error("Variable '" + varName + "' is not present in any plot");
		auto ser = plot->getSeries(varName);
		if (plot->getArrayDisplay())
		{
			if (name == "get_variable_stats")
				throw std::runtime_error("Time statistics are unavailable for array snapshots");
			const auto snapshot = ser->arrayValues.load();
			const size_t count = snapshot ? snapshot->size() : 0;
			const size_t maxPoints = static_cast<size_t>(std::clamp(args.value("max_points", 200), 1, 10000));
			json indices = json::array(), values = json::array();
			const size_t step = std::max<size_t>(1, (count + maxPoints - 1) / maxPoints);
			for (size_t index = 0; index < count; index += step)
			{
				indices.push_back(index);
				values.push_back((*snapshot)[index]);
			}
			return jsonDump({{"name", varName}, {"total", count}, {"returned", values.size()}, {"indices", indices}, {"values", values}});
		}
		auto timeBuf = plot->getXAxisSeries();
		double lastS = args.value("last_s", 0.0);

		std::vector<double> values;
		std::vector<double> times;
		{
			std::lock_guard<std::mutex> lock(*mtx);
			const uint32_t size = ser->buffer->getSize();
			values = ser->buffer->getLinearData(0, size);
			if (timeBuf)
				times = timeBuf->getLinearData(0, timeBuf->getSize());
		}
		if (lastS > 0.0 && !times.empty() && times.size() == values.size())
		{
			const double threshold = times.back() - lastS;
			size_t first = 0;
			while (first < times.size() && times[first] < threshold)
				first++;
			values.erase(values.begin(), values.begin() + static_cast<long>(first));
			times.erase(times.begin(), times.begin() + static_cast<long>(first));
		}

		if (name == "get_variable_stats")
		{
			json result = {
				{"name", varName},
				{"current", var->getValue()},
				{"min", 0.0}, {"max", 0.0}, {"delta", 0.0}, {"mean", 0.0}, {"std_dev", 0.0},
				{"is_found", var->getIsFound()},
				{"is_sampled", var->getIsCurrentlySampled()},
				{"time_start_s", times.empty() ? 0.0 : times.front()},
				{"time_end_s", times.empty() ? 0.0 : times.back()}
			};
			if (!values.empty())
			{
				auto [minIt, maxIt] = std::minmax_element(values.begin(), values.end());
				double sum = 0.0;
				for (double v : values)
					sum += v;
				const double mean = sum / double(values.size());
				double variance = 0.0;
				for (double v : values)
					variance += (v - mean) * (v - mean);
				variance /= double(values.size());
				result["min"] = *minIt;
				result["max"] = *maxIt;
				result["delta"] = *maxIt - *minIt;
				result["mean"] = mean;
				result["std_dev"] = std::sqrt(variance);
			}
			return jsonDump(result);
		}

		const size_t maxPoints = static_cast<size_t>(std::clamp(args.value("max_points", 200), 1, 10000));
		json outTimes = json::array();
		json outValues = json::array();
		const size_t total = values.size();
		if (total > 0)
		{
			const size_t step = std::max<size_t>(1, (total + maxPoints - 1) / maxPoints);
			for (size_t i = 0; i < total; i += step)
			{
				outValues.push_back(values[i]);
				outTimes.push_back((i < times.size()) ? times[i] : static_cast<double>(i));
			}
		}
		json result = {
			{"name", varName},
			{"total", total},
			{"returned", outValues.size()},
			{"time_start_s", times.empty() ? 0.0 : times.front()},
			{"time_end_s", times.empty() ? 0.0 : times.back()},
			{"times", outTimes},
			{"values", outValues}
		};
		return jsonDump(result);
	}
	if (name == "list_groups")
	{
		json groups = json::array();
		for (const auto& [groupName, group] : *plotGroupHandler)
		{
			json groupInfo = {
				{"name", groupName},
				{"active", groupName == plotGroupHandler->getActiveGroup()->getName()},
				{"plots", json::array()}
			};
			for (const auto& [plotName, elem] : *group)
				groupInfo["plots"].push_back({{"name", plotName}, {"visible", elem.visibility}, {"type", plotTypeToString(elem.plot->getType())}});
			groups.push_back(groupInfo);
		}
		return jsonDump(groups);
	}
	if (name == "list_plots")
	{
		std::shared_ptr<PlotGroup> group = plotGroupHandler->getActiveGroup();
		if (args.contains("group") && !args["group"].get<std::string>().empty())
		{
			const std::string groupName = args["group"].get<std::string>();
			if (!plotGroupHandler->checkIfGroupExists(groupName))
				throw std::runtime_error("Group '" + groupName + "' does not exist");
			group = plotGroupHandler->getGroup(groupName);
		}
		json plots = json::array();
		for (const auto& [plotName, elem] : *group)
		{
			json vars = json::array();
			for (const auto& [varName, ser] : elem.plot->getSeriesMap())
				vars.push_back(varName);
			plots.push_back({{"name", plotName}, {"visible", elem.visibility}, {"type", plotTypeToString(elem.plot->getType())},
							 {"array_display", elem.plot->getArrayDisplay()}, {"variables", vars}});
		}
		return jsonDump(plots);
	}
	if (name == "set_active_group")
	{
		const std::string groupName = args.value("name", "");
		if (!plotGroupHandler->checkIfGroupExists(groupName))
			throw std::runtime_error("Group '" + groupName + "' does not exist");
		plotGroupHandler->setActiveGroup(groupName);
		return jsonDump({{"active_group", groupName}});
	}
	if (name == "add_plot")
	{
		const std::string groupName = args.value("group", plotGroupHandler->getActiveGroup()->getName());
		if (!plotGroupHandler->checkIfGroupExists(groupName))
			throw std::runtime_error("Group '" + groupName + "' does not exist");
		auto group = plotGroupHandler->getGroup(groupName);
		const auto type = plotTypeFromString(args.value("type", "curve"));
		std::string plotName = args.value("name", "");
		if (plotName.empty())
			plotName = plotHandler->nextPlotName(type);
		if (plotHandler->checkIfPlotExists(plotName))
			throw std::runtime_error("Plot '" + plotName + "' already exists");
		auto plot = plotHandler->addPlot(plotName);
		plot->setType(type);
		group->addPlot(plot);
		return jsonDump({{"name", plotName}, {"group", groupName}, {"type", plotTypeToString(plot->getType())}});
	}
	if (name == "delete_plot")
	{
		const std::string groupName = args.value("group", plotGroupHandler->getActiveGroup()->getName());
		const std::string plotName = args.value("name", "");
		if (!plotGroupHandler->checkIfGroupExists(groupName))
			throw std::runtime_error("Group '" + groupName + "' does not exist");
		auto group = plotGroupHandler->getGroup(groupName);
		group->removePlot(plotName);
		// Keep the plot object if it is still referenced by another group.
		bool referenced = false;
		for (const auto& [gn, g] : *plotGroupHandler)
			if (g->hasPlot(plotName))
				referenced = true;
		if (!referenced)
			plotHandler->removePlot(plotName);
		return jsonDump({{"deleted", plotName}, {"group", groupName}});
	}
	if (name == "configure_plot")
	{
		const std::string groupName = args.value("group", plotGroupHandler->getActiveGroup()->getName());
		const std::string plotName = args.value("name", "");
		if (!plotGroupHandler->checkIfGroupExists(groupName))
			throw std::runtime_error("Group '" + groupName + "' does not exist");
		auto group = plotGroupHandler->getGroup(groupName);
		std::shared_ptr<Plot> plot;
		for (const auto& [pn, pe] : *group)
			if (pn == plotName)
				plot = pe.plot;
		if (!plot)
			throw std::runtime_error("Plot '" + plotName + "' does not exist in group '" + groupName + "'");
		json changed = json::object();
		auto setBool = [&](const char* key, bool& target)
		{
			if (args.contains(key))
			{
				target = args[key].get<int>() != 0;
				changed[key] = target;
			}
		};
		setBool("connect_points", plot->connectPoints);
		setBool("secondary_write_enabled", plot->secondaryWriteEnabled);
		setBool("address_column_enabled", plot->addressColumnEnabled);
		setBool("highlight_enabled", plot->highlightEnabled);
		setBool("x_auto_follow", plot->xAutoFollow);
		setBool("x_auto_fit", plot->xAutoFit);
		setBool("x_show_label", plot->xShowLabel);
		setBool("snap_to_sample", plot->snapToSample);
		setBool("y_auto_fit", plot->yAutoFit);
		setBool("y_manual_limits", plot->yManualLimits);
		if (args.contains("highlight_condition"))
		{
			plot->highlightCondition = static_cast<Plot::HighlightCondition>(std::clamp(args["highlight_condition"].get<int>(), 0, 5));
			changed["highlight_condition"] = static_cast<int>(plot->highlightCondition);
		}
		if (args.contains("highlight_threshold"))
		{
			plot->highlightThreshold = args["highlight_threshold"].get<double>();
			changed["highlight_threshold"] = plot->highlightThreshold;
		}
		if (args.contains("sampling_rate_limit"))
		{
			plot->samplingRateLimit = static_cast<uint32_t>(std::max(0, args["sampling_rate_limit"].get<int>()));
			changed["sampling_rate_limit"] = plot->samplingRateLimit;
		}
		if (args.contains("cursor_mode"))
		{
			plot->cursorMode = static_cast<Plot::CursorMode>(std::clamp(args["cursor_mode"].get<int>(), 0, 2));
			changed["cursor_mode"] = static_cast<int>(plot->cursorMode);
		}
		if (args.contains("y_manual_min"))
		{
			plot->yManualMin = args["y_manual_min"].get<double>();
			changed["y_manual_min"] = plot->yManualMin;
		}
		if (args.contains("y_manual_max"))
		{
			plot->yManualMax = args["y_manual_max"].get<double>();
			changed["y_manual_max"] = plot->yManualMax;
		}
		return jsonDump(changed);
	}
	if (name == "add_variable_to_plot")
	{
		const std::string groupName = args.value("group", plotGroupHandler->getActiveGroup()->getName());
		const std::string plotName = args.value("plot", "");
		if (!plotGroupHandler->checkIfGroupExists(groupName))
			throw std::runtime_error("Group '" + groupName + "' does not exist");
		auto group = plotGroupHandler->getGroup(groupName);
		if (!group->hasPlot(plotName))
			throw std::runtime_error("Plot '" + plotName + "' does not exist in group '" + groupName + "'");
		auto plot = plotGroupHandler->getGroup(groupName)->begin()->second.plot;
		for (const auto& [pn, pe] : *group)
			if (pn == plotName)
				plot = pe.plot;

		json result = json::array();
		std::vector<std::string> names;
		if (args.contains("variables") && args["variables"].is_array())
			for (const auto& n : args["variables"])
				names.push_back(n.get<std::string>());
		else if (args.contains("variable"))
			names.push_back(args["variable"].get<std::string>());
		for (const auto& varName : names)
		{
			if (!variableHandler->contains(varName))
			{
				result.push_back({{"name", varName}, {"status", "not_found"}});
				continue;
			}
			if (plot->getSeriesMap().contains(varName))
			{
				result.push_back({{"name", varName}, {"status", "already_in_plot"}});
				continue;
			}
			std::lock_guard<std::mutex> lock(*mtx);
			auto variable = variableHandler->getVariable(varName);
			if (!plot->acceptsSeries(*variable))
			{
				result.push_back({{"name", varName}, {"status", "array_required"}, {"error", "请导入数组变量"}});
				continue;
			}
			plot->addSeries(variable.get());
			result.push_back({{"name", varName}, {"status", "added"}});
		}
		return jsonDump(result);
	}
	if (name == "add_variable")
	{
		json result = json::array();
		json entries = json::array();
		if (args.contains("variables") && args["variables"].is_array())
			entries = args["variables"];
		else if (args.contains("name") && !args["name"].get<std::string>().empty())
			entries.push_back({{"name", args["name"]}, {"type", args.value("type", "u32")}});

		for (const auto& entry : entries)
		{
			const std::string varName = entry.value("name", "");
			if (varName.empty())
			{
				result.push_back({{"name", ""}, {"status", "error"}});
				continue;
			}
			if (variableHandler->contains(varName))
			{
				result.push_back({{"name", varName}, {"status", "already_exists"}});
				continue;
			}
			Variable::Type type = Variable::Type::U32;
			if (!shortToVarType(entry.value("type", "u32"), type))
				type = Variable::Type::U32;
			{
				std::lock_guard<std::mutex> lock(*mtx);
				variableHandler->addNewVariable(varName);
				auto var = variableHandler->getVariable(varName);
				var->setType(type);
				var->setTrackedName(varName);
			}
			result.push_back({{"name", varName}, {"type", varTypeToShort(type)}, {"status", "created"}});
		}
		return jsonDump(result);
	}
	if (name == "remove_variable")
	{
		const std::string varName = args.value("name", "");
		if (!variableHandler->contains(varName))
			throw std::runtime_error("Variable '" + varName + "' does not exist");
		{
			std::lock_guard<std::mutex> lock(*mtx);
			for (auto plot : *plotHandler)
				plot->removeSeries(varName);
			variableHandler->erase(varName);
		}
		return jsonDump({{"removed", varName}});
	}
	if (name == "configure_variable")
	{
		const std::string varName = args.value("name", "");
		if (varName.empty())
			throw std::runtime_error("'name' must not be empty");
		auto var = requireVar(varName);
		json changed = json::object();
		if (args.contains("tracked_name"))
		{
			const std::string tracked = args["tracked_name"].get<std::string>();
			if (tracked.empty() || tracked == var->getName())
			{
				var->setTrackedName(var->getName());
				var->setIsTrackedNameDifferent(false);
			}
			else
			{
				var->setTrackedName(tracked);
				var->setIsTrackedNameDifferent(true);
			}
			changed["tracked_name"] = var->getTrackedName();
		}
		if (args.contains("write_enabled"))
		{
			var->setWriteEnabled(args["write_enabled"].get<int>() != 0);
			changed["write_enabled"] = var->getWriteEnabled();
		}
		if (args.contains("write_limits_enabled"))
		{
			var->setWriteLimitsEnabled(args["write_limits_enabled"].get<int>() != 0);
			changed["write_limits_enabled"] = var->getWriteLimitsEnabled();
		}
		if (args.contains("write_min") || args.contains("write_max"))
		{
			const double minV = args.value("write_min", var->getWriteLimitMin());
			const double maxV = args.value("write_max", var->getWriteLimitMax());
			if (minV > maxV)
				throw std::runtime_error("write_min must not be greater than write_max");
			var->setWriteLimits(minV, maxV);
			changed["write_min"] = minV;
			changed["write_max"] = maxV;
		}
		if (args.contains("shift"))
		{
			const uint32_t shift = static_cast<uint32_t>(std::clamp(args["shift"].get<int>(), 0, 31));
			var->setShift(shift);
			changed["shift"] = shift;
		}
		if (args.contains("mask"))
		{
			const uint32_t mask = static_cast<uint32_t>(args["mask"].get<int64_t>());
			var->setMask(mask);
			changed["mask"] = mask;
		}
		if (args.contains("interpretation"))
		{
			const std::string mode = args["interpretation"].get<std::string>();
			if (mode == "none")
				var->setHighLevelType(Variable::HighLevelType::NONE);
			else if (mode == "signed_frac")
				var->setHighLevelType(Variable::HighLevelType::SIGNEDFRAC);
			else if (mode == "unsigned_frac")
				var->setHighLevelType(Variable::HighLevelType::UNSIGNEDFRAC);
			changed["interpretation"] = mode;
		}
		if (args.contains("fractional_bits") || args.contains("base"))
		{
			auto frac = var->getFractional();
			if (args.contains("fractional_bits"))
				frac.fractionalBits = static_cast<uint32_t>(std::clamp(args["fractional_bits"].get<int>(), 0, 31));
			if (args.contains("base"))
			{
				frac.base = args["base"].get<double>();
				frac.baseVariable = nullptr;
			}
			var->setFractional(frac);
			changed["fractional_bits"] = frac.fractionalBits;
			changed["base"] = frac.base;
		}
		if (args.contains("enum_labels") && args["enum_labels"].is_array())
		{
			var->getCustomEnum().clear();
			for (const auto& item : args["enum_labels"])
			{
				Variable::EnumEntry entry;
				entry.label = item.value("label", std::string(""));
				entry.value = item.value("value", int64_t(0));
				if (!entry.label.empty())
					var->getCustomEnum().push_back(entry);
			}
			changed["enum_count"] = var->getCustomEnum().size();
		}
		return jsonDump(changed);
	}
	if (name == "set_trigger")
	{
		const std::string groupName = args.value("group", plotGroupHandler->getActiveGroup()->getName());
		if (!plotGroupHandler->checkIfGroupExists(groupName))
			throw std::runtime_error("Group '" + groupName + "' does not exist");
		auto group = plotGroupHandler->getGroup(groupName);
		Trigger::Settings trig = group->getTrigger();
		if (args.contains("enabled"))
			trig.enabled = args["enabled"].is_boolean() ? args["enabled"].get<bool>() : (args["enabled"].get<int>() != 0);
		if (args.contains("source"))
			trig.source = args["source"].get<std::string>();
		if (args.contains("type"))
		{
			const std::string t = args["type"].get<std::string>();
			const char* names[] = {"edge", "window", "value", "pulse", "period", "frequency", "timeout"};
			for (int i = 0; i < 7; i++)
				if (t == names[i])
					trig.type = static_cast<Trigger::Type>(i);
		}
		if (args.contains("edge"))
		{
			const std::string e = args["edge"].get<std::string>();
			if (e == "falling") trig.edge = Trigger::Edge::FALLING;
			else if (e == "either") trig.edge = Trigger::Edge::EITHER;
			else trig.edge = Trigger::Edge::RISING;
		}
		trig.level = args.value("level", trig.level);
		trig.hysteresis = args.value("hysteresis", trig.hysteresis);
		trig.upper = args.value("upper", trig.upper);
		trig.lower = args.value("lower", trig.lower);
		trig.positionPercent = args.value("position_percent", trig.positionPercent);
		trig.holdoffMs = args.value("holdoff_ms", trig.holdoffMs);
		group->setTrigger(trig);
		return jsonDump({{"group", groupName}, {"enabled", trig.enabled}, {"source", trig.source},
						 {"type", static_cast<int>(trig.type)}, {"edge", static_cast<int>(trig.edge)},
						 {"level", trig.level}, {"hysteresis", trig.hysteresis}});
	}
	if (name == "detect_recorder")
	{
		std::string errMsg;
		const auto info = viewerDataHandler->detectRecorder(errMsg);
		if (!info)
			return jsonDump({{"detected", false}, {"error", errMsg}});
		return jsonDump({
			{"detected", true},
			{"version", info->version},
			{"revision", info->revision},
			{"timebase_ns", info->timebaseNs},
			{"max_buffer_size", info->maxBufferSize},
			{"max_variables", info->maxVariables},
			{"float_support", info->floatSupport}
		});
	}
	if (name == "set_sampling")
	{
		auto settings = viewerDataHandler->getSettings();
		bool changed = false;
		if (args.contains("sample_frequency_hz"))
		{
			settings.sampleFrequencyHz = static_cast<uint32_t>(std::clamp(args["sample_frequency_hz"].get<int>(), 1, 1000000));
			changed = true;
		}
		if (args.contains("viewport_width_ms"))
		{
			settings.viewportWidthMs = static_cast<uint32_t>(std::clamp(args["viewport_width_ms"].get<double>(), 1.0, 3600000.0));
			changed = true;
		}
		if (args.contains("recorder_enabled"))
		{
			settings.recorderEnabled = args["recorder_enabled"].is_boolean()
				? args["recorder_enabled"].get<bool>()
				: (args["recorder_enabled"].get<int>() != 0);
			changed = true;
		}
		if (changed)
			viewerDataHandler->setSettings(settings);
		return jsonDump({{"changed", changed}, {"sample_frequency_hz", settings.sampleFrequencyHz},
						 {"viewport_width_ms", settings.viewportWidthMs},
						 {"recorder_enabled", settings.recorderEnabled}});
	}
	if (name == "set_logging")
	{
		auto settings = viewerDataHandler->getSettings();
		if (args.contains("enabled"))
			settings.shouldLog = args["enabled"].get<int>() != 0;
		if (args.contains("log_dir"))
			settings.logFilePath = args["log_dir"].get<std::string>();
		viewerDataHandler->setSettings(settings);
		return jsonDump({{"enabled", settings.shouldLog}, {"log_dir", settings.logFilePath}});
	}
	throw std::runtime_error("Unknown tool: " + name);
}
