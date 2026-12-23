#include "discord/discord_presence.h"

#include "version.h"
#include "discord_rpc.h"

#include <cstdio>
#include <cstring>
#include <ctime>

namespace
{
	constexpr char kApplicationId[] = "1526697979879231658";
	constexpr char kDownloadButtonLabel[] = "⬇️ Скачать AntiZapret";
	constexpr char kDefaultDownloadUrl[] =
		"https://github.com/multimaks2/AntiZapret/releases/latest/download/AntiZapret-Installer.exe";
	constexpr float kCallbackIntervalSec = 0.5f;
	constexpr float kForceRefreshSec = 12.f;

	void BuildServicesState(bool zapret, bool tg, bool vpn, char* out, size_t outSize)
	{
		if (!zapret && !tg && !vpn)
		{
			strncpy_s(out, outSize, "😴 ничего не запущено", _TRUNCATE);
			return;
		}

		out[0] = '\0';
		bool first = true;
		auto append = [&](const char* label) {
			if (!first)
				strncat_s(out, outSize, " ", _TRUNCATE);
			strncat_s(out, outSize, label, _TRUNCATE);
			first = false;
		};

		if (vpn)
			append("🔒 VPN");
		if (zapret)
			append("🛡️ Антизапрет");
		if (tg)
			append("✈️ TG");
	}

	bool LooksLikeHttpUrl(const std::string& url)
	{
		return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0;
	}

	bool ButtonsEqual(const DiscordPresenceButtons& a, const DiscordPresenceButtons& b)
	{
		return a.downloadEnabled == b.downloadEnabled
			&& a.importEnabled == b.importEnabled
			&& a.downloadUrl == b.downloadUrl
			&& a.importUrl == b.importUrl
			&& a.importLabel == b.importLabel;
	}
}

AppRichPresence::AppRichPresence()
	: m_initialized(false)
	, m_hasPresence(false)
	, m_lastTab(UiTab::Home)
	, m_lastZapret(false)
	, m_lastTg(false)
	, m_lastVpn(false)
	, m_lastEnabled(false)
	, m_callbackAge(0.f)
	, m_refreshAge(0.f)
	, m_sessionStartedAt(0)
{
}

void AppRichPresence::Initialize()
{
	if (m_initialized)
		return;

	DiscordEventHandlers handlers;
	std::memset(&handlers, 0, sizeof(handlers));
	Discord_Initialize(kApplicationId, &handlers, 0, nullptr);
	m_sessionStartedAt = static_cast<long long>(std::time(nullptr));
	m_initialized = true;
	m_hasPresence = false;
	m_callbackAge = 0.f;
	m_refreshAge = kForceRefreshSec;
}

void AppRichPresence::Shutdown()
{
	if (!m_initialized)
		return;

	Discord_ClearPresence();
	Discord_Shutdown();
	m_initialized = false;
	m_hasPresence = false;
}

void AppRichPresence::Update(
	UiTab activeTab,
	bool zapretRunning,
	bool tgRunning,
	bool vpnRunning,
	const std::string& detailsText,
	bool enabled,
	const DiscordPresenceButtons& buttons,
	long long startTimestamp,
	float deltaTime)
{
	if (!enabled)
	{
		if (m_initialized)
		{
			m_callbackAge += deltaTime;
			if (m_callbackAge >= kCallbackIntervalSec)
			{
				Discord_RunCallbacks();
				m_callbackAge = 0.f;
			}
			if (m_hasPresence || m_lastEnabled)
			{
				Discord_ClearPresence();
				m_hasPresence = false;
				m_lastEnabled = false;
			}
		}
		return;
	}

	if (!m_initialized)
		Initialize();

	m_callbackAge += deltaTime;
	if (m_callbackAge >= kCallbackIntervalSec)
	{
		Discord_RunCallbacks();
		m_callbackAge = 0.f;
	}

	m_refreshAge += deltaTime;

	const bool startChanged = startTimestamp != m_sessionStartedAt;
	if (startTimestamp > 0)
		m_sessionStartedAt = startTimestamp;

	const bool changed = !m_hasPresence
		|| !m_lastEnabled
		|| startChanged
		|| activeTab != m_lastTab
		|| zapretRunning != m_lastZapret
		|| tgRunning != m_lastTg
		|| vpnRunning != m_lastVpn
		|| detailsText != m_lastDetails
		|| !ButtonsEqual(buttons, m_lastButtons);

	if (!changed && m_refreshAge < kForceRefreshSec)
		return;

	PushPresence(activeTab, zapretRunning, tgRunning, vpnRunning, detailsText, buttons);
	m_lastTab = activeTab;
	m_lastZapret = zapretRunning;
	m_lastTg = tgRunning;
	m_lastVpn = vpnRunning;
	m_lastEnabled = true;
	m_lastButtons = buttons;
	m_lastDetails = detailsText;
	m_hasPresence = true;
	m_refreshAge = 0.f;
}

