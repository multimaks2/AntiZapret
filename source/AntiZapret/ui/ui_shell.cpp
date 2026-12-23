#include "ui/ui_shell.h"

#include "app/app_log.h"
#include "app/app_settings.h"
#include "app/app_version.h"
#include "app/protocol_handler.h"
#include "discord/discord_invite_codec.h"
#include "gfx/font_manager.h"
#include "gfx/theme_manager.h"
#include "lua/lua_api.h"
#include "ui/ui_common.h"
#ifdef ANTIZAPRET_LAN
#include "ui/ui_lan_page.h"
#endif
#include "window/window_manager.h"
#include "vpn/vpn_flag_icons.h"
#include "vpn/vpn_module_update_check.h"
#include "vpn/vpn_rules_updater.h"
#include "zapret/strategies.hpp"
#include "zapret/zapret_paths.h"
#include "zapret/zapret_update_apply.h"
#include "zapret/zapret_update_check.h"
#include "imgui.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <ctime>
#include <string>

namespace
{
	constexpr float kTitleBarHeight = 28.f;
	constexpr float kTitlePadLeft = 12.f;
	constexpr float kButtonSize = 14.f;
	constexpr float kButtonGap = 8.f;
	// Must be hosted with Content-Type: text/html (jsDelivr serves .html as text/plain).
	constexpr char kDiscordInviteOpenBase[] =
		"https://multimaks2.github.io/AntiZapret/open.html";
	// Discord Rich Presence button URLs are limited to 512 bytes.
	constexpr size_t kDiscordButtonUrlMax = 512;

	std::string BuildDiscordVpnInviteHttpsLink(const std::string& shareUri)
	{
		// Active server share-URI (vless/vmess/...), compressed when needed to fit Discord.
		return DiscordInviteCodec::BuildVpnServerInviteHttps(
			kDiscordInviteOpenBase,
			shareUri,
			kDiscordButtonUrlMax);
	}

	std::string BuildDiscordStrategyInviteHttpsLink(const std::string& strategyId)
	{
		return std::string(kDiscordInviteOpenBase) + "?t=az&id=" + ProtocolHandler::UrlEncode(strategyId)
			+ "&start=1";
	}

	bool FitsDiscordButtonUrl(const std::string& url)
	{
		return !url.empty() && url.size() <= kDiscordButtonUrlMax;
	}

	std::wstring Utf8ToWideLocal(const std::string& text)
	{
		if (text.empty())
			return {};
		const int needed = MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, nullptr, 0);
		if (needed <= 1)
			return {};
		std::wstring wide(static_cast<size_t>(needed - 1), L'\0');
		MultiByteToWideChar(CP_UTF8, 0, text.c_str(), -1, wide.data(), needed);
		return wide;
	}

	void SetWindowTitleUtf8(HWND hwnd, const char* text)
	{
		if (!hwnd || !text)
			return;

		wchar_t wide[256] = {};
		const int len = MultiByteToWideChar(CP_UTF8, 0, text, -1, wide, static_cast<int>(sizeof wide / sizeof wide[0]));
		if (len > 0)
			SetWindowTextW(hwnd, wide);
	}

#ifdef _DEBUG
	std::string BuildDebugTitle(HWND hwnd, const std::string& baseTitle)
	{
		const ImGuiIO& io = ImGui::GetIO();
		const UINT monitorHz = WindowManager::QueryMonitorHzForWindow(hwnd);
		char buffer[192] = {};
		snprintf(
			buffer,
			sizeof buffer,
			"%s | UI %.1f FPS (%.2f ms, monitor %u Hz)",
			baseTitle.c_str(),
			io.Framerate,
			io.DeltaTime * 1000.f,
			monitorHz);
		return buffer;
	}
#endif
}

void UiShell::Render(
	HWND hwnd,
	lua_State* L,
	WindowManager& window,
	ThemeManager& theme,
	FontManager& fonts,
	LuaApi& api)
{
	RECT clientRect = {};
	GetClientRect(hwnd, &clientRect);
	const float width = float(clientRect.right - clientRect.left);
	const float height = float(clientRect.bottom - clientRect.top);
	m_window = &window;

	api.BeginFrame(hwnd);
	bool openSnakeGame = false;
	TitleBar{}.Draw(
		hwnd,
		L,
		window,
		theme,
		api,
		width,
		m_minimizeBurstClicks,
		m_minimizeBurstLastClick,
		openSnakeGame);
	if (openSnakeGame)
	{
		m_showSnakeGame = true;
		m_snakeGame.Reset();
		m_minimizeBurstClicks = 0;
	}
	api.BeginContent(kTitleBarHeight, width, height - kTitleBarHeight);
	DrawMainLayout(theme, fonts, width, height - kTitleBarHeight);
	DrawReleaseNotes(theme);
	api.EndContent();
	api.EndFrame();
}

