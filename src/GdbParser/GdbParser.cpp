#include "GdbParser.hpp"
#include <charconv>
#include <limits>
#include <string_view>
#ifdef _WIN32
#include <windows.h>
#endif

namespace
{
std::string resolveGdbCommand(std::string command)
{
#ifdef _WIN32
	if (command == "gdb" || command == "gdb.exe")
	{
		wchar_t buf[MAX_PATH] = {};
		if (GetModuleFileNameW(nullptr, buf, MAX_PATH))
		{
			const auto candidate = std::filesystem::path(buf).parent_path() / "gdb.exe";
			if (std::filesystem::exists(candidate))
				return "\"" + candidate.string() + "\"";
		}
	}
#endif
	return command;
}

std::optional<uint32_t> addressFromGdb(const std::string& response)
{
	const auto resultStart = response.find('$');
	if (resultStart == std::string::npos)
		return std::nullopt;
	const auto valueStart = response.find('=', resultStart);
	if (valueStart == std::string::npos)
		return std::nullopt;
	const char* digits = response.data() + valueStart + 1;
	const char* const end = response.data() + response.size();
	while (digits < end && *digits == ' ')
		++digits;
	int64_t address = 0;
	const auto parsed = std::from_chars(digits, end, address);
	if (parsed.ec != std::errc{} || address < std::numeric_limits<int32_t>::min() ||
		address > std::numeric_limits<uint32_t>::max())
		return std::nullopt;
	return static_cast<uint32_t>(address);
}

uint32_t readArrayLength(std::string_view suffix)
{
	if (suffix.size() < 3 || suffix.front() != '[' || suffix.back() != ']')
		return 0;
	suffix.remove_prefix(1);
	suffix.remove_suffix(1);
	uint32_t count = 0;
	const auto result = std::from_chars(suffix.data(), suffix.data() + suffix.size(), count);
	return result.ec == std::errc{} && result.ptr == suffix.data() + suffix.size() ? count : 0;
}
}

GdbParser::GdbParser(VariableHandler* variableHandler, spdlog::logger* logger) : variableHandler(variableHandler), logger(logger)
{
	changeCurrentGDBCommand(defaultGDBCommand);
	validateGDB();
}

void GdbParser::changeCurrentGDBCommand(const std::string& command)
{
	currentGDBCommand = resolveGdbCommand(command);
}

std::optional<uint32_t> GdbParser::findSymbolAddress(const std::string& elfPath, const std::string& command, const std::string& symbolName)
{
	std::error_code error;
	if (symbolName.empty() || !std::filesystem::is_regular_file(elfPath, error))
		return std::nullopt;
	ProcessHandler lookup;
	const auto launch = resolveGdbCommand(command.empty() ? "gdb" : command) + " --interpreter=mi \"" + elfPath + "\"";
	if (lookup.executeCmd(launch, "(gdb)").find("(gdb)") == std::string::npos)
		return std::nullopt;
	return addressFromGdb(lookup.executeCmd("p /d (unsigned int)&" + symbolName + "\n", "(gdb)"));
}

std::optional<uint32_t> GdbParser::findSerialDriverAddress(const std::string& elfPath, const std::string& command)
{
	return findSymbolAddress(elfPath, command, "____serialDriverSettings");
}

std::optional<std::pair<uint32_t, uint32_t>> GdbParser::findRecorderAddresses(const std::string& elfPath, const std::string& command)
{
	std::error_code error;
	if (!std::filesystem::is_regular_file(elfPath, error))
		return std::nullopt;
	ProcessHandler lookup;
	const auto launch = resolveGdbCommand(command.empty() ? "gdb" : command) + " --interpreter=mi \"" + elfPath + "\"";
	if (lookup.executeCmd(launch, "(gdb)").find("(gdb)") == std::string::npos)
		return std::nullopt;
	const auto settingsAddr = addressFromGdb(lookup.executeCmd("p /d (unsigned int)&____recorderSettings\n", "(gdb)"));
	const auto ctrlAddr = addressFromGdb(lookup.executeCmd("p /d (unsigned int)&____recorder\n", "(gdb)"));
	if (!settingsAddr || !ctrlAddr)
		return std::nullopt;
	return std::pair{*settingsAddr, *ctrlAddr};
}

