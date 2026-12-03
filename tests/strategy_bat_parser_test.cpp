#include "zapret/strategy_bat_parser.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>

namespace fs = std::filesystem;
static void write(const fs::path& path, const std::string& value) { std::ofstream f(path, std::ios::binary); f << value; }
static bool check(bool value, const char* message) { if (!value) std::cerr << "FAIL: " << message << '\n'; return value; }
int wmain(int argc, wchar_t** argv)
{
    if (argc != 3) return 2;
    const fs::path root(argv[1]);
    const fs::path real(argv[2]);
    fs::create_directories(root / L"utils");
    fs::remove(root / L"utils" / L"youtube_ws.enabled");
    const auto bat = root / L"general.bat";
    write(bat, "start \"title\" /min \"%BIN%winws2.exe\" --head=%GameFilterTCP% %YoutubeWSOptions% ^\r\n\r\n--lua-init=@\"%LUA%blobs.lua\" ^\r\n\r\n%YoutubeWSProfile% ^\r\n--tail=%GameFilterUDP%\r\n");
    std::wstring exe;
    auto parse = [&] { return StrategyBatParser::BuildExpandedArgsFromBat(bat.wstring(), "C:\\test\\bin\\", "C:\\test\\lists\\", "12", "34", &exe); };
    auto args = parse();
    if (!check(exe == L"winws2.exe" && args.find("--tail=34") != std::string::npos && args.find("C:\\test\\lua\\blobs.lua") != std::string::npos, "v2 executable, continuation and Lua path")) return 1;
    if (!check(args.find("GooglevideoWS") != std::string::npos && args.find("midsld-1") != std::string::npos && args.find('%') == std::string::npos, "default WS mode")) return 1;
    write(root / L"utils" / L"youtube_ws.enabled", "mode=disabled\r\n");
    args = parse();
    if (!check(args.find("GooglevideoWS") == std::string::npos && args.find("--tail=34") != std::string::npos, "disabled WS")) return 1;
    write(root / L"utils" / L"youtube_ws.enabled", "mode=ws-fake\r\n");
    args = parse();
    if (!check(args.find("--blob=gz:0x00000000") != std::string::npos && args.find("tcp_seq=-10000") != std::string::npos, "fake WS")) return 1;
    write(root / L"utils" / L"youtube_ws.enabled", "mode=ws-disorder2\r\n");
    args = parse();
    if (!check(args.find("endhost-3") != std::string::npos, "disorder2 WS")) return 1;
    write(bat, "start \"title\" \"%BIN%winws.exe\" --legacy=1 ^\r\n--end=2\r\n");
    args = parse();
    if (!check(exe == L"winws.exe" && args.find("--legacy=1") != std::string::npos && args.find("--end=2") != std::string::npos, "legacy executable and args")) return 1;
    int count = 0;
    for (const auto& entry : fs::directory_iterator(real))
    {
        auto name = entry.path().filename().wstring();
        if (name.rfind(L"general", 0) != 0 || entry.path().extension() != L".bat") continue;
        args = StrategyBatParser::BuildExpandedArgsFromBat(entry.path().wstring(), "C:\\test\\bin\\", "C:\\test\\lists\\", "12", "34", &exe);
        if (!check(!args.empty() && args.find('%') == std::string::npos, "installed strategy expansion")) { std::wcerr << entry.path() << '\n'; return 1; }
        if (exe == L"winws2.exe" && !check(args.find("zapret-antidpi.lua") != std::string::npos && args.find("--name=\"GameFilter UDP\"") != std::string::npos, "full v2 strategy")) { std::wcerr << entry.path() << '\n'; return 1; }
        ++count;
    }
    if (!check(count > 0, "installed strategies found")) return 1;
    std::cout << "OK: modes, legacy, v2 and " << count << " installed strategies\n";
    return 0;
}
