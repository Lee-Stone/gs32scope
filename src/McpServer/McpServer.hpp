#ifndef _MCPSERVER_HPP
#define _MCPSERVER_HPP

#include <atomic>
#include <functional>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "PlotGroupHandler.hpp"
#include "PlotHandler.hpp"
#include "VariableHandler.hpp"
#include "ViewerDataHandler.hpp"
#include <nlohmann/json.hpp>

class McpServer
{
   public:
	McpServer(PlotHandler* plotHandler, PlotGroupHandler* plotGroupHandler, VariableHandler* variableHandler,
			  ViewerDataHandler* viewerDataHandler, std::mutex* mtx, spdlog::logger* logger);
	~McpServer();

	bool start(uint32_t preferredPort = 8765);
	void stop();
	bool isRunning() const { return running_.load(); }
	uint32_t getPort() const { return port_.load(); }
	bool isAgentConnected() const;
	void setProjectInfo(const std::string& projectPath, const std::string& elfPath);
	void setProjectPath(const std::string& projectPath);
	void setElfPath(const std::string& elfPath);

	/* Process one JSON-RPC message. Public for tests. */
	std::string handleRpc(const std::string& requestBody, bool& isNotification);

   private:
	void acceptLoop();
	std::string dispatchTool(const std::string& name, const nlohmann::json& args, bool& isError);
	std::string buildToolList() const;
	std::string getStatusState() const;

   private:
	PlotHandler* plotHandler;
	PlotGroupHandler* plotGroupHandler;
	VariableHandler* variableHandler;
	ViewerDataHandler* viewerDataHandler;
	std::mutex* mtx;
	spdlog::logger* logger;

	std::atomic<bool> running_{false};
	std::atomic<uint32_t> port_{0};
	std::atomic<int64_t> lastRequestMs_{0};
	std::atomic<uintptr_t> listenSocket_{0};
	std::thread acceptThread_;
	mutable std::mutex infoMtx_;
	std::string projectPath_;
	std::string elfPath_;};

#endif
