// CaretakerVR -- module registry implementation.
#include "core/module.hpp"

#include "core/log.hpp"
#include "core/seh.hpp"

#include <cstdio>
#include <exception>
#include <utility>

namespace cvr {

Registry& Registry::instance() noexcept {
    // Intentionally leaked: modules must remain callable during shutdown.
    static Registry* singleton = new Registry();
    return *singleton;
}

Module* Registry::add(std::unique_ptr<Module> module) noexcept {
    try {
        if (!module) {
            return nullptr;
        }
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        auto entry = std::make_unique<Entry>();
        entry->module = std::move(module);
        Module* raw = entry->module.get();
        entries_.push_back(std::move(entry));
        log::debug("Registry: registered module '%s' (%zu total)", raw->name(), entries_.size());
        return raw;
    } catch (const std::exception& e) {
        log::error("Registry: failed to register module: %s", e.what());
        return nullptr;
    } catch (...) {
        log::error("Registry: failed to register module (unknown exception)");
        return nullptr;
    }
}

bool Registry::init_all() noexcept {
    bool all_ok = true;
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        for (auto& entry : entries_) {
            if (!entry || !entry->module) {
                continue;
            }
            Module* module = entry->module.get();
            std::uint32_t seh_code = 0;
            bool ok = false;
            bool threw = false;
            const bool no_seh = seh::call([&] {
                try {
                    ok = module->init();
                } catch (const std::exception& e) {
                    threw = true;
                    log::error("Registry: '%s' threw in init(): %s", module->name(), e.what());
                } catch (...) {
                    threw = true;
                    log::error("Registry: '%s' threw an unknown exception in init()", module->name());
                }
            }, &seh_code);

            if (!no_seh) {
                all_ok = false;
                entry->init_failed = true;
                module->set_enabled(false);
                log::error("Registry: '%s' hit SEH fault 0x%08X in init() and was disabled",
                           module->name(), static_cast<unsigned>(seh_code));
            } else if (threw) {
                all_ok = false;
                entry->init_failed = true;
                module->set_enabled(false);
            } else {
                entry->init_failed = !ok;
                if (ok) {
                    log::info("Registry: '%s' initialised", module->name());
                } else {
                    all_ok = false;
                    module->set_enabled(false);
                    log::warn("Registry: '%s' failed init() and was disabled", module->name());
                }
            }
        }
        initialized_ = true;
    } catch (...) {
        all_ok = false;
    }
    return all_ok;
}

void Registry::safe_tick(float delta_seconds) noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        ++ticks_;
        for (auto& entry : entries_) {
            if (!entry || !entry->module || !entry->module->enabled()) {
                continue;
            }
            std::uint32_t seh_code = 0;
            bool ok = false;
            std::string err;
            const bool no_seh = seh::call([&] {
                try {
                    entry->module->tick(delta_seconds);
                    ok = true;
                } catch (const std::exception& e) {
                    err = e.what();
                } catch (...) {
                    err = "unknown exception";
                }
            }, &seh_code);

            if (!no_seh) {
                char buf[48];
                std::snprintf(buf, sizeof(buf), "SEH fault 0x%08X", static_cast<unsigned>(seh_code));
                on_failure(*entry, buf);
            } else if (!ok) {
                on_failure(*entry, err.c_str());
            } else {
                entry->consecutive_failures = 0;
                ++entry->ticks;
            }
        }
    } catch (...) {
        // The registry itself must never propagate into the engine callback.
    }
}

void Registry::reset_all() noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        for (auto& entry : entries_) {
            if (!entry || !entry->module) {
                continue;
            }
            Module* module = entry->module.get();
            std::uint32_t seh_code = 0;
            const bool no_seh = seh::call([&] {
                try {
                    module->reset();
                    entry->consecutive_failures = 0;
                    log::debug("Registry: '%s' reset", module->name());
                } catch (const std::exception& e) {
                    log::warn("Registry: '%s' threw in reset(): %s", module->name(), e.what());
                } catch (...) {
                    log::warn("Registry: '%s' threw an unknown exception in reset()", module->name());
                }
            }, &seh_code);
            if (!no_seh) {
                log::error("Registry: '%s' hit SEH fault 0x%08X in reset()",
                           module->name(), static_cast<unsigned>(seh_code));
            }
        }
    } catch (...) {
    }
}

void Registry::clear() noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        entries_.clear();
        initialized_ = false;
        log::debug("Registry: cleared");
    } catch (...) {
    }
}

std::size_t Registry::size() const noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return entries_.size();
    } catch (...) {
        return 0;
    }
}

Module* Registry::find(const char* name) const noexcept {
    if (name == nullptr) {
        return nullptr;
    }
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        for (const auto& entry : entries_) {
            if (entry && entry->module) {
                const char* candidate = entry->module->name();
                if (candidate != nullptr && std::string(candidate) == name) {
                    return entry->module.get();
                }
            }
        }
    } catch (...) {
    }
    return nullptr;
}

std::vector<std::string> Registry::module_names() const noexcept {
    std::vector<std::string> names;
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        names.reserve(entries_.size());
        for (const auto& entry : entries_) {
            if (entry && entry->module) {
                const char* candidate = entry->module->name();
                names.emplace_back(candidate != nullptr ? candidate : "<unnamed>");
            }
        }
    } catch (...) {
        names.clear();
    }
    return names;
}

std::uint64_t Registry::tick_count() const noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return ticks_;
    } catch (...) {
        return 0;
    }
}

bool Registry::initialized() const noexcept {
    try {
        std::lock_guard<std::recursive_mutex> lock(mutex_);
        return initialized_;
    } catch (...) {
        return false;
    }
}

void Registry::on_failure(Entry& entry, const char* what) noexcept {
    try {
        ++entry.consecutive_failures;
        const char* name = entry.module ? entry.module->name() : "<null>";
        log::error("Registry: '%s' threw during tick (%u consecutive): %s",
                   name != nullptr ? name : "<unnamed>",
                   entry.consecutive_failures,
                   what != nullptr ? what : "unknown");

        if (entry.consecutive_failures >= kMaxConsecutiveFailures && entry.module) {
            entry.module->set_enabled(false);
            log::error("Registry: '%s' disabled after %u consecutive tick failures; other modules continue",
                       name != nullptr ? name : "<unnamed>",
                       entry.consecutive_failures);
        }
    } catch (...) {
    }
}

void safe_tick(float delta_seconds) noexcept {
    Registry::instance().safe_tick(delta_seconds);
}

} // namespace cvr