void AppRichPresence::PushPresence(
	UiTab tab,
	bool zapret,
	bool tg,
	bool vpn,
	const std::string& detailsText,
	const DiscordPresenceButtons& buttons) const
{
	char details[128] = {};
	char state[128] = {};
	char largeText[128] = {};

	strncpy_s(details, sizeof details, detailsText.c_str(), _TRUNCATE);
	BuildServicesState(zapret, tg, vpn, state, sizeof state);
	snprintf(largeText, sizeof largeText, "AntiZapret %s", ANTIZAPRET_VERSION);

	DiscordRichPresence presence;
	std::memset(&presence, 0, sizeof(presence));
	presence.details = details;
	presence.state = state;
	presence.startTimestamp = m_sessionStartedAt;
	presence.largeImageKey = "main";
	presence.largeImageText = largeText;
	presence.smallImageKey = TabImageKey(tab);
	presence.smallImageText = TabLabel(tab);

	const bool importOk = buttons.importEnabled && LooksLikeHttpUrl(buttons.importUrl) && !buttons.importLabel.empty();
	const bool downloadOk = buttons.downloadEnabled;

	if (importOk)
	{
		m_pushImportLabel = buttons.importLabel;
		m_pushImportUrl = buttons.importUrl;
		presence.button1Label = m_pushImportLabel.c_str();
		presence.button1Url = m_pushImportUrl.c_str();
	}

	if (downloadOk)
	{
		m_pushDownloadUrl = LooksLikeHttpUrl(buttons.downloadUrl) ? buttons.downloadUrl : kDefaultDownloadUrl;
		if (importOk)
		{
			presence.button2Label = kDownloadButtonLabel;
			presence.button2Url = m_pushDownloadUrl.c_str();
		}
		else
		{
			presence.button1Label = kDownloadButtonLabel;
			presence.button1Url = m_pushDownloadUrl.c_str();
		}
	}

	presence.instance = 0;
	Discord_UpdatePresence(&presence);
}

const char* AppRichPresence::TabImageKey(UiTab tab)
{
	switch (tab)
	{
	case UiTab::Home: return "icon-home";
	case UiTab::AntiZapret: return "icon-antizapret";
	case UiTab::TgWsProxy: return "icon-tgfix";
	case UiTab::Vpn: return "icon-vpn";
	case UiTab::Routing: return "icon-routing";
	case UiTab::Dns: return "icon-dns";
	case UiTab::Console: return "icon-console";
	case UiTab::Settings: return "icon-settings";
	case UiTab::About: return "icon-about";
	case UiTab::CrashDumps: return "icon-about";
#ifdef ANTIZAPRET_LAN
	case UiTab::Lan: return "icon-home";
#endif
	}
	return "icon-home";
}

const char* AppRichPresence::TabLabel(UiTab tab)
{
	switch (tab)
	{
	case UiTab::Home: return "🏠 Главная";
	case UiTab::AntiZapret: return "🛡️ Антизапрет";
	case UiTab::TgWsProxy: return "✈️ TG Fix";
	case UiTab::Vpn: return "🔒 VPN";
	case UiTab::Routing: return "🗺️ Маршрутизация";
	case UiTab::Dns: return "🌐 DNS";
	case UiTab::Console: return "📋 Консоль";
	case UiTab::Settings: return "⚙️ Настройки";
	case UiTab::About: return "ℹ️ О приложении";
	case UiTab::CrashDumps: return "📄 Краш-дампы";
#ifdef ANTIZAPRET_LAN
	case UiTab::Lan: return "AntiZapret";
#endif
	}
	return "AntiZapret";
}
