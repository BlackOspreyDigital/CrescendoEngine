#include "modules/image/MaterialMipFilter.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <iostream>

using namespace Crescendo;

int main() {
    // Two rows of footprints containing respectively 2, 1, 1 and 0 opaque texels.
    std::array<uint8_t, 8 * 4 * 4> base{};
    for (std::size_t y = 0; y < 4; ++y) {
        for (std::size_t x = 0; x < 8; ++x) {
            auto* pixel = base.data() + (y * 8 + x) * 4;
            pixel[0] = static_cast<uint8_t>(30 * x);
            pixel[1] = static_cast<uint8_t>(60 * y);
            pixel[2] = 140;
            pixel[3] = y % 2 == 0 && (x < 3 || x == 4) ? 255 : 0;
        }
    }

    std::array<uint8_t, 4 * 2 * 4> filtered{};
    filterMaterialMip(base.data(), 8, 4, filtered.data(), MaterialTextureRole::Color);
    for (const uint8_t cutoff : {153, 52}) {
        const double target = materialAlphaCoverage(base.data(), 32, cutoff);
        auto mip = filtered;
        preserveMaterialAlphaCoverage(mip.data(), 8, cutoff, target);
        if (target != 0.25 || materialAlphaCoverage(filtered.data(), 8, cutoff) == target ||
            materialAlphaCoverage(mip.data(), 8, cutoff) != target) {
            std::cerr << "Filtered foliage lost coverage at cutoff " << int(cutoff) << '\n';
            return 1;
        }
        for (std::size_t i = 0; i < mip.size(); ++i) {
            if ((i % 4 != 3 && mip[i] != filtered[i]) || (filtered[i] == 0 && mip[i] != 0)) {
                std::cerr << "Coverage correction changed RGB or filled a transparent texel\n";
                return 1;
            }
        }
    }

    std::array<uint8_t, 7 * 4> odd{};
    odd[5 * 4 + 3] = odd[6 * 4 + 3] = 255;
    std::array<uint8_t, 3 * 4> oddMip{};
    filterMaterialMip(odd.data(), 7, 1, oddMip.data(), MaterialTextureRole::Color);
    const double oddCoverage = materialAlphaCoverage(odd.data(), 7, 230);
    preserveMaterialAlphaCoverage(oddMip.data(), 3, 230, oddCoverage);
    if (oddMip[3] != 0 || oddMip[7] != 0 || oddMip[11] < 230) {
        std::cerr << "Odd-sized mip lost coverage on the trailing edge\n";
        return 1;
    }

    std::array<uint8_t, 4> last{0, 128, 255, 180};
    preserveMaterialAlphaCoverage(last.data(), 1, 100, oddCoverage);
    if (last[3] >= 100) {
        std::cerr << "One-texel mip rounded sparse coverage up to a solid silhouette\n";
        return 1;
    }
}
