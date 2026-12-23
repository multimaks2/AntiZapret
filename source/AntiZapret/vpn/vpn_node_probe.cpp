#include "vpn/vpn_node_probe.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <WinSock2.h>
#include <WS2tcpip.h>
#include <Windows.h>
#include <WinInet.h>
#include <iphlpapi.h>
#include <icmpapi.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>

#pragma comment(lib, "wininet.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "iphlpapi.lib")

namespace
{
	enum class IoLane : int
	{
		Ping = 0,
		Speed = 1,
	};

	thread_local IoLane t_ioLane = IoLane::Ping;

	struct LaneIo
	{
		std::mutex mu;
		std::vector<SOCKET> socks;
		std::vector<HINTERNET> nets;
		std::vector<HANDLE> icmps;
	};

	LaneIo g_lanes[2];

	LaneIo& Lane()
	{
		return g_lanes[static_cast<int>(t_ioLane)];
	}

	void RegisterSocket(SOCKET s)
	{
		if (s == INVALID_SOCKET)
			return;
		std::lock_guard<std::mutex> lock(Lane().mu);
		Lane().socks.push_back(s);
	}

	void UnregisterSocket(SOCKET s)
	{
		if (s == INVALID_SOCKET)
			return;
		std::lock_guard<std::mutex> lock(Lane().mu);
		auto& v = Lane().socks;
		v.erase(std::remove(v.begin(), v.end(), s), v.end());
	}

	void RegisterNet(HINTERNET h)
	{
		if (!h)
			return;
		std::lock_guard<std::mutex> lock(Lane().mu);
		Lane().nets.push_back(h);
	}

	void UnregisterNet(HINTERNET h)
	{
		if (!h)
			return;
		std::lock_guard<std::mutex> lock(Lane().mu);
		auto& v = Lane().nets;
		v.erase(std::remove(v.begin(), v.end(), h), v.end());
	}

	void RegisterIcmp(HANDLE h)
	{
		if (!h || h == INVALID_HANDLE_VALUE)
			return;
		std::lock_guard<std::mutex> lock(Lane().mu);
		Lane().icmps.push_back(h);
	}

	void UnregisterIcmp(HANDLE h)
	{
		if (!h || h == INVALID_HANDLE_VALUE)
			return;
		std::lock_guard<std::mutex> lock(Lane().mu);
		auto& v = Lane().icmps;
		v.erase(std::remove(v.begin(), v.end(), h), v.end());
	}

	void AbortLane(IoLane lane)
	{
		LaneIo& io = g_lanes[static_cast<int>(lane)];
		std::vector<SOCKET> socks;
		std::vector<HINTERNET> nets;
		std::vector<HANDLE> icmps;
		{
			std::lock_guard<std::mutex> lock(io.mu);
			socks.swap(io.socks);
			nets.swap(io.nets);
			icmps.swap(io.icmps);
		}
		for (SOCKET s : socks)
		{
			if (s != INVALID_SOCKET)
				closesocket(s);
		}
		for (HINTERNET h : nets)
		{
			if (h)
				InternetCloseHandle(h);
		}
		for (HANDLE h : icmps)
		{
			if (h && h != INVALID_HANDLE_VALUE)
				IcmpCloseHandle(h);
		}
	}

	void EnsureWinsock()
	{
		static bool ready = false;
		if (ready)
			return;
		WSADATA data = {};
		ready = WSAStartup(MAKEWORD(2, 2), &data) == 0;
	}

