// CaretakerVR -- module lifecycle and fault isolation.
//
// Every feature is a Module. The Registry owns them and calls them from the
// game thread only. Each init/tick/reset invocation is wrapped in try/catch:
// one misbehaving subsystem is logged and (after repeated failures) disabled,
// it can never take down the game or its siblings.
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace cvr {

class Module {
public:
    virtual ~Module() = default;

    // Stable identifier for logs and diagnostics. Must not throw.
    virtual const char* name() const noexcept = 0;

    // Called once by Registry::init_all(). Return false to mark the module
    // degraded; it stays disabled until explicitly re-enabled.
    virtual bool init() { return true; }

    // Called every engine tick while enabled. Must be cheap and must not block.
    virtual void tick(float delta_seconds) { (void)delta_seconds; }

    // Called on device reset / level change: drop cached engine state here.
    virtual void reset() {}

    bool enabled() const noexcept { return enabled_; }
    void set_enabled(bool value) noexcept { enabled_ = value; }

private:
    bool enabled_{true};
};

// Owns modules and isolates their failures. The instance is a leaked singleton
// so it stays valid through DLL_PROCESS_DETACH, mirroring the logger.
class Registry {
public:
    static Registry& instance() noexcept;

    // Takes ownership. Returns the raw pointer (nullptr if allocation failed).
    Module* add(std::unique_ptr<Module> module) noexcept;

    // Calls init() on every module in registration order, under try/catch.
    // Returns true when every module initialised cleanly.
    bool init_all() noexcept;

    // One frame: ticks every enabled module, catching per module.
    void safe_tick(float delta_seconds) noexcept;

    // Calls reset() on every module, catching per module.
    void reset_all() noexcept;

    // Destroys all modules. Not called during normal shutdown on purpose.
    void clear() noexcept;

    std::size_t size() const noexcept;
    Module* find(const char* name) const noexcept;
    std::vector<std::string> module_names() const noexcept;

    std::uint64_t tick_count() const noexcept;
    bool initialized() const noexcept;

    // Consecutive failures before a module is auto-disabled.
    static constexpr unsigned kMaxConsecutiveFailures = 3;

private:
    Registry() = default;
    ~Registry() = default;
    Registry(const Registry&) = delete;
    Registry& operator=(const Registry&) = delete;

    struct Entry {
        std::unique_ptr<Module> module;
        unsigned consecutive_failures{0};
        bool init_failed{false};
        std::uint64_t ticks{0};
    };

    void on_failure(Entry& entry, const char* what) noexcept;

    mutable std::recursive_mutex mutex_;
    std::vector<std::unique_ptr<Entry>> entries_;
    std::uint64_t ticks_{0};
    bool initialized_{false};
};

// Convenience wrapper so the plugin entry point does not have to name the
// singleton: cvr::safe_tick(dt).
void safe_tick(float delta_seconds) noexcept;

} // namespace cvr