void UiShell::DrawReleaseNotes(ThemeManager& theme)
{
	static const std::string version = AppVersion::ReadEmbedded();
	static const std::string title = "Что нового в AntiZapret " + version;
	// Обновлённый список показывается один раз, даже если номер версии не менялся.
	static const std::string notesKey = version == "1.4.1b" ? version + ":2" : version;
	constexpr const char* popupId = "##ReleaseNotes";
	if (!m_releaseNotesChecked)
	{
		m_releaseNotesChecked = true;
		if (m_appSettings.GetSeenReleaseNotesVersion() != notesKey)
			ImGui::OpenPopup(popupId);
	}

	const auto colors = theme.GetColors();
	const bool light = UiCommon::IsLightTheme(colors);
	const auto popupBg = light ? ImVec4(0.90f, 0.90f, 0.92f, 0.98f) : UiCommon::WithAlpha(colors.tileBg, 0.98f);
	ImGui::PushStyleColor(ImGuiCol_PopupBg, popupBg);
	ImGui::PushStyleColor(ImGuiCol_Border, UiCommon::WithAlpha(colors.tileBorder, light ? 0.55f : 0.40f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, UiMetrics::kCardRadius);
	ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, UiMetrics::kCardRadius);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 18.f, 16.f });
	ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, UiMetrics::kCardRadius);
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 10.f, 8.f });
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, { 0.5f, 0.5f });
	if (ImGui::BeginPopupModal(popupId, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings))
	{
		constexpr float dialogWidth = 340.f;
		constexpr float buttonWidth = 112.f;
		const float left = ImGui::GetCursorPosX();
		const auto green = UiCommon::FixedStartAccent();
		ImGui::TextColored(green, "%s", title.c_str());
		ImGui::Dummy({ 0.f, 4.f });
		ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
		ImGui::PushTextWrapPos(left + dialogWidth);
		const auto wrappedBullet = [](const char* text) { ImGui::Bullet(); ImGui::TextUnformatted(text); };
		if (version == "1.5.3")
		{
			wrappedBullet("Flowseal перевёл zapret-discord-youtube на ядро zapret2. AntiZapret теперь использует новое ядро.");
		}
		else if (version == "1.5.2")
		{
			wrappedBullet("Обновляйте папки по LAN без повторной отправки файлов, которые уже есть на другом ПК.");
			wrappedBullet("Перед передачей выберите, какие существующие файлы заменить, а какие пропустить. Решение можно применить ко всем совпадающим или ко всем отличающимся файлам отдельно.");
			wrappedBullet("Для обмена файлами обновите AntiZapret на обоих ПК.");
		}
		else if (version == "1.5.1a")
		{
			ImGui::BulletText("Во вкладке «Обмен файлами LAN» можно отправлять файлы и папки напрямую между ПК.");
			ImGui::BulletText("Получатель выбирает папку сохранения. Большие списки передаются за один сеанс, без повторных подключений.");
			ImGui::BulletText("На карточке компьютера видна задержка и доступна проверка скорости. Обновите оба ПК до одной версии.");
		}
		else if (version == "1.5.0")
		{
			ImGui::BulletText("Новые светлые и тёмные палитры, русские названия тем и обновлённое оформление настроек.");
			ImGui::BulletText("Обновлён график сети: отдельные линии загрузки и отдачи, плавный автомасштаб и подсказки.");
			ImGui::BulletText("Под графиком видны активные соединения приложений. Столбцы можно сортировать и менять их ширину.");
			ImGui::BulletText("Показатели сети помещаются в шапке широкого окна, а в узком переходят на строку ниже.");
			ImGui::BulletText("В VPN появился Kill Switch для блокировки трафика при обрыве туннеля.");
			ImGui::BulletText("В списке VPN-серверов обновлены флаги, индикаторы пинга и кнопки групповых проверок.");
			ImGui::BulletText("TG WS Proxy может тихо установить Python с python.org, если его нет.");
			ImGui::BulletText("Установщик запускается без предварительной установки Visual C++ Redistributable.");
			ImGui::BulletText("Обновлены панели действий VPN и консоли. На главной видно название активной стратегии.");
		}
		else
			ImGui::TextUnformatted("Для этой версии список изменений не добавлен.");
		ImGui::PopTextWrapPos();
		ImGui::PopStyleColor();
		ImGui::Dummy({ dialogWidth, 0.f });
		ImGui::Dummy({ 0.f, 14.f });
		const float availableWidth = (std::max)(dialogWidth, ImGui::GetContentRegionAvail().x);
		ImGui::SetCursorPosX(left + (availableWidth - buttonWidth) * 0.5f);
		if (UiCommon::AccentButton("Закрыть", { buttonWidth, UiMetrics::kSmallBtnHeight }, green, colors) || ImGui::IsKeyPressed(ImGuiKey_Escape))
		{
			m_appSettings.SetSeenReleaseNotesVersion(notesKey);
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}
	ImGui::PopStyleVar(5);
	ImGui::PopStyleColor(2);
}