	bool SetSocketTimeouts(SOCKET sock, int timeoutMs)
	{
		const DWORD t = static_cast<DWORD>((std::max)(timeoutMs, 1));
		return setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&t), sizeof(t)) == 0
			&& setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&t), sizeof(t)) == 0;
	}

	bool ParseIpv4(const std::string& text, unsigned& a, unsigned& b, unsigned& c, unsigned& d)
	{
		a = b = c = d = 0;
		int n = 0;
		unsigned aa = 0, bb = 0, cc = 0, dd = 0;
		if (sscanf_s(text.c_str(), "%u.%u.%u.%u%n", &aa, &bb, &cc, &dd, &n) != 4)
			return false;
		if (n <= 0 || static_cast<size_t>(n) != text.size())
			return false;
		if (aa > 255 || bb > 255 || cc > 255 || dd > 255)
			return false;
		a = aa;
		b = bb;
		c = cc;
		d = dd;
		return true;
	}

	bool IsClashFakeIp(const std::string& ip)
	{
		unsigned a = 0, b = 0, c = 0, d = 0;
		if (!ParseIpv4(ip, a, b, c, d))
			return false;
		// Clash/mihomo fake-ip default: 198.18.0.0/16 (sometimes documented as /15).
		return a == 198 && (b == 18 || b == 19);
	}

	std::string HttpGetUtf8(const char* url, const char* headers, int timeoutMs)
	{
		HINTERNET internet = InternetOpenA(
			"AntiZapretDnsResolve",
			INTERNET_OPEN_TYPE_PRECONFIG,
			nullptr,
			nullptr,
			0);
		if (!internet)
			return {};
		RegisterNet(internet);

		DWORD timeout = static_cast<DWORD>((std::max)(timeoutMs, 1000));
		InternetSetOptionA(internet, INTERNET_OPTION_CONNECT_TIMEOUT, &timeout, sizeof(timeout));
		InternetSetOptionA(internet, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeout, sizeof(timeout));
		InternetSetOptionA(internet, INTERNET_OPTION_SEND_TIMEOUT, &timeout, sizeof(timeout));

		HINTERNET request = InternetOpenUrlA(
			internet,
			url,
			headers,
			headers ? static_cast<DWORD>(strlen(headers)) : 0,
			INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI
				| INTERNET_FLAG_SECURE | INTERNET_FLAG_KEEP_CONNECTION,
			0);
		if (!request)
		{
			UnregisterNet(internet);
			InternetCloseHandle(internet);
			return {};
		}
		RegisterNet(request);

		std::string body;
		char buffer[4096];
		DWORD read = 0;
		while (InternetReadFile(request, buffer, sizeof buffer, &read) && read > 0)
		{
			body.append(buffer, buffer + read);
			if (body.size() > 256 * 1024)
				break;
		}

		UnregisterNet(request);
		InternetCloseHandle(request);
		UnregisterNet(internet);
		InternetCloseHandle(internet);
		return body;
	}

	void AppendUniqueIpv4(std::vector<std::string>& out, const std::string& ip)
	{
		if (ip.empty() || IsClashFakeIp(ip))
			return;
		unsigned a = 0, b = 0, c = 0, d = 0;
		if (!ParseIpv4(ip, a, b, c, d))
			return;
		if (std::find(out.begin(), out.end(), ip) != out.end())
			return;
		out.push_back(ip);
	}

	void CollectIpv4FromDnsJson(const std::string& json, std::vector<std::string>& out)
	{
		// Google/Cloudflare DNS JSON: "data":"a.b.c.d" for A records.
		size_t pos = 0;
		while (pos < json.size())
		{
			const size_t key = json.find("\"data\"", pos);
			if (key == std::string::npos)
				break;
			const size_t colon = json.find(':', key + 6);
			if (colon == std::string::npos)
				break;
			const size_t q1 = json.find('"', colon + 1);
			if (q1 == std::string::npos)
				break;
			const size_t q2 = json.find('"', q1 + 1);
			if (q2 == std::string::npos)
				break;
			AppendUniqueIpv4(out, json.substr(q1 + 1, q2 - q1 - 1));
			pos = q2 + 1;
		}
	}

	std::string JoinIps(const std::vector<std::string>& ips)
	{
		std::string out;
		for (const auto& ip : ips)
		{
			if (!out.empty())
				out += ", ";
			out += ip;
		}
		return out;
	}

	std::string ResolveViaDoh(const std::string& host)
	{
		std::vector<std::string> ips;

		// Prefer Google JSON API (no special Accept header).
		{
			char url[512];
			snprintf(url, sizeof url, "https://dns.google/resolve?name=%s&type=A", host.c_str());
			CollectIpv4FromDnsJson(HttpGetUtf8(url, nullptr, 4000), ips);
		}

		// Cloudflare DoH JSON — merge, DNS anycast often returns different subsets.
		{
			char url[512];
			snprintf(url, sizeof url, "https://cloudflare-dns.com/dns-query?name=%s&type=A", host.c_str());
			CollectIpv4FromDnsJson(
				HttpGetUtf8(url, "Accept: application/dns-json\r\n", 4000),
				ips);
		}
		return JoinIps(ips);
	}

	std::string ResolveViaGetAddrInfo(const std::string& host)
	{
		EnsureWinsock();

		addrinfo hints = {};
		hints.ai_family = AF_INET;
		hints.ai_socktype = SOCK_STREAM;
		addrinfo* result = nullptr;
		if (getaddrinfo(host.c_str(), nullptr, &hints, &result) != 0 || !result)
			return {};

		std::vector<std::string> ips;
		for (addrinfo* entry = result; entry != nullptr; entry = entry->ai_next)
		{
			if (!entry->ai_addr || entry->ai_family != AF_INET)
				continue;
			char ipBuf[INET_ADDRSTRLEN] = {};
			const auto* addr = reinterpret_cast<sockaddr_in*>(entry->ai_addr);
			if (inet_ntop(AF_INET, &addr->sin_addr, ipBuf, sizeof(ipBuf)))
				AppendUniqueIpv4(ips, ipBuf);
		}
		freeaddrinfo(result);
		return JoinIps(ips);
	}

	void SplitJoinedIps(const std::string& joined, std::vector<std::string>& out)
	{
		size_t start = 0;
		while (start < joined.size())
		{
			size_t end = joined.find(',', start);
			if (end == std::string::npos)
				end = joined.size();
			std::string part = joined.substr(start, end - start);
			while (!part.empty() && (part.front() == ' ' || part.front() == '\t'))
				part.erase(part.begin());
			while (!part.empty() && (part.back() == ' ' || part.back() == '\t'))
				part.pop_back();
			AppendUniqueIpv4(out, part);
			start = end + 1;
		}
	}
}

