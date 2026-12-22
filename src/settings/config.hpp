#pragma once
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "../dlss_sdk/geometry.hpp"

namespace mhw::settings {
// mhw_dlss.ini next to the DLL. Lines are "key = value"; '#' or ';'
// starts a comment; keys and values are case-insensitive; unknown keys and bad
// values are reported as warnings and keep the default. Relative folders are
// relative to the DLL's folder. The defaults are the shipped ini's (v0.30.0):
// DLSS, frame generation and Reflex off; the mode (Performance) and the
// multiplier (2x) are what turning them on starts with.
//
//   dlss_mode = off         ; off, dlaa, quality, balanced, performance
//   dlss_model = transformer ; transformer, or cnn (the older model: about half the
//                           ; cost on RTX 20/30, softer)
//   dlss_preset = k         ; the transformer's preset: recommended (NVIDIA's per
//                           ; mode), j, k, l or m (0.32.0; e and f, the CNN's, read as cnn)
//   sharpness = 0           ; 0 (off) to 100: NVIDIA's NVSharpen on the image while DLSS
//                           ; draws (0.32.0, sharpen/sharpen.hpp)
//   frame_generation = off  ; off, 2x, 3x, 4x, 5x, 6x, dynamic (the menu turns it on and off live)
//   frame_generation_plugin = auto ; auto: DLSS-G loads where the card supports
//                           ; it; off: never (no frame generation, Reflex Off possible)
//   dynamic_target = display ; display (its refresh rate) or 30 to 1000 (frames per second)
//   frame_generation_auto = off ; on: DLSS-G pauses a fixed multiplier when it would slow the game
//   reflex = off            ; on, boost, off (off only with frame_generation = off;
//                           ; unset, it follows frame generation)
//   runtime_dir = .         ; Streamline and NVIDIA DLSS DLLs
//   log_dir = logs          ; log files of each launch
//   profile = off           ; on: the CPU stack sampler for performance work
//                           ; ("profile" events in the log; a little overhead)
//   perf_ab = off           ; on: DLSS alternates every 30 s between running and
//                           ; paused (hooks installed), for A/B timing in one
//                           ; launch; needs frame_generation_plugin = off
//   hook_timing = off       ; on: every 64th hooked call is timed ("hook_timing"
//                           ; events every 20 s; perf/hook_timing.hpp)
//   texture_bias = on       ; off: textures keep the game's own mip bias while
//                           ; DLSS draws (continuous_dlaa/texture_bias.hpp)
//   texture_bias_ab = off   ; on: the bias alternates every 10 s with the game's
//                           ; own, to compare in one launch (diagnostic)
//   gpu_timing = off        ; on: GPU timestamps around this mod's work in the
//                           ; TAA slot ("gpu_timing" events; perf/gpu_timing.hpp)
//   auto_exposure = on      ; off: DLSS without its own exposure estimate, to time
//                           ; it (diagnostic; dlss_sdk/options.hpp)
//   chaos = off             ; on: random 0-500 ms delays before start-up steps, to
//                           ; show start-up races (diagnostic; perf/chaos.hpp)
//   jitter_ab = off         ; on: the camera jitter alternates every 10 s between the
//                           ; mod's own and the game's table (diagnostic; dlss_sdk/jitter.hpp)
//   fg_wait = free          ; while DLSS-G is loaded the game's per-frame wait: free (Reflex
//                           ; alone paces), chain (its latency waitable, before 0.32.0), ab
//                           ; (the two every 10 s); diagnostic; reflex/presentation.hpp
//
// The DLSS mode sets the render scale asked of the game (Performance 50%,
// Balanced 58%, Quality 67%, DLAA 100%). Off: the mod steps aside and the
// game renders as without it (its own anti-aliasing option, resolution and
// aspect); frame generation pauses (its inputs come from DLSS). The menu
// changes it live.
// Frame generation: a fixed multiplier, or dynamic (DLSS-G picks the count
// toward dynamic_target; RTX 50 and driver 595.41 or newer, else the session
// falls back to the fixed multiplier, 2x from the ini). Auto is NVIDIA's legacy
// mode for fixed multipliers. Dynamic and Auto both turn the game's V-Sync off
// (DLSS-G guide 22.5, 22.8).
// Frame generation (v0.27.0): DLSS-G loads at every start on a card and
// system that support it, so the setting turns it on and off live; a loaded
// DLSS-G paces the swap chain and needs Reflex until the game closes.
// frame_generation_plugin = off keeps it unloaded.
// Reflex: NVIDIA Reflex Low Latency (on), the same with Boost (the GPU keeps
// its clocks up when the CPU is the limit), or off. DLSS Frame Generation
// needs Reflex, so off applies only while frame generation is off, and only
// takes effect without DLSS-G loaded (else Reflex stays on).
enum class ReflexMode : unsigned { off, on, boost };
enum class Upscaler : unsigned { dlss = 0, fsr = 1 };
enum class FgProvider : unsigned { auto_pick = 0, dlss = 1, fsr3 = 2 };
enum class Language : unsigned { en = 0, zh = 1 };
inline constexpr unsigned min_dynamic_target = 30, max_dynamic_target = 1000;
struct Config {
    Upscaler upscaler = Upscaler::dlss;
    FgProvider fg_provider = FgProvider::auto_pick;
    dlss_sdk::ReconstructionMode dlss_mode = dlss_sdk::ReconstructionMode::performance; // the mode DLSS turns on with
    bool dlss{}; // dlss_mode = off (the default): false; dlss_mode keeps its default
    bool frame_generation{};
    unsigned multiplier = 2;             // the fixed multiplier (kept while dynamic or off)
    bool dynamic{};                      // frame_generation = dynamic
    unsigned dynamic_target{};           // frames per second; 0: the display's refresh rate
    bool generation_auto{};              // frame_generation_auto = on
    bool generation_plugin = true;       // frame_generation_plugin = auto (off: DLSS-G never loads)
    ReflexMode reflex = ReflexMode::off; // On when frame generation is on and reflex is unset
    bool profile{};                      // profile = on (diagnostic; not in the shipped ini)
    bool perf_ab{};                      // perf_ab = on (diagnostic; not in the shipped ini)
    bool hook_timing{};                  // hook_timing = on (diagnostic; not in the shipped ini)
    bool texture_bias = true;            // texture_bias = off: no mip bias
    bool texture_bias_ab{};              // texture_bias_ab = on (diagnostic; not in the shipped ini)
    bool gpu_timing{};                   // gpu_timing = on (diagnostic; not in the shipped ini)
    bool auto_exposure = true;           // auto_exposure = off (diagnostic; not in the shipped ini)
    bool chaos{};                        // chaos = on (diagnostic; not in the shipped ini)
    bool jitter_ab{};                    // jitter_ab = on (diagnostic; not in the shipped ini)
    unsigned fg_wait{};                  // fg_wait: 0 free, 1 chain, 2 ab (reflex::GameWait; diagnostic)
    bool dlss_cnn{};                     // dlss_model = cnn
    unsigned dlss_preset = 11;           // the transformer's NGX preset: 0 recommended, 10 J, 11 K, 12 L, 13 M
    unsigned dlss_scale = 77;            // custom render scale % (50..100) when dlss_mode = custom
    unsigned sharpness{};                // RCAS sharpness, 0 (off) to 100 %
    unsigned overlay_key = 0x2DU;        // VK_INSERT (0: overlay disabled)
    bool dlss5{};                        // dlss5 = on/off
    int dlss5_style = 2;                 // 0 default, 1 natural, 2 cinematic
    int dlss5_preset{};                  // 0..4
    float dlss5_intensity = 1.0f;        // 0.0..1.0
    float dlss5_local_tone = 1.0f;       // 0.0..2.0
    float dlss5_local_struct = 1.0f;     // 0.0..2.0
    float dlss5_skin = 1.0f;             // 0.0..2.0
    int dlss5_passes = 1;                // 1..5 (multi-layer)
    unsigned dlss5_scale = 100;          // 50..100 % (DLSS5 resolution)
    float dlss5_boost = 1.0f;            // 1.0..3.0
    float dlss5_color_strength = 1.0f;   // 0.0..1.0
    float dlss5_exposure = 1.0f;         // 0.25..4.0
    bool dlss5_auto_mask = false;        // dlss5_auto_mask = on/off
    bool antilag2 = true;                // antilag2 = on/off (AMD RX 5000+)
    unsigned antilag2_max_fps = 0;       // antilag2_max_fps = 0..1000 (0 = unlimited)
    bool debug_log = false;              // debug_log = on/off (verbose 20s heartbeat logs)
    Language language{Language::en};     // language = en / zh (ImGui UI language)
    std::filesystem::path runtime_dir, log_dir;
    std::vector<std::string> warnings;
};

inline std::string trimmed_lower(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    std::string out(s);
    for (auto &c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

inline const char *upscaler_value(Upscaler u) {
    return u == Upscaler::fsr ? "fsr" : "dlss";
}
inline const char *fg_provider_value(FgProvider p) {
    return p == FgProvider::dlss ? "dlss" : p == FgProvider::fsr3 ? "fsr3" : "auto";
}
inline const char *language_value(Language l) {
    return l == Language::zh ? "zh" : "en";
}
// The ini value of a DLSS mode, and the mode of an ini value (false if unknown).
inline const char *dlss_mode_value(dlss_sdk::ReconstructionMode m) {
    switch (m) {
    case dlss_sdk::ReconstructionMode::dlaa: return "dlaa";
    case dlss_sdk::ReconstructionMode::ultra_quality: return "ultra_quality";
    case dlss_sdk::ReconstructionMode::quality: return "quality";
    case dlss_sdk::ReconstructionMode::balanced: return "balanced";
    case dlss_sdk::ReconstructionMode::custom: return "custom";
    case dlss_sdk::ReconstructionMode::performance: break;
    }
    return "performance";
}
// The mode as players read it (menu and status lines).
inline const char *dlss_mode_name(dlss_sdk::ReconstructionMode m) {
    switch (m) {
    case dlss_sdk::ReconstructionMode::dlaa: return "DLAA";
    case dlss_sdk::ReconstructionMode::ultra_quality: return "Ultra Quality";
    case dlss_sdk::ReconstructionMode::quality: return "Quality";
    case dlss_sdk::ReconstructionMode::balanced: return "Balanced";
    case dlss_sdk::ReconstructionMode::custom: return "Custom";
    case dlss_sdk::ReconstructionMode::performance: break;
    }
    return "Performance";
}
// The ini value of a Reflex mode, the name players read, and the mode of an ini
// value (false if unknown).
inline const char *reflex_value(ReflexMode m) {
    return m == ReflexMode::off ? "off" : m == ReflexMode::boost ? "boost" : "on";
}
inline const char *reflex_name(ReflexMode m) {
    return m == ReflexMode::off ? "Off" : m == ReflexMode::boost ? "Boost" : "On";
}
inline bool parse_reflex(std::string_view value, ReflexMode &m) {
    for (const auto candidate : {ReflexMode::off, ReflexMode::on, ReflexMode::boost})
        if (value == reflex_value(candidate)) {
            m = candidate;
            return true;
        }
    return false;
}
// The DLSS model (0.32.0): the NGX render preset DLSS is created with (CNN: E,
// the CNN's latest; the transformer: its preset, 0 being NVIDIA's own per
// mode), and the ini's spellings.
constexpr unsigned ngx_preset(bool cnn, unsigned preset) noexcept {
    return cnn ? 5U : preset;
}
inline const char *dlss_model_value(bool cnn) {
    return cnn ? "cnn" : "transformer";
}
inline const char *dlss_preset_value(unsigned preset) {
    switch (preset) {
    case 0: return "recommended";
    case 10: return "j";
    case 12: return "l";
    case 13: return "m";
    default: return "k";
    }
}
// The ini value of a dynamic target ("display" for 0), and the target of an
// ini value (false if not display or a whole number from 30 to 1000).
inline std::string dynamic_target_value(unsigned target) {
    return target ? std::to_string(target) : "display";
}
inline bool parse_dynamic_target(std::string_view value, unsigned &target) {
    if (value == "display") {
        target = 0;
        return true;
    }
    if (value.empty() || value.size() > 4) return false;
    unsigned n = 0;
    for (const char c : value) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + static_cast<unsigned>(c - '0');
    }
    if (n < min_dynamic_target || n > max_dynamic_target) return false;
    target = n;
    return true;
}
// The sharpness of an ini value: off (0) or a whole number from 0 to 100.
inline constexpr unsigned max_sharpness = 100;
inline bool parse_sharpness(std::string_view value, unsigned &sharpness) {
    if (value == "off") {
        sharpness = 0;
        return true;
    }
    if (value.empty() || value.size() > 3) return false;
    unsigned n = 0;
    for (const char c : value) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + static_cast<unsigned>(c - '0');
    }
    if (n > max_sharpness) return false;
    sharpness = n;
    return true;
}
inline constexpr unsigned overlay_vk_mask = 0xFFFFU;
inline constexpr unsigned overlay_mod_ctrl = 0x10000U;
inline constexpr unsigned overlay_mod_shift = 0x20000U;

inline bool overlay_vk_is_modifier(unsigned vk) noexcept {
    return vk == 0x10U || vk == 0x11U || vk == 0x12U || (vk >= 0xA0U && vk <= 0xA5U);
}

inline bool parse_overlay_base_key(std::string_view token, unsigned &vk) {
    constexpr std::pair<std::string_view, unsigned> keys[]{
        {"insert", 0x2DU},     {"home", 0x24U},   {"end", 0x23U},      {"delete", 0x2EU},    {"del", 0x2EU},
        {"pageup", 0x21U},     {"pgup", 0x21U},   {"pagedown", 0x22U}, {"pgdn", 0x22U},      {"pause", 0x13U},
        {"scrolllock", 0x91U}, {"tab", 0x09U},    {"space", 0x20U},    {"backspace", 0x08U}, {"tilde", 0xC0U},
        {"minus", 0xBDU},      {"equals", 0xBBU}, {"lbracket", 0xDBU}, {"rbracket", 0xDDU},  {"backslash", 0xDCU},
        {"semicolon", 0xBAU},  {"quote", 0xDEU},  {"comma", 0xBCU},    {"period", 0xBEU},    {"slash", 0xBFU},
        {"f1", 0x70U},         {"f2", 0x71U},     {"f3", 0x72U},       {"f4", 0x73U},        {"f5", 0x74U},
        {"f6", 0x75U},         {"f7", 0x76U},     {"f8", 0x77U},       {"f9", 0x78U},        {"f10", 0x79U},
        {"f11", 0x7AU},        {"f12", 0x7BU},    {"num0", 0x60U},     {"num1", 0x61U},      {"num2", 0x62U},
        {"num3", 0x63U},       {"num4", 0x64U},   {"num5", 0x65U},     {"num6", 0x66U},      {"num7", 0x67U},
        {"num8", 0x68U},       {"num9", 0x69U},
    };
    const auto found = std::find_if(std::begin(keys), std::end(keys), [&](const auto &p) { return p.first == token; });
    if (found != std::end(keys)) {
        vk = found->second;
        return true;
    }
    if (token.size() == 1) {
        const char ch = token[0];
        if (ch >= 'a' && ch <= 'z') {
            vk = static_cast<unsigned>('A' + (ch - 'a'));
            return true;
        }
        if (ch >= '0' && ch <= '9') {
            vk = static_cast<unsigned>(ch);
            return true;
        }
    }
    if (token.size() == 5 && token.substr(0, 3) == "vk_") {
        auto hex = [](char c) -> int {
            if (c >= '0' && c <= '9') return c - '0';
            if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
            return -1;
        };
        const int hi = hex(token[3]), lo = hex(token[4]);
        if (hi >= 0 && lo >= 0) {
            const unsigned v = static_cast<unsigned>((hi << 4) | lo);
            if (v >= 0x01U && v <= 0xFEU && v != 0x1BU && !overlay_vk_is_modifier(v)) {
                vk = v;
                return true;
            }
        }
    }
    return false;
}

inline bool parse_overlay_key(std::string_view value, unsigned &out) {
    if (value == "off") {
        out = 0x00U;
        return true;
    }
    unsigned mods = 0;
    std::string_view rest = value;
    while (true) {
        const auto plus = rest.find('+');
        if (plus == std::string_view::npos) break;
        const auto part = rest.substr(0, plus);
        if (part == "ctrl" || part == "control")
            mods |= overlay_mod_ctrl;
        else if (part == "shift")
            mods |= overlay_mod_shift;
        else
            return false;
        rest.remove_prefix(plus + 1);
    }
    unsigned vk = 0;
    if (!parse_overlay_base_key(rest, vk)) return false;
    out = mods | vk;
    return true;
}

inline std::string overlay_base_key_name(unsigned vk, bool pretty) {
    struct Entry {
        unsigned vk;
        const char *ini;
        const char *label;
    };
    constexpr Entry keys[]{
        {0x2DU, "insert", "Insert"},
        {0x24U, "home", "Home"},
        {0x23U, "end", "End"},
        {0x2EU, "delete", "Delete"},
        {0x21U, "pageup", "PageUp"},
        {0x22U, "pagedown", "PageDown"},
        {0x13U, "pause", "Pause"},
        {0x91U, "scrolllock", "ScrollLock"},
        {0x09U, "tab", "Tab"},
        {0x20U, "space", "Space"},
        {0x08U, "backspace", "Backspace"},
        {0xC0U, "tilde", "~"},
        {0xBDU, "minus", "-"},
        {0xBBU, "equals", "="},
        {0xDBU, "lbracket", "["},
        {0xDDU, "rbracket", "]"},
        {0xDCU, "backslash", "\\"},
        {0xBAU, "semicolon", ";"},
        {0xDEU, "quote", "'"},
        {0xBCU, "comma", ","},
        {0xBEU, "period", "."},
        {0xBFU, "slash", "/"},
        {0x70U, "f1", "F1"},
        {0x71U, "f2", "F2"},
        {0x72U, "f3", "F3"},
        {0x73U, "f4", "F4"},
        {0x74U, "f5", "F5"},
        {0x75U, "f6", "F6"},
        {0x76U, "f7", "F7"},
        {0x77U, "f8", "F8"},
        {0x78U, "f9", "F9"},
        {0x79U, "f10", "F10"},
        {0x7AU, "f11", "F11"},
        {0x7BU, "f12", "F12"},
        {0x60U, "num0", "Num0"},
        {0x61U, "num1", "Num1"},
        {0x62U, "num2", "Num2"},
        {0x63U, "num3", "Num3"},
        {0x64U, "num4", "Num4"},
        {0x65U, "num5", "Num5"},
        {0x66U, "num6", "Num6"},
        {0x67U, "num7", "Num7"},
        {0x68U, "num8", "Num8"},
        {0x69U, "num9", "Num9"},
    };
    for (const auto &k : keys)
        if (k.vk == vk) return pretty ? k.label : k.ini;
    if (vk >= 'A' && vk <= 'Z') return std::string(1, static_cast<char>(pretty ? vk : ('a' + (vk - 'A'))));
    if (vk >= '0' && vk <= '9') return std::string(1, static_cast<char>(vk));
    constexpr char hex[] = "0123456789abcdef";
    std::string out = pretty ? "VK_" : "vk_";
    out.push_back(hex[(vk >> 4) & 0xFU]);
    out.push_back(hex[vk & 0xFU]);
    return out;
}

inline std::string overlay_key_value(unsigned code) {
    const unsigned vk = code & overlay_vk_mask;
    if (!vk) return "off";
    std::string out;
    if (code & overlay_mod_ctrl) out += "ctrl+";
    if (code & overlay_mod_shift) out += "shift+";
    out += overlay_base_key_name(vk, false);
    return out;
}

inline std::string overlay_key_label(unsigned code) {
    const unsigned vk = code & overlay_vk_mask;
    if (!vk) return "Off";
    std::string out;
    if (code & overlay_mod_ctrl) out += "Ctrl + ";
    if (code & overlay_mod_shift) out += "Shift + ";
    out += overlay_base_key_name(vk, true);
    return out;
}
// The ini value of the DLSS setting: "off" or the mode's.
inline const char *dlss_setting_value(bool dlss, dlss_sdk::ReconstructionMode m) {
    return dlss ? dlss_mode_value(m) : "off";
}
inline bool parse_dlss_scale(std::string_view value, unsigned &scale) {
    if (value.empty() || value.size() > 3) return false;
    unsigned n = 0;
    for (const char c : value) {
        if (c < '0' || c > '9') return false;
        n = n * 10 + static_cast<unsigned>(c - '0');
    }
    if (n < 50 || n > 100) return false;
    scale = n;
    return true;
}
inline bool parse_dlss_mode(std::string_view value, dlss_sdk::ReconstructionMode &m) {
    if (value == "ultraquality") {
        m = dlss_sdk::ReconstructionMode::ultra_quality;
        return true;
    }
    for (const auto candidate : {dlss_sdk::ReconstructionMode::dlaa, dlss_sdk::ReconstructionMode::ultra_quality,
                                 dlss_sdk::ReconstructionMode::quality, dlss_sdk::ReconstructionMode::balanced,
                                 dlss_sdk::ReconstructionMode::performance, dlss_sdk::ReconstructionMode::custom})
        if (value == dlss_mode_value(candidate)) {
            m = candidate;
            return true;
        }
    return false;
}

inline Config parse_config(std::string_view text, const std::filesystem::path &dll_folder) {
    Config c;
    std::string runtime = ".", logs = "logs";
    bool reflex_set{}; // the file says reflex = ...
    unsigned line_number = 0;
    while (!text.empty()) {
        const auto end = text.find('\n');
        auto line = text.substr(0, end);
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        ++line_number;
        if (const auto comment = line.find_first_of("#;"); comment != std::string_view::npos)
            line = line.substr(0, comment);
        if (trimmed_lower(line).empty()) continue;
        const auto equals = line.find('=');
        const auto where = "line " + std::to_string(line_number) + ": ";
        if (equals == std::string_view::npos) {
            c.warnings.push_back(where + "expected key = value");
            continue;
        }
        const auto key = trimmed_lower(line.substr(0, equals));
        const auto raw = line.substr(equals + 1);
        const auto value = trimmed_lower(raw);
        if (key == "upscaler") {
            if (value == "dlss")
                c.upscaler = Upscaler::dlss;
            else if (value == "fsr" || value == "fsr3" || value == "fsr4")
                c.upscaler = Upscaler::fsr;
            else
                c.warnings.push_back(where + "upscaler must be dlss or fsr");
        } else if (key == "fg_provider") {
            if (value == "auto")
                c.fg_provider = FgProvider::auto_pick;
            else if (value == "dlss" || value == "dlssg")
                c.fg_provider = FgProvider::dlss;
            else if (value == "fsr" || value == "fsr3" || value == "fsr4")
                c.fg_provider = FgProvider::fsr3;
            else
                c.warnings.push_back(where + "fg_provider must be auto, dlss or fsr3");
        } else if (key == "dlss_mode") {
            if (value == "off")
                c.dlss = false;
            else if (parse_dlss_mode(value, c.dlss_mode))
                c.dlss = true;
            else
                c.warnings.push_back(
                    where + "dlss_mode must be off, dlaa, ultra_quality, quality, balanced, performance or custom");
        } else if (key == "dlss_scale") {
            if (!parse_dlss_scale(value, c.dlss_scale))
                c.warnings.push_back(where + "dlss_scale must be a whole number from 50 to 100");
        } else if (key == "frame_generation") {
            if (value == "off")
                c.frame_generation = c.dynamic = false;
            else if (value == "dynamic")
                c.frame_generation = c.dynamic = true;
            else if (value == "2x" || value == "3x" || value == "4x" || value == "5x" || value == "6x") {
                c.frame_generation = true;
                c.dynamic = false;
                c.multiplier = static_cast<unsigned>(value[0] - '0');
            } else
                c.warnings.push_back(where + "frame_generation must be off, 2x, 3x, 4x, 5x, 6x or dynamic");
        } else if (key == "dynamic_target") {
            if (!parse_dynamic_target(value, c.dynamic_target))
                c.warnings.push_back(where + "dynamic_target must be display or a frame rate from 30 to 1000");
        } else if (key == "frame_generation_auto") {
            if (value == "on" || value == "off")
                c.generation_auto = value == "on";
            else
                c.warnings.push_back(where + "frame_generation_auto must be on or off");
        } else if (key == "frame_generation_plugin") {
            if (value == "auto" || value == "off")
                c.generation_plugin = value == "auto";
            else
                c.warnings.push_back(where + "frame_generation_plugin must be auto or off");
        } else if (key == "hook_timing") {
            if (value == "on" || value == "off")
                c.hook_timing = value == "on";
            else
                c.warnings.push_back(where + "hook_timing must be on or off");
        } else if (key == "texture_bias" || key == "texture_bias_ab") {
            if (value == "on" || value == "off")
                (key == "texture_bias" ? c.texture_bias : c.texture_bias_ab) = value == "on";
            else
                c.warnings.push_back(where + key + " must be on or off");
        } else if (key == "dlss_model") {
            if (value == "transformer" || value == "cnn")
                c.dlss_cnn = value == "cnn";
            else
                c.warnings.push_back(where + "dlss_model must be transformer or cnn");
        } else if (key == "dlss_preset") {
            // 0.31.1's diagnostic values stay: default is recommended, e and f the CNN.
            constexpr std::pair<std::string_view, unsigned> presets[]{{"recommended", 0}, {"default", 0}, {"j", 10},
                                                                      {"k", 11},          {"l", 12},      {"m", 13}};
            const auto found =
                std::find_if(std::begin(presets), std::end(presets), [&](const auto &p) { return p.first == value; });
            if (found != std::end(presets))
                c.dlss_preset = found->second;
            else if (value == "e" || value == "f")
                c.dlss_cnn = true;
            else
                c.warnings.push_back(where + "dlss_preset must be recommended, j, k, l or m");
        } else if (key == "sharpness") {
            if (!parse_sharpness(value, c.sharpness))
                c.warnings.push_back(where + "sharpness must be off or a whole number from 0 to 100");
        } else if (key == "overlay_key") {
            if (!parse_overlay_key(value, c.overlay_key))
                c.warnings.push_back(where + "overlay_key must be off or a key name (with optional ctrl+/shift+)");
        } else if (key == "antilag2") {
            if (value == "on" || value == "off")
                c.antilag2 = value == "on";
            else
                c.warnings.push_back(where + "antilag2 must be on or off");
        } else if (key == "debug_log") {
            if (value == "on" || value == "off")
                c.debug_log = value == "on";
            else
                c.warnings.push_back(where + "debug_log must be on or off");
        } else if (key == "language") {
            if (value == "en" || value == "english")
                c.language = Language::en;
            else if (value == "zh" || value == "zh_cn" || value == "zh-cn" || value == "chinese")
                c.language = Language::zh;
            else
                c.warnings.push_back(where + "language must be en or zh");
        } else if (key == "antilag2_max_fps") {
            unsigned fps = 0;
            bool ok = !value.empty();
            for (char ch : value) {
                if (ch < '0' || ch > '9') {
                    ok = false;
                    break;
                }
                fps = fps * 10 + static_cast<unsigned>(ch - '0');
                if (fps > 1000) {
                    ok = false;
                    break;
                }
            }
            if (ok)
                c.antilag2_max_fps = fps;
            else
                c.warnings.push_back(where + "antilag2_max_fps must be a whole number from 0 to 1000");
        } else if (key == "dlss5") {
            if (value == "on" || value == "off")
                c.dlss5 = value == "on";
            else
                c.warnings.push_back(where + "dlss5 must be on or off");
        } else if (key == "dlss5_style") {
            if (value == "default" || value == "0")
                c.dlss5_style = 0;
            else if (value == "natural" || value == "1")
                c.dlss5_style = 1;
            else if (value == "cinematic" || value == "2")
                c.dlss5_style = 2;
            else
                c.warnings.push_back(where + "dlss5_style must be default, natural or cinematic");
        } else if (key == "dlss5_preset") {
            if (value.size() == 1 && value[0] >= '0' && value[0] <= '4')
                c.dlss5_preset = value[0] - '0';
            else
                c.warnings.push_back(where + "dlss5_preset must be 0 to 4");
        } else if (key == "dlss5_passes") {
            if (value.size() == 1 && value[0] >= '1' && value[0] <= '5')
                c.dlss5_passes = value[0] - '0';
            else
                c.warnings.push_back(where + "dlss5_passes must be 1 to 5");
        } else if (key == "dlss5_scale") {
            if (!parse_dlss_scale(value, c.dlss5_scale))
                c.warnings.push_back(where + "dlss5_scale must be a whole number from 50 to 100");
        } else if (key == "dlss5_auto_mask") {
            if (value == "on" || value == "off")
                c.dlss5_auto_mask = value == "on";
            else
                c.warnings.push_back(where + "dlss5_auto_mask must be on or off");
        } else if (key == "dlss5_intensity" || key == "dlss5_local_tone" || key == "dlss5_local_structure" ||
                   key == "dlss5_skin" || key == "dlss5_boost" || key == "dlss5_color_strength" ||
                   key == "dlss5_exposure") {
            try {
                const float fv = std::stof(value);
                const float lo = key == "dlss5_boost" ? 1.0f : key == "dlss5_exposure" ? 0.25f : 0.0f;
                const float hi = (key == "dlss5_intensity" || key == "dlss5_color_strength") ? 1.0f
                                 : key == "dlss5_boost"                                      ? 3.0f
                                 : key == "dlss5_exposure"                                   ? 4.0f
                                                                                             : 2.0f;
                if (fv >= lo && fv <= hi) {
                    if (key == "dlss5_intensity")
                        c.dlss5_intensity = fv;
                    else if (key == "dlss5_local_tone")
                        c.dlss5_local_tone = fv;
                    else if (key == "dlss5_local_structure")
                        c.dlss5_local_struct = fv;
                    else if (key == "dlss5_skin")
                        c.dlss5_skin = fv;
                    else if (key == "dlss5_boost")
                        c.dlss5_boost = fv;
                    else if (key == "dlss5_color_strength")
                        c.dlss5_color_strength = fv;
                    else
                        c.dlss5_exposure = fv;
                } else {
                    c.warnings.push_back(where + key + " out of range");
                }
            } catch (...) {
                c.warnings.push_back(where + key + " must be a number");
            }
        } else if (key == "fg_wait") {
            if (value == "free" || value == "chain" || value == "ab")
                c.fg_wait = value == "free" ? 0U : value == "chain" ? 1U : 2U;
            else
                c.warnings.push_back(where + "fg_wait must be free, chain or ab");
        } else if (key == "jitter_ab") {
            if (value == "on" || value == "off")
                c.jitter_ab = value == "on";
            else
                c.warnings.push_back(where + "jitter_ab must be on or off");
        } else if (key == "gpu_timing" || key == "auto_exposure" || key == "chaos") {
            if (value == "on" || value == "off")
                (key == "gpu_timing" ? c.gpu_timing : key == "chaos" ? c.chaos : c.auto_exposure) = value == "on";
            else
                c.warnings.push_back(where + key + " must be on or off");
        } else if (key == "full_post") {
            // Retired in v0.26.0: after DLSS the game's post chain always runs
            // at the output size (scaled_temporal/full_post.hpp). Older ini
            // files keep the line harmlessly.
        } else if (key == "perf_ab") {
            if (value == "on" || value == "off")
                c.perf_ab = value == "on";
            else
                c.warnings.push_back(where + "perf_ab must be on or off");
        } else if (key == "profile") {
            if (value == "on" || value == "off")
                c.profile = value == "on";
            else
                c.warnings.push_back(where + "profile must be on or off");
        } else if (key == "reflex") {
            if (parse_reflex(value, c.reflex))
                reflex_set = true;
            else
                c.warnings.push_back(where + "reflex must be on, boost or off");
        } else if (key == "runtime_dir" || key == "log_dir") {
            // Folder names keep their case; only surrounding spaces and quotes go.
            std::string folder(raw);
            while (!folder.empty() && (std::isspace(static_cast<unsigned char>(folder.back())) || folder.back() == '"'))
                folder.pop_back();
            std::size_t first = 0;
            while (first < folder.size() &&
                   (std::isspace(static_cast<unsigned char>(folder[first])) || folder[first] == '"'))
                ++first;
            folder = folder.substr(first);
            if (folder.empty())
                c.warnings.push_back(where + key + " is empty");
            else
                (key == "runtime_dir" ? runtime : logs) = folder;
        } else {
            c.warnings.push_back(where + "unknown key " + key);
        }
    }
    // The keys may come in any order, so this is decided once all are read.
    if (c.perf_ab && c.generation_plugin) {
        c.perf_ab = false;
        c.warnings.push_back("perf_ab needs frame_generation_plugin = off; off");
    }
    if (c.texture_bias_ab && !c.texture_bias) {
        c.texture_bias_ab = false;
        c.warnings.push_back("texture_bias_ab needs texture_bias = on; off");
    }
    // Frame generation needs Reflex: only a written "reflex = off" is worth a
    // warning; the default (off) simply follows frame generation.
    if (c.reflex == ReflexMode::off && c.frame_generation) {
        if (reflex_set)
            c.warnings.push_back("reflex = off needs frame_generation = off (frame generation needs Reflex); using on");
        c.reflex = ReflexMode::on;
    }
    const auto resolve = [&](const std::string &folder) {
        const std::filesystem::path p(std::u8string(folder.begin(), folder.end())); // the file is UTF-8
        auto r = (p.is_absolute() ? p : dll_folder / p).lexically_normal();
        if (!r.has_filename() && r.has_relative_path()) r = r.parent_path(); // "folder\." -> "folder"
        return r;
    };
    c.runtime_dir = resolve(runtime);
    c.log_dir = resolve(logs);
    return c;
}

// The ini value of the frame generation setting: "off", "2x" to "6x", or "dynamic".
inline std::string frame_generation_value(bool on, unsigned multiplier, bool dynamic = false) {
    return !on ? "off" : dynamic ? "dynamic" : std::to_string(multiplier) + "x";
}

// `text` with `key` set to `value`. Only the value of the last line with that
// key changes (the one parse_config ends up with): its key, spacing, comment
// and line ending stay, as does every other byte. Without such a line, one is
// added at the end with the file's line ending. `key` is lower case.
inline std::string with_value(std::string_view text, std::string_view key, std::string_view value) {
    constexpr auto none = std::string_view::npos;
    std::size_t begin = none, end = none;
    for (std::size_t pos = 0; pos < text.size();) {
        const auto newline = text.find('\n', pos);
        auto line = text.substr(pos, (newline == none ? text.size() : newline) - pos);
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (const auto comment = line.find_first_of("#;"); comment != none) line = line.substr(0, comment);
        if (const auto equals = line.find('='); equals != none && trimmed_lower(line.substr(0, equals)) == key) {
            auto first = equals + 1, last = line.size();
            while (first < last && std::isspace(static_cast<unsigned char>(line[first]))) ++first;
            while (last > first && std::isspace(static_cast<unsigned char>(line[last - 1]))) --last;
            begin = pos + first;
            end = pos + last;
        }
        pos = newline == none ? text.size() : newline + 1;
    }
    if (begin != none) return std::string(text.substr(0, begin)).append(value).append(text.substr(end));
    const std::string_view newline = text.find("\r\n") != none ? "\r\n" : "\n";
    std::string out(text);
    if (!out.empty() && out.back() != '\n') out.append(newline);
    return out.append(key).append(" = ").append(value).append(newline);
}
inline std::string with_frame_generation(std::string_view text, std::string_view value) {
    return with_value(text, "frame_generation", value);
}
inline std::string with_reflex(std::string_view text, ReflexMode mode) {
    return with_value(text, "reflex", reflex_value(mode));
}
} // namespace mhw::settings
