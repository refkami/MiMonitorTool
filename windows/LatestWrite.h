#pragma once
#include <cstdint>
#include <optional>

// Owned exclusively by the tray thread. A slow device gets the first value
// and the most recent pending value, never a backlog of intermediate writes.
class LatestWrite {
public:
    struct Job { int value; uint64_t id; };
    std::optional<Job> Submit(int value) {
        if (active) {
            if (value == active->value) pending.reset();
            else pending=value;
            return {};
        }
        active=Job{value,++serial};
        return active;
    }
    bool Current(Job job) const { return active && active->id==job.id && !pending; }
    std::optional<Job> Finish(Job job) {
        if (!active || job.id!=active->id) return {};
        active.reset();
        if (!pending) return {};
        auto next=*pending;
        pending.reset();
        return Submit(next);
    }
    void Reset(){active.reset();pending.reset();}
    bool Busy() const {return active.has_value();}
private:
    uint64_t serial=0;
    std::optional<Job> active;
    std::optional<int> pending;
};