std::string VpnNodeProbe::ResolveHostIpv4(const std::string& host)
{
	if (host.empty())
		return {};

	// Merge DoH + system resolver: anycast DNS often returns different A subsets,
	// and getaddrinfo may see records DoH missed (and vice versa).
	std::vector<std::string> ips;
	SplitJoinedIps(ResolveViaDoh(host), ips);
	SplitJoinedIps(ResolveViaGetAddrInfo(host), ips);
	return JoinIps(ips);
}

namespace
{
	std::string ResolveFirstPublicIpv4(const std::string& host)
	{
		unsigned a = 0, b = 0, c = 0, d = 0;
		if (ParseIpv4(host, a, b, c, d) && !IsClashFakeIp(host))
			return host;

		std::string resolved = VpnNodeProbe::ResolveHostIpv4(host);
		const size_t comma = resolved.find(',');
		if (comma != std::string::npos)
			resolved = resolved.substr(0, comma);
		while (!resolved.empty() && (resolved.front() == ' ' || resolved.front() == '\t'))
			resolved.erase(resolved.begin());
		while (!resolved.empty() && (resolved.back() == ' ' || resolved.back() == '\t'))
			resolved.pop_back();
		if (!resolved.empty() && !IsClashFakeIp(resolved) && ParseIpv4(resolved, a, b, c, d))
			return resolved;
		return {};
	}
}

int VpnNodeProbe::IcmpPingMs(const std::string& host, int timeoutMs, std::atomic_bool* cancelFlag)
{
	if (host.empty() || timeoutMs <= 0)
		return -1;
	if (cancelFlag && cancelFlag->load())
		return -1;

	EnsureWinsock();
	const std::string connectIp = ResolveFirstPublicIpv4(host);
	if (connectIp.empty() || (cancelFlag && cancelFlag->load()))
		return -1;

	IN_ADDR addr = {};
	if (inet_pton(AF_INET, connectIp.c_str(), &addr) != 1)
		return -1;

	HANDLE icmp = IcmpCreateFile();
	if (icmp == INVALID_HANDLE_VALUE)
		return -1;
	RegisterIcmp(icmp);

	constexpr char kPayload[] = "AntiZapretICMP";
	constexpr DWORD kReplySlots = 2;
	const DWORD replySize = sizeof(ICMP_ECHO_REPLY) + sizeof(kPayload) + 16;
	std::vector<unsigned char> reply(replySize * kReplySlots, 0);

	// Slice long waits so Stop can interrupt between echoes (~250ms chunks).
	const int sliceMs = (std::min)(timeoutMs, 250);
	int bestMs = -1;
	int spent = 0;
	for (int attempt = 0; attempt < 2 && spent < timeoutMs; ++attempt)
	{
		if (cancelFlag && cancelFlag->load())
			break;
		const int thisTimeout = (std::min)(sliceMs, timeoutMs - spent);
		spent += thisTimeout;
		const DWORD replies = IcmpSendEcho(
			icmp,
			addr.S_un.S_addr,
			const_cast<char*>(kPayload),
			static_cast<WORD>(sizeof(kPayload) - 1),
			nullptr,
			reply.data(),
			static_cast<DWORD>(reply.size()),
			static_cast<DWORD>(thisTimeout));
		if (replies > 0)
		{
			const auto* echo = reinterpret_cast<const ICMP_ECHO_REPLY*>(reply.data());
			if (echo->Status == IP_SUCCESS && echo->RoundTripTime >= 0)
			{
				const int rtt = static_cast<int>(echo->RoundTripTime);
				const int ms = rtt <= 0 ? 1 : rtt;
				if (bestMs < 0 || ms < bestMs)
					bestMs = ms;
			}
		}
		if (attempt == 0 && bestMs < 0)
		{
			if (cancelFlag && cancelFlag->load())
				break;
			Sleep(30);
		}
		else if (attempt == 0)
			break;
	}

	UnregisterIcmp(icmp);
	IcmpCloseHandle(icmp);
	return bestMs;
}

