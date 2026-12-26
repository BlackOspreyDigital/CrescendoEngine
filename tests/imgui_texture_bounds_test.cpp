// Regression coverage for ImGui texture allocation size hardening.

#include "imgui.h"

#include <iostream>

namespace {

int failures = 0;

void expect(bool condition, const char* message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << "\n";
    } else {
        std::cout << "PASS: " << message << "\n";
    }
}

} // namespace

int main() {
    {
        ImTextureData texture;
        texture.Create(ImTextureFormat_RGBA32, 65536, 65536);
        expect(texture.Pixels == nullptr, "overflowing RGBA32 texture size is rejected");
        expect(texture.Status == ImTextureStatus_Destroyed, "rejected texture stays destroyed");
    }
    {
        ImTextureData texture;
        texture.Create(ImTextureFormat_Alpha8, 65536, 65536);
        expect(texture.Pixels == nullptr, "overflowing Alpha8 texture size is rejected");
        expect(texture.Status == ImTextureStatus_Destroyed, "rejected Alpha8 texture stays destroyed");
    }
    {
        ImTextureData texture;
        texture.Create(ImTextureFormat_RGBA32, 0, 4);
        expect(texture.Pixels == nullptr, "zero-width texture is rejected");
        expect(texture.Status == ImTextureStatus_Destroyed, "zero-width texture stays destroyed");
    }
    {
        ImTextureData texture;
        texture.Create(ImTextureFormat_RGBA32, 4, 4);
        expect(texture.Pixels != nullptr, "valid texture still allocates");
        expect(texture.Status == ImTextureStatus_WantCreate, "valid texture is queued for creation");
        if (texture.Pixels != nullptr) {
            expect(texture.GetSizeInBytes() == 64, "valid texture size is preserved");
            expect(texture.Pixels[0] == 0, "valid texture pixels are zeroed");
        }
    }

    if (failures != 0) {
        std::cerr << failures << " ImGui texture bounds check(s) failed.\n";
        return 1;
    }
    std::cout << "All ImGui texture bounds checks passed.\n";
    return 0;
}