void UiShell::DrawMainLayout(ThemeManager& theme, FontManager& fonts, float width, float height)
{
	if (!m_zapretPageInitialized)
	{
		ZapretPaths::EnsureDataLayout();
		m_appSettings.Load();
		m_appSettings.SyncWindowsAutostart();
		if (theme.GetTheme() != m_appSettings.GetThemeId())
			theme.SetTheme(m_appSettings.GetThemeId());

		m_tgWsProxyManager.SetSettings(&m_appSettings);
		m_antiZapretPage.SetManager(&m_zapretManager);
		m_antiZapretPage.SetTgProxyManager(&m_tgWsProxyManager);
		m_antiZapretPage.SetAppSettings(&m_appSettings);
		m_zapretManager.SetTgProxyManager(&m_tgWsProxyManager);
		m_zapretManager.SetAppSettings(&m_appSettings);
		m_tgFixPage.SetManager(&m_tgWsProxyManager);
		m_tgFixPage.SetSettings(&m_appSettings);
		m_vpnPage.SetManager(&m_vpnManager);
		m_vpnPage.SetWindowManager(m_window);
		m_routingPage.SetVpnManager(&m_vpnManager);
		m_routingPage.SetAppSettings(&m_appSettings);
		m_homePage.SetManagers(
			&m_zapretManager,
			&m_tgWsProxyManager,
			&m_vpnManager,
			&m_vpnPage,
			&m_appSettings,
			&m_trafficMonitor,
			&m_processNetMonitor);
		m_pageHost.SetAppSettings(&m_appSettings);
		m_settingsPage.SetAppSettings(&m_appSettings);
		m_settingsPage.SetThemeManager(&theme);
		m_settingsPage.SetVpnManager(&m_vpnManager);
		VpnRulesUpdater::StartBackgroundUpdate();
		VpnFlagIcons::Instance().StartBackgroundDownloadAll();
		// Only check versions in background — download starts from the page button.
		ZapretUpdateCheck::Instance().StartBackgroundCheck();
		VpnModuleUpdateCheck::Instance().StartBackgroundCheck();
		m_appLaunchAt = static_cast<std::int64_t>(std::time(nullptr));
		m_runtimeLastFlushAt = m_appLaunchAt;
		m_zapretPageInitialized = true;
	}

	ImGui::GetStyle().FontScaleMain = m_appSettings.GetFontScale();

	if (!m_startupActionsDone)
	{
		m_zapretManager.LoadStore();
		// Тумблеры «Автозапуск обхода / TG / VPN» — при любом старте приложения.
		if (m_appSettings.GetAutostartBypass())
		{
			const int strategyIndex = m_zapretManager.GetPreferredStrategyIndex(
				m_appSettings.GetAutoSelectBestStrategy());
			if (strategyIndex >= 0)
			{
				char msg[128] = {};
				snprintf(
					msg,
					sizeof msg,
					"Автозапуск: AntiZapret, стратегия %s",
					ZapretStrategies::GetStrategyLabel(strategyIndex).data());
				AppLog::Instance().Append(LogSource::Zapret, msg);
				if (m_appSettings.GetAutoStartTgProxyWithAntiZapret())
					m_antiZapretPage.SetStartupAutostartBypass(true);
				m_zapretManager.RequestStart(strategyIndex, ZapretStrategies::GameFilterMode::Disabled);
			}
		}
		if (m_appSettings.GetAutostartTelegram())
		{
			AppLog::Instance().Append(LogSource::Telegram, "Автозапуск: TG WS Proxy");
			m_tgWsProxyManager.RequestStart(false);
		}
		if (m_appSettings.GetAutostartVpn())
		{
			m_vpnPage.UpdateRuntime();
			if (m_vpnPage.HasActiveServer())
			{
				AppLog::Instance().Append(LogSource::VpnRouting, "Автозапуск: VPN");
				m_vpnPage.SetVpnEnabled(true);
				m_vpnPage.UpdateRuntime();
			}
			else
			{
				AppLog::Instance().Append(
					LogSource::VpnRouting,
					"Автозапуск VPN пропущен: нет активного сервера.");
			}
		}
		m_startupActionsDone = true;
	}

	ProcessProtocolCommands();

	if (m_activeTab == UiTab::Console && m_previousTab != UiTab::Console)
		m_consolePage.SetFilterFromTab(m_previousTab);
	m_previousTab = m_activeTab;

	m_tgWsProxyManager.Update(ImGui::GetIO().DeltaTime);
	m_zapretManager.Update(ImGui::GetIO().DeltaTime);
	m_vpnManager.Update(ImGui::GetIO().DeltaTime);
	m_vpnPage.UpdateRuntime();
	m_trafficMonitor.Update(ImGui::GetIO().DeltaTime);
	m_processNetMonitor.Update(ImGui::GetIO().DeltaTime);
	m_appSettings.TickDiscordImportExpiry();
	if (m_activeTab == UiTab::AntiZapret)
		m_appSettings.ActivateDiscordImportForTab(false);
	else if (m_activeTab == UiTab::Vpn)
		m_appSettings.ActivateDiscordImportForTab(true);

	std::string discordDetails = "☕ В AntiZapret";
	if (m_vpnManager.IsRunning())
	{
		const std::string serverLabel = m_vpnPage.GetActiveServerPresenceLabel();
		if (!serverLabel.empty())
			discordDetails = "🔒 " + serverLabel;
		else
			discordDetails = "🔒 VPN";
	}
	else if (m_zapretManager.IsRunning())
	{
		std::string strategyName;
		{
			const int activeIndex = m_zapretManager.GetActiveStrategyIndex();
			if (activeIndex >= 0)
				strategyName = m_zapretManager.GetStrategyLabel(activeIndex);
		}
		if (strategyName.empty())
			strategyName = "стратегия";

		const char* gameFilterLabel = nullptr;
		switch (m_zapretManager.GetActiveGameFilterMode())
		{
		case ZapretStrategies::GameFilterMode::Tcp:
			gameFilterLabel = "TCP";
			break;
		case ZapretStrategies::GameFilterMode::Udp:
			gameFilterLabel = "UDP";
			break;
		case ZapretStrategies::GameFilterMode::All:
			gameFilterLabel = "ALL";
			break;
		case ZapretStrategies::GameFilterMode::Disabled:
		default:
			break;
		}

		char buf[160] = {};
		if (gameFilterLabel)
			snprintf(buf, sizeof buf, "🛡️ %s · GF: %s", strategyName.c_str(), gameFilterLabel);
		else
			snprintf(buf, sizeof buf, "🛡️ %s", strategyName.c_str());
		discordDetails = buf;
		constexpr size_t kMaxDiscordDetails = 120;
		if (discordDetails.size() > kMaxDiscordDetails)
			discordDetails.resize(kMaxDiscordDetails);
	}
	DiscordPresenceButtons discordButtons;
	discordButtons.downloadEnabled = m_appSettings.GetDiscordDownloadButtonEnabled();
	discordButtons.downloadUrl = m_appSettings.GetDiscordDownloadUrl();

	const bool importWindowOpen = m_appSettings.IsDiscordImportButtonAvailable();
	if (importWindowOpen)
	{
		const bool wantAz =
			m_appSettings.IsDiscordImportAntiZapretActive() && m_activeTab == UiTab::AntiZapret;
		const bool wantVpn =
			m_appSettings.IsDiscordImportVpnActive() && m_activeTab == UiTab::Vpn;
		if (wantAz)
		{
			std::string strategyId;
			if (m_zapretManager.IsRunning() && m_zapretManager.GetActiveStrategyIndex() >= 0)
				strategyId = m_zapretManager.GetStrategyId(m_zapretManager.GetActiveStrategyIndex());
			else
				strategyId = m_zapretManager.GetStore().GetLastStrategy();

			if (!strategyId.empty())
			{
				const std::string inviteUrl = BuildDiscordStrategyInviteHttpsLink(strategyId);
				if (FitsDiscordButtonUrl(inviteUrl))
				{
					discordButtons.importEnabled = true;
					discordButtons.importLabel = "📥 Антизапрет";
					discordButtons.importUrl = inviteUrl;
				}
			}
		}
		else if (wantVpn)
		{
			const std::string shareUri = m_vpnPage.GetActiveServerShareUri();
			if (!shareUri.empty())
			{
				const std::string inviteUrl = BuildDiscordVpnInviteHttpsLink(shareUri);
				if (FitsDiscordButtonUrl(inviteUrl))
				{
					discordButtons.importEnabled = true;
					discordButtons.importLabel = "📥 VPN";
					discordButtons.importUrl = inviteUrl;
				}
			}
		}
	}

	const std::int64_t nowSec = static_cast<std::int64_t>(std::time(nullptr));
	if (m_appLaunchAt <= 0)
	{
		m_appLaunchAt = nowSec;
		m_runtimeLastFlushAt = nowSec;
	}

	m_runtimeFlushAge += ImGui::GetIO().DeltaTime;
	if (m_runtimeFlushAge >= 30.f)
	{
		FlushAppRuntime();
		m_runtimeFlushAge = 0.f;
	}

	long long presenceStart = static_cast<long long>(m_appLaunchAt);
	if (m_appSettings.GetDiscordShowTotalUptime())
	{
		const std::int64_t unflushed = nowSec > m_runtimeLastFlushAt ? (nowSec - m_runtimeLastFlushAt) : 0;
		presenceStart = static_cast<long long>(
			nowSec - (m_appSettings.GetAppTotalRuntimeSec() + unflushed));
	}

	m_discordPresence.Update(
		m_activeTab,
		m_zapretManager.IsRunning(),
		m_tgWsProxyManager.IsRunning(),
		m_vpnManager.IsRunning(),
		discordDetails,
		m_appSettings.GetDiscordPresenceEnabled(),
		discordButtons,
		presenceStart,
		ImGui::GetIO().DeltaTime);

	const UiThemeColors colors = theme.GetColors();
	UiCommon::SyncImGuiStyle(colors);
	constexpr float kPagePad = 12.f;

	m_sidebar.Update(ImGui::GetIO().DeltaTime);

	auto displayVersion = [](const std::string& raw) -> std::string {
		// Sidebar/title: only show digit-based versions (e.g. 1.9.9d), not Unknown/Установлен.
		if (raw.empty() || raw == "—" || raw == "Unknown" || raw == "Установлен")
			return {};
		for (unsigned char ch : raw)
		{
			if (ch >= '0' && ch <= '9')
				return raw;
		}
		return {};
	};

	const auto& updateCheck = ZapretUpdateCheck::Instance();
	const UiSidebarVersionInfo azVersion {
		updateCheck.GetZapretStatus(),
		displayVersion(updateCheck.GetZapretLocalVersion())
	};
	const UiSidebarVersionInfo tgVersion {
		updateCheck.GetTgProxyStatus(),
		displayVersion(updateCheck.GetTgProxyLocalVersion())
	};

	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0.f, 0.f });

	if (m_showSnakeGame)
	{
		ImGui::PushStyleColor(ImGuiCol_ChildBg, colors.bg);
		ImGui::BeginChild("##SnakeGame", { width, height }, ImGuiChildFlags_None);

		ImGui::SetCursorPos({ kPagePad, kPagePad });
		constexpr char kRedCrossUtf8[] = "\xE2\x9C\x95";
		const ImVec4 crossRed = { 0.96f, 0.26f, 0.21f, 1.f };
		const ImVec2 glyphSize = ImGui::CalcTextSize(kRedCrossUtf8);
		const float side = (glyphSize.x > glyphSize.y ? glyphSize.x : glyphSize.y) + 10.f;
		const ImVec2 btnSize = { side, side };
		const bool backClicked = ImGui::InvisibleButton("##snake_back", btnSize);
		const ImVec2 rMin = ImGui::GetItemRectMin();
		const ImVec2 rMax = ImGui::GetItemRectMax();
		ImDrawList* dl = ImGui::GetWindowDrawList();
		const float rounding = 6.f;
		if (ImGui::IsItemHovered())
			dl->AddRectFilled(rMin, rMax, ImGui::GetColorU32(UiCommon::WithAlpha(crossRed, 0.14f)), rounding);
		dl->AddRect(
			rMin,
			rMax,
			ImGui::GetColorU32(UiCommon::WithAlpha(colors.textMuted, 0.45f)),
			rounding,
			0,
			1.f);
		const ImVec2 textPos = {
			rMin.x + (side - glyphSize.x) * 0.5f + 1.25f,
			rMin.y + (side - glyphSize.y) * 0.5f
		};
		dl->AddText(textPos, ImGui::GetColorU32(crossRed), kRedCrossUtf8);

		const ImVec2 contentMin = { rMax.x + 12.f, ImGui::GetWindowPos().y + kPagePad };
		const ImVec2 contentMax = {
			ImGui::GetWindowPos().x + width - kPagePad,
			ImGui::GetWindowPos().y + height - kPagePad
		};
		m_snakeGame.Update(ImGui::GetIO().DeltaTime);
		const bool exitRequested = m_snakeGame.Draw(
			contentMin,
			contentMax,
			colors,
			theme.GetAccents());
		if (backClicked || exitRequested || UiCommon::IsMouseNavBackClicked())
			m_showSnakeGame = false;

		ImGui::EndChild();
		ImGui::PopStyleColor();
		ImGui::PopStyleVar();
		return;
	}

	bool openSnakeFromSidebar = false;
	const float sidebarWidth = m_sidebar.Draw(
		m_activeTab,
		theme,
		fonts,
		height,
		azVersion,
		tgVersion,
		&openSnakeFromSidebar);
	if (openSnakeFromSidebar)
	{
		m_showSnakeGame = true;
		m_snakeGame.Reset();
	}

	ImGui::SameLine(0.f, 0.f);

	ImGui::PushStyleColor(ImGuiCol_ChildBg, colors.workspaceBg);
	ImGui::BeginChild("##MainArea", { width - sidebarWidth, height }, ImGuiChildFlags_None);

	ImGui::SetCursorPos({ kPagePad, kPagePad });
	float contentWidth = ImGui::GetContentRegionAvail().x - kPagePad;
	const float contentHeight = ImGui::GetContentRegionAvail().y - kPagePad;
	// VPN: extend to MainArea's right edge so the scrollbar sits near the window edge.
	// Content↔bar gap is handled inside UiSmoothScroll (not an extra page pad).
	if (m_activeTab == UiTab::Vpn)
		contentWidth += kPagePad;

	m_pageHost.Draw(
		m_activeTab,
		theme,
		fonts,
		contentWidth,
		contentHeight,
		m_antiZapretPage,
		m_homePage,
		m_tgFixPage,
		m_vpnPage,
		m_routingPage,
		m_dnsPage,
		m_consolePage,
		m_settingsPage,
		m_aboutPage,
		m_crashPage);

	// Restore the ItemSpacing style var pushed before the sidebar/main split.
	ImGui::EndChild();
	ImGui::PopStyleColor();
	ImGui::PopStyleVar();
}