bool GdbParser::validateGDB()
{
	ProcessHandler process;

	auto output = process.executeCmd(currentGDBCommand + std::string(" -v"), "GNU gdb");

	if (output.find("GNU") != std::string::npos || output.find("gnu") != std::string::npos)
	{
		logger->info("GDB executable working!");
		return true;
	}
	else
	{
		logger->error("GDB executable error! Please check the GDB path in the acqusition settings!");
		return false;
	}
}

bool GdbParser::updateVariableMap(const std::string& elfPath)
{
	if (!validateGDB())
		return false;

	if (!std::filesystem::exists(elfPath))
		return false;

	std::string cmd = currentGDBCommand + std::string(" --interpreter=mi \"") + elfPath + std::string("\"");
	process.executeCmd(cmd, "(gdb)");

	for (std::shared_ptr<Variable> var : *variableHandler)
	{
		std::string name = var->getName();
		if (var->getShouldUpdateFromElf() == false)
			continue;

		var->setIsFound(false);
		var->setType(Variable::Type::UNKNOWN);
		var->setArrayLength(0);

		const auto info = readVariable(var->getTrackedName());
		if (!info)
			continue;

		var->setIsFound(true);
		var->setAddress(info->address);
		var->setType(info->type);
		var->setArrayLength(info->arrayLength);
	}

	process.closePipes();

	return true;
}

bool GdbParser::parse(const std::string& elfPath)
{
	if (!validateGDB())
		return false;

	if (!std::filesystem::exists(elfPath))
		return false;

	std::unique_lock<std::mutex> lock(mtx);
	parsedData.clear();
	lock.unlock();

	std::string cmd = currentGDBCommand + std::string(" --interpreter=mi \"") + elfPath + std::string("\"");
	process.executeCmd(cmd, "(gdb)");
	auto out = process.executeCmd("info variables\n", "(gdb)");

	size_t start = 0;
	while (out.length() > 0)
	{
		std::string delimiter = "File";

		auto end = out.find(delimiter, start);
		if (end == std::string::npos)
			break;
		/* find tylda sign next */
		start = out.find("~", end);
		if (start == std::string::npos)
			break;
		/* account for tylda and " */
		start += 2;
		/* find the end of filepath */
		end = out.find(":", start);
		if (end == std::string::npos)
			break;

		auto filename = out.substr(start, end - start);

		auto end1 = out.find("~\"\\n", end);
		start = end;

		if (end1 != std::string::npos)
		{
			end = end1;
			parseVariableChunk(out.substr(start, end - start));
		}
		start = end;
	}

	process.closePipes();

	return true;
}

void GdbParser::parseVariableChunk(const std::string& chunk)
{
	size_t start = 0;

	while (1)
	{
		auto semicolonPos = chunk.find(';', start);
		if (semicolonPos == std::string::npos)
			break;

		auto spacePos = chunk.rfind(' ', semicolonPos);
		if (spacePos == std::string::npos)
			break;

		std::string variableName = chunk.substr(spacePos + 1, semicolonPos - spacePos - 1);

		checkVariableType(variableName);
		start = semicolonPos + 1;
	}
}

void GdbParser::checkVariableType(std::string& name)
{
	std::string out;
	const auto info = readVariable(name, &out);
	if (!info)
		return;
	if (info->type != Variable::Type::UNKNOWN)
	{
		/* trivial type */
		std::lock_guard<std::mutex> lock(mtx);
		parsedData[name] = *info;
	}
	else
	{
		auto subStart = 0;

		while (1)
		{
			auto semicolonPos = out.find(';', subStart);

			logger->debug("POS: {}", subStart);
			logger->debug("SEMICOLON POS: {}", semicolonPos);
			logger->debug("OUT: {}", out);

			if (semicolonPos == std::string::npos)
				break;

			if (out[semicolonPos - 1] == ')')
			{
				subStart = semicolonPos + 1;
				continue;
			}

			auto spacePos = out.rfind(' ', semicolonPos);

			logger->debug("SPACE POS: {}", spacePos);

			if (spacePos == std::string::npos)
				break;

			auto varName = out.substr(spacePos + 1, semicolonPos - spacePos - 1);

			logger->debug("VAR NAME: {}", varName);

			/* if a const method or a pointer */
			if (varName == "const" || varName[0] == '*')
			{
				subStart = semicolonPos + 1;
				continue;
			}

			auto fullName = name + "." + varName;

			logger->debug("FULL NAME: {}", fullName);

			if (fullName.size() < 100)
				checkVariableType(fullName);

			subStart = semicolonPos + 1;
		}
	}
}

