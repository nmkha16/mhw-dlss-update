// The shared helpers in src/common: require/hr, quoted, log_path, platform.
#include "../src/common/require.hpp"
#include "../src/common/json.hpp"
#include "../src/common/log_path.hpp"
#include "../src/common/platform.hpp"
#include "../src/proxy/unlocker_select.hpp"
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace {
void check(bool ok, const char *what) {
    if (!ok) {
        std::fprintf(stderr, "failed: %s\n", what);
        std::exit(1);
    }
}
} // namespace

int main() {
    bool threw = false;
    try {
        mhw::require(false, "why");
    } catch (const std::runtime_error &e) {
        threw = std::string(e.what()) == "why";
    }
    check(threw, "require throws its reason");
    mhw::require(true, "unused");
    threw = false;
    try {
        mhw::hr(E_FAIL, "hr");
    } catch (const std::runtime_error &) {
        threw = true;
    }
    check(threw, "hr throws on a failed HRESULT");
    mhw::hr(S_OK, "unused");

    check(mhw::quoted("a\"b\\c\n") == "\"a\\\"b\\\\c\\u000a\"",
          "quoted escapes quotes, backslashes, control characters");

    check(SetEnvironmentVariableW(L"USERPROFILE", L"C:\\Users\\Player") != 0, "set the profile");
    check(mhw::log_path(L"C:\\Users\\Player\\MO2\\mods\\x") == "%USERPROFILE%\\MO2\\mods\\x",
          "the profile folder is written as %USERPROFILE%");
    check(mhw::log_path(L"c:\\users\\player") == "%USERPROFILE%", "case-insensitive, the profile itself");
    check(mhw::log_path(L"C:\\Users\\Player2\\x") == "C:\\Users\\Player2\\x", "only the whole folder name");
    check(mhw::log_path(L"D:\\MO2\\MHW\\mods") == "D:\\MO2\\MHW\\mods", "other paths unchanged");

    // On Windows: no Wine exports, then the NGX core, all on one line.
    std::ostringstream platform;
    platform << std::boolalpha;
    mhw::write_platform(platform);
    const auto line = platform.str();
    check(line.rfind("{\"event\":\"platform\",\"wine\":false,\"ngx_core_registered\":", 0) == 0,
          "platform: wine false, then the NGX core");
    check(line.ends_with("}\n") && line.find('\n') == line.size() - 1, "platform is one line");
    check(line.find(",\"cpu\":\"") != std::string::npos && line.find(",\"cpu_threads\":") != std::string::npos &&
              line.find(",\"cpu_threads\":0,") == std::string::npos &&
              line.find(",\"cpu_cores\":0,") == std::string::npos,
          "platform ends with the processor: brand, cores and threads");
    // GPU classification and dlssg_for_sm86 vs MFG Unlocker fallback selection.
    {
        using mhw::proxy::NvidiaGen;
        using mhw::proxy::UnlockerChoice;
        check(mhw::proxy::classify_nvidia_gpu(0x10DE, L"NVIDIA GeForce RTX 2080 Ti") == NvidiaGen::rtx20, "RTX 2080 Ti");
        check(mhw::proxy::classify_nvidia_gpu(0x10DE, L"NVIDIA GeForce RTX 3060") == NvidiaGen::rtx30, "RTX 3060");
        check(mhw::proxy::classify_nvidia_gpu(0x10DE, L"NVIDIA GeForce RTX 3080 Laptop GPU") == NvidiaGen::rtx30,
              "RTX 3080 Laptop");
        check(mhw::proxy::classify_nvidia_gpu(0x10DE, L"NVIDIA GeForce RTX 4070 Ti SUPER") == NvidiaGen::rtx40,
              "RTX 4070 Ti SUPER");
        check(mhw::proxy::classify_nvidia_gpu(0x10DE, L"NVIDIA GeForce RTX 5090") == NvidiaGen::rtx50, "RTX 5090");
        check(mhw::proxy::classify_nvidia_gpu(0x10DE, L"NVIDIA RTX A4000") == NvidiaGen::rtx30, "RTX A4000");
        check(mhw::proxy::classify_nvidia_gpu(0x10DE, L"NVIDIA RTX 4000 Ada Generation") == NvidiaGen::rtx40,
              "RTX 4000 Ada");
        check(mhw::proxy::classify_nvidia_gpu(0x1002, L"AMD Radeon RX 9070 XT") == NvidiaGen::non_nvidia, "AMD GPU");

        // Single unlocker installed: always pick the installed one.
        check(mhw::proxy::choose_unlocker(false, false, NvidiaGen::rtx30) == UnlockerChoice::none, "neither");
        check(mhw::proxy::choose_unlocker(true, false, NvidiaGen::rtx30) == UnlockerChoice::sm86, "only sm86");
        check(mhw::proxy::choose_unlocker(false, true, NvidiaGen::rtx30) == UnlockerChoice::mfg_unlocker, "only mfg");
        check(mhw::proxy::choose_unlocker(false, true, NvidiaGen::rtx40) == UnlockerChoice::mfg_unlocker,
              "only mfg on 40");

        // Both installed: RTX 20/30 -> prefer sm86; RTX 40 -> prefer MFG Unlocker; RTX 50 -> none (native).
        check(mhw::proxy::choose_unlocker(true, true, NvidiaGen::rtx20) == UnlockerChoice::sm86,
              "both on RTX 20 prefers sm86");
        check(mhw::proxy::choose_unlocker(true, true, NvidiaGen::rtx30) == UnlockerChoice::sm86,
              "both on RTX 30 prefers sm86");
        check(mhw::proxy::choose_unlocker(true, true, NvidiaGen::rtx40) == UnlockerChoice::mfg_unlocker,
              "both on RTX 40 prefers MFG Unlocker");
        check(mhw::proxy::choose_unlocker(true, true, NvidiaGen::rtx50) == UnlockerChoice::none,
              "both on RTX 50 skips both (native MFG)");
        check(mhw::proxy::choose_unlocker(true, true, NvidiaGen::unknown) == UnlockerChoice::sm86,
              "both on unknown prefers sm86");
    }

    // Log rotation: keeps only `current` and `prev` under log_root.
    {
        const auto root = std::filesystem::temp_directory_path() /
                          (L"mhw_dlss_log_rotate_test_" + std::to_wstring(GetCurrentProcessId()));
        std::error_code ec;
        std::filesystem::remove_all(root, ec);

        // Launch 1: creates `current`, no `prev`.
        const auto cur1 = mhw::rotate_log_folders(root);
        check(cur1 == root / L"current" && std::filesystem::is_directory(cur1), "launch 1 creates current");
        check(!std::filesystem::exists(root / L"prev"), "launch 1 has no prev");
        {
            std::ofstream f(cur1 / L"session1.jsonl");
            f << "one\n";
        }

        // Launch 2: moves session 1 to `prev`, creates fresh empty `current`.
        const auto cur2 = mhw::rotate_log_folders(root);
        check(std::filesystem::is_directory(cur2) && !std::filesystem::exists(cur2 / L"session1.jsonl"),
              "launch 2 has fresh current");
        check(std::filesystem::exists(root / L"prev" / L"session1.jsonl"), "launch 2 moved session 1 to prev");
        {
            std::ofstream f(cur2 / L"session2.jsonl");
            f << "two\n";
        }

        // Launch 3: deletes session 1 from `prev`, moves session 2 to `prev`, creates fresh `current`.
        const auto cur3 = mhw::rotate_log_folders(root);
        check(std::filesystem::is_directory(cur3) && !std::filesystem::exists(cur3 / L"session2.jsonl"),
              "launch 3 has fresh current");
        check(!std::filesystem::exists(root / L"prev" / L"session1.jsonl"), "launch 3 deleted old prev");
        check(std::filesystem::exists(root / L"prev" / L"session2.jsonl"), "launch 3 moved session 2 to prev");

        std::filesystem::remove_all(root, ec);
    }

    std::printf("%s", line.c_str());
    std::printf("common tests passed\n");
}
