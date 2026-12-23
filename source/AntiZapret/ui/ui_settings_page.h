#pragma once

#include <string>

class AppSettings;
class FontManager;
class ThemeManager;
class VpnManager;

class UiSettingsPage
{
public:
	void SetAppSettings(AppSettings* settings);
	void SetThemeManager(ThemeManager* theme) { m_theme = theme; }
	void SetVpnManager(VpnManager* manager) { m_vpnManager = manager; }
	void DrawContent(ThemeManager& theme, FontManager& fonts, float width);

private:
	AppSettings* m_appSettings = nullptr;
	ThemeManager* m_theme = nullptr;
	float m_autostartAppMix = 0.f;
	float m_autoCheckUpdatesMix = 1.f;
	float m_autostartBypassMix = 0.f;
	float m_autostartTelegramMix = 0.f;
	float m_autostartVpnMix = 0.f;
	float m_confirmAdultMix = 0.f;
	float m_discordPresenceMix = 1.f;
	float m_discordTotalUptimeMix = 0.f;
	float m_discordDownloadButtonMix = 1.f;
	float m_discordImportAzMix = 0.f;
	float m_discordImportVpnMix = 0.f;
	float m_discordImportTimedMix = 1.f;
	char m_discordDownloadUrl[512] = {};
	char m_discordImportMinutes[16] = "5";
	char m_customHwid[96] = {};
	bool m_loadedFromSettings = false;
	float m_scrollForAllPages = 2.f;
	VpnManager* m_vpnManager = nullptr;
	std::string m_protocolStatus;
	bool m_protocolStatusError = false;
};
