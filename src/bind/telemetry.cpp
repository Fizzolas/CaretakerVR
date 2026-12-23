// CaretakerVR -- localhost-only live telemetry & tuning HTTP/JSON server.
#include "bind/telemetry.hpp"

#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <future>
#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "bind/arms.hpp"
#include "bind/interaction_driver.hpp"
#include "bind/lumen_vr.hpp"
#include "bind/probe.hpp"
#include "bind/sdk_dump.hpp"
#include "bind/ue.hpp"
#include "bind/uevr_host.hpp"
#include "bind/vr_actions.hpp"
#include "core/config.hpp"
#include "core/log.hpp"
#include "rig/ik.hpp"

namespace cvr {

namespace {

std::string json_escape(const std::string& s) {
    std::string out;
    out.reserve(s.size() + 8);
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\r': break;
            case '\n': out += "\\n"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) out += ' ';
                else out.push_back(static_cast<char>(c));
                break;
        }
    }
    return out;
}

std::string trim(std::string s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    return s;
}

bool parse_bool_val(const std::string& v, bool fallback) {
    if (v == "1" || v == "true" || v == "TRUE" || v == "on" || v == "yes") return true;
    if (v == "0" || v == "false" || v == "FALSE" || v == "off" || v == "no") return false;
    return fallback;
}

Vec3 parse_vec3(const std::string& v, Vec3 fallback) {
    Vec3 r;
    if (std::sscanf(v.c_str(), "%lf , %lf , %lf", &r.x, &r.y, &r.z) == 3) return r;
    return fallback;
}

Rot parse_rot3(const std::string& v, Rot fallback) {
    Rot r;
    if (std::sscanf(v.c_str(), "%lf , %lf , %lf", &r.pitch, &r.yaw, &r.roll) == 3) return r;
    return fallback;
}

std::string fmt_vec(const Vec3& v) {
    char b[96];
    std::snprintf(b, sizeof(b), "%.1f,%.1f,%.1f", v.x, v.y, v.z);
    return b;
}

std::string fmt_rot(const Rot& r) {
    char b[96];
    std::snprintf(b, sizeof(b), "%.1f,%.1f,%.1f", r.pitch, r.yaw, r.roll);
    return b;
}

void send_http(SOCKET s, int code, const char* status_text, const char* ctype, const std::string& body) {
    char hdr[256];
    const int n = std::snprintf(
        hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n\r\n",
        code, status_text, ctype, body.size());
    if (n > 0) send(s, hdr, n, 0);
    if (!body.empty()) send(s, body.data(), static_cast<int>(body.size()), 0);
}

} // namespace

TelemetryModule::TelemetryModule(UevrHost& host, ArmsModule& arms, InteractionModule& interact,
                                 LumenVrModule& lumen_vr, ProbeModule& probe, SdkDumpModule& sdk_dump,
                                 VrActionBridge& bridge, Config& config,
                                 const char* version, uint16_t port)
    : host_(host), arms_(arms), interact_(interact), lumen_vr_(lumen_vr),
      probe_(probe), sdk_dump_(sdk_dump), bridge_(bridge), config_(config),
      version_(version ? version : "0.5.1"), port_(port) {}

TelemetryModule::~TelemetryModule() {
    stop();
}

bool TelemetryModule::init() {
    if (running_.load(std::memory_order_acquire)) return true;
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        cvr::log::warn("[telemetry] WSAStartup failed; live dashboard disabled");
        return true; // non-fatal
    }
    wsa_started_ = true;
    running_.store(true, std::memory_order_release);
    thread_ = std::thread([this] { server_loop(); });
    cvr::log::info("[telemetry] listening on http://127.0.0.1:%u/status", static_cast<unsigned>(port_));
    return true;
}

void TelemetryModule::stop() {
    if (running_.exchange(false, std::memory_order_acq_rel)) {
        if (thread_.joinable()) thread_.join();
    }
    if (wsa_started_) {
        WSACleanup();
        wsa_started_ = false;
    }
}