int VpnNodeProbe::PingWithFallbackMs(
	const std::string& host,
	int port,
	int icmpTimeoutMs,
	int tcpTimeoutMs,
	PingKind* kindOut,
	std::atomic_bool* cancelFlag)
{
	if (kindOut)
		*kindOut = PingKind::Failed;
	if (cancelFlag && cancelFlag->load())
		return -1;

	const int icmpMs = IcmpPingMs(host, icmpTimeoutMs, cancelFlag);
	if (icmpMs >= 0)
	{
		if (kindOut)
			*kindOut = PingKind::Icmp;
		return icmpMs;
	}
	if (cancelFlag && cancelFlag->load())
		return -1;

	const int tcpMs = TcpPingMs(host, port, tcpTimeoutMs, cancelFlag);
	if (tcpMs >= 0)
	{
		if (kindOut)
			*kindOut = PingKind::Tcp;
		return tcpMs;
	}

	return -1;
}

int VpnNodeProbe::TcpPingMs(
	const std::string& host,
	int port,
	int timeoutMs,
	std::atomic_bool* cancelFlag)
{
	if (host.empty() || port <= 0 || port > 65535)
		return -1;
	if (cancelFlag && cancelFlag->load())
		return -1;

	EnsureWinsock();

	// With mihomo TUN + fake-ip, system DNS returns 198.18.x.x and connect()
	// completes locally against Clash (~10–20 ms) — not real RTT from the PC.
	// Resolve a real public IPv4 (DoH) and TCP-connect to that address directly.
	const std::string connectIp = ResolveFirstPublicIpv4(host);
	if (connectIp.empty() || (cancelFlag && cancelFlag->load()))
		return -1;

	sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_port = htons(static_cast<u_short>(port));
	if (inet_pton(AF_INET, connectIp.c_str(), &addr.sin_addr) != 1)
		return -1;

	SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	if (sock == INVALID_SOCKET)
		return -1;
	RegisterSocket(sock);

	SetSocketTimeouts(sock, timeoutMs);
	u_long nonBlocking = 1;
	ioctlsocket(sock, FIONBIO, &nonBlocking);

	int responseMs = -1;
	const auto started = std::chrono::steady_clock::now();
	const int connectResult = connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
	if (connectResult == 0)
	{
		responseMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
			std::chrono::steady_clock::now() - started).count());
	}
	else if (WSAGetLastError() == WSAEWOULDBLOCK)
	{
		const int sliceMs = 50;
		int remaining = timeoutMs;
		while (remaining > 0)
		{
			if (cancelFlag && cancelFlag->load())
				break;
			fd_set writeSet;
			FD_ZERO(&writeSet);
			FD_SET(sock, &writeSet);
			const int waitMs = (std::min)(sliceMs, remaining);
			timeval tv = {};
			tv.tv_sec = waitMs / 1000;
			tv.tv_usec = (waitMs % 1000) * 1000;
			const int sel = select(0, nullptr, &writeSet, nullptr, &tv);
			remaining -= waitMs;
			if (sel > 0)
			{
				int soError = 0;
				int soLen = sizeof(soError);
				const int optionResult = getsockopt(sock, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soError), &soLen);
				if (optionResult == 0 && soError == 0)
				{
					responseMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
						std::chrono::steady_clock::now() - started).count());
				}
				break;
			}
			if (sel < 0)
				break;
		}
	}

	UnregisterSocket(sock);
	closesocket(sock);
	return responseMs;
}

