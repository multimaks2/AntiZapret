#include "ui/ui_about_page.h"

#include "app/app_version.h"
#include "gfx/font_manager.h"
#include "gfx/theme_manager.h"
#include "ui/ui_common.h"
#include "imgui.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <shellapi.h>
#include <wininet.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#pragma comment(lib, "wininet.lib")

namespace
{
	constexpr char kAppReleasesApiUrl[] =
		"https://api.github.com/repos/multimaks2/AntiZapret/releases/latest";
	constexpr const char* kUpdateModalId = "Доступно обновление##about_update_modal";

	struct CreditEntry
	{
		const char* name;
		const char* note;
		const char* url;
	};

	struct AppUpdateState
	{
		std::mutex mutex;
		std::atomic<bool> running{ false };
		bool finished = false;
		bool hasUpdate = false;
		bool failed = false;
		bool modalPending = false;
		std::string localVersion;
		std::string remoteVersion;
		std::string error;
		std::string launchError;
	};

	struct AppUpdateSnapshot
	{
		bool running = false;
		bool finished = false;
		bool hasUpdate = false;
		bool failed = false;
		std::string localVersion;
		std::string remoteVersion;
		std::string error;
		std::string launchError;
	};

	std::shared_ptr<AppUpdateState> GetAppUpdateState()
	{
		static const std::shared_ptr<AppUpdateState> state = std::make_shared<AppUpdateState>();
		return state;
	}

	AppUpdateSnapshot ReadAppUpdateSnapshot(const std::shared_ptr<AppUpdateState>& state)
	{
		AppUpdateSnapshot out;
		out.running = state->running.load();
		std::lock_guard<std::mutex> lock(state->mutex);
		out.finished = state->finished;
		out.hasUpdate = state->hasUpdate;
		out.failed = state->failed;
		out.localVersion = state->localVersion;
		out.remoteVersion = state->remoteVersion;
		out.error = state->error;
		out.launchError = state->launchError;
		return out;
	}

	bool ConsumeAppUpdateModal(const std::shared_ptr<AppUpdateState>& state)
	{
		std::lock_guard<std::mutex> lock(state->mutex);
		if (!state->modalPending)
			return false;
		state->modalPending = false;
		return true;
	}

	void SetAppUpdateLaunchError(const std::shared_ptr<AppUpdateState>& state, const std::string& text)
	{
		std::lock_guard<std::mutex> lock(state->mutex);
		state->launchError = text;
	}

	std::string AboutTrim(std::string value)
	{
		while (!value.empty() && (value.back() == '\r' || value.back() == '\n' || value.back() == ' ' || value.back() == '\t'))
			value.pop_back();
		const size_t start = value.find_first_not_of(" \t");
		if (start == std::string::npos)
			return {};
		return value.substr(start);
	}

	std::string AboutNormalizeVersion(std::string value)
	{
		value = AboutTrim(std::move(value));
		if (!value.empty() && (value[0] == 'v' || value[0] == 'V'))
			value.erase(0, 1);
		return value;
	}

	bool AboutIsRemoteNewer(const std::string& localRaw, const std::string& remoteRaw)
	{
		const std::string local = AboutNormalizeVersion(localRaw);
		const std::string remote = AboutNormalizeVersion(remoteRaw);
		if (remote.empty())
			return false;
		if (local.empty())
			return true;
		if (local == remote)
			return false;

		auto parse = [](const std::string& s, int parts[8], int& letterRank) {
			for (int i = 0; i < 8; ++i)
				parts[i] = 0;
			letterRank = 0;
			size_t pos = 0;
			int count = 0;
			while (pos < s.size() && count < 8)
			{
				if (s[pos] < '0' || s[pos] > '9')
					break;
				int value = 0;
				while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9')
				{
					value = value * 10 + (s[pos] - '0');
					++pos;
				}
				parts[count++] = value;
				if (pos < s.size() && s[pos] == '.')
					++pos;
				else
					break;
			}
			if (pos < s.size())
			{
				unsigned char ch = static_cast<unsigned char>(s[pos]);
				if (ch >= 'A' && ch <= 'Z')
					ch = static_cast<unsigned char>(ch - 'A' + 'a');
				if (ch >= 'a' && ch <= 'z')
					letterRank = static_cast<int>(ch - 'a' + 1);
			}
		};

		int localParts[8] = {};
		int remoteParts[8] = {};
		int localLetter = 0;
		int remoteLetter = 0;
		parse(local, localParts, localLetter);
		parse(remote, remoteParts, remoteLetter);

		for (int i = 0; i < 8; ++i)
		{
			if (remoteParts[i] > localParts[i])
				return true;
			if (remoteParts[i] < localParts[i])
				return false;
		}
		return remoteLetter > localLetter;
	}

