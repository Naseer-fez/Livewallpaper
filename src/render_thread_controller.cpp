#include "render_thread_controller.h"
#include "render_cadence.h"
#include "utils.h"
#include "timer.h"
#include <algorithm>

RenderThreadController::RenderThreadController() {
    m_syncManager = std::make_unique<SynchronizationManager>();
    m_stateMachine = std::make_unique<RenderStateMachine>();
}

RenderThreadController::~RenderThreadController() {
    Stop();
}

bool RenderThreadController::Start(HWND hWnd, const std::wstring& videoPath) {
    if (m_syncManager->IsRunning()) {
        LOG_WARN("RenderThreadController is already running.");
        return false;
    }

    m_hWnd = hWnd;
    m_videoPath = videoPath;
    m_syncManager->SetRunning(true);

    m_renderThread = std::thread(&RenderThreadController::ThreadProc, this);
    LOG_INFO("RenderThreadController thread successfully started.");
    return true;
}

void RenderThreadController::Stop() {
    if (!m_syncManager->IsRunning()) return;

    LOG_INFO("Stopping RenderThreadController thread...");
    m_syncManager->SetRunning(false);

    if (m_renderThread.joinable()) {
        m_renderThread.join();
    }
    LOG_INFO("RenderThreadController thread stopped.");
}

void RenderThreadController::RequestResize(int width, int height) {
    m_syncManager->RequestResize(width, height);
}

void RenderThreadController::RequestRecreate(HWND newHWnd) {
    m_syncManager->RequestRecreate(newHWnd);
}

bool RenderThreadController::IsDetached() const {
    if (m_syncManager) {
        return m_syncManager->IsDetached();
    }
    return true;
}

bool RenderThreadController::WaitForDetached(DWORD timeoutMs) const {
    if (m_syncManager) {
        return m_syncManager->WaitForDetached(timeoutMs);
    }
    return true;
}

void RenderThreadController::RequestChangeVideo(const std::wstring& path) {
    m_syncManager->RequestChangeVideo(path);
}

void RenderThreadController::SetPaused(bool paused) {
    m_syncManager->SetPaused(paused);
}

void RenderThreadController::SetThrottled(bool throttled) {
    m_syncManager->SetThrottled(throttled);
}

void RenderThreadController::SetFPSLimit(int fpsLimit) {
    m_syncManager->SetFPSLimit(fpsLimit);
}

void RenderThreadController::SetMaximumVisuals(bool enabled) {
    m_maximumVisuals.store(enabled, std::memory_order_release);
}

bool RenderThreadController::IsShaderFile(const std::wstring& path) {
    if (path.length() < 5) return false;
    std::wstring ext = path.substr(path.length() - 5);
    for (auto& c : ext) c = std::tolower(c);
    return ext == L".hlsl";
}

bool RenderThreadController::InitializeMediaPipeline(HWND hWnd, const std::wstring& videoPath) {
    if (!hWnd) return false;
    RECT rect;
    GetClientRect(hWnd, &rect);
    int w = rect.right - rect.left;
    int h = rect.bottom - rect.top;
    if (w == 0) w = 800;
    if (h == 0) h = 600;

    if (!m_deviceManager->Initialize()) {
        LOG_ERROR("InitializeMediaPipeline: D3D device initialization failed.");
        TeardownMediaPipeline();
        return false;
    }

    m_pMultithread.Reset();
    if (m_deviceManager->GetDevice()) {
        m_deviceManager->GetDevice()->QueryInterface(IID_PPV_ARGS(&m_pMultithread));
    }

    if (!m_swapChainManager->Initialize(m_deviceManager->GetDevice(), hWnd, w, h)) {
        LOG_ERROR("InitializeMediaPipeline: swap chain initialization failed.");
        TeardownMediaPipeline();
        return false;
    }

    if (!m_videoRenderer->Initialize(m_deviceManager.get(), m_swapChainManager.get())) {
        LOG_ERROR("InitializeMediaPipeline: video renderer initialization failed.");
        TeardownMediaPipeline();
        return false;
    }

    m_pipelineInitialized = true;
    if (videoPath.empty()) return true;

    if (IsShaderFile(videoPath)) {
        if (!m_shaderBridge->Load()) {
            LOG_ERROR_W(L"InitializeMediaPipeline: Rust shader library failed to load: %ls", videoPath.c_str());
            return true; // The D3D pipeline remains usable for a later media change.
        }

        wchar_t errBuf[1024] = { 0 };
        m_shaderHost = nullptr;
        HRESULT hr = m_shaderBridge->InitShaderHost(
            m_deviceManager->GetDevice(),
            m_deviceManager->GetContext(),
            videoPath,
            errBuf,
            ARRAYSIZE(errBuf),
            &m_shaderHost
        );
        if (FAILED(hr)) {
            m_shaderHost = nullptr;
            LOG_ERROR_W(L"Failed to initialize Rust Shader Host. HR: 0x%08X. Error: %ls", hr, errBuf);
        }
    } else if (m_decoder->Initialize(m_deviceManager->GetDevice())) {
        if (!m_decoder->LoadVideo(videoPath)) {
            LOG_ERROR_W(L"InitializeMediaPipeline: video failed to load: %ls", videoPath.c_str());
        }
    } else {
        LOG_ERROR_W(L"InitializeMediaPipeline: decoder initialization failed for: %ls", videoPath.c_str());
    }

    return true;
}

