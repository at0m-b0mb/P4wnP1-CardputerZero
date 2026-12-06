// Application config: the setup_shown flag round-trips and coexists with
// dark_mode and with keys the parser does not own.
#include "../src/app/application_config.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

using app::ApplicationConfig;
using app::load_application_config;
using app::save_application_config;

static int failures = 0;
static void expect(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) {
        ++failures;
    }
}

static std::string slurp(const std::string& path) {
    std::ifstream in(path);
    std::ostringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

static bool contains(const std::string& haystack, const std::string& needle) {
    return haystack.find(needle) != std::string::npos;
}

int main() {
    const auto dir = std::filesystem::temp_directory_path() / "p4wnp1_cfg_test";
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "p4wnp1_panel.conf").string();

    // 1. setup_shown defaults false and round-trips true.
    {
        ApplicationConfig cfg;
        expect(!cfg.setup_shown, "setup_shown defaults to false");
        cfg.dark_mode = false;
        cfg.setup_shown = true;
        std::string err;
        expect(save_application_config(path, cfg, err), "save with setup_shown=true");

        ApplicationConfig back;
        expect(load_application_config(path, back, err), "reload");
        expect(back.setup_shown, "setup_shown persisted true");
        expect(!back.dark_mode, "dark_mode persisted false");
    }

    // 2. Toggling dark_mode via a fresh struct that already carries setup_shown
    //    keeps both (this mirrors the app's load-modify-save).
    {
        ApplicationConfig cfg;
        std::string err;
        load_application_config(path, cfg, err);  // setup_shown=true from step 1
        cfg.dark_mode = true;                     // user flips theme
        expect(save_application_config(path, cfg, err), "save after theme flip");

        ApplicationConfig back;
        load_application_config(path, back, err);
        expect(back.dark_mode && back.setup_shown, "both flags survive a theme flip");

        const std::string text = slurp(path);
        expect(contains(text, "dark_mode=yes"), "file has dark_mode=yes");
        expect(contains(text, "setup_shown=yes"), "file has setup_shown=yes");
    }

    // 3. A hand-written config with an unknown key keeps that key after a save.
    {
        {
            std::ofstream out(path, std::ios::trunc);
            out << "[application]\n"
                << "dark_mode=no\n"
                << "# a human comment\n"
                << "custom_key=keepme\n";
        }
        ApplicationConfig cfg;
        std::string err;
        load_application_config(path, cfg, err);
        cfg.setup_shown = true;
        expect(save_application_config(path, cfg, err), "save preserves unknown keys");

        const std::string text = slurp(path);
        expect(contains(text, "custom_key=keepme"), "unknown key preserved");
        expect(contains(text, "# a human comment"), "comment preserved");
        expect(contains(text, "setup_shown=yes"), "setup_shown added to existing section");
    }

    // 4. One bad value does not cost the keys after it. The loader used to
    //    stop at "dark_mode=on", the following save wrote defaults for
    //    everything it had not reached, and setup_shown=yes became no.
    {
        {
            std::ofstream out(path, std::ios::trunc);
            out << "[application]\n"
                << "dark_mode=on\n"
                << "setup_shown=yes\n"
                << "network_mode=share\n";
        }
        ApplicationConfig cfg;
        std::string err;
        expect(load_application_config(path, cfg, err), "a bad value does not fail the load");
        expect(!err.empty(), "...but is named for the log");
        expect(!cfg.dark_mode, "...and that key keeps its default");
        expect(cfg.setup_shown, "keys after a bad value are still read");
        expect(cfg.network_mode == "share", "...all of them");
    }

    // 5. The save replaces the file whole: no temp file is left beside it,
    //    and what lands is complete.
    {
        ApplicationConfig cfg;
        cfg.setup_shown = true;
        cfg.dark_mode = true;
        std::string err;
        expect(save_application_config(path, cfg, err), "save by write-and-rename");
        expect(!std::filesystem::exists(path + ".tmp"), "...leaves no temp file behind");
        ApplicationConfig back;
        expect(load_application_config(path, back, err) && back.dark_mode && back.setup_shown,
               "...and the renamed file is the whole config");
    }

    std::filesystem::remove_all(dir);
    std::printf("\n%s\n", failures ? "APP CONFIG FAILURES" : "ALL APP CONFIG CHECKS PASS");
    return failures ? 1 : 0;
}