std::optional<GdbParser::VariableData> GdbParser::readVariable(const std::string& name, std::string* output)
{
	// "info variables" prints test[1000], but that expression refers to element 1000.
	// Verify the declaration through GDB before replacing it with the base address.
	const auto bracket = name.rfind('[');
	if (bracket != std::string::npos)
	{
		const auto declaredLength = readArrayLength(std::string_view(name).substr(bracket));
		if (declaredLength != 0)
		{
			const auto base = name.substr(0, bracket);
			uint32_t arrayLength = 0;
			const auto type = checkType(base, nullptr, arrayLength);
			if (type != Variable::Type::UNKNOWN && arrayLength == declaredLength)
				if (const auto address = checkAddress(base))
					return VariableData{*address, type, arrayLength};
		}
	}

	const auto address = checkAddress(name);
	if (!address)
		return std::nullopt;
	uint32_t arrayLength = 0;
	const auto type = checkType(name, output, arrayLength);
	return VariableData{*address, type, arrayLength};
}

Variable::Type GdbParser::checkType(const std::string& name, std::string* output, uint32_t& arrayLength)
{
	auto out = process.executeCmd(std::string("ptype ") + name + std::string("\n"), "(gdb)");
	if (output != nullptr)
		*output = out;
	auto start = out.find("type = ");
	if (start == std::string::npos)
		return Variable::Type::UNKNOWN;
	start += 7;
	auto end = out.find("\\n", start);

	auto line = out.substr(start, end - start);

	logger->debug("CHECKING TYPE FOR LINE: {}", line);

	while (line.starts_with("volatile ") || line.starts_with("const ") || line.starts_with("static "))
		line.erase(0, line.find(' ') + 1);
	if (line.starts_with("enum {"))
		return Variable::Type::I32;

	const auto bracket = line.find('[');
	if (bracket != std::string::npos)
	{
		arrayLength = readArrayLength(std::string_view(line).substr(bracket));
		if (arrayLength == 0)
			return Variable::Type::UNKNOWN;
		line.erase(bracket);
		line.erase(line.find_last_not_of(' ') + 1);
	}
	if (!isTrivial.contains(line))
	{
		arrayLength = 0;
		return Variable::Type::UNKNOWN;
	}

	return isTrivial.at(line);
}

std::optional<uint32_t> GdbParser::checkAddress(const std::string& name)
{
	auto out = process.executeCmd(std::string("p /d &") + name + std::string("\n"), "(gdb)");

	size_t dolarSignPos = out.find('$');

	if (dolarSignPos == std::string::npos)
		return std::nullopt;

	auto out2 = out.substr(dolarSignPos + 1);

	size_t equalSignPos = out2.find('=');

	if (equalSignPos == std::string::npos)
		return std::nullopt;

	/* this finds the \n as a string consting of '\' and 'n' not '\n' */
	size_t eol = out2.find("\\n");
	/* +2 is to skip = and a space */
	auto address = out2.substr(equalSignPos + 2, eol - equalSignPos - 2);

	try
	{
		const auto value = std::stoll(address);
		if (value >= std::numeric_limits<int32_t>::min() && value <= std::numeric_limits<uint32_t>::max())
			return static_cast<uint32_t>(value);
	}
	catch (...)
	{
		logger->warn("Invalid address for {}: {}", name, address);
	}

	return std::nullopt;
}

std::map<std::string, GdbParser::VariableData> GdbParser::getParsedData()
{
	std::lock_guard<std::mutex> lock(mtx);
	return parsedData;
}