void RenderThreadController::TeardownMediaPipeline() {
    m_pipelineInitialized = false;
    if (m_shaderHost) {
        m_shaderBridge->ShutdownShaderHost(m_shaderHost);
        m_shaderHost = nullptr;
    }
    m_decoder->Shutdown();
    m_videoRenderer->Shutdown();
    m_swapChainManager->Shutdown();
    m_deviceManager->Shutdown();
    m_pMultithread.Reset();
}

void RenderThreadController::ThreadProc() {
    LOG_INFO("RenderThreadController::ThreadProc entry.");
    m_screenCleared = false;
    m_firstFrameMilestoneLogged = false;

    LOG_INFO("ThreadProc: Initializing multi-threaded COM library (COINIT_MULTITHREADED)...");
    HRESULT hrCOM = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    LOG_INFO("ThreadProc: CoInitializeEx completed. HRESULT = 0x%08X", hrCOM);
    if (FAILED(hrCOM)) {
        LOG_ERROR("CoInitializeEx failed in RenderThreadController thread. HRESULT: 0x%08X", hrCOM);
    }

    m_deviceManager = std::make_unique<DeviceManager>();
    m_swapChainManager = std::make_unique<SwapChainManager>();
    m_videoRenderer = std::make_unique<VideoRenderer>();
    m_decoder = std::make_unique<VideoDecoder>();
    m_shaderBridge = std::make_unique<FFIShaderBridge>();

    // Initialize the D3D pipeline even with an empty media path so the first
    // later video/shader selection can use the existing device and swap chain.
    m_pipelineInitialized = InitializeMediaPipeline(m_hWnd, m_videoPath);
    if (m_pipelineInitialized) {
        m_pipelineRetryDelayMs = 1000;
    } else {
        m_nextPipelineRetryTick = GetTickCount64() + m_pipelineRetryDelayMs;
    }

    Timer frameRateTimer;

    while (m_syncManager->IsRunning()) {
        frameRateTimer.Reset();

        // 1. Handle HWND Recreation (Phase 7 - Explorer Recovery)
        HWND targetHWnd = nullptr;
        bool recreateNeeded = m_syncManager->CheckRecreate(targetHWnd);
        if (recreateNeeded) {
            m_hWnd = targetHWnd;
            LOG_INFO("RenderThreadController: Re-initializing device manager on new handle.");
            m_screenCleared = false;
            
            TeardownMediaPipeline();

            if (targetHWnd == nullptr) {
                m_syncManager->SetDetached(true);
                m_syncManager->SignalDetached();
            } else {
                m_syncManager->SetDetached(false);
            }

            m_pipelineInitialized = InitializeMediaPipeline(targetHWnd, m_videoPath);
            if (m_pipelineInitialized) {
                m_pipelineRetryDelayMs = 1000;
            } else if (targetHWnd) {
                m_nextPipelineRetryTick = GetTickCount64() + m_pipelineRetryDelayMs;
            }
        }

        // 2. Handle Video/Shader Change
        std::wstring poppedPath;
        bool changeVideoNeeded = false;
        while (m_syncManager->PopVideoChange(poppedPath)) {
            changeVideoNeeded = true;
        }
        if (changeVideoNeeded) {
            m_videoPath = poppedPath;
            LOG_INFO_W(L"RenderThreadController: Changing wallpaper to: %ls", m_videoPath.c_str());
            m_screenCleared = false;

            if (m_shaderHost) {
                m_shaderBridge->ShutdownShaderHost(m_shaderHost);
                m_shaderHost = nullptr;
            }
            m_decoder->Shutdown();
            
            if (m_pipelineInitialized && m_deviceManager->GetDevice() && !m_videoPath.empty()) {
                if (IsShaderFile(m_videoPath)) {
                    if (m_shaderBridge->Load()) {
                        wchar_t errBuf[1024] = { 0 };
                        HRESULT hr = m_shaderBridge->InitShaderHost(m_deviceManager->GetDevice(), m_deviceManager->GetContext(), m_videoPath, errBuf, 1024, &m_shaderHost);
                        if (FAILED(hr)) {
                            LOG_ERROR_W(L"Failed to initialize Rust Shader Host. HR: 0x%08X. Error: %ls", hr, errBuf);
                        }
                    }
                } else {
                    if (m_decoder->Initialize(m_deviceManager->GetDevice())) {
                        m_decoder->LoadVideo(m_videoPath);
                    }
                }
            }
        }

        // A failed device/swap-chain/renderer initialization must not leave a
        // live render thread permanently disconnected from the desktop.
        if (!m_pipelineInitialized && m_hWnd && GetTickCount64() >= m_nextPipelineRetryTick) {
            if (InitializeMediaPipeline(m_hWnd, m_videoPath)) {
                m_pipelineInitialized = true;
                m_pipelineRetryDelayMs = 1000;
                LOG_INFO("RenderThreadController: D3D pipeline retry succeeded.");
            } else {
                m_nextPipelineRetryTick = GetTickCount64() + m_pipelineRetryDelayMs;
                m_pipelineRetryDelayMs = (std::min)(m_pipelineRetryDelayMs * 2, static_cast<DWORD>(30000));
                LOG_WARN("RenderThreadController: D3D pipeline retry failed; retrying in %lu ms.", m_pipelineRetryDelayMs);
            }
        }

        // 3. Handle Resizing
        int newWidth = 0, newHeight = 0;
        bool resizeNeeded = m_syncManager->CheckResize(newWidth, newHeight);
        if (resizeNeeded && newWidth > 0 && newHeight > 0 && m_deviceManager->GetDevice()) {
            if (!m_swapChainManager->Resize(m_deviceManager->GetDevice(), m_deviceManager->GetContext(), newWidth, newHeight)) {
                LOG_ERROR("RenderThreadController: swap-chain resize failed; requesting full pipeline recreation.");
                m_syncManager->RequestRecreate(m_hWnd);
            }
        }

        ID3D10Multithread* pMultithread = m_pMultithread.Get();

        // 4. Pause & Throttle Checks
        bool isPaused = m_syncManager->IsPaused();
        bool isThrottled = m_syncManager->IsThrottled();
        if (m_decoder && !m_shaderHost) {
            m_decoder->SetPaused(isPaused || m_videoPath.empty());
        }

        if (m_videoPath.empty() || isPaused) {
            if (m_videoPath.empty() && m_deviceManager->GetContext() && m_swapChainManager->GetSwapChain() &&
                m_swapChainManager->GetRenderTargetView() && !m_screenCleared) {
                float black[4] = {0,0,0,1};
                if (pMultithread) pMultithread->Enter();
                m_deviceManager->GetContext()->ClearRenderTargetView(m_swapChainManager->GetRenderTargetView(), black);
                m_swapChainManager->Present(m_syncManager->GetFPSLimit());
                if (pMultithread) pMultithread->Leave();
                m_screenCleared = true;
            }
            Timer::PreciseSleep(100.0);
            continue;
        }

        const DWORD occlusionWaitMs = GetOcclusionWaitMilliseconds(
            isThrottled, m_maximumVisuals.load(std::memory_order_acquire));
        if (occlusionWaitMs > 0) {
            // Keep the wake-event path while selecting the covered-desktop cadence.
            WaitForSingleObject(m_syncManager->GetWakeEvent(), occlusionWaitMs);
        }

        // 6. Update and Render Frame
        bool deviceValid = m_deviceManager->GetDevice() != nullptr;
        HRESULT hrPresent = S_OK;
        bool frameUpdated = false;
        bool forceRedraw = recreateNeeded || changeVideoNeeded || resizeNeeded;

        // Update state machine state
        bool decoderDeviceLost = m_decoder && m_decoder->IsDeviceLost();
        RenderState nextState = m_stateMachine->DetermineNextState(
            m_syncManager->IsRunning(),
            isPaused,
            m_hWnd != nullptr,
            IsShaderFile(m_videoPath),
            m_decoder->IsVideoLoaded(),
            !deviceValid || decoderDeviceLost
        );
        m_stateMachine->TransitionTo(nextState);

        double waitTimeMs = 0.0;
        if (deviceValid) {
            if (m_shaderHost) {
                POINT ptCursor = { 0 };
                GetCursorPos(&ptCursor);
                ScreenToClient(m_hWnd, &ptCursor);
                bool isMouseDown = (GetKeyState(VK_LBUTTON) & 0x8000) != 0;
                float audioData[4] = { 0.0f, 0.0f, 0.0f, 0.0f };

                if (pMultithread) pMultithread->Enter();
                HRESULT shaderHr = m_shaderBridge->RenderShaderFrame(
                    m_shaderHost, 
                    m_swapChainManager->GetRenderTargetView(),
                    m_swapChainManager->GetWidth(),
                    m_swapChainManager->GetHeight(),
                    (float)ptCursor.x, (float)ptCursor.y, isMouseDown, audioData, 4
                );
                
                if (FAILED(shaderHr)) {
                    if (m_lastRenderError != shaderHr) {
                        LOG_ERROR("RenderThreadController: Rust shader rendering failed. HRESULT = 0x%08X", shaderHr);
                    }
                    m_lastRenderError = shaderHr;
                    hrPresent = shaderHr;
                        frameUpdated = false;
                } else {
                    m_lastRenderError = S_OK;
                    hrPresent = m_swapChainManager->Present(m_syncManager->GetFPSLimit());
                    frameUpdated = SUCCEEDED(hrPresent);
                }
                if (pMultithread) pMultithread->Leave();
            } else if (m_decoder->IsVideoLoaded()) {
                waitTimeMs = 0.0;
                if (pMultithread) pMultithread->Enter();
                frameUpdated = m_decoder->UpdateFrame(m_deviceManager->GetContext(), waitTimeMs);

                if (frameUpdated || forceRedraw) {
                    HRESULT renderHr = m_videoRenderer->RenderVideoFrame(
                        m_decoder->GetSRV_Y(),
                        m_decoder->GetSRV_UV(),
                        m_decoder->GetTextureWidth(),
                        m_decoder->GetTextureHeight(),
                        m_decoder->GetVideoWidth(),
                        m_decoder->GetVideoHeight()
                    );
                    if (FAILED(renderHr)) {
                        if (m_lastRenderError != renderHr) {
                            LOG_ERROR("RenderThreadController: Video rendering failed. HRESULT = 0x%08X", renderHr);
                        }
                        m_lastRenderError = renderHr;
                        hrPresent = renderHr;
                        frameUpdated = false;
                    } else {
                        m_lastRenderError = S_OK;
                        hrPresent = m_swapChainManager->Present(m_syncManager->GetFPSLimit());
                    }
                    if (pMultithread) pMultithread->Leave();
                    
                    // Milestone Logging: First Frame Presented
                    if (frameUpdated && SUCCEEDED(hrPresent) && !m_firstFrameMilestoneLogged) {
                        LOG_INFO("MILESTONE: First video frame successfully decoded AND presented to desktop. TimeTick: %llu", GetTickCount64());
                        m_firstFrameMilestoneLogged = true;
                    }
                } else {
                    if (pMultithread) pMultithread->Leave();
                    if (waitTimeMs > 0.0) {
                        Timer::PreciseSleep(waitTimeMs < 1.0 ? 1.0 : waitTimeMs);
                    }
                }
            }
        }

        // 7. Device Loss Recovery
        if (!deviceValid || FAILED(hrPresent) || decoderDeviceLost) {
            if (hrPresent == DXGI_ERROR_DEVICE_REMOVED || hrPresent == DXGI_ERROR_DEVICE_RESET ||
                hrPresent == DXGI_ERROR_DEVICE_HUNG || hrPresent == DXGI_ERROR_DRIVER_INTERNAL_ERROR ||
                decoderDeviceLost) {
                LOG_WARN("RenderThreadController: Device loss detected. Triggering recovery...");
                m_syncManager->RequestRecreate(m_hWnd);
                Timer::PreciseSleep(500.0);
            }
        }

        // 8. Frame rate limiting
        int fps = m_syncManager->GetFPSLimit();
        if (fps > 0 && frameUpdated) {
            double targetFrameTimeMs = 1000.0 / fps;
            double elapsedMs = frameRateTimer.GetElapsedMilliseconds();
            if (elapsedMs < targetFrameTimeMs) {
                Timer::PreciseSleep(targetFrameTimeMs - elapsedMs);
            }
        } else if (!frameUpdated && waitTimeMs <= 0.0) {
            // Fallback sleep to prevent 100% CPU core spin when detached, recovering, or missing media
            Timer::PreciseSleep(30.0);
        }
    }

    LOG_INFO("RenderThreadController: Releasing resources on thread exit.");
    if (m_shaderHost) {
        m_shaderBridge->ShutdownShaderHost(m_shaderHost);
        m_shaderHost = nullptr;
    }
    m_decoder->Shutdown();
    m_videoRenderer->Shutdown();
    m_swapChainManager->Shutdown();
    m_deviceManager->Shutdown();
    m_syncManager->SetDetached(true);

    m_shaderBridge->Unload();

    m_decoder.reset();
    m_videoRenderer.reset();
    m_swapChainManager.reset();
    m_deviceManager.reset();
    m_shaderBridge.reset();

    if (SUCCEEDED(hrCOM)) CoUninitialize();
    LOG_INFO("RenderThreadController thread procedure exiting.");
}
