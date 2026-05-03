#include "rawinputservice.h"

#include <QByteArray>
#include <QtGlobal>

#if defined(Q_OS_WIN32)
#include <Windows.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace {

constexpr wchar_t kRawInputServiceWindowClass[] = L"QtScrcpyRawInputServiceWindow";
constexpr UINT kRawInputServiceEnableMessage = WM_APP + 0x42;
constexpr UINT kRawInputServiceDisableMessage = WM_APP + 0x43;
constexpr UINT kRawInputServiceShutdownMessage = WM_APP + 0x44;

bool registerRawMouseInputForWindow(HWND hwnd, bool enable)
{
    RAWINPUTDEVICE rawInputDevice{};
    rawInputDevice.usUsagePage = 0x01;
    rawInputDevice.usUsage = 0x02;
    rawInputDevice.dwFlags = enable ? RIDEV_INPUTSINK : RIDEV_REMOVE;
    rawInputDevice.hwndTarget = enable ? hwnd : nullptr;
    return RegisterRawInputDevices(&rawInputDevice, 1, sizeof(rawInputDevice)) == TRUE;
}

} // namespace

struct RawInputService::Worker
{
    ~Worker()
    {
        shutdown();
    }

    void setDeltaSink(DeltaSink nextSink)
    {
        std::lock_guard<std::mutex> lock(sinkMutex);
        sink = std::move(nextSink);
    }

    bool start()
    {
        if (!ensureThread()) {
            return false;
        }
        HWND target = hwnd.load(std::memory_order_acquire);
        if (!target) {
            return false;
        }
        return postControlCommand(target, kRawInputServiceEnableMessage);
    }

    void stop()
    {
        HWND target = hwnd.load(std::memory_order_acquire);
        if (target) {
            postControlCommand(target, kRawInputServiceDisableMessage);
        } else {
            active.store(false, std::memory_order_release);
        }
    }

    void shutdown()
    {
        active.store(false, std::memory_order_release);
        HWND target = hwnd.load(std::memory_order_acquire);
        if (target) {
            PostMessageW(target, kRawInputServiceShutdownMessage, 0, 0);
        } else {
            const DWORD id = threadId.load(std::memory_order_acquire);
            if (id != 0) {
                PostThreadMessageW(id, WM_QUIT, 0, 0);
            }
        }
        if (workerThread.joinable()) {
            workerThread.join();
        }
        running.store(false, std::memory_order_release);
        hwnd.store(nullptr, std::memory_order_release);
        threadId.store(0, std::memory_order_release);
    }

    bool isRunning() const
    {
        return active.load(std::memory_order_acquire);
    }

private:
    bool postControlCommand(HWND target, UINT message)
    {
        int id = 0;
        {
            std::lock_guard<std::mutex> lock(commandMutex);
            id = ++commandId;
        }
        if (!PostMessageW(target, message, static_cast<WPARAM>(id), 0)) {
            return false;
        }
        std::unique_lock<std::mutex> lock(commandMutex);
        const bool signaled = commandCv.wait_for(lock, std::chrono::milliseconds(500), [this, id]() {
            return commandDoneId >= id;
        });
        return signaled && commandResult;
    }

    void finishControlCommand(WPARAM wParam, bool result)
    {
        const int id = static_cast<int>(wParam);
        {
            std::lock_guard<std::mutex> lock(commandMutex);
            commandDoneId = qMax(commandDoneId, id);
            commandResult = result;
        }
        commandCv.notify_all();
    }

    bool ensureThread()
    {
        if (running.load(std::memory_order_acquire) && hwnd.load(std::memory_order_acquire)) {
            return true;
        }
        if (workerThread.joinable()) {
            workerThread.join();
        }
        {
            std::lock_guard<std::mutex> lock(startMutex);
            startFinished = false;
            startSucceeded = false;
        }

        workerThread = std::thread([this]() {
            threadMain();
        });

        std::unique_lock<std::mutex> lock(startMutex);
        const bool signaled = startCv.wait_for(lock, std::chrono::seconds(2), [this]() {
            return startFinished;
        });
        if (!signaled || !startSucceeded) {
            lock.unlock();
            shutdown();
            return false;
        }
        return true;
    }
    static ATOM registerWindowClass()
    {
        static std::once_flag once;
        static ATOM atom = 0;
        std::call_once(once, []() {
            WNDCLASSEXW wc{};
            wc.cbSize = sizeof(wc);
            wc.lpfnWndProc = &Worker::windowProc;
            wc.hInstance = GetModuleHandleW(nullptr);
            wc.lpszClassName = kRawInputServiceWindowClass;
            atom = RegisterClassExW(&wc);
        });
        return atom;
    }

