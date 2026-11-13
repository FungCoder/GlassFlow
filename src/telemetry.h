#pragma once
#include "model.h"
#include <memory>

namespace gf {
class Telemetry {
public:
    Telemetry();
    ~Telemetry();
    Telemetry(const Telemetry&) = delete;
    Telemetry& operator=(const Telemetry&) = delete;
    void start(uint64_t adapter);
    void stop();
    void selectAdapter(uint64_t adapter);
    Snapshot snapshot() const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
}
