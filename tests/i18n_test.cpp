// Written by NFG.
#include "../host/i18n.hpp"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

#define CHECK(cond)                                                                                   \
    do {                                                                                              \
        if (!(cond)) {                                                                                \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                      \
            std::exit(1);                                                                             \
        }                                                                                             \
    } while (0)

int main() {
    namespace fs = std::filesystem;
    const fs::path root = fs::current_path();
    nocturne::i18n::init(root, "es");

    const auto langs = nocturne::i18n::available_languages();
    CHECK(langs.size() >= 3);
    CHECK(langs[0].code == "en");

    CHECK(nocturne::i18n::active_code() == "es");
    CHECK(nocturne::i18n::active_native_name() == "Espa\xC3\xB1ol");
    CHECK(nocturne::i18n::tr("qm.main.resume", "Resume Game") == "Reanudar partida");
    CHECK(nocturne::i18n::tr("nonexistent.key", "Fallback") == "Fallback");
    CHECK(nocturne::i18n::tr_fmt("launcher.lang_prefix", "Lang: {0}", {"Espa\xC3\xB1ol"}) == "Idioma: Espa\xC3\xB1ol");
    // Ensure tr_fmt does not double-substitute placeholders present inside arg values
    CHECK(nocturne::i18n::tr_fmt("nonexistent.fmt", "{0} / {1}", {"{1}", "safe"}) == "{1} / safe");

    CHECK(nocturne::i18n::set_language("it"));
    CHECK(nocturne::i18n::active_code() == "it");
    CHECK(nocturne::i18n::tr("qm.main.resume", "Resume Game") == "Riprendi partita");

    // Unknown language cleanly falls back to English
    CHECK(!nocturne::i18n::set_language("xx_unknown"));
    CHECK(nocturne::i18n::active_code() == "en");
    CHECK(nocturne::i18n::tr("qm.main.resume", "Resume Game") == "Resume Game");

    // Test \uXXXX + lone surrogate + malformed array [} + UTF-8 BOM + achievement ID lookup in a temp pack
    const fs::path tmp = fs::temp_directory_path() / "nocturne_i18n_test";
    fs::create_directories(tmp / "assets" / "lang");
    {
        std::ofstream f(tmp / "assets" / "lang" / "fr.json", std::ios::binary);
        f << "\xEF\xBB\xBF"
          << R"({"_meta":{"code":"fr","name":"French","native_name":"Fran\u00e7ais"},"strings":{"ach.demo.title":"R\u00e9veil","bad_surr":"\uD800"}})";
    }
    {
        std::ofstream f(tmp / "assets" / "lang" / "broken.json", std::ios::binary);
        f << R"({"bad":[},"strings":{"x":"y"}})";
    }
    nocturne::i18n::init(tmp, "fr");
    CHECK(nocturne::i18n::active_code() == "fr");
    CHECK(nocturne::i18n::active_native_name() == "Fran\xC3\xA7" "ais");
    CHECK(nocturne::i18n::tr("ach.demo.title", "Awakening") == "R\xC3\xA9veil");
    CHECK(nocturne::i18n::tr("ach.demo.desc", "Default Desc") == "Default Desc");
    CHECK(nocturne::i18n::tr("bad_surr", "") == "\xEF\xBF\xBD");

    std::error_code ec;
    fs::remove_all(tmp, ec);
    std::printf("i18n_test: ALL PASSED\n");
    return 0;
}