	std::string ExtractLatestTag(const std::string& json)
	{
		const std::string key = "\"tag_name\"";
		const size_t keyPos = json.find(key);
		if (keyPos == std::string::npos)
			return {};
		const size_t colon = json.find(':', keyPos + key.size());
		if (colon == std::string::npos)
			return {};
		const size_t q1 = json.find('"', colon + 1);
		if (q1 == std::string::npos)
			return {};
		const size_t q2 = json.find('"', q1 + 1);
		if (q2 == std::string::npos)
			return {};
		return AboutNormalizeVersion(json.substr(q1 + 1, q2 - q1 - 1));
	}

	bool AboutHttpGet(const char* url, std::string& outBody, std::string& outError)
	{
		outBody.clear();
		outError.clear();
		HINTERNET internet = InternetOpenA("AntiZapret", INTERNET_OPEN_TYPE_PRECONFIG, nullptr, nullptr, 0);
		if (!internet)
		{
			outError = "не удалось инициализировать сетевое соединение";
			return false;
		}
		DWORD timeoutMs = 15000;
		InternetSetOptionA(internet, INTERNET_OPTION_CONNECT_TIMEOUT, &timeoutMs, sizeof(timeoutMs));
		InternetSetOptionA(internet, INTERNET_OPTION_RECEIVE_TIMEOUT, &timeoutMs, sizeof(timeoutMs));

		const char headers[] = "User-Agent: AntiZapret\r\nAccept: application/vnd.github+json\r\n";
		HINTERNET request = InternetOpenUrlA(
			internet,
			url,
			headers,
			static_cast<DWORD>(sizeof(headers) - 1),
			INTERNET_FLAG_RELOAD | INTERNET_FLAG_NO_CACHE_WRITE | INTERNET_FLAG_SECURE,
			0);
		if (!request)
		{
			InternetCloseHandle(internet);
			outError = "не удалось подключиться к GitHub";
			return false;
		}

		char buffer[8192];
		DWORD read = 0;
		while (InternetReadFile(request, buffer, sizeof(buffer), &read) && read > 0)
			outBody.append(buffer, buffer + read);

		InternetCloseHandle(request);
		InternetCloseHandle(internet);
		if (outBody.empty())
		{
			outError = "GitHub вернул пустой ответ";
			return false;
		}
		return true;
	}

	void StartAppUpdateCheck(const std::shared_ptr<AppUpdateState>& state, const std::string& localVersion)
	{
		if (state->running.load())
			return;
		{
			std::lock_guard<std::mutex> lock(state->mutex);
			state->finished = false;
			state->hasUpdate = false;
			state->failed = false;
			state->modalPending = false;
			state->localVersion = localVersion;
			state->remoteVersion.clear();
			state->error.clear();
			state->launchError.clear();
		}
		state->running.store(true);

		std::thread([state, localVersion]() {
			std::string body;
			std::string error;
			std::string remoteVersion;
			std::string failure;
			bool hasUpdate = false;

			if (!AboutHttpGet(kAppReleasesApiUrl, body, error))
			{
				failure = error;
			}
			else
			{
				remoteVersion = ExtractLatestTag(body);
				if (remoteVersion.empty())
					failure = "в ответе GitHub не найден номер версии";
				else
					hasUpdate = AboutIsRemoteNewer(localVersion, remoteVersion);
			}

			{
				std::lock_guard<std::mutex> lock(state->mutex);
				state->finished = true;
				state->hasUpdate = hasUpdate;
				state->failed = !failure.empty();
				state->remoteVersion = remoteVersion;
				state->error = failure;
				state->modalPending = hasUpdate;
			}
			state->running.store(false);
		}).detach();
	}

