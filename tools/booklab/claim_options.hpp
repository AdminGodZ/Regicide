#pragma once

#include <algorithm>
#include <string_view>

// Shared command line only. The search and the referee evaluate the
// certificate, the board and the table result independently.
struct ClaimOptions {
    bool hold = false;
    bool to_six = false;

    ClaimOptions(int& argc, char** argv) {
        while (argc > 1) {
            const std::string_view flag(argv[argc - 1]);
            if (flag == "--hold" && !hold) hold = true;
            else if (flag == "--to-six" && !to_six) to_six = true;
            else break;
            --argc;
        }
    }

    int limit(int available) const { return to_six ? std::min(6, available) : available; }
};
