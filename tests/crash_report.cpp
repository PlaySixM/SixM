// server/crash_report.hpp: "crash <dir>" faults on purpose; "check <dir>" verifies the report it left.
#include "server/crash_report.hpp"
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const std::filesystem::path dir = argv[2];
    if (std::strcmp(argv[1], "crash") == 0) {
#ifdef _WIN32
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);  // no Windows Error Reporting dialog
#endif
        if (!sixm::crash::install(dir, "test")) return 3;
        volatile int* p = nullptr;
        *p = 1;  // the fault under test
        return 4;
    }
    int text = 0, dumps = 0;
    for (const auto& e : std::filesystem::directory_iterator(dir)) {
        if (e.path().extension() == ".dmp") ++dumps;
        if (e.path().extension() != ".txt") continue;
        std::ifstream f(e.path());
        std::stringstream s;
        s << f.rdbuf();
        if (s.str().find("sixm-server test crashed") != std::string::npos) ++text;
    }
#ifdef _WIN32
    const bool ok = text == 1 && dumps == 1;
#else
    const bool ok = text == 1;
#endif
    std::printf("crash report: %d note(s), %d dump(s): %s\n", text, dumps, ok ? "ok" : "MISSING");
    return ok ? 0 : 1;
}
