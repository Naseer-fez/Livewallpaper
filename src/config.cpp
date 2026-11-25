#include "config.h"
#include "utils.h"
#include <windows.h>
#include <vector>
#include <string>

Config::Config() {}
Config::Config(const std::wstring& configFilePath) : m_configFilePath(configFilePath) {}
Config::~Config() {}

std::wstring Config::GetConfigFilePath() const {
    return m_configFilePath.empty() ? Utils::GetAppDataPath() + L"\\config.ini" : m_configFilePath;
}

bool Config::Load() {
    std::wstring path = GetConfigFilePath();
    
    wchar_t videoPath[MAX_PATH];
    GetPrivateProfileStringW(L"Settings", L"VideoPath", L"", videoPath, MAX_PATH, path.c_str());
    m_videoPath = videoPath;
    if (!m_videoPath.empty() && !Utils::ValidateFilePath(m_videoPath, false, false)) {
        LOG_WARN("Config loaded invalid or unsafe VideoPath: %ls. Clearing.", m_videoPath.c_str());
        m_videoPath.clear();
    }

    int paused = GetPrivateProfileIntW(L"Settings", L"Paused", 0, path.c_str());
    m_isPaused = (paused != 0);

    // Load Playlist (using large buffer to accommodate multiple long paths)
    std::vector<wchar_t> playlistBuffer(32768);
    GetPrivateProfileStringW(L"Settings", L"Playlist", L"", playlistBuffer.data(), static_cast<DWORD>(playlistBuffer.size()), path.c_str());
    std::wstring playlistStr(playlistBuffer.data());

    m_playlist.clear();
    if (!playlistStr.empty()) {
        const bool version2 = playlistStr.rfind(L"v2:", 0) == 0;
        size_t playlistStart = version2 ? 3 : 0;
        const wchar_t* delimiters = version2 ? L"|" : L"|,";
        size_t start = playlistStart;
        size_t end = playlistStr.find_first_of(delimiters, start);
        while (end != std::wstring::npos) {
            std::wstring item = playlistStr.substr(start, end - start);
            if (!item.empty()) {
                if (Utils::ValidateFilePath(item, false, false)) {
                    m_playlist.push_back(item);
                } else {
                    LOG_WARN("Config loaded invalid or unsafe playlist item: %ls. Skipping.", item.c_str());
                }
            }
            start = end + 1;
            end = playlistStr.find_first_of(delimiters, start);
        }
        std::wstring lastItem = playlistStr.substr(start);
        if (!lastItem.empty()) {
            if (Utils::ValidateFilePath(lastItem, false, false)) {
                m_playlist.push_back(lastItem);
            } else {
                LOG_WARN("Config loaded invalid or unsafe playlist item: %ls. Skipping.", lastItem.c_str());
            }
        }
    }

    m_rotationIntervalMinutes = GetPrivateProfileIntW(L"Settings", L"RotationInterval", 0, path.c_str());
    m_idleTimeoutMinutes = GetPrivateProfileIntW(L"Settings", L"IdleTimeout", 5, path.c_str());
    m_fpsLimit = GetPrivateProfileIntW(L"Settings", L"FPSLimit", 0, path.c_str());
    // Existing config files have no MaximumVisuals key; default them to the requested mode.
    m_maximumVisuals = GetPrivateProfileIntW(L"Settings", L"MaximumVisuals", 1, path.c_str()) != 0;

    return true;
}

bool Config::Save() {
    std::wstring path = GetConfigFilePath();
    if (path.empty()) return false;
    const size_t separator = path.find_last_of(L"\\/");
    std::wstring directory = separator == std::wstring::npos
        ? Utils::GetAppDataPath()
        : path.substr(0, separator);
    if (directory.empty()) return false;
    if (!CreateDirectoryW(directory.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS) {
        return false;
    }
    // Keep an .ini suffix so the Win32 profile API persists its writes before
    // the temporary file is atomically promoted to the configured path.
    const std::wstring tempPath = path + L".tmp.ini";
    
    auto write = [&](const wchar_t* key, const wchar_t* value) {
        return WritePrivateProfileStringW(L"Settings", key, value, tempPath.c_str()) != FALSE;
    };

    if (!write(L"VideoPath", m_videoPath.c_str()) ||
        !write(L"Paused", m_isPaused ? L"1" : L"0")) {
        DeleteFileW(tempPath.c_str());
        LOG_ERROR("Config::Save failed writing temporary config file.");
        return false;
    }

    // Save Playlist
    std::wstring joinedPlaylist = L"v2:";
    for (size_t i = 0; i < m_playlist.size(); ++i) {
        joinedPlaylist += m_playlist[i];
        if (i + 1 < m_playlist.size()) {
            joinedPlaylist += L"|";
        }
    }
    if (!write(L"Playlist", joinedPlaylist.c_str())) {
        DeleteFileW(tempPath.c_str());
        LOG_ERROR("Config::Save failed writing playlist.");
        return false;
    }

    // Save Rotation Interval
    wchar_t intervalStr[32];
    swprintf_s(intervalStr, L"%d", m_rotationIntervalMinutes);
    if (!write(L"RotationInterval", intervalStr)) {
        DeleteFileW(tempPath.c_str());
        LOG_ERROR("Config::Save failed writing rotation interval.");
        return false;
    }

    // Save Idle Timeout
    wchar_t idleStr[32];
    swprintf_s(idleStr, L"%d", m_idleTimeoutMinutes);
    if (!write(L"IdleTimeout", idleStr)) {
        DeleteFileW(tempPath.c_str());
        LOG_ERROR("Config::Save failed writing idle timeout.");
        return false;
    }

    // Save FPS Limit
    wchar_t fpsStr[32];
    swprintf_s(fpsStr, L"%d", m_fpsLimit);
    if (!write(L"FPSLimit", fpsStr)) {
        DeleteFileW(tempPath.c_str());
        LOG_ERROR("Config::Save failed writing FPS limit.");
        return false;
    }

    if (!write(L"MaximumVisuals", m_maximumVisuals ? L"1" : L"0")) {
        DeleteFileW(tempPath.c_str());
        LOG_ERROR("Config::Save failed writing MaximumVisuals.");
        return false;
    }

    // Flush the profile API's cache before atomically replacing the live file.
    if (!WritePrivateProfileStringW(nullptr, nullptr, nullptr, nullptr) ||
        !MoveFileExW(tempPath.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DWORD error = GetLastError();
        DeleteFileW(tempPath.c_str());
        LOG_ERROR("Config::Save failed committing config file. Win32 error: %lu", error);
        return false;
    }

    return true;
}

void Config::SetVideoPath(const std::wstring& path) {
    m_videoPath = path;
}

void Config::SetPaused(bool paused) {
    m_isPaused = paused;
}

void Config::SetPlaylist(const std::vector<std::wstring>& playlist) {
    m_playlist = playlist;
}

void Config::SetRotationIntervalMinutes(int minutes) {
    m_rotationIntervalMinutes = minutes;
}

void Config::SetIdleTimeoutMinutes(int minutes) {
    m_idleTimeoutMinutes = minutes;
}

void Config::SetFPSLimit(int fps) {
    m_fpsLimit = fps;
}

void Config::RemoveFromPlaylist(size_t index) {
    if (index < m_playlist.size()) {
        m_playlist.erase(m_playlist.begin() + index);
    }
}