void UiShell::ProcessProtocolCommands()
{
	ProtocolCommand cmd;
	while (ProtocolHandler::TryDequeue(cmd))
	{
		if (!cmd.valid)
			continue;

		auto setTab = [this](const std::string& tab) {
			if (tab == "home" || tab == "главная")
				m_activeTab = UiTab::Home;
			else if (tab == "vpn")
				m_activeTab = UiTab::Vpn;
			else if (tab == "antizapret" || tab == "zapret" || tab == "bypass")
				m_activeTab = UiTab::AntiZapret;
			else if (tab == "tg" || tab == "telegram" || tab == "tgws" || tab == "tgfix")
				m_activeTab = UiTab::TgWsProxy;
			else if (tab == "routing" || tab == "route")
				m_activeTab = UiTab::Routing;
			else if (tab == "dns")
				m_activeTab = UiTab::Dns;
			else if (tab == "console" || tab == "log" || tab == "logs")
				m_activeTab = UiTab::Console;
			else if (tab == "settings" || tab == "options")
				m_activeTab = UiTab::Settings;
			else if (tab == "about")
				m_activeTab = UiTab::About;
			else if (tab == "crash" || tab == "dumps" || tab == "dump")
				m_activeTab = UiTab::CrashDumps;
		};

		if (cmd.action == "import")
		{
			m_activeTab = UiTab::Vpn;
			if (!cmd.importUrl.empty())
				m_vpnPage.ImportSubscriptionUrl(cmd.importUrl);
			else
				AppLog::Instance().Append(LogSource::VpnRouting, "Protocol import: empty url");
			continue;
		}

		if (cmd.action == "strategy")
		{
			m_activeTab = UiTab::AntiZapret;
			std::string strategyId = cmd.strategyId;
			if (strategyId.empty())
			{
				for (const auto& p : cmd.params)
				{
					if (p.first == "id" || p.first == "strategy")
					{
						strategyId = p.second;
						break;
					}
				}
			}
			if (strategyId.empty())
			{
				AppLog::Instance().Append(LogSource::VpnRouting, "Protocol strategy: empty id");
				continue;
			}

			const int index = m_zapretManager.FindStrategyIndexById(strategyId);
			if (index < 0)
			{
				AppLog::Instance().Append(LogSource::VpnRouting, "Protocol strategy: unknown id " + strategyId);
				continue;
			}
			m_antiZapretPage.SelectStrategy(index);
			m_zapretManager.RememberSelectedStrategy(index);
			if (cmd.startStrategy)
				m_zapretManager.RequestStart(index, ZapretStrategies::GameFilterMode::Disabled);
			AppLog::Instance().Append(LogSource::VpnRouting, "Protocol strategy: " + strategyId);
			continue;
		}

		if (cmd.action == "open")
		{
			setTab(cmd.openTab);
			AppLog::Instance().Append(LogSource::VpnRouting, "Protocol open: " + cmd.openTab);
			continue;
		}

		if (cmd.action == "control")
		{
			// Foundation for future remote control: target/action + query params are parsed and logged.
			// Handlers can be added per target (vpn, zapret, tg, app) without changing the URI scheme.
			std::string detail = "Protocol control: " + cmd.target;
			if (!cmd.controlAction.empty())
				detail += "/" + cmd.controlAction;
			for (const auto& p : cmd.params)
				detail += " " + p.first + "=" + p.second;
			AppLog::Instance().Append(LogSource::VpnRouting, detail);

			if (cmd.target == "vpn")
			{
				m_activeTab = UiTab::Vpn;
				if (cmd.controlAction == "import" || cmd.controlAction == "add")
				{
					std::string url = cmd.importUrl;
					if (url.empty())
					{
						for (const auto& p : cmd.params)
						{
							if (p.first == "url")
							{
								url = p.second;
								break;
							}
						}
					}
					if (!url.empty())
						m_vpnPage.ImportSubscriptionUrl(url);
				}
				else if (cmd.controlAction == "enable" || cmd.controlAction == "on" || cmd.controlAction == "start")
				{
					m_vpnPage.UpdateRuntime();
					m_vpnPage.SetVpnEnabled(true);
					m_vpnPage.UpdateRuntime();
				}
				else if (cmd.controlAction == "disable" || cmd.controlAction == "off" || cmd.controlAction == "stop")
				{
					m_vpnPage.SetVpnEnabled(false);
					m_vpnPage.UpdateRuntime();
				}
			}
			else if (cmd.target == "zapret" || cmd.target == "antizapret")
			{
				m_activeTab = UiTab::AntiZapret;
				if (cmd.controlAction == "strategy" || cmd.controlAction == "apply" || cmd.controlAction == "start")
				{
					std::string strategyId = cmd.strategyId;
					for (const auto& p : cmd.params)
					{
						if ((p.first == "id" || p.first == "strategy") && strategyId.empty())
							strategyId = p.second;
					}
					if (!strategyId.empty())
					{
						const int index = m_zapretManager.FindStrategyIndexById(strategyId);
						if (index >= 0)
						{
							m_antiZapretPage.SelectStrategy(index);
							m_zapretManager.RememberSelectedStrategy(index);
							m_zapretManager.RequestStart(index, ZapretStrategies::GameFilterMode::Disabled);
						}
					}
				}
			}
			else if (cmd.target == "app" && (cmd.controlAction == "open" || cmd.controlAction == "focus"))
			{
				setTab(cmd.openTab.empty() ? "home" : cmd.openTab);
			}
			continue;
		}

		AppLog::Instance().Append(LogSource::VpnRouting, "Protocol unknown: " + cmd.raw);
	}
}