	bool LaunchAppUpdater()
	{
		wchar_t exePath[MAX_PATH] = {};
		if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH))
			return false;
		const std::filesystem::path updater =
			std::filesystem::path(exePath).parent_path() / L"AntiZapret-Updater.exe";
		if (!std::filesystem::exists(updater))
			return false;
		const HINSTANCE result = ShellExecuteW(
			nullptr,
			L"open",
			updater.wstring().c_str(),
			L"--updated",
			nullptr,
			SW_SHOWNORMAL);
		return reinterpret_cast<INT_PTR>(result) > 32;
	}

	void DrawCredit(const CreditEntry& entry, const UiThemeColors& colors)
	{
		ImGui::TextLinkOpenURL(entry.name, entry.url);
		if (entry.note && entry.note[0])
		{
			ImGui::SameLine(0.f, 8.f);
			ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
			ImGui::TextUnformatted("—");
			ImGui::SameLine(0.f, 8.f);
			const float wrapWidth = ImGui::GetContentRegionAvail().x;
			if (wrapWidth > 0.f)
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrapWidth);
			ImGui::TextUnformatted(entry.note);
			if (wrapWidth > 0.f)
				ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
		}
		ImGui::Dummy({ 0.f, 2.f });
	}

	template <size_t N>
	void DrawCreditsSection(
		const char* title,
		const CreditEntry (&entries)[N],
		const UiThemeColors& colors)
	{
		UiCommon::SectionHeader(title, colors);
		ImGui::Dummy({ 0.f, 4.f });
		for (const auto& entry : entries)
			DrawCredit(entry, colors);
		ImGui::Dummy({ 0.f, UiMetrics::kRowGap });
	}

	void DrawUrlSchemeRow(
		const char* scheme,
		const char* note,
		const char* copyId,
		const UiThemeColors& colors)
	{
		const float availW = ImGui::GetContentRegionAvail().x;
		const float lineStartX = ImGui::GetCursorPosX();
		const float btnW = 112.f;
		const float btnH = 26.f;
		const float schemeW = ImGui::CalcTextSize(scheme).x;
		const bool placeButtonOnLine = availW > schemeW + btnW + 28.f;

		ImGui::PushStyleColor(ImGuiCol_Text, colors.textPrimary);
		ImGui::TextUnformatted(scheme);
		ImGui::PopStyleColor();

		char copyLabel[96] = {};
		snprintf(copyLabel, sizeof(copyLabel), "Копировать##url_copy_%s", copyId);
		if (placeButtonOnLine)
		{
			ImGui::SameLine();
			const float targetX = lineStartX + availW - btnW;
			if (targetX > ImGui::GetCursorPosX())
				ImGui::SetCursorPosX(targetX);
		}
		else
		{
			ImGui::Dummy({ 0.f, 2.f });
		}
		if (UiCommon::SecondaryButton(copyLabel, { btnW, btnH }, colors))
			ImGui::SetClipboardText(scheme);

		ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
		const float wrapW = ImGui::GetContentRegionAvail().x;
		if (wrapW > 0.f)
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + wrapW);
		ImGui::TextUnformatted(note);
		if (wrapW > 0.f)
			ImGui::PopTextWrapPos();
		ImGui::PopStyleColor();
		ImGui::Dummy({ 0.f, 6.f });
	}
}

