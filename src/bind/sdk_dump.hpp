// CaretakerVR -- UE 5.8.2 reflection SDK & enum dumper.
//
// Walks FUObjectArray under SEH and writes CaretakerVR-sdk.txt next to the
// plugin DLL: a sorted, diff-friendly reference of every /Script/Voyage.*
// UClass, UScriptStruct, and UEnum (plus PoseableMeshComponent and
// WidgetInteractionComponent). Re-run after any game update (F6 or HTTP /probe).
#pragma once

#include <atomic>

#include "core/module.hpp"

namespace cvr {

class UevrHost;

class SdkDumpModule final : public Module {
public:
    explicit SdkDumpModule(UevrHost& host) : host_(host) {}
    const char* name() const noexcept override { return "SdkDump"; }
    void tick(float dt) override;
    void trigger_now() noexcept { requested_.store(true, std::memory_order_release); }
    bool run();

private:
    UevrHost& host_;
    unsigned long long done_gen_{0};
    double settle_{0.0};
    bool prev_key_{false};
    std::atomic<bool> requested_{false};
};

} // namespace cvr