void UiShell::ShutdownDiscord()
{
	FlushAppRuntime();
	m_discordPresence.Shutdown();
}

void UiShell::FlushAppRuntime()
{
	if (m_appLaunchAt <= 0)
		return;
	const std::int64_t nowSec = static_cast<std::int64_t>(std::time(nullptr));
	const std::int64_t delta = nowSec > m_runtimeLastFlushAt ? (nowSec - m_runtimeLastFlushAt) : 0;
	if (delta > 0)
		m_appSettings.AddAppTotalRuntimeSec(delta);
	m_runtimeLastFlushAt = nowSec;
}

TrayMenuState UiShell::GetTrayMenuState()
{
	TrayMenuState state = {};
	const ZapretRunStatus azStatus = m_zapretManager.GetCachedRunStatus();
	state.azRunning = azStatus == ZapretRunStatus::Running || azStatus == ZapretRunStatus::Starting;
	state.azBusy = m_zapretManager.IsOperationInFlight();
	state.azProbeRunning = m_zapretManager.GetStrategyTestState() == StrategyTestState::Running
		|| m_zapretManager.GetStrategyTestState() == StrategyTestState::Paused;
	state.azActiveStrategy = m_zapretManager.GetActiveStrategyIndex();

	const bool showExtra = m_appSettings.GetShowExtraStrategies();
	const int visibleCount = m_zapretManager.GetVisibleStrategyCount(showExtra);
	state.strategies.reserve(static_cast<size_t>(visibleCount));
	for (int i = 0; i < visibleCount; ++i)
	{
		const int strategyIndex = m_zapretManager.GetVisibleStrategyAt(i, showExtra);
		if (strategyIndex < 0)
			continue;
		const std::string& label = m_zapretManager.GetStrategyLabel(strategyIndex);
		state.strategies.emplace_back(strategyIndex, Utf8ToWideLocal(label));
	}

	state.tgRunning = m_tgWsProxyManager.IsRunning();
	state.tgCanAction = m_tgWsProxyManager.CanPrimaryAction();

	m_vpnPage.EnsureStoreLoadedForTray();
	state.vpnActive = m_vpnManager.IsRunning() || m_vpnPage.IsVpnEnabled();
	state.vpnCanStart = m_vpnPage.HasActiveServer();
	state.vpnWorkMode = m_vpnPage.GetWorkMode();
	state.vpnTransportMode = m_vpnPage.GetTransportMode();
	state.vpnActiveServer = m_vpnPage.GetActiveServerIndex();

	const int serverCount = m_vpnPage.GetServerCount();
	constexpr int kMaxServers = 64;
	state.vpnServers.reserve(static_cast<size_t>((std::min)(serverCount, kMaxServers)));
	if (serverCount <= kMaxServers)
	{
		for (int i = 0; i < serverCount; ++i)
			state.vpnServers.emplace_back(i, Utf8ToWideLocal(m_vpnPage.GetServerTrayLabel(i)));
	}
	else
	{
		// Keep active server visible, then fill remaining slots.
		std::vector<char> used(static_cast<size_t>(serverCount), 0);
		if (state.vpnActiveServer >= 0 && state.vpnActiveServer < serverCount)
		{
			state.vpnServers.emplace_back(
				state.vpnActiveServer,
				Utf8ToWideLocal(m_vpnPage.GetServerTrayLabel(state.vpnActiveServer)));
			used[static_cast<size_t>(state.vpnActiveServer)] = 1;
		}
		for (int i = 0; i < serverCount && static_cast<int>(state.vpnServers.size()) < kMaxServers; ++i)
		{
			if (used[static_cast<size_t>(i)])
				continue;
			state.vpnServers.emplace_back(i, Utf8ToWideLocal(m_vpnPage.GetServerTrayLabel(i)));
		}
	}
	return state;
}

