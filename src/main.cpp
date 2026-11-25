#include <windows.h>
#include "utils.h"
#include "explorer_integration.h"
#include "render_thread_controller.h"
#include "config.h"
#include "tray_icon.h"
#include "power_monitor.h"
#include "playlist_dialog.h"
#include "diagnostics.h"
#include "timer.h"
#include <sddl.h>
#include <cstring>
#include <mfapi.h>
#include <shellapi.h>
#include <atomic>

// Global flag to force WARP software renderer (simulates target machine with no GPU drivers)
bool g_forceWARP = false;
bool g_isHeadlessTest = false;

// Helper function to retrieve the current user's SID string dynamically
static std::wstring GetCurrentUserSidString() {
    std::wstring sidString;
    HANDLE hToken = NULL;
    if (OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &hToken)) {
        DWORD dwSize = 0;
        GetTokenInformation(hToken, TokenUser, NULL, 0, &dwSize);
        if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
            std::vector<BYTE> buffer(dwSize);
            PTOKEN_USER pTokenUser = reinterpret_cast<PTOKEN_USER>(buffer.data());
            if (GetTokenInformation(hToken, TokenUser, pTokenUser, dwSize, &dwSize)) {
                LPWSTR pSidStr = NULL;
                if (ConvertSidToStringSidW(pTokenUser->User.Sid, &pSidStr)) {
                    sidString = pSidStr;
                    LocalFree(pSidStr);
                }
            }
        }
        CloseHandle(hToken);
    }
    return sidString;
}

