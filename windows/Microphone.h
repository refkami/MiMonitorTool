#pragma once
#include <atomic>
#include <string>
#include <thread>
#include <mutex>

namespace MonitorMic {
    bool Enable(std::wstring const& hostPort, std::wstring const& code);
    void Disable();
    void PowerChanged(bool sleeping);
    bool Enabled();
    std::wstring Status();
    std::wstring Diagnostic(bool online);

    class Probe {
        std::atomic<bool> cancelled{false}, active{false};
        std::mutex lock;
        std::wstring result;
        std::thread worker;
        void Set(std::wstring value);
        void RecordAndPlay();
        void Run(std::wstring address, std::wstring code);
    public:
        void Listen();
        void Start(std::wstring address, std::wstring code);
        void Cancel();
        std::wstring Status();
        ~Probe();
    };

    class Receiver {
        std::atomic<bool> stop{false};
        std::thread worker;
        void Run();
    public:
        Receiver();
        ~Receiver();
        Receiver(Receiver const&) = delete;
        Receiver& operator=(Receiver const&) = delete;
    };
}