void UiShell::HandleTrayCommand(TrayCommand command, int param)
{
	switch (command)
	{
	case TrayCommand::AzStart:
	{
		if (m_zapretManager.IsOperationInFlight())
			break;
		const int strategyIndex = m_zapretManager.GetPreferredStrategyIndex(
			m_appSettings.GetAutoSelectBestStrategy());
		if (strategyIndex >= 0)
			m_zapretManager.RequestStart(strategyIndex, ZapretStrategies::GameFilterMode::Disabled);
		break;
	}
	case TrayCommand::AzStop:
		m_zapretManager.RequestStop();
		break;
	case TrayCommand::AzProbe:
		m_zapretManager.HandleStrategyTestButton(ZapretStrategies::GameFilterMode::Disabled);
		break;
	case TrayCommand::AzStopProbe:
		m_zapretManager.RequestStopStrategyTest();
		break;
	case TrayCommand::AzStartStrategy:
		if (param >= 0)
		{
			m_antiZapretPage.SelectStrategy(param);
			m_zapretManager.RememberSelectedStrategy(param);
			m_zapretManager.RequestStart(param, ZapretStrategies::GameFilterMode::Disabled);
		}
		break;
	case TrayCommand::TgToggle:
		m_tgWsProxyManager.HandlePrimaryAction(m_appSettings.GetOpenTelegramOnProxyStart());
		break;
	case TrayCommand::TgCopyLink:
		m_tgWsProxyManager.CopyTelegramLinkToClipboard();
		break;
	case TrayCommand::TgOpenTelegram:
		m_tgWsProxyManager.OpenTelegramLink();
		break;
	case TrayCommand::VpnToggle:
		if (m_vpnManager.IsRunning() || m_vpnPage.IsVpnEnabled())
			m_vpnPage.SetVpnEnabled(false);
		else if (m_vpnPage.HasActiveServer())
			m_vpnPage.SetVpnEnabled(true);
		break;
	case TrayCommand::VpnSetWorkMode:
		m_vpnPage.SetWorkModeFromTray(param);
		break;
	case TrayCommand::VpnSetTransportMode:
		m_vpnPage.SetTransportModeFromTray(param);
		break;
	case TrayCommand::VpnSelectServer:
		m_vpnPage.SelectServerFromTray(param);
		break;
	case TrayCommand::Open:
	case TrayCommand::Exit:
	default:
		break;
	}
}