int WINAPI WinMain(HINSTANCE hInstance, HINSTANCE hPrevInstance, LPSTR lpCmdLine, int nCmdShow) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    // Single instance check using a named session-local mutex to mitigate cross-session squatting
    SECURITY_ATTRIBUTES sa;
    sa.nLength = sizeof(SECURITY_ATTRIBUTES);
    sa.bInheritHandle = FALSE;
    PSECURITY_DESCRIPTOR pSD = NULL;
    
    // Construct SDDL: Restrict access to Local System, Built-in Administrators, and the Current User SID.
    // Also set a Mandatory Integrity Label SACL to Low Integrity (LW) with No-Write-Up (NW) policy
    // to allow low-integrity processes of the same user to interact with/be protected from the mutex.
    std::wstring sddl = L"D:(A;;GA;;;SY)(A;;GA;;;BA)";
    std::wstring userSid = GetCurrentUserSidString();
    if (!userSid.empty()) {
        sddl += L"(A;;GA;;;" + userSid + L")";
    } else {
        sddl += L"(A;;GA;;;OW)"; // Fallback to Owner Rights
    }
    sddl += L"S:(ML;;NW;;;LW)";

    if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &pSD, NULL)) {
        sa.lpSecurityDescriptor = pSD;
    } else {
        sa.lpSecurityDescriptor = NULL;
    }
    HANDLE hMutex = CreateMutexW(&sa, TRUE, L"Local\\LiveWallpaperEngineUniqueMutex");
    DWORD dwMutexErr = GetLastError();
    if (pSD) LocalFree(pSD);
    if (hMutex == NULL) {
        return -1;
    }

    Utils::InitializeLogging();
    Timer::BeginHighResolution();
    LOG_INFO("LiveWallpaper main application starting.");
    LOG_INFO("WinMain starting. CmdLine: '%s'", lpCmdLine);

    if (dwMutexErr == ERROR_ALREADY_EXISTS) {
        LOG_WARN("Another instance of LiveWallpaper is already running. Exiting process.");
        Timer::EndHighResolution();
        Utils::ShutdownLogging();
        CloseHandle(hMutex);
        return 0; // Exit if another instance is already running
    }

    // Validate and parse command line arguments robustly
    bool runDiagnose = false;
    std::wstring cliWallpaperPath;

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            std::wstring token = argv[i];
            if (token == L"--diagnose" || token == L"/diagnose") {
                runDiagnose = true;
            } else if (token == L"--force-warp" || token == L"/force-warp") {
                g_forceWARP = true;
                LOG_WARN("*** FORCE-WARP MODE: Skipping hardware GPU, using WARP software renderer ***");
            } else if (token == L"--test-env" || token == L"/test-env") {
                g_forceWARP = true;
                LOG_WARN("*** TEST-ENV MODE: Simulating fresh target machine (WARP + cleared config) ***");
                std::wstring configPath = Utils::GetAppDataPath() + L"\\config.ini";
                DeleteFileW(configPath.c_str());
                LOG_INFO("Deleted config.ini to simulate fresh environment.");
            } else if (token == L"--video" || token == L"/video") {
                if (i + 1 < argc) {
                    cliWallpaperPath = argv[++i];
                }
            } else if (token.rfind(L"--video=", 0) == 0) {
                cliWallpaperPath = token.substr(8);
            } else if (token.rfind(L"/video=", 0) == 0) {
                cliWallpaperPath = token.substr(7);
            } else if (Utils::ValidateFilePath(token, false, false)) {
                cliWallpaperPath = token;
            } else if (!token.empty() && (token[0] == L'-' || token[0] == L'/')) {
                LOG_ERROR_W(L"Unknown or invalid command line argument: '%ls'", token.c_str());
                LocalFree(argv);
                Timer::EndHighResolution();
                Utils::ShutdownLogging();
                CloseHandle(hMutex);
                return -1;
            }
        }
        LocalFree(argv);
    }

    // Diagnostic mode: run environment report and exit without rendering
    if (runDiagnose) {
        LOG_INFO("Diagnostic mode activated via command line.");
        HRESULT hrDiag = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
        Diagnostics::RunDiagnosticReport();
        if (SUCCEEDED(hrDiag)) CoUninitialize();
        Timer::EndHighResolution();
        Utils::ShutdownLogging();
        CloseHandle(hMutex);
        return 0;
    }
    
    LOG_INFO("WinMain: Initializing COM library (COINIT_APARTMENTTHREADED)...");
    HRESULT hrCOM = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    LOG_INFO("WinMain: CoInitializeEx completed. HRESULT = 0x%08X", hrCOM);
    if (FAILED(hrCOM)) {
        LOG_ERROR("CoInitializeEx failed in main thread. HRESULT: 0x%08X", hrCOM);
    }

    // Check if Progman exists. If not, we are in a headless/E2E testing environment (Session 0).
    // Register and create a dummy Progman window so that the application has a valid parent
    // and can simulate WorkerW desktop attachment.
    HWND existingProgman = FindWindowW(L"Progman", NULL);
    if (!existingProgman) {
        g_isHeadlessTest = true;
        WNDCLASSEXW dummyWcx = { 0 };
        dummyWcx.cbSize = sizeof(dummyWcx);
        dummyWcx.lpfnWndProc = DefWindowProcW;
        dummyWcx.hInstance = hInstance;
        dummyWcx.lpszClassName = L"Progman";
        if (RegisterClassExW(&dummyWcx) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
            int scrW = GetSystemMetrics(SM_CXVIRTUALSCREEN);
            int scrH = GetSystemMetrics(SM_CYVIRTUALSCREEN);
            if (scrW <= 0) scrW = GetSystemMetrics(SM_CXSCREEN);
            if (scrH <= 0) scrH = GetSystemMetrics(SM_CYSCREEN);
            HWND dummyProgman = CreateWindowExW(0, L"Progman", L"Progman", WS_POPUP, 0, 0, scrW, scrH, NULL, NULL, hInstance, NULL);
            if (dummyProgman) {
                LOG_INFO("Created dummy Progman window for headless/testing environment.");
                WNDCLASSEXW shellWcx = { 0 };
                shellWcx.cbSize = sizeof(shellWcx);
                shellWcx.lpfnWndProc = DefWindowProcW;
                shellWcx.hInstance = hInstance;
                shellWcx.lpszClassName = L"SHELLDLL_DefView";
                if (RegisterClassExW(&shellWcx) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) {
                    CreateWindowExW(0, L"SHELLDLL_DefView", L"", WS_CHILD, 0, 0, 10, 10, dummyProgman, NULL, hInstance, NULL);
                    LOG_INFO("Created dummy SHELLDLL_DefView window inside dummy Progman.");
                }
            }
        }
    }

    LOG_INFO("WinMain: Initializing Media Foundation...");
    HRESULT hrMF = MFStartup(MF_VERSION);
    LOG_INFO("WinMain: MFStartup completed. HRESULT = 0x%08X", hrMF);
    if (FAILED(hrMF)) {
        LOG_ERROR("MFStartup failed in main thread. HRESULT: 0x%08X", hrMF);
    }

    ExplorerIntegration host;
    if (!host.Initialize(hInstance)) {
        LOG_ERROR("Failed to initialize Explorer Integration on startup. Will retry in background.");
    }

    Config config;
    config.Load();
    auto SaveConfig = [&]() {
        if (!config.Save()) {
            LOG_ERROR("Configuration changes could not be saved; they may be lost after restart.");
        }
    };
    
    std::wstring videoPath = config.GetVideoPath();
    std::vector<std::wstring> playlist = config.GetPlaylist();

    // Check if a wallpaper/shader path was passed via command line argument
    if (!cliWallpaperPath.empty() && Utils::ValidateFilePath(cliWallpaperPath, false, false)) {
        videoPath = cliWallpaperPath;
        LOG_INFO_W(L"WinMain: Loaded wallpaper path from command line: %ls", videoPath.c_str());
        config.SetVideoPath(videoPath);
        playlist = { videoPath };
        config.SetPlaylist(playlist);
        SaveConfig();
    }

    // Migrate old single video config to playlist if playlist is empty
    if (playlist.empty() && !videoPath.empty()) {
        playlist.push_back(videoPath);
        config.SetPlaylist(playlist);
        SaveConfig();
    }

    // Provide a default fallback if absolutely nothing is saved
    if (playlist.empty()) {
        videoPath = Utils::FindFallbackVideo();
        if (!videoPath.empty()) {
            playlist.push_back(videoPath);
            config.SetVideoPath(videoPath);
            config.SetPlaylist(playlist);
            SaveConfig();
        } else {
            LOG_INFO("No fallback video found in user's Videos folder. Initializing with empty playlist.");
        }
    }

    size_t currentPlaylistItem = 0;
    for (size_t i = 0; i < playlist.size(); ++i) {
        if (playlist[i] == videoPath) {
            currentPlaylistItem = i;
            break;
        }
    }

    ULONGLONG lastTransitionTime = GetTickCount64();

    RenderThreadController renderThread;
    renderThread.SetFPSLimit(config.GetFPSLimit());
    renderThread.SetMaximumVisuals(config.IsMaximumVisualsEnabled());
    // Load video on dedicated render thread
    if (!renderThread.Start(host.GetHWND(), videoPath)) {
        LOG_ERROR("Failed to start RenderThreadController.");
        return -1;
    }
    
    // Apply initial pause state
    renderThread.SetPaused(config.IsPaused());

    std::atomic<bool> isSystemPowerPaused(false);
    PowerMonitor powerMonitor;
    if (powerMonitor.Initialize(hInstance)) {
        powerMonitor.SetPauseCallback([&](bool pauseForPower) {
            isSystemPowerPaused = pauseForPower;
            bool effectivePause = config.IsPaused() || isSystemPowerPaused;
            renderThread.SetPaused(effectivePause);
            LOG_INFO("Power state changed. Effective pause state: %d", effectivePause);
        });
        powerMonitor.SetThrottleCallback([&](bool throttleForOcclusion) {
            renderThread.SetThrottled(throttleForOcclusion);
            LOG_INFO("Occlusion state changed. Throttled: %d", throttleForOcclusion);
        });
    } else {
        LOG_WARN("Failed to initialize Power Monitor.");
    }

    auto TransitionToNextVideo = [&]() {
        if (playlist.size() <= 1) return;
        size_t prevItem = currentPlaylistItem;
        currentPlaylistItem = (currentPlaylistItem + 1) % playlist.size();
        if (currentPlaylistItem == prevItem) return;
        std::wstring nextVideo = playlist[currentPlaylistItem];
        config.SetVideoPath(nextVideo);
        SaveConfig();
        renderThread.RequestChangeVideo(nextVideo);
        lastTransitionTime = GetTickCount64();
        LOG_INFO("Transitioned to next video: %ls (index: %zu)", nextVideo.c_str(), currentPlaylistItem);
    };
    TrayIcon trayIcon;
    PlaylistDialog playlistDialog;
    playlistDialog.Initialize(hInstance);
    
    playlistDialog.SetOnPlaylistUpdatedCallback([&](const std::vector<std::wstring>& updatedPlaylist, size_t newCurrentIndex) {
        if (updatedPlaylist.empty()) {
            playlist.clear();
            currentPlaylistItem = 0;
            config.SetPlaylist(playlist);
            config.SetVideoPath(L"");
            SaveConfig();
            trayIcon.UpdatePlaylistSize(0);
            renderThread.RequestChangeVideo(L"");
            return;
        }
        
        bool videoChanged = false;
        if (newCurrentIndex < updatedPlaylist.size() && (playlist.empty() || updatedPlaylist[newCurrentIndex] != config.GetVideoPath())) {
            videoChanged = true;
        }
        
        playlist = updatedPlaylist;
        currentPlaylistItem = newCurrentIndex;
        if (currentPlaylistItem >= playlist.size()) currentPlaylistItem = 0;
        
        std::wstring currentVideo = playlist[currentPlaylistItem];
        if (videoChanged || config.GetVideoPath() != currentVideo) {
            config.SetVideoPath(currentVideo);
            renderThread.RequestChangeVideo(currentVideo);
            lastTransitionTime = GetTickCount64();
        }
        
        config.SetPlaylist(playlist);
        SaveConfig();
        trayIcon.UpdatePlaylistSize(playlist.size());
    });

    if (!trayIcon.Initialize(hInstance)) {
        LOG_WARN("Failed to initialize Tray Icon. Continuing without tray UI.");
    } else {
        trayIcon.UpdatePauseState(config.IsPaused());
        trayIcon.UpdateRotationInterval(config.GetRotationIntervalMinutes());
        trayIcon.UpdatePlaylistSize(playlist.size());
        trayIcon.UpdateFPSLimit(config.GetFPSLimit());
        trayIcon.UpdateMaximumVisuals(config.IsMaximumVisualsEnabled());
        
        trayIcon.SetChangeVideoCallback([&](const std::wstring& newPath) {
            if (Utils::ValidateFilePath(newPath)) {
                playlist.clear();
                playlist.push_back(newPath);
                currentPlaylistItem = 0;
                
                config.SetVideoPath(newPath);
                config.SetPlaylist(playlist);
                SaveConfig();
                
                trayIcon.UpdatePlaylistSize(playlist.size());
                renderThread.RequestChangeVideo(newPath);
            } else {
                LOG_ERROR("Rejected invalid or unsafe dropped file path: %ls", newPath.c_str());
            }
        });
        
        trayIcon.SetTogglePauseCallback([&](bool isPaused) {
            config.SetPaused(isPaused);
            SaveConfig();
            bool effectivePause = config.IsPaused() || isSystemPowerPaused;
            renderThread.SetPaused(effectivePause);
        });
        
        trayIcon.SetExitCallback([&]() {
            PostQuitMessage(0);
        });

        // Phase 7 playlist callbacks
        trayIcon.SetAddVideoCallback([&](const std::wstring& newPath) {
            if (Utils::ValidateFilePath(newPath)) {
                playlist.push_back(newPath);
                config.SetPlaylist(playlist);
                SaveConfig();
                trayIcon.UpdatePlaylistSize(playlist.size());
                
                if (playlist.size() == 1) {
                    currentPlaylistItem = 0;
                    config.SetVideoPath(newPath);
                    SaveConfig();
                    renderThread.RequestChangeVideo(newPath);
                }
                LOG_INFO("Added video to playlist: %ls", newPath.c_str());
            } else {
                LOG_ERROR("Rejected invalid or unsafe file path: %ls", newPath.c_str());
            }
        });

        trayIcon.SetClearPlaylistCallback([&]() {
            playlist.clear();
            currentPlaylistItem = 0;
            config.SetPlaylist(playlist);
            config.SetVideoPath(L"");
            SaveConfig();
            trayIcon.UpdatePlaylistSize(0);
            renderThread.RequestChangeVideo(L"");
            LOG_INFO("Playlist cleared.");
        });

        trayIcon.SetNextVideoCallback([&]() {
            TransitionToNextVideo();
        });

        trayIcon.SetManagePlaylistCallback([&]() {
            playlistDialog.Show(NULL, playlist, currentPlaylistItem);
        });

        trayIcon.SetIntervalCallback([&](int minutes) {
            config.SetRotationIntervalMinutes(minutes);
            SaveConfig();
            trayIcon.UpdateRotationInterval(minutes);
            lastTransitionTime = GetTickCount64(); // Reset timer on interval change
            LOG_INFO("Rotation interval updated to %d minutes", minutes);
        });

        trayIcon.SetFPSLimitCallback([&](int fps) {
            config.SetFPSLimit(fps);
            SaveConfig();
            trayIcon.UpdateFPSLimit(fps);
            renderThread.SetFPSLimit(fps);
            LOG_INFO("FPS limit updated to %d", fps);
        });

        trayIcon.SetMaximumVisualsCallback([&](bool enabled) {
            config.SetMaximumVisualsEnabled(enabled);
            SaveConfig();
            trayIcon.UpdateMaximumVisuals(enabled);
            renderThread.SetMaximumVisuals(enabled);
            LOG_INFO("Maximum visuals mode %s", enabled ? "enabled" : "disabled");
        });

        trayIcon.SetDisplayChangeCallback([&]() {
            LOG_INFO("Display change detected via TrayIcon. Repositioning wallpaper host.");
            if (host.GetHWND() && IsWindow(host.GetHWND())) {
                SendMessageW(host.GetHWND(), WM_DISPLAYCHANGE, 0, 0);
            }
        });
    }

    HWND lastHWnd = host.GetHWND();
    int lastWidth = -1;
    int lastHeight = -1;
    ULONGLONG lastRecoveryAttemptTick = 0;
    ULONGLONG retryIntervalMs = 1000;

    MSG msg = { 0 };
    while (true) {
        // Wait for Win32 messages or a 1-second timeout to check watchdog updates (prevents 100% CPU busy-loop)
        MsgWaitForMultipleObjectsEx(0, NULL, 1000, QS_ALLINPUT, MWMO_INPUTAVAILABLE);

        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                goto exit_loop;
            }
            if (playlistDialog.GetHWND() && IsWindow(playlistDialog.GetHWND()) && IsDialogMessageW(playlistDialog.GetHWND(), &msg)) {
                continue;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        // Recovery check & watchdog updates in main message loop
        ULONGLONG currentTick = GetTickCount64();
        if (host.NeedsRecovery()) {
            if (currentTick - lastRecoveryAttemptTick >= retryIntervalMs) {
                lastRecoveryAttemptTick = currentTick;
                LOG_WARN("Explorer restart or window invalidation detected (startup failure or invalidation) (retry interval: %llu ms)... Triggering recovery", retryIntervalMs);
                
                // Signal RenderThread to recreate with nullptr to detach D3D11 resources
                renderThread.RequestRecreate(nullptr);
                if (!renderThread.WaitForDetached(1000)) {
                    LOG_WARN("RenderThread did not detach D3D11 resources within 1000ms limit.");
                } else {
                    LOG_INFO("RenderThread successfully detached D3D11 resources.");
                }

                host.Shutdown();

                if (host.Initialize(hInstance)) {
                    LOG_INFO("Successfully recovered and re-injected wallpaper host.");
                    retryIntervalMs = 1000; // Reset backoff
                    renderThread.RequestRecreate(host.GetHWND());
                } else {
                    LOG_ERROR("Failed to recover wallpaper host.");
                    retryIntervalMs = retryIntervalMs * 2;
                    if (retryIntervalMs > 30000) {
                        retryIntervalMs = 30000;
                    }
                }
            }
        }

        // Idle time updates
        host.Update();

        // Check power/idle states
        powerMonitor.CheckForegroundAndIdleStates(config.GetIdleTimeoutMinutes());

        // Check rotation interval timer
        int intervalMinutes = config.GetRotationIntervalMinutes();
        if (intervalMinutes > 0 && !playlist.empty() && !(config.IsPaused() || isSystemPowerPaused)) {
            ULONGLONG currentTime = GetTickCount64();
            ULONGLONG intervalMs = static_cast<ULONGLONG>(intervalMinutes) * 60 * 1000;
            if (currentTime - lastTransitionTime >= intervalMs) {
                TransitionToNextVideo();
            }
        } else if (config.IsPaused() || isSystemPowerPaused) {
            // Keep resetting timer while paused so we get a full interval when resumed
            lastTransitionTime = GetTickCount64();
        }

        HWND currentHWnd = host.GetHWND();
        if (currentHWnd != lastHWnd) {
            LOG_INFO("Host window recreated! Requesting RenderThread recovery on new handle.");
            renderThread.RequestRecreate(currentHWnd);
            lastHWnd = currentHWnd;
            lastWidth = -1;
            lastHeight = -1;
        }

        if (currentHWnd && IsWindow(currentHWnd)) {
            RECT rect;
            if (GetClientRect(currentHWnd, &rect)) {
                int w = rect.right - rect.left;
                int h = rect.bottom - rect.top;
                if (w != lastWidth || h != lastHeight) {
                    renderThread.RequestResize(w, h);
                    lastWidth = w;
                    lastHeight = h;
                }
            }
        }
    }

exit_loop:
    LOG_INFO("Exiting main message loop. Stopping RenderThreadController and cleaning up...");
    powerMonitor.Shutdown();
    trayIcon.Shutdown();
    renderThread.Stop();
    host.Shutdown();

    LOG_INFO("LiveWallpaper main application exiting.");

    if (SUCCEEDED(hrMF)) {
        MFShutdown();
    }

    if (SUCCEEDED(hrCOM)) {
        CoUninitialize();
    }

    Timer::EndHighResolution();
    Utils::ShutdownLogging();

    CloseHandle(hMutex);
    return (int)msg.wParam;
}


