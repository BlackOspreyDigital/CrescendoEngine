#include <crescendo/SpectraHost.hpp>

#ifdef __linux__
#include "servers/display/CrescendoWindowIcon.hpp"
#endif

int main(int argc, char* argv[]) {
#ifdef __linux__
    Crescendo::SetCrescendoDesktopId("io.github.blackospreydigital.Spectra");
#endif
    return RunSpectra(argc, argv);
}