void UiShell::UpdateBackground(float deltaTime)
{
#ifdef ANTIZAPRET_LAN
	UpdateLanPage(m_activeTab == UiTab::Lan);
#endif
	PumpProtocolCommands();
	if (!m_zapretPageInitialized)
		return;
	m_tgWsProxyManager.Update(deltaTime);
	m_zapretManager.Update(deltaTime);
	m_vpnManager.Update(deltaTime);
	m_vpnPage.UpdateRuntime();
}

void UiShell::PumpProtocolCommands()
{
	ProcessProtocolCommands();
}

float UiShell::TitleBarHeight()
{
	return kTitleBarHeight;
}

void UiShell::GetMinWindowSize(int* minWidth, int* minHeight)
{
	if (minWidth)
		*minWidth = 720;
	if (minHeight)
		*minHeight = 560;
}

namespace UiLayout
{
	float TitleBarHeight()
	{
		return UiShell::TitleBarHeight();
	}

	void GetMinWindowSize(int* minWidth, int* minHeight)
	{
		UiShell::GetMinWindowSize(minWidth, minHeight);
	}
}

void UiShell::TitleBar::Draw(
	HWND hwnd,
	lua_State* L,
	WindowManager& window,
	ThemeManager& theme,
	LuaApi& api,
	float width,
	int& minimizeBurstClicks,
	double& minimizeBurstLastClick,
	bool& openSnakeGame)
{
	const UiThemeColors colors = theme.GetColors();
	std::string title = L ? api.GetTitleBarText(L) : "AntiZapret";
#ifdef _DEBUG
	title = BuildDebugTitle(hwnd, title);
	SetWindowTitleUtf8(hwnd, title.c_str());
#endif

	ImGui::PushStyleColor(ImGuiCol_ChildBg, colors.bg);
	ImGui::BeginChild("##TitleBar", { width, kTitleBarHeight }, false, ImGuiWindowFlags_NoScrollbar);
	ImDrawList* drawList = ImGui::GetWindowDrawList();
	const ImVec2 barMin = ImGui::GetWindowPos();
	DrawBrand(drawList, barMin, kTitleBarHeight, title.c_str(), theme);
	DrawButtons(
		hwnd,
		window,
		width,
		kTitleBarHeight,
		minimizeBurstClicks,
		minimizeBurstLastClick,
		openSnakeGame);
	ImGui::EndChild();
	ImGui::PopStyleColor();
}