    static LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        Worker *worker = nullptr;
        if (message == WM_NCCREATE) {
            auto *createStruct = reinterpret_cast<CREATESTRUCTW *>(lParam);
            worker = static_cast<Worker *>(createStruct ? createStruct->lpCreateParams : nullptr);
            SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(worker));
        } else {
            worker = reinterpret_cast<Worker *>(GetWindowLongPtrW(window, GWLP_USERDATA));
        }
        return worker
            ? worker->handleWindowMessage(window, message, wParam, lParam)
            : DefWindowProcW(window, message, wParam, lParam);
    }

    LRESULT handleWindowMessage(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
    {
        Q_UNUSED(wParam);
        if (message == WM_INPUT) {
            handleRawInput(reinterpret_cast<HRAWINPUT>(lParam));
            return 0;
        }
        if (message == kRawInputServiceEnableMessage) {
            const bool ok = registerRawMouseInputForWindow(window, true);
            active.store(ok, std::memory_order_release);
            finishControlCommand(wParam, ok);
            return 0;
        }
        if (message == kRawInputServiceDisableMessage) {
            const bool ok = registerRawMouseInputForWindow(nullptr, false);
            active.store(false, std::memory_order_release);
            finishControlCommand(wParam, ok);
            return 0;
        }
        if (message == kRawInputServiceShutdownMessage) {
            DestroyWindow(window);
            return 0;
        }
        if (message == WM_DESTROY) {
            registerRawMouseInputForWindow(nullptr, false);
            hwnd.store(nullptr, std::memory_order_release);
            active.store(false, std::memory_order_release);
            running.store(false, std::memory_order_release);
            PostQuitMessage(0);
            return 0;
        }
        return DefWindowProcW(window, message, wParam, lParam);
    }

    void threadMain()
    {
        threadId.store(GetCurrentThreadId(), std::memory_order_release);

        bool ok = false;
        if (registerWindowClass() != 0) {
            HWND window = CreateWindowExW(0,
                                          kRawInputServiceWindowClass,
                                          L"",
                                          0,
                                          0,
                                          0,
                                          0,
                                          0,
                                          HWND_MESSAGE,
                                          nullptr,
                                          GetModuleHandleW(nullptr),
                                          this);
            if (window) {
                hwnd.store(window, std::memory_order_release);
                running.store(true, std::memory_order_release);
                ok = true;
            }
        }

        {
            std::lock_guard<std::mutex> lock(startMutex);
            startSucceeded = ok;
            startFinished = true;
        }
        startCv.notify_all();

        if (!ok) {
            threadId.store(0, std::memory_order_release);
            return;
        }

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }

        HWND window = hwnd.exchange(nullptr, std::memory_order_acq_rel);
        if (window) {
            registerRawMouseInputForWindow(nullptr, false);
            DestroyWindow(window);
        }
        running.store(false, std::memory_order_release);
        threadId.store(0, std::memory_order_release);
    }

    void handleRawInput(HRAWINPUT input)
    {
        UINT size = 0;
        if (GetRawInputData(input, RID_INPUT, nullptr, &size, sizeof(RAWINPUTHEADER)) != 0
            || size < sizeof(RAWINPUTHEADER)) {
            return;
        }

        QByteArray rawData(static_cast<int>(size), 0);
        if (GetRawInputData(input, RID_INPUT, rawData.data(), &size, sizeof(RAWINPUTHEADER)) != size) {
            return;
        }

        const RAWINPUT *raw = reinterpret_cast<const RAWINPUT *>(rawData.constData());
        if (!active.load(std::memory_order_acquire)
            || raw->header.dwType != RIM_TYPEMOUSE
            || (raw->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)
            || (raw->data.mouse.lLastX == 0 && raw->data.mouse.lLastY == 0)) {
            return;
        }

        DeltaSink sinkCopy;
        {
            std::lock_guard<std::mutex> lock(sinkMutex);
            sinkCopy = sink;
        }
        if (sinkCopy) {
            sinkCopy(QPointF(raw->data.mouse.lLastX, raw->data.mouse.lLastY));
        }
    }

private:
    std::thread workerThread;
    std::atomic_bool running{false};
    std::atomic_bool active{false};
    std::atomic<HWND> hwnd{nullptr};
    std::atomic<DWORD> threadId{0};
    std::mutex sinkMutex;
    DeltaSink sink;
    std::mutex startMutex;
    std::condition_variable startCv;
    bool startFinished = false;
    bool startSucceeded = false;
    std::mutex commandMutex;
    std::condition_variable commandCv;
    int commandId = 0;
    int commandDoneId = 0;
    bool commandResult = false;
};

#else

struct RawInputService::Worker
{
    void setDeltaSink(DeltaSink sink) { Q_UNUSED(sink); }
    bool start() { return false; }
    void stop() {}
    bool isRunning() const { return false; }
};

#endif

RawInputService::RawInputService()
    : m_worker(new Worker())
{
}

RawInputService::~RawInputService()
{
    stop();
}

void RawInputService::setDeltaSink(DeltaSink sink)
{
    m_worker->setDeltaSink(std::move(sink));
}

bool RawInputService::start()
{
    return m_worker->start();
}

void RawInputService::stop()
{
    m_worker->stop();
}

bool RawInputService::isRunning() const
{
    return m_worker->isRunning();
}
