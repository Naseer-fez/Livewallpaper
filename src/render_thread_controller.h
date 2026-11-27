#pragma once
#include <windows.h>
#include <string>
#include <thread>
#include <memory>
#include <atomic>
#include <vector>
#include "device_manager.h"
#include "swap_chain_manager.h"
#include "playlist_manager.h"
#include "synchronization_manager.h"
#include "render_state_machine.h"
#include "video_renderer.h"
#include "video_decoder.h"
#include "ffi_shader_bridge.h"

class RenderThreadController {
public:
    RenderThreadController();
    ~RenderThreadController();

    bool Start(HWND hWnd, const std::wstring& videoPath);
    void Stop();

    void RequestResize(int width, int height);
    void RequestRecreate(HWND newHWnd);
    bool IsDetached() const;
    bool WaitForDetached(DWORD timeoutMs) const;
    void RequestChangeVideo(const std::wstring& path);

    void SetPaused(bool paused);
    void SetThrottled(bool throttled);
    void SetFPSLimit(int fpsLimit);
    void SetMaximumVisuals(bool enabled);

private:
    void ThreadProc();
    bool IsShaderFile(const std::wstring& path);
    bool InitializeMediaPipeline(HWND hWnd, const std::wstring& videoPath);
    void TeardownMediaPipeline();

    HWND m_hWnd = nullptr;
    std::wstring m_videoPath;

    std::thread m_renderThread;

    // Component dependencies (split per architecture design)
    std::unique_ptr<DeviceManager> m_deviceManager;
    std::unique_ptr<SwapChainManager> m_swapChainManager;
    std::unique_ptr<SynchronizationManager> m_syncManager;
    std::unique_ptr<RenderStateMachine> m_stateMachine;
    
    std::unique_ptr<VideoRenderer> m_videoRenderer;
    std::unique_ptr<VideoDecoder> m_decoder;
    std::unique_ptr<FFIShaderBridge> m_shaderBridge;
    
    Microsoft::WRL::ComPtr<ID3D10Multithread> m_pMultithread;

    void* m_shaderHost = nullptr; // Opaque Rust pointer
    bool m_screenCleared = false;
    bool m_firstFrameMilestoneLogged = false;
    bool m_pipelineInitialized = false; // Render-thread owned
    ULONGLONG m_nextPipelineRetryTick = 0; // Render-thread owned
    DWORD m_pipelineRetryDelayMs = 1000; // Render-thread owned, capped at 30 seconds
    std::atomic<bool> m_maximumVisuals{ true };
    HRESULT m_lastRenderError = S_OK; // Render-thread owned; suppress repeated identical errors
};