void UiAboutPage::DrawContent(ThemeManager& theme, FontManager& fonts, float width)
{
	(void)fonts;
	const UiThemeColors colors = theme.GetColors();
	const UiAccentColors accents = theme.GetAccents();
	const std::string appVersion = AppVersion::ReadLocal();
	const auto updateState = GetAppUpdateState();
	const AppUpdateSnapshot update = ReadAppUpdateSnapshot(updateState);

	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0.f, UiMetrics::kRowGap });
	UiCommon::PageTitle(
		fonts,
		0xf05a,
		"О приложении",
		"Автор, версия, URL-схемы и используемые проекты",
		colors,
		UiCommon::TitleIconFont::Solid);

	if (UiCommon::BeginCard("##about_author", width, colors))
	{
		const float innerWidth = ImGui::GetContentRegionAvail().x;

		char versionLine[64] = {};
		snprintf(versionLine, sizeof versionLine, "AntiZapret %s", appVersion.c_str());
		ImGui::PushStyleColor(ImGuiCol_Text, colors.textPrimary);
		ImGui::TextUnformatted(versionLine);
		ImGui::PopStyleColor();

		ImGui::Dummy({ 0.f, 6.f });
		ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
		ImGui::TextUnformatted("Автор:");
		ImGui::PopStyleColor();
		ImGui::SameLine();
		ImGui::TextLinkOpenURL("LLIEPLLIEHb", "https://github.com/multimaks2");

		ImGui::Dummy({ 0.f, UiMetrics::kRowGap });
		ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerWidth);
		ImGui::TextUnformatted(
			"Приложение для обхода блокировок Discord, YouTube и Telegram, "
			"ускорения Telegram через MTProto-прокси и управления VPN.");
		ImGui::PopTextWrapPos();
		ImGui::PopStyleColor();

		ImGui::Dummy({ 0.f, UiMetrics::kRowGap });
		ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
		ImGui::TextUnformatted("Проверка новой версии AntiZapret");
		ImGui::PopStyleColor();
		ImGui::Dummy({ 0.f, 4.f });

		if (update.running)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
			ImGui::TextUnformatted("Проверка обновлений на GitHub…");
			ImGui::PopStyleColor();
		}
		else if (update.finished && update.failed)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, accents.fail);
			if (innerWidth > 0.f)
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerWidth);
			ImGui::Text("Не удалось проверить обновления: %s.", update.error.c_str());
			if (innerWidth > 0.f)
				ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
		}
		else if (update.finished && update.hasUpdate)
		{
			const ImVec4 updateColor(1.f, 0.68f, 0.16f, 1.f);
			ImGui::PushStyleColor(ImGuiCol_Text, updateColor);
			if (innerWidth > 0.f)
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerWidth);
			ImGui::Text("Доступно обновление %s (установлена %s). Требуется обновить приложение.",
				update.remoteVersion.c_str(),
				update.localVersion.c_str());
			if (innerWidth > 0.f)
				ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
		}
		else if (update.finished)
		{
			ImGui::PushStyleColor(ImGuiCol_Text, accents.ok);
			ImGui::Text("Установлена последняя версия AntiZapret (%s).", update.localVersion.c_str());
			ImGui::PopStyleColor();
		}

		if (!update.launchError.empty())
		{
			ImGui::PushStyleColor(ImGuiCol_Text, accents.fail);
			if (innerWidth > 0.f)
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerWidth);
			ImGui::Text("%s", update.launchError.c_str());
			if (innerWidth > 0.f)
				ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
		}

		if (update.finished && update.hasUpdate && !update.running)
		{
			ImGui::Dummy({ 0.f, 6.f });
			if (UiCommon::AccentButton("Обновить сейчас", { 190.f, 30.f }, colors.navActive, colors))
			{
				if (!LaunchAppUpdater())
					SetAppUpdateLaunchError(updateState,
						"Не удалось запустить AntiZapret-Updater.exe рядом с приложением.");
			}
			ImGui::SameLine(0.f, 8.f);
			if (UiCommon::SecondaryButton("Проверить снова##about_recheck", { 170.f, 30.f }, colors))
				StartAppUpdateCheck(updateState, appVersion);
		}
		else
		{
			ImGui::Dummy({ 0.f, 6.f });
			if (UiCommon::SecondaryButton(
					update.running ? "Проверка…" : "Проверить обновление##about_check",
					{ 190.f, 30.f },
					colors,
					!update.running))
			{
				StartAppUpdateCheck(updateState, appVersion);
			}
		}

		ImGui::Dummy({ 0.f, UiMetrics::kRowGap });
		ImGui::Separator();
		ImGui::Dummy({ 0.f, 2.f });
		// Same expander style as Settings -> "Настроить по вкладкам".
		UiCommon::PushInputStyle(colors);
		ImGui::PushStyleColor(ImGuiCol_Header, ImGui::GetStyleColorVec4(ImGuiCol_FrameBg));
		ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgHovered));
		ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImGui::GetStyleColorVec4(ImGuiCol_FrameBgActive));
		const bool urlSchemesExpanded = ImGui::CollapsingHeader("URL-схемы##about_url_schemes");
		if (ImGui::IsItemVisible())
		{
			const ImVec2 min = ImGui::GetItemRectMin();
			const ImVec2 max = ImGui::GetItemRectMax();
			const float alpha = urlSchemesExpanded ? 1.f : (ImGui::IsItemHovered() ? 0.85f : 0.55f);
			ImGui::GetWindowDrawList()->AddRectFilled(
				{ max.x - 13.f, min.y + 7.f },
				{ max.x - 10.f, max.y - 7.f },
				ImGui::GetColorU32(UiCommon::WithAlpha(theme.GetAccents().download, alpha)),
				1.5f);
		}
		ImGui::PopStyleColor(3);
		UiCommon::PopInputStyle();
		if (urlSchemesExpanded)
		{
			ImGui::Dummy({ 0.f, 4.f });
			ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
			const float introW = ImGui::GetContentRegionAvail().x;
			if (introW > 0.f)
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + introW);
			ImGui::TextUnformatted(
				"Ссылки открываются из браузера и других приложений. Схемы antizapret:// и antizapret_vpn:// "
				"регистрируются в Windows автоматически при запуске AntiZapret. Примеры:");
			if (introW > 0.f)
				ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
			ImGui::Dummy({ 0.f, 6.f });

			DrawUrlSchemeRow(
				"antizapret_vpn://add/<ссылка>",
				"Добавить подписку или конфигурацию в VPN (Happ-совместимый формат, как happ://add/).",
				"vpn_add",
				colors);
			DrawUrlSchemeRow(
				"antizapret://add/<ссылка>",
				"То же добавление подписки или конфигурации через схему antizapret://.",
				"add",
				colors);
			DrawUrlSchemeRow(
				"antizapret://import?url=<ссылка>",
				"Импорт подписки или конфигурации, переданной в параметре url.",
				"import_url",
				colors);
			DrawUrlSchemeRow(
				"antizapret://import?z=<base64url(zlib(...))>",
				"Сжатый импорт ссылки (используется приглашениями Discord).",
				"import_z",
				colors);
			DrawUrlSchemeRow(
				"antizapret://import?b=<base64url(...)>",
				"Импорт ссылки в кодировке base64url.",
				"import_b",
				colors);
			DrawUrlSchemeRow(
				"antizapret://strategy?id=<id>&start=1",
				"Выбрать стратегию обхода по идентификатору и запустить её (start=0 — только выбрать).",
				"strategy",
				colors);
			DrawUrlSchemeRow(
				"antizapret://open?tab=<вкладка>",
				"Открыть вкладку: vpn, home, antizapret, tg, routing, dns, console, settings, about, crash.",
				"open_tab",
				colors);
			DrawUrlSchemeRow(
				"antizapret://v1/control/vpn/add?url=<ссылка>",
				"Управление VPN: add/import, enable/on/start, disable/off/stop.",
				"control_vpn",
				colors);
			DrawUrlSchemeRow(
				"antizapret://v1/control/zapret/apply?id=<id>",
				"Запуск стратегии через control: zapret/apply, strategy, start.",
				"control_zapret",
				colors);
			DrawUrlSchemeRow(
				"antizapret://v1/control/app/open?tab=<вкладка>",
				"Открыть нужную вкладку AntiZapret через команду управления.",
				"control_app",
				colors);
		}
	}
	UiCommon::EndCard();
	UiCommon::CardGap();

	if (UiCommon::BeginCard("##about_credits", width, colors))
	{
		const CreditEntry devLibraries[] = {
			{ "Dear ImGui", "Интерфейс (ocornut/imgui)", "https://github.com/ocornut/imgui" },
			{ "Lua", "Встроенный скриптовый движок", "https://www.lua.org/" },
			{ "miniz", "Распаковка ZIP (richgel999/miniz)", "https://github.com/richgel999/miniz" },
			{ "Premake5", "Генерация проектов Visual Studio", "https://premake.github.io/" },
			{ "DirectX 11", "Рендеринг (Microsoft)", "https://learn.microsoft.com/windows/win32/direct3d11/direct3d-11-graphics" },
		};
		DrawCreditsSection("Библиотеки и инструменты", devLibraries, colors);

		const CreditEntry bypass[] = {
			{ "Flowseal / zapret-discord-youtube", "Обход Discord/YouTube: стратегии, списки и runtime", "https://github.com/Flowseal/zapret-discord-youtube" },
			{ "bol-van / zapret-win-bundle", "winws.exe и WinDivert (поставляется в составе сборки выше)", "https://github.com/bol-van/zapret-win-bundle" },
			{ "WinDivert", "Перехват сетевого трафика", "https://reqrypt.org/windivert.html" },
			{ "Flowseal / tg-ws-proxy", "MTProto-прокси для Telegram", "https://github.com/Flowseal/tg-ws-proxy" },
		};
		DrawCreditsSection("Обход блокировок", bypass, colors);

		const CreditEntry vpn[] = {
			{ "mihomo", "VPN-ядро (Clash Meta)", "https://github.com/MetaCubeX/mihomo" },
			{ "Wintun", "TUN-адаптер для Windows", "https://www.wintun.net/" },
			{ "v2rayN", "Идеи и подход к VPN-интерфейсу", "https://github.com/2dust/v2rayN" },
			{ "russia-v2ray-rules-dat", "Rule-set для маршрутизации RUv1", "https://github.com/runetfreedom/russia-v2ray-rules-dat" },
			{ "russia-v2ray-custom-routing-list", "Пресеты маршрутизации", "https://github.com/runetfreedom/russia-v2ray-custom-routing-list" },
			{ "meta-rules-dat", "База GeoIP (geoip.metadb)", "https://github.com/MetaCubeX/meta-rules-dat" },
		};
		DrawCreditsSection("VPN и маршрутизация", vpn, colors);

		const CreditEntry data[] = {
			{ "Font Awesome", "Иконки сайдбара (Solid) и сервисов в маршрутизации (Brands)", "https://fontawesome.com/" },
			{ "flagcdn.com", "Иконки флагов стран в списке VPN", "https://flagcdn.com/" },
			{ "Segoe MDL2 Assets", "Дополнительные иконки интерфейса (Microsoft)", "https://learn.microsoft.com/windows/apps/design/style/segoe-ui-symbol-font" },
		};
		DrawCreditsSection("Данные и ресурсы", data, colors);

		ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
		ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x);
		ImGui::TextUnformatted(
			"Спасибо всем авторам перечисленных проектов. "
			"AntiZapret не аффилирован с ними; ссылки ведут на оригинальные репозитории.");
		ImGui::PopTextWrapPos();
		ImGui::PopStyleColor();
	}
	UiCommon::EndCard();

	// Modal is opened only after a background check reports a newer release.
	if (!update.running && ConsumeAppUpdateModal(updateState))
		ImGui::OpenPopup(kUpdateModalId);

	{
		const bool light = UiCommon::IsLightTheme(colors);
		const ImVec4 popupBg = light
			? ImVec4(0.90f, 0.90f, 0.92f, 0.98f)
			: UiCommon::WithAlpha(colors.tileBg, 0.98f);
		ImGui::PushStyleColor(ImGuiCol_PopupBg, popupBg);
		ImGui::PushStyleColor(ImGuiCol_Border, UiCommon::WithAlpha(colors.tileBorder, light ? 0.55f : 0.40f));
		ImGui::PushStyleColor(ImGuiCol_TitleBg, popupBg);
		ImGui::PushStyleColor(ImGuiCol_TitleBgActive, popupBg);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, UiMetrics::kCardRadius);
		ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, UiMetrics::kCardRadius);
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, { 18.f, 16.f });
		ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, UiMetrics::kCardRadius);
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 10.f, 8.f });
		ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, { 0.5f, 0.5f });
		if (ImGui::BeginPopupModal(
				kUpdateModalId,
				nullptr,
				ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings))
		{
			constexpr float kDialogW = 420.f;
			ImGui::PushStyleColor(ImGuiCol_Text, colors.textPrimary);
			ImGui::TextUnformatted("Доступно обновление");
			ImGui::PopStyleColor();
			ImGui::Dummy({ 0.f, 2.f });
			ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + kDialogW);
			const std::string remoteVersion = update.remoteVersion.empty()
				? std::string("(новая версия)")
				: update.remoteVersion;
			ImGui::Text("Установлена версия %s, на GitHub доступна %s. Обновить приложение сейчас?",
				appVersion.c_str(),
				remoteVersion.c_str());
			ImGui::PopTextWrapPos();
			ImGui::PopStyleColor();
			if (!update.launchError.empty())
			{
				ImGui::PushStyleColor(ImGuiCol_Text, accents.fail);
				ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + kDialogW);
				ImGui::TextUnformatted(update.launchError.c_str());
				ImGui::PopTextWrapPos();
				ImGui::PopStyleColor();
			}
			ImGui::Dummy({ kDialogW, 0.f });
			ImGui::Dummy({ 0.f, 4.f });
			if (UiCommon::AccentButton("Обновить сейчас##about_modal_update", { 190.f, 30.f }, colors.navActive, colors))
			{
				if (LaunchAppUpdater())
					ImGui::CloseCurrentPopup();
				else
					SetAppUpdateLaunchError(updateState,
						"Не удалось запустить AntiZapret-Updater.exe рядом с приложением.");
			}
			ImGui::SameLine(0.f, 8.f);
			if (UiCommon::SecondaryButton("Позже##about_modal_later", { 110.f, 30.f }, colors))
				ImGui::CloseCurrentPopup();
			ImGui::EndPopup();
		}
		ImGui::PopStyleVar(5);
		ImGui::PopStyleColor(4);
	}

	ImGui::PopStyleVar();
}