void TelemetryModule::server_loop() {
    SOCKET listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listen_sock == INVALID_SOCKET) {
        cvr::log::warn("[telemetry] socket() failed");
        return;
    }

    int opt = 1;
    setsockopt(listen_sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port_);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (bind(listen_sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == SOCKET_ERROR ||
        listen(listen_sock, 4) == SOCKET_ERROR) {
        cvr::log::warn("[telemetry] could not bind 127.0.0.1:%u (port busy?)", static_cast<unsigned>(port_));
        closesocket(listen_sock);
        return;
    }

    while (running_.load(std::memory_order_acquire)) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(listen_sock, &rfds);
        timeval tv{};
        tv.tv_usec = 50000; // 50 ms responsive shutdown

        const int sel = select(0, &rfds, nullptr, nullptr, &tv);
        if (sel <= 0 || !FD_ISSET(listen_sock, &rfds)) continue;

        SOCKET client = accept(listen_sock, nullptr, nullptr);
        if (client == INVALID_SOCKET) continue;
        DWORD timeout_ms = 200;
        setsockopt(client, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
        setsockopt(client, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
        handle_client(static_cast<uintptr_t>(client));
        closesocket(client);
    }

    closesocket(listen_sock);
}

void TelemetryModule::handle_client(uintptr_t client_sock) {
    SOCKET s = static_cast<SOCKET>(client_sock);
    std::string req;
    req.reserve(2048);
    char chunk[2048];

    // 1. Read until end of HTTP headers (\r\n\r\n).
    std::size_t hdr_end = std::string::npos;
    while (hdr_end == std::string::npos && req.size() < 16384) {
        const int n = recv(s, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        req.append(chunk, static_cast<std::size_t>(n));
        hdr_end = req.find("\r\n\r\n");
    }
    if (req.empty() || hdr_end == std::string::npos) return;

    // 2. Parse Content-Length and finish reading the full body across TCP packets.
    std::size_t content_len = 0;
    {
        const std::string headers = req.substr(0, hdr_end);
        std::istringstream hss(headers);
        std::string hline;
        while (std::getline(hss, hline)) {
            std::string lower_line = hline;
            for (char& c : lower_line) {
                if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
            }
            if (lower_line.rfind("content-length:", 0) == 0) {
                const std::string v = trim(hline.substr(15));
                long parsed = std::strtol(v.c_str(), nullptr, 10);
                if (parsed > 0 && parsed < 65536) content_len = static_cast<std::size_t>(parsed);
            }
        }
    }
    const std::size_t body_start = hdr_end + 4;
    while (req.size() - body_start < content_len && req.size() < 65536) {
        const int n = recv(s, chunk, sizeof(chunk), 0);
        if (n <= 0) break;
        req.append(chunk, static_cast<std::size_t>(n));
    }

    const auto sp1 = req.find(' ');
    const auto sp2 = sp1 != std::string::npos ? req.find(' ', sp1 + 1) : std::string::npos;
    if (sp1 == std::string::npos || sp2 == std::string::npos) {
        send_http(s, 400, "Bad Request", "application/json", "{\"error\":\"bad request\"}");
        shutdown(s, SD_SEND);
        return;
    }
    const std::string method = req.substr(0, sp1);
    const std::string path = req.substr(sp1 + 1, sp2 - sp1 - 1);
    const std::string body = req.substr(body_start, std::min(content_len > 0 ? content_len : req.size() - body_start, req.size() - body_start));

    if (method == "GET" && (path == "/status" || path == "/")) {
        std::string snap;
        {
            std::lock_guard<std::mutex> lock(snap_mutex_);
            snap = snapshot_json_;
        }
        send_http(s, 200, "OK", "application/json", snap);
        shutdown(s, SD_SEND);
        return;
    }
    if (method == "POST" && path == "/config") {
        std::lock_guard<std::mutex> lock(cmd_mutex_);
        cmds_.push_back([this, body] { apply_config_text(body); });
        send_http(s, 200, "OK", "application/json", "{\"ok\":true}");
        shutdown(s, SD_SEND);
        return;
    }
    if (method == "POST" && path == "/toggle_ik") {
        std::lock_guard<std::mutex> lock(cmd_mutex_);
        cmds_.push_back([this] { arms_.toggle_poseable_ik(); });
        send_http(s, 200, "OK", "application/json", "{\"ok\":true}");
        shutdown(s, SD_SEND);
        return;
    }
    if (method == "POST" && path == "/probe") {
        std::lock_guard<std::mutex> lock(cmd_mutex_);
        cmds_.push_back([this] {
            probe_.run();
            sdk_dump_.trigger_now();
        });
        send_http(s, 200, "OK", "application/json", "{\"ok\":true}");
        shutdown(s, SD_SEND);
        return;
    }
    if (method == "POST" && path == "/reload") {
        reload_requested_.store(true, std::memory_order_release);
        send_http(s, 200, "OK", "application/json", "{\"ok\":true,\"reloading\":true}");
        shutdown(s, SD_SEND);
        return;
    }
    if (method == "POST" && path == "/virtual_hmd") {
        auto prom = std::make_shared<std::promise<std::string>>();
        auto fut = prom->get_future();
        {
            std::lock_guard<std::mutex> lock(cmd_mutex_);
            cmds_.push_back([this, body, prom] { prom->set_value(apply_virtual_hmd_text(body)); });
        }
        if (fut.wait_for(std::chrono::milliseconds(600)) == std::future_status::ready) {
            send_http(s, 200, "OK", "application/json", fut.get());
        } else {
            send_http(s, 503, "Service Unavailable", "application/json", "{\"error\":\"game thread timeout\"}");
        }
        shutdown(s, SD_SEND);
        return;
    }
    if ((method == "POST" || method == "GET") && path == "/inspect") {
        auto prom = std::make_shared<std::promise<std::string>>();
        auto fut = prom->get_future();
        {
            std::lock_guard<std::mutex> lock(cmd_mutex_);
            cmds_.push_back([this, prom] { prom->set_value(build_inspect_json()); });
        }
        if (fut.wait_for(std::chrono::milliseconds(600)) == std::future_status::ready) {
            send_http(s, 200, "OK", "application/json", fut.get());
        } else {
            send_http(s, 503, "Service Unavailable", "application/json", "{\"error\":\"game thread timeout\"}");
        }
        shutdown(s, SD_SEND);
        return;
    }
    send_http(s, 404, "Not Found", "application/json", "{\"error\":\"not found\"}");
    shutdown(s, SD_SEND);
}

void TelemetryModule::apply_config_text(const std::string& body) {
    ArmsConfig ac = arms_.live_config();
    InteractionConfig ic = interact_.live_config();
    VrCameraConfig vc = host_.vr_camera_cfg();
    rig::LumenVrConfig lc = lumen_vr_.live_config();
    bool lumen_changed = false;

    std::vector<std::pair<std::string, std::string>> kvs;
    bool has_sim_override = false;
    bool has_explicit_persist = false;
    bool explicit_persist = true;

    std::istringstream iss(body);
    std::string line;
    while (std::getline(iss, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq));
        const std::string v = trim(line.substr(eq + 1));
        if (k == "sim_override") has_sim_override = true;
        if (k == "persist") {
            has_explicit_persist = true;
            explicit_persist = parse_bool_val(v, true);
        }
        kvs.emplace_back(k, v);
    }

    const bool persist = has_explicit_persist ? explicit_persist : !has_sim_override;
    bool changed = false;

    for (const auto& kv : kvs) {
        const std::string& k = kv.first;
        const std::string& v = kv.second;

        if (k == "arms_mode") {
            if (v == "poseable") ac.mode = ArmsMode::PoseableIk;
            else if (v == "ik") ac.mode = ArmsMode::Ik;
            else if (v == "follow") ac.mode = ArmsMode::Follow;
            else if (v == "off") ac.mode = ArmsMode::Off;
            else ac.mode = ArmsMode::Auto;
            if (persist) config_.set_string("arms", "mode", v);
            changed = true;
        } else if (k == "left_rot_offset_deg") {
            ac.rot_offset[0] = parse_rot3(v, ac.rot_offset[0]);
            if (persist) config_.set_string("arms", "left_rot_offset_deg", fmt_rot(ac.rot_offset[0]));
            changed = true;
        } else if (k == "right_rot_offset_deg") {
            ac.rot_offset[1] = parse_rot3(v, ac.rot_offset[1]);
            if (persist) config_.set_string("arms", "right_rot_offset_deg", fmt_rot(ac.rot_offset[1]));
            changed = true;
        } else if (k == "left_offset_cm") {
            ac.offset[0] = parse_vec3(v, ac.offset[0]);
            if (persist) config_.set_string("arms", "left_offset_cm", fmt_vec(ac.offset[0]));
            changed = true;
        } else if (k == "right_offset_cm") {
            ac.offset[1] = parse_vec3(v, ac.offset[1]);
            if (persist) config_.set_string("arms", "right_offset_cm", fmt_vec(ac.offset[1]));
            changed = true;
        } else if (k == "reach_m") {
            double rm = ic.reach_m;
            if (std::sscanf(v.c_str(), "%lf", &rm) == 1 && rm >= 0.4 && rm <= 5.0) {
                ic.reach_m = rm;
                char buf[32];
                std::snprintf(buf, sizeof(buf), "%.2f", rm);
                if (persist) config_.set_string("interaction", "reach_m", buf);
                changed = true;
            }
        } else if (k == "show_hand_ray") {
            ic.show_hand_ray = parse_bool_val(v, ic.show_hand_ray);
            if (persist) config_.set_string("interaction", "show_hand_ray", ic.show_hand_ray ? "true" : "false");
            changed = true;
        } else if (k == "remap_actions") {
            ic.remap_actions = parse_bool_val(v, ic.remap_actions);
            if (persist) config_.set_string("vr_input", "remap_actions", ic.remap_actions ? "true" : "false");
            changed = true;
        } else if (k == "left_handed") {
            ic.left_handed = parse_bool_val(v, ic.left_handed);
            if (persist) config_.set_string("vr_input", "left_handed", ic.left_handed ? "true" : "false");
            changed = true;
        } else if (k == "diegetic_slots") {
            ic.diegetic_slots = parse_bool_val(v, ic.diegetic_slots);
            if (persist) config_.set_string("vr_input", "diegetic_slots", ic.diegetic_slots ? "true" : "false");
            changed = true;
        } else if (k == "shift_chords") {
            ic.shift_chords = parse_bool_val(v, ic.shift_chords);
            if (persist) config_.set_string("vr_input", "shift_chords", ic.shift_chords ? "true" : "false");
            changed = true;
        } else if (k == "physical_gestures") {
            ic.physical_gestures = parse_bool_val(v, ic.physical_gestures);
            if (persist) config_.set_string("vr_input", "physical_gestures", ic.physical_gestures ? "true" : "false");
            changed = true;
        } else if (k == "physical_ads") {
            ic.physical_ads = parse_bool_val(v, ic.physical_ads);
            if (persist) config_.set_string("vr_input", "physical_ads", ic.physical_ads ? "true" : "false");
            changed = true;
        } else if (k == "hand_aim_placement") {
            ic.hand_aim_placement = parse_bool_val(v, ic.hand_aim_placement);
            if (persist) config_.set_string("vr_input", "hand_aim_placement", ic.hand_aim_placement ? "true" : "false");
            changed = true;
        } else if (k == "decouple_hand_from_camera") {
            vc.decouple_hand_from_camera = parse_bool_val(v, vc.decouple_hand_from_camera);
            if (persist) config_.set_string("vr_camera", "decouple_hand_from_camera", vc.decouple_hand_from_camera ? "true" : "false");
            changed = true;
        } else if (k == "lock_right_stick_pitch") {
            vc.lock_right_stick_pitch = parse_bool_val(v, vc.lock_right_stick_pitch);
            if (persist) config_.set_string("vr_camera", "lock_right_stick_pitch", vc.lock_right_stick_pitch ? "true" : "false");
            changed = true;
        } else if (k == "lumen_preset") {
            lc = rig::lumen_preset_config(rig::parse_lumen_preset(v));
            if (persist) {
                config_.set_string("vr_lumen", "preset", rig::to_string(lc.preset));
                config_.set_string("vr_lumen", "enabled", lc.enabled ? "true" : "false");
                config_.set_string("vr_lumen", "screen_probe_downsample", std::to_string(lc.screen_probe_downsample));
                config_.set_string("vr_lumen", "radiance_cache_grid_res", std::to_string(lc.radiance_cache_grid_res));
                config_.set_string("vr_lumen", "radiance_cache_probe_res", std::to_string(lc.radiance_cache_probe_res));
                config_.set_string("vr_lumen", "reuse_gi_for_reflections", lc.reuse_gi_for_reflections ? "true" : "false");
                char rbuf[32];
                std::snprintf(rbuf, sizeof(rbuf), "%.2f", lc.refl_max_roughness_clamp);
                config_.set_string("vr_lumen", "refl_max_roughness_clamp", rbuf);
            }
            lumen_changed = true;
            changed = true;
        } else if (k == "lumen_enabled") {
            lc.enabled = parse_bool_val(v, lc.enabled);
            if (persist) config_.set_string("vr_lumen", "enabled", lc.enabled ? "true" : "false");
            lumen_changed = true;
            changed = true;
        } else if (k == "lumen_probe_downsample") {
            int iv = lc.screen_probe_downsample;
            if (std::sscanf(v.c_str(), "%d", &iv) == 1) {
                lc.screen_probe_downsample = iv;
                if (persist) config_.set_string("vr_lumen", "screen_probe_downsample", std::to_string(rig::sanitize_lumen_config(lc).screen_probe_downsample));
                lumen_changed = true;
                changed = true;
            }
        } else if (k == "lumen_radiance_grid") {
            int iv = lc.radiance_cache_grid_res;
            if (std::sscanf(v.c_str(), "%d", &iv) == 1) {
                lc.radiance_cache_grid_res = iv;
                if (persist) config_.set_string("vr_lumen", "radiance_cache_grid_res", std::to_string(rig::sanitize_lumen_config(lc).radiance_cache_grid_res));
                lumen_changed = true;
                changed = true;
            }
        } else if (k == "lumen_radiance_probe") {
            int iv = lc.radiance_cache_probe_res;
            if (std::sscanf(v.c_str(), "%d", &iv) == 1) {
                lc.radiance_cache_probe_res = iv;
                if (persist) config_.set_string("vr_lumen", "radiance_cache_probe_res", std::to_string(rig::sanitize_lumen_config(lc).radiance_cache_probe_res));
                lumen_changed = true;
                changed = true;
            }
        } else if (k == "lumen_refl_max_roughness") {
            double dv = lc.refl_max_roughness_clamp;
            if (std::sscanf(v.c_str(), "%lf", &dv) == 1) {
                lc.refl_max_roughness_clamp = dv;
                if (persist) {
                    char rbuf[32];
                    std::snprintf(rbuf, sizeof(rbuf), "%.2f", rig::sanitize_lumen_config(lc).refl_max_roughness_clamp);
                    config_.set_string("vr_lumen", "refl_max_roughness_clamp", rbuf);
                }
                lumen_changed = true;
                changed = true;
            }
        } else if (k == "lumen_reuse_gi_reflections") {
            lc.reuse_gi_for_reflections = parse_bool_val(v, lc.reuse_gi_for_reflections);
            if (persist) config_.set_string("vr_lumen", "reuse_gi_for_reflections", lc.reuse_gi_for_reflections ? "true" : "false");
            lumen_changed = true;
            changed = true;
        } else if (k == "sim_override") {
            // Runtime-only diagnostic hook; NEVER saved to CaretakerVR.ini.
            const bool on = parse_bool_val(v, host_.sim_override());
            host_.set_sim_override(on);
            cvr::log::info("[telemetry] runtime sim_override=%s (not persisted)", on ? "true" : "false");
        }
    }

    if (changed) {
        arms_.apply_live_config(ac);
        interact_.apply_live_config(ic);
        host_.set_vr_camera_cfg(vc);
        if (lumen_changed) lumen_vr_.apply_live_config(lc);
        if (persist) {
            config_.save();
            cvr::log::info("[telemetry] applied live config update & saved CaretakerVR.ini");
        } else {
            cvr::log::info("[telemetry] applied transient live config update (persist=false)");
        }
    }
}

std::string TelemetryModule::apply_virtual_hmd_text(const std::string& body) {
    rig::VirtualHmdConfig cfg = host_.virtual_hmd();
    std::istringstream iss(body);
    std::string line;
    while (std::getline(iss, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(line.substr(0, eq));
        const std::string v = trim(line.substr(eq + 1));

        if (k == "active") cfg.active = parse_bool_val(v, cfg.active);
        else if (k == "preset") cfg.preset = rig::parse_virtual_preset(v);
        else if (k == "head_yaw_deg") {
            double d = cfg.head_yaw_offset_deg;
            if (std::sscanf(v.c_str(), "%lf", &d) == 1) cfg.head_yaw_offset_deg = d;
        } else if (k == "head_pitch_deg") {
            double d = cfg.head_pitch_offset_deg;
            if (std::sscanf(v.c_str(), "%lf", &d) == 1) cfg.head_pitch_offset_deg = d;
        } else if (k == "l_grip") cfg.buttons.grip[0] = parse_bool_val(v, cfg.buttons.grip[0]);
        else if (k == "r_grip") cfg.buttons.grip[1] = parse_bool_val(v, cfg.buttons.grip[1]);
        else if (k == "l_trigger") cfg.buttons.trigger[0] = parse_bool_val(v, cfg.buttons.trigger[0]);
        else if (k == "r_trigger") cfg.buttons.trigger[1] = parse_bool_val(v, cfg.buttons.trigger[1]);
        else if (k == "l_a") cfg.buttons.a[0] = parse_bool_val(v, cfg.buttons.a[0]);
        else if (k == "r_a") cfg.buttons.a[1] = parse_bool_val(v, cfg.buttons.a[1]);
        else if (k == "l_b") cfg.buttons.b[0] = parse_bool_val(v, cfg.buttons.b[0]);
        else if (k == "r_b") cfg.buttons.b[1] = parse_bool_val(v, cfg.buttons.b[1]);
        else if (k == "l_stick_click") cfg.buttons.stick_click[0] = parse_bool_val(v, cfg.buttons.stick_click[0]);
        else if (k == "r_stick_click") cfg.buttons.stick_click[1] = parse_bool_val(v, cfg.buttons.stick_click[1]);
        else if (k == "l_stick_x") { double d = 0.0; if (std::sscanf(v.c_str(), "%lf", &d) == 1) cfg.buttons.stick_x[0] = d; }
        else if (k == "l_stick_y") { double d = 0.0; if (std::sscanf(v.c_str(), "%lf", &d) == 1) cfg.buttons.stick_y[0] = d; }
        else if (k == "r_stick_x") { double d = 0.0; if (std::sscanf(v.c_str(), "%lf", &d) == 1) cfg.buttons.stick_x[1] = d; }
        else if (k == "r_stick_y") { double d = 0.0; if (std::sscanf(v.c_str(), "%lf", &d) == 1) cfg.buttons.stick_y[1] = d; }
    }
    host_.set_virtual_hmd(cfg);
    char buf[160];
    std::snprintf(buf, sizeof(buf), "{\"ok\":true,\"active\":%s,\"preset\":\"%s\"}",
                  cfg.active ? "true" : "false", rig::to_string(cfg.preset));
    return buf;
}

std::string TelemetryModule::build_inspect_json() const {
    const double reach_m = interact_.live_config().reach_m;
    const HandPose hmd = host_.hmd();

    auto hand_json = [&](Side s) -> std::string {
        const HandPose hp = host_.hand(s);
        const TraceResult tr = host_.trace_hand(s, reach_m);
        ue::UObject* hit_comp = host_.last_hit_component(s);
        auto* hit_actor = tr.hit ? reinterpret_cast<ue::UObject*>(static_cast<uintptr_t>(tr.actor_id)) : nullptr;
        const std::string actor_s = (tr.hit && ue::alive(hit_actor)) ? ue::short_name(hit_actor) : "none";
        const std::string comp_s = ue::alive(hit_comp) ? ue::short_name(hit_comp) : "none";
        const HandPose aim = host_.hand_aim(s);
        const double w2m = host_.world_to_metres() > 0.0 ? (1.0 / host_.world_to_metres()) : 100.0;
        const Vec3 hit_pt = tr.hit ? (aim.pos + mathx::q_forward(aim.rot) * (tr.distance_m * w2m)) : Vec3{};
        ue::UObject* sock = (tr.hit && ue::alive(hit_actor)) ? host_.find_socket_on_hit(hit_actor, hit_comp, hit_pt) : nullptr;
        const InteractiveHit ih = (tr.hit && ue::alive(hit_actor)) ? host_.find_interactive_on_hit(hit_actor, hit_comp, hit_pt) : InteractiveHit{};
        const bool near_chest = host_.hand_near_body_socket(s, 28.0);
        const bool in_stow = rig::is_in_shoulder_stow_zone(hmd, hp.pos);

        char buf[512];
        std::snprintf(
            buf, sizeof(buf),
            "{\"valid\":%s,\"hit\":%s,\"actor\":\"%s\",\"component\":\"%s\","
            "\"distance_m\":%.2f,\"has_interactive\":%s,\"interactive_comp\":\"%s\","
            "\"part_id\":%d,\"hold_time_s\":%.2f,\"has_socket\":%s,\"socket_comp\":\"%s\","
            "\"near_chest_socket\":%s,\"in_shoulder_stow_zone\":%s}",
            hp.valid ? "true" : "false",
            tr.hit ? "true" : "false",
            json_escape(actor_s).c_str(),
            json_escape(comp_s).c_str(),
            tr.distance_m,
            ih.valid() ? "true" : "false",
            json_escape(ih.valid() ? ue::short_name(ih.comp) : "none").c_str(),
            static_cast<int>(ih.part_id),
            ih.hold_time_s,
            ue::alive(sock) ? "true" : "false",
            json_escape(ue::alive(sock) ? ue::short_name(sock) : "none").c_str(),
            near_chest ? "true" : "false",
            in_stow ? "true" : "false");
        return buf;
    };

    ue::UObject* eq = host_.active_equipped_actor();
    const std::string eq_name = ue::alive(eq) ? ue::short_name(eq) : "none";

    std::string out;
    out.reserve(1536);
    out += "{";
    out += "\"world_ready\":" + std::string(host_.world_ready() ? "true" : "false") + ",";
    out += "\"pose_source\":\"" + std::string(to_string(host_.source())) + "\",";
    out += "\"no_hmd_failsafe\":" + std::string(host_.no_hmd_failsafe_active() ? "true" : "false") + ",";
    out += "\"widget_hovered\":" + std::string(host_.is_widget_hovered() ? "true" : "false") + ",";
    out += "\"pointer_hover\":" + std::string(host_.has_pointer_hover() ? "true" : "false") + ",";
    out += "\"grabbing\":" + std::string(host_.is_game_grabbing() ? "true" : "false") + ",";
    out += "\"can_stow\":" + std::string(host_.can_stow_grabbed() ? "true" : "false") + ",";
    out += "\"is_stowing\":" + std::string(host_.is_stowing() ? "true" : "false") + ",";
    out += "\"equipped_actor\":\"" + json_escape(eq_name) + "\",";
    out += "\"attached_equip\":\"" + json_escape(arms_.attached_equip_name()) + "\",";
    out += "\"on_ladder\":" + std::string(host_.is_using_ladder() ? "true" : "false") + ",";
    out += "\"in_vehicle\":" + std::string(host_.in_vehicle() ? "true" : "false") + ",";
    out += "\"menu_open\":" + std::string(host_.is_menu_or_radial_open() ? "true" : "false") + ",";
    out += "\"placement_active\":" + std::string(host_.is_placement_active() ? "true" : "false") + ",";
    out += "\"input_context\":\"" + std::string(rig::to_string(interact_.input_context())) + "\",";
    out += "\"shift_active\":" + std::string(interact_.shift_active() ? "true" : "false") + ",";
    out += "\"body_zone_l\":\"" + std::string(rig::to_string(interact_.body_zone(Side::Left))) + "\",";
    out += "\"body_zone_r\":\"" + std::string(rig::to_string(interact_.body_zone(Side::Right))) + "\",";
    out += "\"last_command\":\"" + json_escape(interact_.last_command()) + "\",";
    out += "\"left\":" + hand_json(Side::Left) + ",";
    out += "\"right\":" + hand_json(Side::Right) + ",";
    out += "\"lumen_vr\":" + lumen_vr_.live_readback_json();
    out += "}";
    return out;
}

void TelemetryModule::drain_commands() {
    std::vector<std::function<void()>> local;
    {
        std::lock_guard<std::mutex> lock(cmd_mutex_);
        local.swap(cmds_);
    }
    for (auto& fn : local) {
        if (fn) fn();
    }
}

void TelemetryModule::refresh_snapshot(float dt) {
    if (dt > 0.0f) {
        dt_accum_ += static_cast<double>(dt);
        ++frame_accum_;
    }
    if (frame_accum_ < 10) return;

    fps_ = dt_accum_ > 0.0 ? (static_cast<double>(frame_accum_) / dt_accum_) : 0.0;
    dt_accum_ = 0.0;
    frame_accum_ = 0;

    const ArmsConfig ac = arms_.live_config();
    const InteractionConfig ic = interact_.live_config();
    const VrCameraConfig vc = host_.vr_camera_cfg();
    const std::string pawn_name = host_.world_ready() ? ue::class_name(host_.pawn_object()) : "none";
    ue::UObject* eq = host_.world_ready() ? host_.active_equipped_actor() : nullptr;
    const std::string eq_name = ue::alive(eq) ? ue::short_name(eq) : "none";
    const auto recent_logs = cvr::log::recent(24);

    std::string j;
    j.reserve(2048);
    char head[1408];
    const rig::VirtualHmdConfig vh = host_.virtual_hmd();
    const rig::LumenVrConfig lc = lumen_vr_.live_config();
    std::snprintf(
        head, sizeof(head),
        "{\"version\":\"%s\",\"fps\":%.1f,\"runtime_state\":\"%s\",\"pose_source\":\"%s\",\"runtime\":\"%s\","
        "\"runtime_ready\":%s,\"hmd_active\":%s,\"stereo_anchored\":%s,\"no_hmd_failsafe\":%s,"
        "\"uevr_gui_open\":%s,\"virtual_hmd\":%s,\"virtual_preset\":\"%s\","
        "\"lumen_vr_active\":%s,\"lumen_preset\":\"%s\",\"lumen_probe_downsample\":%d,\"lumen_refl_max_roughness\":%.2f,"
        "\"world_ready\":%s,\"pawn\":\"%s\","
        "\"arms_mode\":\"%s\",\"poseable_verified\":%s,\"sim_override\":%s,"
        "\"ik_err_l_cm\":%.1f,\"ik_err_r_cm\":%.1f,"
        "\"grabbing\":%s,\"equipped_actor\":\"%s\",\"on_ladder\":%s,\"in_vehicle\":%s,"
        "\"xinput_flags\":%u,\"vr_camera_decoupled\":%s,",
        json_escape(version_).c_str(), fps_,
        json_escape(host_.runtime_state()).c_str(),
        to_string(host_.source()),
        json_escape(host_.runtime_name()).c_str(),
        host_.runtime_ready() ? "true" : "false",
        host_.hmd_active() ? "true" : "false",
        host_.stereo_anchored() ? "true" : "false",
        host_.no_hmd_failsafe_active() ? "true" : "false",
        host_.uevr_gui_open() ? "true" : "false",
        vh.active ? "true" : "false",
        rig::to_string(vh.preset),
        lumen_vr_.is_applied() ? "true" : "false",
        rig::to_string(lc.preset),
        lc.screen_probe_downsample,
        lc.refl_max_roughness_clamp,
        host_.world_ready() ? "true" : "false",
        json_escape(pawn_name).c_str(),
        json_escape(arms_.active_mode_name()).c_str(),
        arms_.poseable_verified() ? "true" : "false",
        host_.sim_override() ? "true" : "false",
        arms_.last_ik_err_cm(0), arms_.last_ik_err_cm(1),
        host_.is_game_grabbing() ? "true" : "false",
        json_escape(eq_name).c_str(),
        host_.is_using_ladder() ? "true" : "false",
        host_.in_vehicle() ? "true" : "false",
        static_cast<unsigned>(bridge_.flags()),
        host_.camera_decoupled_applied() ? "true" : "false");
    j += head;

    j += "\"focus_l\":\"" + json_escape(interact_.focus_summary(Side::Left)) + "\",";
    j += "\"focus_r\":\"" + json_escape(interact_.focus_summary(Side::Right)) + "\",";
    j += "\"input_context\":\"" + std::string(rig::to_string(interact_.input_context())) + "\",";
    j += "\"shift_active\":" + std::string(interact_.shift_active() ? "true" : "false") + ",";
    j += "\"body_zone_l\":\"" + std::string(rig::to_string(interact_.body_zone(Side::Left))) + "\",";
    j += "\"body_zone_r\":\"" + std::string(rig::to_string(interact_.body_zone(Side::Right))) + "\",";
    j += "\"last_command\":\"" + json_escape(interact_.last_command()) + "\",";
    j += "\"menu_open\":" + std::string(host_.world_ready() && host_.is_menu_or_radial_open() ? "true" : "false") + ",";
    j += "\"placement_active\":" + std::string(host_.world_ready() && host_.is_placement_active() ? "true" : "false") + ",";
    j += "\"tuning\":{";
    j += "\"arms_mode\":\"" + json_escape(arms_.active_mode_name()) + "\",";
    j += "\"left_rot_offset_deg\":\"" + fmt_rot(ac.rot_offset[0]) + "\",";
    j += "\"right_rot_offset_deg\":\"" + fmt_rot(ac.rot_offset[1]) + "\",";
    j += "\"left_offset_cm\":\"" + fmt_vec(ac.offset[0]) + "\",";
    j += "\"right_offset_cm\":\"" + fmt_vec(ac.offset[1]) + "\",";
    char rbuf[64];
    std::snprintf(rbuf, sizeof(rbuf), "%.2f", ic.reach_m);
    j += "\"reach_m\":" + std::string(rbuf) + ",";
    j += "\"show_hand_ray\":" + std::string(ic.show_hand_ray ? "true" : "false") + ",";
    j += "\"remap_actions\":" + std::string(ic.remap_actions ? "true" : "false") + ",";
    j += "\"left_handed\":" + std::string(ic.left_handed ? "true" : "false") + ",";
    j += "\"diegetic_slots\":" + std::string(ic.diegetic_slots ? "true" : "false") + ",";
    j += "\"shift_chords\":" + std::string(ic.shift_chords ? "true" : "false") + ",";
    j += "\"physical_gestures\":" + std::string(ic.physical_gestures ? "true" : "false") + ",";
    j += "\"physical_ads\":" + std::string(ic.physical_ads ? "true" : "false") + ",";
    j += "\"hand_aim_placement\":" + std::string(ic.hand_aim_placement ? "true" : "false") + ",";
    j += "\"decouple_hand_from_camera\":" + std::string(vc.decouple_hand_from_camera ? "true" : "false") + ",";
    j += "\"lock_right_stick_pitch\":" + std::string(vc.lock_right_stick_pitch ? "true" : "false") + ",";
    j += "\"lumen_preset\":\"" + std::string(rig::to_string(lc.preset)) + "\",";
    j += "\"lumen_probe_downsample\":" + std::to_string(lc.screen_probe_downsample) + ",";
    char lbuf[64];
    std::snprintf(lbuf, sizeof(lbuf), "%.2f", lc.refl_max_roughness_clamp);
    j += "\"lumen_refl_max_roughness\":" + std::string(lbuf) + ",";
    j += "\"lumen_reuse_gi_reflections\":" + std::string(lc.reuse_gi_for_reflections ? "true" : "false");
    j += "},\"logs\":[";
    for (std::size_t i = 0; i < recent_logs.size(); ++i) {
        if (i > 0) j += ",";
        j += "\"" + json_escape(recent_logs[i]) + "\"";
    }
    j += "]}";

    std::lock_guard<std::mutex> lock(snap_mutex_);
    snapshot_json_.swap(j);
}

void TelemetryModule::tick(float dt) {
    drain_commands();
    refresh_snapshot(dt);
}

} // namespace cvr
