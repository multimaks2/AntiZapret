#pragma once

#include <cstdint>
#include <string>
#include <vector>

class FontManager;
class ThemeManager;

class UiCrashPage
{
public:
	void DrawContent(ThemeManager& theme, FontManager& fonts, float width);

private:
	struct Entry
	{
		std::wstring path;
		std::string nameUtf8;
		std::string pathUtf8;
		std::uint64_t size = 0;
		std::uint64_t modified = 0; // FILETIME packed as 64-bit
		bool isDump = false;
		bool isLog = false;
	};

	void Refresh();
	std::wstring LoadedDir() const;

	std::vector<Entry> m_entries;
	bool m_loaded = false;
	std::wstring m_pendingDelete;
	bool m_pendingDeleteIsDump = false;
	bool m_openDeletePopup = false;
	bool m_openClearPopup = false;
};
