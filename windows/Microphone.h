#pragma once
#include <atomic>
#include <string>
#include <thread>

namespace MonitorMic {
    bool Enable(std::wstring const& hostPort, std::wstring const& code);
    void Disable();
    bool Enabled();
    std::wstring Status();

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
