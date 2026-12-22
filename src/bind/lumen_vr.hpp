// CaretakerVR -- live UE 5.8.2 dual-eye Lumen VR CVar optimizer (binding layer).
//
// Shrinks per-eye screen/radiance probe grids and enables GI-ray reuse for
// reflections strictly while VR (or Virtual HMD) is active. Snapshots stock
// flatscreen CVar values before writing and restores them automatically on
// pull-to-flat, hot-reload, or shutdown.
#pragma once

#include <map>
#include <string>

#include "core/module.hpp"
#include "rig/lumen_vr.hpp"

namespace cvr {

class UevrHost;

class LumenVrModule final : public Module {
public:
    LumenVrModule(UevrHost& host, rig::LumenVrConfig cfg);
    const char* name() const noexcept override { return "LumenVR"; }
    bool init() override;
    void tick(float dt) override;
    void reset() override;

    rig::LumenVrConfig live_config() const { return cfg_; }
    void apply_live_config(const rig::LumenVrConfig& cfg);

    bool is_applied() const { return applied_; }
    int  applied_count() const { return applied_count_; }
    int  missing_count() const { return missing_count_; }

    // Must be called on the game thread (reads live values from FConsoleManager).
    std::string live_readback_json() const;

private:
    struct SavedCvar {
        std::string  name;
        std::wstring wname;
        bool  is_float{false};
        int   orig_i{0};
        float orig_f{0.0f};
        bool  saved{false};
    };

    void apply_vr_cvars();
    void restore_stock_cvars();

    UevrHost& host_;
    rig::LumenVrConfig cfg_;
    std::map<std::string, SavedCvar> saved_;
    bool applied_{false};
    bool dirty_{false};
    int  applied_count_{0};
    int  missing_count_{0};
};

} // namespace cvr
