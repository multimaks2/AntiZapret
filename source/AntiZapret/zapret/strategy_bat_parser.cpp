#include "zapret/strategy_bat_parser.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

namespace StrategyBatParser
{
namespace
{
	std::string ReadFileUtf8(const std::wstring& filePath)
	{
		std::ifstream file(filePath, std::ios::binary);
		if (!file) return {};
		return { std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>() };
	}

	void ReplaceAll(std::string& value, const char* from, const std::string& to)
	{
		size_t position = 0;
		const size_t length = std::strlen(from);
		while ((position = value.find(from, position)) != std::string::npos)
		{
			value.replace(position, length, to);
			position += to.size();
		}
	}

	std::string ExtractArgs(const std::string& content, std::wstring* executable)
	{
		size_t offset = 0;
		while (offset < content.size())
		{
			const size_t lineEnd = content.find('\n', offset);
			const size_t end = lineEnd == std::string::npos ? content.size() : lineEnd;
			std::string line = content.substr(offset, end - offset);
			if (!line.empty() && line.back() == '\r') line.pop_back();
			std::string lower = line;
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			size_t exe = lower.find("winws2.exe");
			const bool isV2 = exe != std::string::npos;
			if (!isV2) exe = lower.find("winws.exe");
			if (exe == std::string::npos)
			{
				offset = lineEnd == std::string::npos ? content.size() : lineEnd + 1;
				continue;
			}
			if (executable) *executable = isV2 ? L"winws2.exe" : L"winws.exe";
			std::string args = line.substr(exe + (isV2 ? std::strlen("winws2.exe") : std::strlen("winws.exe")));
			offset = lineEnd == std::string::npos ? content.size() : lineEnd + 1;
			while (!args.empty() && args.back() == '^' && offset < content.size())
			{
				const size_t nextEnd = content.find('\n', offset);
				const size_t next = nextEnd == std::string::npos ? content.size() : nextEnd;
				std::string continuation = content.substr(offset, next - offset);
				if (!continuation.empty() && continuation.back() == '\r') continuation.pop_back();
				offset = nextEnd == std::string::npos ? content.size() : nextEnd + 1;
				if (continuation.find_first_not_of(" \t") == std::string::npos) continue;
				args.pop_back();
				args += continuation;
			}
			const size_t first = args.find_first_not_of(" \t");
			if (first == std::string::npos) return {};
			args.erase(0, first);
			if (!args.empty() && args.front() == '"') args.erase(0, 1);
			const size_t argFirst = args.find_first_not_of(" \t");
			return argFirst == std::string::npos ? std::string() : args.substr(argFirst);
		}
		return {};
	}

	void YoutubeWsValues(const std::wstring& filePath, std::string& options, std::string& profile)
	{
		const auto settings = std::filesystem::path(filePath).parent_path() / L"utils" / L"youtube_ws.enabled";
		std::string mode;
		if (!std::filesystem::exists(settings)) mode = "ws-disorder";
		else
		{
			std::istringstream input(ReadFileUtf8(settings.wstring()));
			std::string line;
			while (std::getline(input, line))
			{
				if (!line.empty() && line.back() == '\r') line.pop_back();
				std::transform(line.begin(), line.end(), line.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (line.rfind("mode=", 0) == 0 && line.size() > 5 && std::isalpha(static_cast<unsigned char>(line[5])) &&
					line.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-", 5) == std::string::npos)
					mode = line.substr(5);
			}
		}
		std::string actions;
		if (mode == "ws-fake") actions = "--lua-desync=fake:blob=gz:tcp_seq=-10000:tcp_ack=-66000:ip_id=zero:repeats=5 --lua-desync=multidisorder:pos=1,midsld:ip_id=zero";
		else if (mode == "ws-disorder") actions = "--lua-desync=multidisorder:pos=1,midsld-1:ip_id=zero";
		else if (mode == "ws-disorder2") actions = "--lua-desync=multidisorder:pos=1,sld+2,midsld+2,endhost-3:ip_id=zero";
		else return;
		options = "--wf-tcp-empty=1 --ipcache-hostname=1 --lua-init=@\"..\\lua\\wssize-compensate.lua\" --lua-init=@\"..\\lua\\wssize-retry.lua\"";
		if (mode == "ws-fake") options += " --blob=gz:0x00000000";
		profile = "--name=GooglevideoWS --filter-tcp=443 --hostlist-domains=googlevideo.com --payload=all --in-range=-s1 --lua-desync=wssize_first_retry --lua-desync=wssize_compensate --in-range=x --lua-desync=wssize:wsize=1:scale=1 --payload=tls_client_hello " + actions + " --new";
	}
}

std::string BuildExpandedArgsFromBat(const std::wstring& filePath, const std::string& binPath,
	const std::string& listsPath, const std::string& gameFilterTcp, const std::string& gameFilterUdp,
	std::wstring* executable)
{
	std::string args = ExtractArgs(ReadFileUtf8(filePath), executable);
	if (args.empty()) return {};
	std::string root = binPath;
	while (!root.empty() && (root.back() == '\\' || root.back() == '/')) root.pop_back();
	const size_t separator = root.find_last_of("\\/");
	const std::string luaPath = (separator == std::string::npos ? std::string() : root.substr(0, separator + 1)) + "lua\\";
	std::string wsOptions, wsProfile;
	YoutubeWsValues(filePath, wsOptions, wsProfile);
	ReplaceAll(args, "%BIN%", binPath);
	ReplaceAll(args, "%LISTS%", listsPath);
	ReplaceAll(args, "%LUA%", luaPath);
	ReplaceAll(args, "%GameFilterTCP%", gameFilterTcp);
	ReplaceAll(args, "%GameFilterUDP%", gameFilterUdp);
	ReplaceAll(args, "%YoutubeWSOptions%", wsOptions);
	ReplaceAll(args, "%YoutubeWSProfile%", wsProfile);
	return args;
}
}
