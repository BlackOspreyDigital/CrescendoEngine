#include "LauncherApp.hpp"

#include <cstdio>
#include <string>

int main(int argc, char* argv[]) {
    std::string sdkPrefix;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--sdk-prefix" && i + 1 < argc) {
            sdkPrefix = argv[++i];
        } else if (argument.rfind("--sdk-prefix=", 0) == 0) {
            sdkPrefix = argument.substr(std::string("--sdk-prefix=").size());
        } else if (argument == "--help" || argument == "-h") {
            std::printf("SpectraLauncher [--sdk-prefix <absolute-prefix>]\n");
            return 0;
        }
    }

    SpectraLauncher::LauncherApp app;
    return app.Run(sdkPrefix, argv[0]);
}