int VpnNodeProbe::HttpRealPingMs(
	const std::string& proxyHost,
	int proxyPort,
	const char* url,
	int timeoutMs)
{
	if (proxyHost.empty() || proxyPort <= 0 || !url || !url[0])
		return -1;

	// v2rayN ConnectionHandler.GetRealPingTime: HTTP GET via proxy, 2 samples, keep min.
	char proxyBuf[128];
	snprintf(proxyBuf, sizeof proxyBuf, "%s:%d", proxyHost.c_str(), proxyPort);

	HINTERNET internet = InternetOpenA(
		"AntiZapretRealPing",
		INTERNET_OPEN_TYPE_PROXY,
		proxyBuf,
		nullptr,
		0);
	if (!internet)
		return -1;
	RegisterNet(internet);

	DWORD connectTimeout = 3000; // v2rayN ConnectTimeout = 3s
	DWORD overallTimeout = static_cast<DWORD>((std::max)(timeoutMs, 1000));
	InternetSetOptionA(internet, INTERNET_OPTION_CONNECT_TIMEOUT, &connectTimeout, sizeof(connectTimeout));
	InternetSetOptionA(internet, INTERNET_OPTION_RECEIVE_TIMEOUT, &overallTimeout, sizeof(overallTimeout));
	InternetSetOptionA(internet, INTERNET_OPTION_SEND_TIMEOUT, &connectTimeout, sizeof(connectTimeout));

	int bestMs = -1;
	for (int attempt = 0; attempt < 2; ++attempt)
	{
		const auto started = std::chrono::steady_clock::now();
		HINTERNET request = InternetOpenUrlA(
			internet,
			url,
			nullptr,
			0,
			INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI
				| INTERNET_FLAG_KEEP_CONNECTION | INTERNET_FLAG_NO_COOKIES,
			0);
		if (request)
		{
			RegisterNet(request);
			char discard[512];
			DWORD read = 0;
			InternetReadFile(request, discard, sizeof discard, &read);
			UnregisterNet(request);
			InternetCloseHandle(request);

			const int elapsedMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(
				std::chrono::steady_clock::now() - started).count());
			if (elapsedMs > 0 && (bestMs < 0 || elapsedMs < bestMs))
				bestMs = elapsedMs;
		}

		if (attempt == 0)
			Sleep(100); // v2rayN delay between samples
	}

	UnregisterNet(internet);
	InternetCloseHandle(internet);
	return bestMs;
}

float VpnNodeProbe::MeasureDownloadPeakMBps(
	const std::string& proxyHost,
	int proxyPort,
	const char* url,
	int timeoutMs,
	std::atomic_bool* cancelFlag,
	const std::function<void(float peakMBps)>& onProgress)
{
	if (proxyHost.empty() || proxyPort <= 0 || !url || !url[0])
		return -1.f;

	// v2rayN: download via local proxy, track peak BytesPerSecondSpeed, report MB/s (/1e6).
	char proxyBuf[128];
	snprintf(proxyBuf, sizeof proxyBuf, "%s:%d", proxyHost.c_str(), proxyPort);

	HINTERNET internet = InternetOpenA(
		"AntiZapretVpnProbe",
		INTERNET_OPEN_TYPE_PROXY,
		proxyBuf,
		nullptr,
		0);
	if (!internet)
		return -1.f;
	RegisterNet(internet);

	// ConnectTimeout ≈ Clamp(timeout/5, 2, 5) seconds like DownloaderHelper.
	const int connectSec = (std::max)(2, (std::min)(5, timeoutMs / 5000));
	DWORD connectTimeout = static_cast<DWORD>(connectSec * 1000);
	DWORD blockTimeout = static_cast<DWORD>((std::max)(timeoutMs, 10000));
	InternetSetOptionA(internet, INTERNET_OPTION_CONNECT_TIMEOUT, &connectTimeout, sizeof(connectTimeout));
	InternetSetOptionA(internet, INTERNET_OPTION_RECEIVE_TIMEOUT, &blockTimeout, sizeof(blockTimeout));
	InternetSetOptionA(internet, INTERNET_OPTION_SEND_TIMEOUT, &connectTimeout, sizeof(connectTimeout));

	HINTERNET request = InternetOpenUrlA(
		internet,
		url,
		nullptr,
		0,
		INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_NO_UI | INTERNET_FLAG_KEEP_CONNECTION,
		0);
	if (!request)
	{
		UnregisterNet(internet);
		InternetCloseHandle(internet);
		return -1.f;
	}
	RegisterNet(request);

	const auto started = std::chrono::steady_clock::now();
	auto sampleStart = started;
	unsigned long long total = 0;
	unsigned long long sampleBytes = 0;
	double maxBytesPerSec = 0.0;
	auto reportProgress = [&]()
	{
		if (!onProgress || maxBytesPerSec <= 0.0)
			return;
		onProgress(static_cast<float>(maxBytesPerSec / 1000.0 / 1000.0));
	};

	char buffer[16384];
	DWORD read = 0;
	while (InternetReadFile(request, buffer, sizeof buffer, &read) && read > 0)
	{
		if (cancelFlag && cancelFlag->load())
		{
			maxBytesPerSec = 0.0;
			break;
		}

		total += read;
		sampleBytes += read;

		const auto now = std::chrono::steady_clock::now();
		const auto sampleMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - sampleStart).count();
		if (sampleMs >= 200)
		{
			const double bps = (static_cast<double>(sampleBytes) * 1000.0) / static_cast<double>(sampleMs);
			if (bps > maxBytesPerSec)
				maxBytesPerSec = bps;
			sampleBytes = 0;
			sampleStart = now;
			reportProgress();
		}

		const auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - started).count();
		if (elapsedMs >= timeoutMs)
			break;
	}

	// Flush last partial sample window.
	{
		const auto now = std::chrono::steady_clock::now();
		const auto sampleMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - sampleStart).count();
		if (sampleMs > 0 && sampleBytes > 0)
		{
			const double bps = (static_cast<double>(sampleBytes) * 1000.0) / static_cast<double>(sampleMs);
			if (bps > maxBytesPerSec)
				maxBytesPerSec = bps;
		}
	}

	UnregisterNet(request);
	InternetCloseHandle(request);
	UnregisterNet(internet);
	InternetCloseHandle(internet);

	if (cancelFlag && cancelFlag->load())
		return -1.f;
	if (total < 64 * 1024 || maxBytesPerSec <= 0.0)
		return -1.f;

	const float peak = static_cast<float>(maxBytesPerSec / 1000.0 / 1000.0);
	if (onProgress)
		onProgress(peak);
	// v2rayN: maxSpeed / 1000 / 1000 → MB/s
	return peak;
}