void UiShell::TitleBar::DrawBrand(ImDrawList* drawList, ImVec2 barMin, float height, const char* title, const ThemeManager& theme) const
{
	ImFont* titleFont = ImGui::GetFont();
	const float titleFontSize = ImGui::GetFontSize();
	const ImVec2 titleSize = titleFont->CalcTextSizeA(titleFontSize, 1e4f, 0.f, title);
	const float titleY = barMin.y + (height - titleSize.y) * 0.5f;
	const float titleX = barMin.x + kTitlePadLeft;
	drawList->AddText(
		titleFont,
		titleFontSize,
		{ titleX, titleY },
		ImGui::GetColorU32(theme.GetColors().textPrimary),
		title);

	const std::string versionStr = AppVersion::ReadLocal();
	const char* version = versionStr.c_str();
	const float versionFontSize = titleFontSize * 0.82f;
	const ImVec2 versionSize = titleFont->CalcTextSizeA(versionFontSize, 1e4f, 0.f, version);
	const float padX = 5.f;
	const float padY = 1.f;
	const float badgeH = versionSize.y + padY * 2.f;
	const float badgeW = versionSize.x + padX * 2.f;
	const float badgeX = titleX + titleSize.x + 8.f;
	const float badgeY = barMin.y + (height - badgeH) * 0.5f;
	const ImVec2 badgeMin = { badgeX, badgeY };
	const ImVec2 badgeMax = { badgeX + badgeW, badgeY + badgeH };
	const ImVec4 versionAccent = UiCommon::FixedVersionStatusAccent(ComponentUpdateStatus::UpToDate);
	const ImU32 border = ImGui::ColorConvertFloat4ToU32(versionAccent);
	const ImU32 fill = ImGui::ColorConvertFloat4ToU32(UiCommon::WithAlpha(versionAccent, 0.11f));
	drawList->AddRectFilled(badgeMin, badgeMax, fill, 3.f);
	drawList->AddRect(badgeMin, badgeMax, border, 3.f, 0, 1.25f);
	drawList->AddText(
		titleFont,
		versionFontSize,
		{ badgeX + padX, badgeY + padY },
		border,
		version);
}

void UiShell::TitleBar::DrawButtons(
	HWND hwnd,
	WindowManager& window,
	float width,
	float height,
	int& minimizeBurstClicks,
	double& minimizeBurstLastClick,
	bool& openSnakeGame)
{
	static bool hoverMinimize = false;
	static bool hoverMaximize = false;
	static bool hoverClose = false;

	static const TrafficLightButton kButtons[] = {
		{
			"##Minimize",
			IM_COL32(38, 191, 84, 255),
			{ 0.13f, 0.69f, 0.30f, 1.f },
			{ 0.15f, 0.75f, 0.33f, 1.f },
			{ 0.11f, 0.60f, 0.26f, 1.f },
			nullptr,
		},
		{
			"##Maximize",
			IM_COL32(255, 204, 26, 255),
			{ 0.95f, 0.76f, 0.06f, 1.f },
			{ 1.0f, 0.80f, 0.10f, 1.f },
			{ 0.85f, 0.65f, 0.05f, 1.f },
			[](HWND, WindowManager& targetWindow) { targetWindow.ToggleMaximize(); },
		},
		{
			"##Close",
			IM_COL32(255, 77, 54, 255),
			{ 0.96f, 0.26f, 0.21f, 1.f },
			{ 1.0f, 0.30f, 0.25f, 1.f },
			{ 0.85f, 0.22f, 0.18f, 1.f },
			[](HWND target, WindowManager&) { PostMessageW(target, WM_CLOSE, 0, 0); },
		},
	};
	bool* hovers[] = { &hoverMinimize, &hoverMaximize, &hoverClose };

	const float y = (height - kButtonSize) * 0.5f;
	float x = width - (kButtonSize * 3 + kButtonGap * 2) - 8.f;
	ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, kButtonSize * 0.5f);
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { kButtonGap, 0 });
	ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.f);
	for (int i = 0; i < 3; ++i)
	{
		const bool leftClicked = DrawButton(kButtons[i], { x, y }, kButtonSize, *hovers[i]);
		const bool rightClicked = *hovers[i] && ImGui::IsMouseClicked(ImGuiMouseButton_Right);

		if (i == 0)
		{
			// Easter egg: 5× ПКМ (или 5× быстрый ЛКМ) по зелёной кнопке → змейка.
			const bool eggClick = rightClicked || leftClicked;
			if (eggClick)
			{
				constexpr double kBurstWindowSec = 2.5;
				const double now = ImGui::GetTime();
				if (now - minimizeBurstLastClick > kBurstWindowSec)
					minimizeBurstClicks = 0;
				++minimizeBurstClicks;
				minimizeBurstLastClick = now;
				if (minimizeBurstClicks >= 5)
				{
					minimizeBurstClicks = 0;
					openSnakeGame = true;
				}
				else if (leftClicked && !openSnakeGame)
				{
					// Обычный ЛКМ — свернуть (если ещё не набрали 5).
					ShowWindow(hwnd, SW_MINIMIZE);
				}
			}
		}
		else if (leftClicked && kButtons[i].action)
		{
			kButtons[i].action(hwnd, window);
		}
		x += kButtonSize + kButtonGap;
	}
	ImGui::PopStyleVar(3);
}

bool UiShell::TitleBar::DrawButton(const TrafficLightButton& button, ImVec2 position, float size, bool& hovered) const
{
	if (hovered)
		DrawGlow(ImGui::GetWindowDrawList(), { position.x + size * 0.5f, position.y + size * 0.5f }, button.glow, size * 0.5f);

	ImGui::SetCursorPos(position);
	ImGui::PushStyleColor(ImGuiCol_Button, button.normal);
	ImGui::PushStyleColor(ImGuiCol_ButtonHovered, button.hovered);
	ImGui::PushStyleColor(ImGuiCol_ButtonActive, button.active);
	const bool pressed = ImGui::Button(button.id, { size, size });
	hovered = ImGui::IsItemHovered();
	ImGui::PopStyleColor(3);
	return pressed;
}

void UiShell::TitleBar::DrawGlow(ImDrawList* drawList, ImVec2 center, ImU32 color, float radius) const
{
	const ImU32 rgb = color & 0x00FFFFFF;
	for (int i = 0; i < 5; ++i)
	{
		const float scale = 2.5f - i * 0.5f;
		const float alpha = 0.02f + i * 0.095f;
		drawList->AddCircleFilled(center, radius * scale, rgb | (ImU32(alpha * 255) << 24), 32);
	}
}
