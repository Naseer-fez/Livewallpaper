#pragma once
#include <string>
#include <vector>
#include <cstddef>

class Config {
public:
    Config();
    // Explicit config path is used by isolated tests and temporary profiles.
    explicit Config(const std::wstring& configFilePath);
    ~Config();

    bool Load();
    bool Save();

    std::wstring GetVideoPath() const { return m_videoPath; }
    void SetVideoPath(const std::wstring& path);

    bool IsPaused() const { return m_isPaused; }
    void SetPaused(bool paused);

    std::vector<std::wstring> GetPlaylist() const { return m_playlist; }
    void SetPlaylist(const std::vector<std::wstring>& playlist);

    int GetRotationIntervalMinutes() const { return m_rotationIntervalMinutes; }
    void SetRotationIntervalMinutes(int minutes);

    int GetIdleTimeoutMinutes() const { return m_idleTimeoutMinutes; }
    void SetIdleTimeoutMinutes(int minutes);

    int GetFPSLimit() const { return m_fpsLimit; }
    void SetFPSLimit(int fps);

    bool IsMaximumVisualsEnabled() const { return m_maximumVisuals; }
    void SetMaximumVisualsEnabled(bool enabled) { m_maximumVisuals = enabled; }

    void RemoveFromPlaylist(size_t index);


private:
    std::wstring GetConfigFilePath() const;

    std::wstring m_videoPath;
    bool m_isPaused = false;
    std::vector<std::wstring> m_playlist;
    int m_rotationIntervalMinutes = 0;
    int m_idleTimeoutMinutes = 5; // Default to 5 minutes idle timeout
    int m_fpsLimit = 0; // Default to 0 (Unlimited/VSync)
    bool m_maximumVisuals = true;
    std::wstring m_configFilePath;
};
