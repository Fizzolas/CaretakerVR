// CaretakerVR -- localhost-only live telemetry & tuning HTTP/JSON server.
//
// Listens on 127.0.0.1:17835 (loopback only). All UObject reads and config
// mutations stay strictly on the game thread via a snapshot + command queue.
//
// Endpoints:
//   GET  /status     -> live JSON snapshot (telemetry, tuning, recent log)
//   POST /config     -> apply key=value tuning live & save CaretakerVR.ini
//   POST /toggle_ik  -> toggle PoseableIk arms on/off
//   POST /probe      -> trigger live Probe + UE 5.8 SDK dump
//   POST /reload     -> request hot-reload of CaretakerVR_Core.dll
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/module.hpp"

namespace cvr {

class ArmsModule;
class Config;
class InteractionModule;
class LumenVrModule;
class ProbeModule;
class SdkDumpModule;
class UevrHost;
class VrActionBridge;

class TelemetryModule final : public Module {
public:
    TelemetryModule(UevrHost& host, ArmsModule& arms, InteractionModule& interact,
                    LumenVrModule& lumen_vr, ProbeModule& probe, SdkDumpModule& sdk_dump,
                    VrActionBridge& bridge, Config& config,
                    const char* version, uint16_t port = 17835);
    ~TelemetryModule() override;

    const char* name() const noexcept override { return "Telemetry"; }
    bool init() override;
    void tick(float dt) override;
    void reset() override {}
    void stop();

    bool consume_reload_request() noexcept {
        return reload_requested_.exchange(false, std::memory_order_acq_rel);
    }

private:
    void server_loop();
    void handle_client(uintptr_t client_sock);
    void drain_commands();
    void refresh_snapshot(float dt);
    void apply_config_text(const std::string& body);
    std::string apply_virtual_hmd_text(const std::string& body);
    std::string build_inspect_json() const;

    UevrHost& host_;
    ArmsModule& arms_;
    InteractionModule& interact_;
    LumenVrModule& lumen_vr_;
    ProbeModule& probe_;
    SdkDumpModule& sdk_dump_;
    VrActionBridge& bridge_;
    Config& config_;
    std::string version_;
    uint16_t port_{17835};

    std::atomic<bool> running_{false};
    std::atomic<bool> reload_requested_{false};
    std::thread thread_;

    mutable std::mutex snap_mutex_;
    std::string snapshot_json_{"{}"};

    std::mutex cmd_mutex_;
    std::vector<std::function<void()>> cmds_;

    int frame_accum_{0};
    double dt_accum_{0.0};
    double fps_{0.0};
    bool wsa_started_{false};
};

} // namespace cvr
