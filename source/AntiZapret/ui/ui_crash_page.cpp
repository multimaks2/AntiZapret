#include "ui/ui_crash_page.h"

#include "gfx/font_manager.h"
#include "gfx/theme_manager.h"
#include "ui/ui_common.h"
#include "ui/ui_types.h"
#include "zapret/zapret_paths.h"
#include "imgui.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>
#include <vector>

namespace
{
	constexpr const char* kDeleteModalId = "Удалить файл?##crash_delete_modal";
	constexpr const char* kClearModalId = "Очистить дампы?##crash_clear_modal";

	std::wstring DumpDirectory()
	{
		return (std::filesystem::path(ZapretPaths::GetAppDirectory()) / L"Dump").wstring();
	}

	bool EndsWithNoCase(const std::wstring& value, const wchar_t* suffix)
	{
		const size_t suffixLen = wcslen(suffix);
		if (value.size() < suffixLen)
			return false;
		return _wcsicmp(value.c_str() + value.size() - suffixLen, suffix) == 0;
	}

	std::string FormatFileSize(std::uint64_t bytes)
	{
		char buf[64] = {};
		if (bytes < 1024ull)
			std::snprintf(buf, sizeof buf, "%llu Б", static_cast<unsigned long long>(bytes));
		else if (bytes < 1024ull * 1024ull)
			std::snprintf(buf, sizeof buf, "%.1f КБ", static_cast<double>(bytes) / 1024.0);
		else if (bytes < 1024ull * 1024ull * 1024ull)
			std::snprintf(buf, sizeof buf, "%.2f МБ", static_cast<double>(bytes) / (1024.0 * 1024.0));
		else
			std::snprintf(buf, sizeof buf, "%.2f ГБ", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
		return buf;
	}

	std::string FormatFileTime(std::uint64_t packed)
	{
		FILETIME ft {};
		ft.dwLowDateTime = static_cast<DWORD>(packed & 0xFFFFFFFFull);
		ft.dwHighDateTime = static_cast<DWORD>(packed >> 32);
		FILETIME localFt {};
		SYSTEMTIME st {};
		if (!FileTimeToLocalFileTime(&ft, &localFt) || !FileTimeToSystemTime(&localFt, &st))
			return {};
		char buf[64] = {};
		std::snprintf(
			buf,
			sizeof buf,
			"%04u-%02u-%02u %02u:%02u",
			static_cast<unsigned>(st.wYear),
			static_cast<unsigned>(st.wMonth),
			static_cast<unsigned>(st.wDay),
			static_cast<unsigned>(st.wHour),
			static_cast<unsigned>(st.wMinute));
		return buf;
	}

	void OpenFolderInExplorer(const std::wstring& dir)
	{
		std::error_code ec;
		std::filesystem::create_directories(dir, ec);
		ShellExecuteW(nullptr, L"open", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	}

	void OpenFile(const std::wstring& path)
	{
		ShellExecuteW(nullptr, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
	}

	void ShowFileInExplorer(const std::wstring& path)
	{
		const std::wstring args = L"/select,\"" + path + L"\"";
		ShellExecuteW(nullptr, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
	}

	void PushModalStyle(const UiThemeColors& colors)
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
	}

	void PopModalStyle()
	{
		ImGui::PopStyleVar(5);
		ImGui::PopStyleColor(4);
	}
}

std::wstring UiCrashPage::LoadedDir() const
{
	return DumpDirectory();
}

void UiCrashPage::Refresh()
{
	m_entries.clear();
	m_loaded = true;

	const std::wstring dir = DumpDirectory();
	const std::wstring pattern = dir + L"\\*";
	WIN32_FIND_DATAW fd {};
	HANDLE find = FindFirstFileW(pattern.c_str(), &fd);
	if (find == INVALID_HANDLE_VALUE)
		return;

	do
	{
		if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
			continue;
		if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
			continue;

		Entry entry;
		entry.path = (std::filesystem::path(dir) / fd.cFileName).wstring();
		entry.nameUtf8 = ZapretPaths::WideToUtf8(fd.cFileName);
		entry.pathUtf8 = ZapretPaths::WideToUtf8(entry.path);
		entry.size = (static_cast<std::uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
		entry.modified = (static_cast<std::uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32)
			| fd.ftLastWriteTime.dwLowDateTime;
		entry.isDump = EndsWithNoCase(fd.cFileName, L".dmp");
		entry.isLog = EndsWithNoCase(fd.cFileName, L".log");
		m_entries.push_back(std::move(entry));
	} while (FindNextFileW(find, &fd));
	FindClose(find);

	std::sort(m_entries.begin(), m_entries.end(), [](const Entry& a, const Entry& b) {
		if (a.modified != b.modified)
			return a.modified > b.modified;
		return a.nameUtf8 < b.nameUtf8;
	});
}

void UiCrashPage::DrawContent(ThemeManager& theme, FontManager& fonts, float width)
{
	const UiThemeColors colors = theme.GetColors();
	const UiAccentColors accents = theme.GetAccents();
	const std::wstring dir = LoadedDir();

	if (!m_loaded)
		Refresh();

	std::size_t dumpCount = 0;
	std::size_t logCount = 0;
	std::uint64_t totalBytes = 0;
	for (const Entry& entry : m_entries)
	{
		if (entry.isDump)
			++dumpCount;
		if (entry.isLog)
			++logCount;
		totalBytes += entry.size;
	}

	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, { 0.f, UiMetrics::kRowGap });
	UiCommon::PageTitle(
		fonts,
		0xf15b,
		"Краш-дампы",
		"Дампы и журналы аварийных завершений и ошибок CRT",
		colors,
		UiCommon::TitleIconFont::Solid);

	if (UiCommon::BeginCard("##crash_summary", width, colors))
	{
		const float innerWidth = ImGui::GetContentRegionAvail().x;
		UiCommon::SectionHeader("Папка с дампами", colors);
		ImGui::Dummy({ 0.f, 4.f });
		const std::string dirUtf8 = ZapretPaths::WideToUtf8(dir);
		ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
		if (innerWidth > 0.f)
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerWidth);
		ImGui::TextUnformatted(dirUtf8.c_str());
		if (innerWidth > 0.f)
			ImGui::PopTextWrapPos();
		ImGui::PopStyleColor();
		ImGui::Dummy({ 0.f, 6.f });

		char stats[256] = {};
		std::snprintf(
			stats,
			sizeof stats,
			"Файлов: %zu  ·  дампов: %zu  ·  логов: %zu  ·  размер: %s",
			m_entries.size(),
			dumpCount,
			logCount,
			FormatFileSize(totalBytes).c_str());
		ImGui::PushStyleColor(ImGuiCol_Text, colors.textPrimary);
		ImGui::TextUnformatted(stats);
		ImGui::PopStyleColor();

		ImGui::Dummy({ 0.f, 6.f });
		ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
		if (innerWidth > 0.f)
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + innerWidth);
		ImGui::TextUnformatted(
			"При ошибке CRT (assert), необработанном исключении или аварийном завершении AntiZapret "
			"сохраняет сюда файлы <дата-время>-crash.dmp и <дата-время>-crash.log со снимком памяти "
			"и журналом приложения.");
		if (innerWidth > 0.f)
			ImGui::PopTextWrapPos();
		ImGui::PopStyleColor();
		ImGui::Dummy({ 0.f, 8.f });

		if (UiCommon::AccentButton("Открыть папку Dump", { 190.f, 30.f }, colors.navActive, colors))
			OpenFolderInExplorer(dir);
		ImGui::SameLine(0.f, 8.f);
		if (UiCommon::SecondaryButton("Обновить##crash_refresh", { 130.f, 30.f }, colors))
			Refresh();
		ImGui::SameLine(0.f, 8.f);
		if (UiCommon::SecondaryButton(
				"Удалить всё##crash_clear",
				{ 150.f, 30.f },
				colors,
				!m_entries.empty()))
		{
			m_openClearPopup = true;
		}
	}
	UiCommon::EndCard();
	UiCommon::CardGap();

	if (UiCommon::BeginCard("##crash_list", width, colors))
	{
		UiCommon::SectionHeader("Сохранённые файлы", colors);
		ImGui::Dummy({ 0.f, 4.f });

		if (m_entries.empty())
		{
			UiCommon::CaptionText(
				"Папка Dump пуста — аварийных завершений и ошибок CRT не зафиксировано.",
				colors,
				ImGui::GetContentRegionAvail().x);
		}
		else
		{
			const float availW = ImGui::GetContentRegionAvail().x;
			for (int i = 0; i < static_cast<int>(m_entries.size()); ++i)
			{
				const Entry& entry = m_entries[static_cast<size_t>(i)];
				ImGui::PushID(i);

				if (i > 0)
				{
					ImGui::Dummy({ 0.f, 4.f });
					ImGui::Separator();
					ImGui::Dummy({ 0.f, 4.f });
				}

				ImGui::PushStyleColor(ImGuiCol_Text, colors.textPrimary);
				ImGui::TextUnformatted(entry.nameUtf8.c_str());
				ImGui::PopStyleColor();

				const char* kind = entry.isDump ? "дамп" : (entry.isLog ? "журнал" : "файл");
				const std::string modTime = FormatFileTime(entry.modified);
				char meta[256] = {};
				if (!modTime.empty())
				{
					std::snprintf(
						meta,
						sizeof meta,
						"%s  ·  %s  ·  %s",
						kind,
						FormatFileSize(entry.size).c_str(),
						modTime.c_str());
				}
				else
				{
					std::snprintf(meta, sizeof meta, "%s  ·  %s", kind, FormatFileSize(entry.size).c_str());
				}
				ImGui::PushStyleColor(ImGuiCol_Text, colors.textMuted);
				ImGui::TextUnformatted(meta);
				ImGui::PopStyleColor();

				ImGui::Dummy({ 0.f, 4.f });
				ImGui::PushID("actions");
				const float btnW = (availW < 620.f) ? 118.f : 126.f;
				if (UiCommon::SecondaryButton("Открыть", { btnW, 26.f }, colors))
					OpenFile(entry.path);
				ImGui::SameLine(0.f, 6.f);
				if (UiCommon::SecondaryButton("Показать в папке", { 150.f, 26.f }, colors))
					ShowFileInExplorer(entry.path);
				ImGui::SameLine(0.f, 6.f);
				if (UiCommon::SecondaryButton("Копировать путь", { 145.f, 26.f }, colors))
					ImGui::SetClipboardText(entry.pathUtf8.c_str());
				ImGui::SameLine(0.f, 6.f);
				if (UiCommon::SecondaryButton("Удалить", { 92.f, 26.f }, colors))
				{
					m_pendingDelete = entry.path;
					m_pendingDeleteIsDump = entry.isDump;
					m_openDeletePopup = true;
				}
				ImGui::PopID();

				ImGui::PopID();
			}
		}
	}
	UiCommon::EndCard();

	if (m_openDeletePopup)
	{
		ImGui::OpenPopup(kDeleteModalId);
		m_openDeletePopup = false;
	}
	if (m_openClearPopup)
	{
		ImGui::OpenPopup(kClearModalId);
		m_openClearPopup = false;
	}

	PushModalStyle(colors);
	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, { 0.5f, 0.5f });
	if (ImGui::BeginPopupModal(
			kDeleteModalId,
			nullptr,
			ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove
				| ImGuiWindowFlags_NoSavedSettings))
	{
		const std::string nameUtf8 = ZapretPaths::WideToUtf8(
			std::filesystem::path(m_pendingDelete).filename().wstring());
		const std::string question = "Удалить файл «" + nameUtf8 + "»?";
		ImGui::PushStyleColor(ImGuiCol_Text, colors.textPrimary);
		ImGui::TextUnformatted(question.c_str());
		ImGui::PopStyleColor();
		ImGui::Dummy({ 0.f, 4.f });
		if (UiCommon::AccentButton("Удалить##crash_delete_confirm", { 120.f, 30.f }, accents.fail, colors))
		{
			std::error_code ec;
			std::filesystem::remove(m_pendingDelete, ec);
			m_pendingDelete.clear();
			Refresh();
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine(0.f, 8.f);
		if (UiCommon::SecondaryButton("Отмена##crash_delete_cancel", { 110.f, 30.f }, colors))
		{
			m_pendingDelete.clear();
			ImGui::CloseCurrentPopup();
		}
		ImGui::EndPopup();
	}

	ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Appearing, { 0.5f, 0.5f });
	if (ImGui::BeginPopupModal(
			kClearModalId,
			nullptr,
			ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove
				| ImGuiWindowFlags_NoSavedSettings))
	{
		ImGui::PushStyleColor(ImGuiCol_Text, colors.textPrimary);
		ImGui::TextUnformatted("Удалить все файлы из папки Dump?");
		ImGui::PopStyleColor();
		ImGui::Dummy({ 0.f, 4.f });
		if (UiCommon::AccentButton("Удалить всё##crash_clear_confirm", { 140.f, 30.f }, accents.fail, colors))
		{
			const std::wstring dirNow = DumpDirectory();
			WIN32_FIND_DATAW fd {};
			HANDLE find = FindFirstFileW((dirNow + L"\\*").c_str(), &fd);
			if (find != INVALID_HANDLE_VALUE)
			{
				do
				{
					if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
						continue;
					std::error_code ec;
					std::filesystem::remove(std::filesystem::path(dirNow) / fd.cFileName, ec);
				} while (FindNextFileW(find, &fd));
				FindClose(find);
			}
			Refresh();
			ImGui::CloseCurrentPopup();
		}
		ImGui::SameLine(0.f, 8.f);
		if (UiCommon::SecondaryButton("Отмена##crash_clear_cancel", { 110.f, 30.f }, colors))
			ImGui::CloseCurrentPopup();
		ImGui::EndPopup();
	}
	PopModalStyle();

	ImGui::PopStyleVar();
}