bool VpnNodeProbe::CopyUtf8ToClipboard(const std::string& text)
{
	if (text.empty() || !OpenClipboard(nullptr))
		return false;

	EmptyClipboard();
	const int wideLen = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
	if (wideLen <= 0)
	{
		CloseClipboard();
		return false;
	}

	HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, static_cast<SIZE_T>(wideLen) * sizeof(wchar_t));
	if (!mem)
	{
		CloseClipboard();
		return false;
	}

	wchar_t* dst = static_cast<wchar_t*>(GlobalLock(mem));
	if (!dst)
	{
		GlobalFree(mem);
		CloseClipboard();
		return false;
	}

	MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, dst, wideLen);
	GlobalUnlock(mem);
	const bool ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
	if (!ok)
		GlobalFree(mem);
	CloseClipboard();
	return ok;
}

std::string VpnNodeProbe::BuildOutboundJson(const VpnNode& node)
{
	auto escape = [](const std::string& value)
	{
		std::string out;
		out.reserve(value.size() + 8);
		for (char ch : value)
		{
			if (ch == '\\' || ch == '"')
				out.push_back('\\');
			out.push_back(ch);
		}
		return out;
	};

	std::ostringstream json;
	json << "{\n"
		<< "  \"name\": \"" << escape(node.name) << "\",\n"
		<< "  \"scheme\": \"" << escape(node.scheme) << "\",\n"
		<< "  \"server\": \"" << escape(node.server) << "\",\n"
		<< "  \"port\": " << node.port << ",\n"
		<< "  \"tls\": " << (node.tls ? "true" : "false") << ",\n"
		<< "  \"uri\": \"" << escape(node.originalUri) << "\"\n"
		<< "}\n";
	return json.str();
}

std::string VpnNodeProbe::NowTimeLabel()
{
	SYSTEMTIME st = {};
	GetLocalTime(&st);
	char buf[32];
	snprintf(buf, sizeof buf, "%02u:%02u:%02u", st.wHour, st.wMinute, st.wSecond);
	return buf;
}

void VpnNodeProbe::BeginPingIoLane()
{
	t_ioLane = IoLane::Ping;
}

void VpnNodeProbe::BeginSpeedIoLane()
{
	t_ioLane = IoLane::Speed;
}

void VpnNodeProbe::AbortPingIo()
{
	AbortLane(IoLane::Ping);
}

void VpnNodeProbe::AbortSpeedIo()
{
	AbortLane(IoLane::Speed);
}
