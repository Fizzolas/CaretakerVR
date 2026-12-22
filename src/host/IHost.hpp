// CaretakerVR plugin — the frozen host contract (S0).
//
// Every engine touch goes through this interface. Pure-logic modules (interaction,
// rig, discovery ranking) must compile and be tested against a mock implementation
// of this, with no UEVR, no Windows headers and no game present.
//
// If a module needs something the engine can give and this interface cannot express
// it, that is a CONTRACT CHANGE: add a method here with a safe default, never reach
// around the interface.
#pragma once

#include "Types.hpp"
#include <string>

namespace cvr {

// Result of asking the engine to attach a component to a tracked hand.
enum class AttachResult { Ok, NotFound, Unsupported, Failed };

class IHost {
public:
    virtual ~IHost() = default;

    // ---------------------------------------------------------------- world
    virtual bool   world_ready() const { return false; }
    // Unreal units -> metres. UE defaults to 100 uu per metre.
    virtual double world_to_metres() const { return 0.01; }

    // ------------------------------------------------------------- tracking
    virtual HandPose hand(Side) const { return {}; }
    virtual HandPose hmd() const { return {}; }
    // Shoulder anchor for the reach envelope. If the engine cannot provide a real
    // one, return hmd position lowered by ~0.25 m; the model tolerates it.
    virtual Vec3     shoulder(Side) const { return {}; }

    // --------------------------------------------------------- pawn/camera
    virtual Vec3 pawn_location() const { return {}; }
    virtual Rot  pawn_rotation() const { return {}; }
    virtual Vec3 camera_location() const { return {}; }

    // ------------------------------------------------------- geometry query
    // Ask the game what is in front of this hand, out to reach_m.
    virtual TraceResult trace_hand(Side, double reach_m) const { return {}; }
    // Is there clear space between the hand and a point (for connect checks)?
    virtual bool        trace_clear(Vec3 from, Vec3 to) const { return true; }

    // ----------------------------------------------------------------- verbs
    // The game's own actions, discovered at runtime. false = not available.
    virtual bool verb_available(Verb) const { return false; }
    virtual bool verb_invoke(Verb, const VerbArgs&) { return false; }

    // ------------------------------------------------------------------- rig
    virtual AttachResult attach_component(Side, const std::string& component_name,
                                          const Vec3& offset_ue, const Rot& rot) {
        return AttachResult::Unsupported;
    }
    virtual bool detach_component(Side) { return false; }
    // Drive a held actor's world transform directly (used when the game has no
    // physics handle). Returns false if the host cannot do it.
    virtual bool set_actor_transform(uint64_t actor_id, const Vec3& pos, const Rot& rot) {
        return false;
    }

    // --------------------------------------------------------------- haptics
    virtual void haptic(Side, double amplitude, double seconds) {}

    // ------------------------------------------------------------------- log
    enum Level { Error = 0, Warn = 1, Info = 2, Debug = 3 };
    virtual void log(Level, const char*) {}
};

} // namespace cvr
