// Regression coverage for the vendored stb_image safety update (v2.30 -> v2.34).
// Exercises the same stb_image entry points used by ImageLoader/tinygltf and
// directly covers allocation-overflow guards and malformed input handling.

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

int failures = 0;

void expect(bool condition, const std::string& message) {
    if (!condition) {
        ++failures;
        std::cerr << "FAIL: " << message << "\n";
    } else {
        std::cout << "PASS: " << message << "\n";
    }
}

void append_be32(std::vector<unsigned char>& out, uint32_t value) {
    out.push_back(static_cast<unsigned char>((value >> 24) & 0xFF));
    out.push_back(static_cast<unsigned char>((value >> 16) & 0xFF));
    out.push_back(static_cast<unsigned char>((value >> 8) & 0xFF));
    out.push_back(static_cast<unsigned char>(value & 0xFF));
}

std::vector<unsigned char> make_png_with_dimensions(uint32_t width, uint32_t height,
                                                    unsigned char depth, unsigned char color) {
    std::vector<unsigned char> png = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
    };
    append_be32(png, 13);
    png.insert(png.end(), {'I', 'H', 'D', 'R'});
    append_be32(png, width);
    append_be32(png, height);
    png.push_back(depth);
    png.push_back(color);
    png.push_back(0); // compression
    png.push_back(0); // filter
    png.push_back(0); // interlace
    append_be32(png, 0); // CRC (not validated by stb_image)
    append_be32(png, 0);
    png.insert(png.end(), {'I', 'E', 'N', 'D'});
    append_be32(png, 0); // CRC
    return png;
}

// Valid 2x2 RGBA PNG.
const unsigned char kPng2x2Rgba[83] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02,
    0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xb6, 0x0d, 0x24, 0x00, 0x00, 0x00,
    0x1a, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0,
    0x9f, 0xe1, 0x3f, 0x43, 0x03, 0x13, 0x23, 0xc3, 0x7f, 0x86, 0xff, 0x0c,
    0x0c, 0x07, 0x00, 0x3a, 0xb7, 0x06, 0x3f, 0xa7, 0x74, 0xa7, 0x9c, 0x00,
    0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
};

// Valid 8x8 RGB JPEG.
const unsigned char kJpeg8x8[665] = {
    0xff, 0xd8, 0xff, 0xe0, 0x00, 0x10, 0x4a, 0x46, 0x49, 0x46, 0x00, 0x01,
    0x01, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xff, 0xdb, 0x00, 0x43,
    0x00, 0x03, 0x02, 0x02, 0x03, 0x02, 0x02, 0x03, 0x03, 0x03, 0x03, 0x04,
    0x03, 0x03, 0x04, 0x05, 0x08, 0x05, 0x05, 0x04, 0x04, 0x05, 0x0a, 0x07,
    0x07, 0x06, 0x08, 0x0c, 0x0a, 0x0c, 0x0c, 0x0b, 0x0a, 0x0b, 0x0b, 0x0d,
    0x0e, 0x12, 0x10, 0x0d, 0x0e, 0x11, 0x0e, 0x0b, 0x0b, 0x10, 0x16, 0x10,
    0x11, 0x13, 0x14, 0x15, 0x15, 0x15, 0x0c, 0x0f, 0x17, 0x18, 0x16, 0x14,
    0x18, 0x12, 0x14, 0x15, 0x14, 0xff, 0xdb, 0x00, 0x43, 0x01, 0x03, 0x04,
    0x04, 0x05, 0x04, 0x05, 0x09, 0x05, 0x05, 0x09, 0x14, 0x0d, 0x0b, 0x0d,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14, 0x14,
    0x14, 0x14, 0xff, 0xc0, 0x00, 0x11, 0x08, 0x00, 0x08, 0x00, 0x08, 0x03,
    0x01, 0x22, 0x00, 0x02, 0x11, 0x01, 0x03, 0x11, 0x01, 0xff, 0xc4, 0x00,
    0x1f, 0x00, 0x00, 0x01, 0x05, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
    0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x10, 0x00,
    0x02, 0x01, 0x03, 0x03, 0x02, 0x04, 0x03, 0x05, 0x05, 0x04, 0x04, 0x00,
    0x00, 0x01, 0x7d, 0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21,
    0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14, 0x32, 0x81,
    0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24,
    0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25,
    0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a,
    0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56,
    0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a,
    0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86,
    0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99,
    0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3,
    0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6,
    0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9,
    0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1,
    0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xc4, 0x00,
    0x1f, 0x01, 0x00, 0x03, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01,
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x05,
    0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0xff, 0xc4, 0x00, 0xb5, 0x11, 0x00,
    0x02, 0x01, 0x02, 0x04, 0x04, 0x03, 0x04, 0x07, 0x05, 0x04, 0x04, 0x00,
    0x01, 0x02, 0x77, 0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31,
    0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32, 0x81, 0x08,
    0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15,
    0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18,
    0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39,
    0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55,
    0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84,
    0x85, 0x86, 0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
    0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9, 0xaa,
    0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4,
    0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7,
    0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea,
    0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa, 0xff, 0xda, 0x00,
    0x0c, 0x03, 0x01, 0x00, 0x02, 0x11, 0x03, 0x11, 0x00, 0x3f, 0x00, 0xe1,
    0xbe, 0x14, 0x7e, 0xca, 0x9f, 0xea, 0x7f, 0xd0, 0xfd, 0x3f, 0x86, 0x8a,
    0x28, 0xaf, 0xe7, 0xcc, 0xdb, 0x89, 0xf3, 0x3f, 0xad, 0x3f, 0xde, 0x1e,
    0xff, 0x00, 0x87, 0xbc, 0x63, 0x9c, 0x7f, 0x61, 0x52, 0xfd, 0xef, 0xf5,
    0x65, 0xe6, 0x7f, 0xff, 0xd9,
};

// Valid 2x2 16-bit grayscale PNG (values 0x0000, 0x8000, 0xFFFF, 0x1234).
const unsigned char kPng16Gray2x2[75] = {
    0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a, 0x00, 0x00, 0x00, 0x0d,
    0x49, 0x48, 0x44, 0x52, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02,
    0x10, 0x00, 0x00, 0x00, 0x00, 0x07, 0x4d, 0x8e, 0xbb, 0x00, 0x00, 0x00,
    0x12, 0x49, 0x44, 0x41, 0x54, 0x78, 0x9c, 0x63, 0x60, 0x60, 0x68, 0x60,
    0x60, 0xf8, 0xff, 0x5f, 0xc8, 0x04, 0x00, 0x0a, 0xdb, 0x02, 0xc5, 0x4c,
    0xa1, 0x04, 0xbf, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44, 0xae,
    0x42, 0x60, 0x82,
};

// Valid 2x2 16-bit PGM (P5) with big-endian samples matching kPng16Gray2x2.
const unsigned char kPnm16Gray2x2[21] = {
    0x50, 0x35, 0x0a, 0x32, 0x20, 0x32, 0x0a, 0x36, 0x35, 0x35, 0x33, 0x35,
    0x0a, 0x00, 0x00, 0x80, 0x00, 0xff, 0xff, 0x12, 0x34,
};

// Valid 2x2 Radiance HDR.
const unsigned char kHdr2x2[61] = {
    0x23, 0x3f, 0x52, 0x41, 0x44, 0x49, 0x41, 0x4e, 0x43, 0x45, 0x0a, 0x46,
    0x4f, 0x52, 0x4d, 0x41, 0x54, 0x3d, 0x33, 0x32, 0x2d, 0x62, 0x69, 0x74,
    0x5f, 0x72, 0x6c, 0x65, 0x5f, 0x72, 0x67, 0x62, 0x65, 0x0a, 0x0a, 0x2d,
    0x59, 0x20, 0x32, 0x20, 0x2b, 0x58, 0x20, 0x32, 0x0a, 0x80, 0x40, 0x20,
    0x81, 0xff, 0x80, 0x40, 0x82, 0x40, 0x20, 0x10, 0x80, 0xc8, 0x64, 0x32,
    0x81,
};

// Valid 1x1 GIF.
const unsigned char kGif1x1[43] = {
    0x47, 0x49, 0x46, 0x38, 0x37, 0x61, 0x01, 0x00, 0x01, 0x00, 0x81, 0x00,
    0x00, 0xff, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x2c, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0x08,
    0x04, 0x00, 0x01, 0x04, 0x04, 0x00, 0x3b,
};

void test_valid_formats() {
    int w = 0, h = 0, c = 0;

    // PNG (RGBA).
    stbi_uc* png = stbi_load_from_memory(kPng2x2Rgba, static_cast<int>(sizeof(kPng2x2Rgba)),
                                        &w, &h, &c, STBI_rgb_alpha);
    expect(png != nullptr, "valid PNG decodes");
    if (png) {
        const unsigned char expected[16] = {
            255, 0, 0, 255,
            0, 255, 0, 128,
            0, 0, 255, 255,
            255, 255, 0, 64,
        };
        expect(w == 2 && h == 2, "PNG dimensions preserved");
        expect(c == 4, "PNG channel count reported");
        expect(std::memcmp(png, expected, sizeof(expected)) == 0, "PNG RGBA pixels preserved");
        stbi_image_free(png);
    }
    int iw = 0, ih = 0, ic = 0;
    expect(stbi_info_from_memory(kPng2x2Rgba, static_cast<int>(sizeof(kPng2x2Rgba)),
                                 &iw, &ih, &ic) == 1 && iw == 2 && ih == 2,
           "valid PNG info probe succeeds");

    // JPEG (RGB expanded to RGBA).
    stbi_uc* jpeg = stbi_load_from_memory(kJpeg8x8, static_cast<int>(sizeof(kJpeg8x8)),
                                         &w, &h, &c, STBI_rgb_alpha);
    expect(jpeg != nullptr, "valid JPEG decodes");
    if (jpeg) {
        expect(w == 8 && h == 8, "JPEG dimensions preserved");
        bool alpha_opaque = true;
        for (int i = 0; i < 8 * 8; ++i) {
            alpha_opaque = alpha_opaque && (jpeg[i * 4 + 3] == 255);
        }
        expect(alpha_opaque, "JPEG RGBA expansion sets opaque alpha");
        stbi_image_free(jpeg);
    }

    // 16-bit PNG through both 8-bit and 16-bit APIs, converting grayscale to RGBA.
    stbi_uc* png16_8 = stbi_load_from_memory(kPng16Gray2x2, static_cast<int>(sizeof(kPng16Gray2x2)),
                                            &w, &h, &c, STBI_rgb_alpha);
    expect(png16_8 != nullptr, "valid 16-bit PNG decodes through 8-bit API");
    if (png16_8) {
        const unsigned char expected[16] = {
            0, 0, 0, 255,
            128, 128, 128, 255,
            255, 255, 255, 255,
            18, 18, 18, 255,
        };
        expect(w == 2 && h == 2, "16-bit PNG dimensions preserved");
        expect(std::memcmp(png16_8, expected, sizeof(expected)) == 0,
               "16-bit grayscale PNG expands and scales to RGBA8");
        stbi_image_free(png16_8);
    }
    expect(stbi_is_16_bit_from_memory(kPng16Gray2x2, static_cast<int>(sizeof(kPng16Gray2x2))) != 0,
           "16-bit PNG detected by stbi_is_16_bit_from_memory");
    expect(stbi_is_16_bit_from_memory(kPng2x2Rgba, static_cast<int>(sizeof(kPng2x2Rgba))) == 0,
           "8-bit PNG not reported as 16-bit");

    stbi__uint16* png16_16 = stbi_load_16_from_memory(kPng16Gray2x2,
                                                      static_cast<int>(sizeof(kPng16Gray2x2)),
                                                      &w, &h, &c, STBI_rgb_alpha);
    expect(png16_16 != nullptr, "valid 16-bit PNG decodes through 16-bit API");
    if (png16_16) {
        const stbi__uint16 expected[16] = {
            0x0000, 0x0000, 0x0000, 0xFFFF,
            0x8000, 0x8000, 0x8000, 0xFFFF,
            0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
            0x1234, 0x1234, 0x1234, 0xFFFF,
        };
        expect(std::memcmp(png16_16, expected, sizeof(expected)) == 0,
               "16-bit grayscale PNG expands to RGBA16");
        stbi_image_free(png16_16);
    }

    // 16-bit PNM (big-endian input converted to native samples).
    stbi_uc* pnm8 = stbi_load_from_memory(kPnm16Gray2x2, static_cast<int>(sizeof(kPnm16Gray2x2)),
                                         &w, &h, &c, STBI_rgb_alpha);
    expect(pnm8 != nullptr, "valid 16-bit PNM decodes through 8-bit API");
    if (pnm8) {
        const unsigned char expected[16] = {
            0, 0, 0, 255,
            128, 128, 128, 255,
            255, 255, 255, 255,
            18, 18, 18, 255,
        };
        expect(w == 2 && h == 2, "16-bit PNM dimensions preserved");
        expect(std::memcmp(pnm8, expected, sizeof(expected)) == 0,
               "16-bit PNM expands and scales to RGBA8");
        stbi_image_free(pnm8);
    }
    stbi__uint16* pnm16 = stbi_load_16_from_memory(kPnm16Gray2x2,
                                                  static_cast<int>(sizeof(kPnm16Gray2x2)),
                                                  &w, &h, &c, STBI_rgb_alpha);
    expect(pnm16 != nullptr, "valid 16-bit PNM decodes through 16-bit API");
    if (pnm16) {
        const stbi__uint16 expected[16] = {
            0x0000, 0x0000, 0x0000, 0xFFFF,
            0x8000, 0x8000, 0x8000, 0xFFFF,
            0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF,
            0x1234, 0x1234, 0x1234, 0xFFFF,
        };
        expect(std::memcmp(pnm16, expected, sizeof(expected)) == 0,
               "16-bit PNM endianness conversion preserves samples");
        stbi_image_free(pnm16);
    }

    // HDR (4-channel and 3-channel requests, matching ImageLoader call sites).
    float* hdr = stbi_loadf_from_memory(kHdr2x2, static_cast<int>(sizeof(kHdr2x2)),
                                       &w, &h, &c, 4);
    expect(hdr != nullptr, "valid HDR decodes");
    if (hdr) {
        expect(w == 2 && h == 2, "HDR dimensions preserved");
        bool finite = true;
        for (int i = 0; i < 2 * 2 * 4; ++i) {
            finite = finite && std::isfinite(hdr[i]);
        }
        expect(finite, "HDR reconstructed values are finite");
        expect(hdr[0] > 0.0f && hdr[3] == 1.0f, "HDR RGBE reconstruction and alpha are valid");
        stbi_image_free(hdr);
    }
    float* hdr3 = stbi_loadf_from_memory(kHdr2x2, static_cast<int>(sizeof(kHdr2x2)),
                                        &w, &h, &c, 3);
    expect(hdr3 != nullptr, "valid HDR decodes with three-channel request");
    if (hdr3) {
        bool finite = true;
        for (int i = 0; i < 2 * 2 * 3; ++i) {
            finite = finite && std::isfinite(hdr3[i]);
        }
        expect(w == 2 && h == 2 && finite, "HDR three-channel output is finite");
        stbi_image_free(hdr3);
    }

    // GIF (single-frame path used by ImageLoader).
    stbi_uc* gif = stbi_load_from_memory(kGif1x1, static_cast<int>(sizeof(kGif1x1)),
                                        &w, &h, &c, STBI_rgb_alpha);
    expect(gif != nullptr, "valid GIF decodes");
    if (gif) {
        expect(w == 1 && h == 1 && gif[3] == 255, "GIF dimensions and opaque alpha preserved");
        stbi_image_free(gif);
    }
}

void test_invalid_inputs() {
    const unsigned char junk[32] = {
        0xFF, 0x00, 0xDE, 0xAD, 0xBE, 0xEF, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66,
        0x77, 0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0x01, 0x02, 0x03, 0x04,
        0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B, 0x0C,
    };
    int w = 0, h = 0, c = 0;
    stbi_uc* px = stbi_load_from_memory(junk, static_cast<int>(sizeof(junk)), &w, &h, &c, STBI_rgb_alpha);
    expect(px == nullptr, "unrecognized image data rejected");
    if (px) stbi_image_free(px);
    float* fp = stbi_loadf_from_memory(junk, static_cast<int>(sizeof(junk)), &w, &h, &c, 4);
    expect(fp == nullptr, "unrecognized HDR image data rejected");
    if (fp) stbi_image_free(fp);

    // Declared PNG dimensions exceed STBI_MAX_DIMENSIONS.
    const std::vector<unsigned char> huge_png = make_png_with_dimensions((1u << 24) + 1u, 1, 16, 0);
    expect(stbi_info_from_memory(huge_png.data(), static_cast<int>(huge_png.size()), &w, &h, &c) == 0,
           "PNG dimensions over STBI_MAX_DIMENSIONS rejected by info probe");
    px = stbi_load_from_memory(huge_png.data(), static_cast<int>(huge_png.size()),
                               &w, &h, &c, STBI_rgb_alpha);
    expect(px == nullptr, "PNG dimensions over STBI_MAX_DIMENSIONS rejected by loader");
    if (px) stbi_image_free(px);

    // Declared 16-bit PNG dimensions overflow the allocation-size computation.
    const std::vector<unsigned char> overflow_png = make_png_with_dimensions(32768, 32768, 16, 0);
    px = stbi_load_from_memory(overflow_png.data(), static_cast<int>(overflow_png.size()),
                               &w, &h, &c, STBI_rgb_alpha);
    expect(px == nullptr, "16-bit PNG dimensions that overflow size math are rejected");
    if (px) stbi_image_free(px);

    // Declared 16-bit PNM dimensions overflow the allocation-size computation.
    const unsigned char huge_pnm[] = {
        'P', '5', '\n', '6', '5', '5', '3', '5', ' ', '6', '5', '5', '3', '5',
        '\n', '6', '5', '5', '3', '5', '\n', 0x12, 0x34, 0x56, 0x78,
    };
    px = stbi_load_from_memory(huge_pnm, static_cast<int>(sizeof(huge_pnm)), &w, &h, &c, STBI_rgb_alpha);
    expect(px == nullptr, "PNM dimensions that overflow size math are rejected");
    if (px) stbi_image_free(px);
    stbi__uint16* px16 = stbi_load_16_from_memory(huge_pnm, static_cast<int>(sizeof(huge_pnm)),
                                                 &w, &h, &c, STBI_rgb_alpha);
    expect(px16 == nullptr, "16-bit PNM dimensions that overflow size math are rejected");
    if (px16) stbi_image_free(px16);

    // Incomplete streams for each supported format.
    expect(stbi_load_from_memory(kPng2x2Rgba, 8, &w, &h, &c, STBI_rgb_alpha) == nullptr,
           "truncated PNG rejected");
    expect(stbi_load_from_memory(kJpeg8x8, 2, &w, &h, &c, STBI_rgb_alpha) == nullptr,
           "truncated JPEG rejected");
    expect(stbi_load_from_memory(kPng16Gray2x2, 8, &w, &h, &c, STBI_rgb_alpha) == nullptr,
           "truncated 16-bit PNG rejected");
    expect(stbi_load_from_memory(kPnm16Gray2x2, 8, &w, &h, &c, STBI_rgb_alpha) == nullptr,
           "truncated PNM rejected");
    fp = stbi_loadf_from_memory(kHdr2x2, 16, &w, &h, &c, 4);
    expect(fp == nullptr, "truncated HDR rejected");
    if (fp) stbi_image_free(fp);
    expect(stbi_load_from_memory(kGif1x1, 6, &w, &h, &c, STBI_rgb_alpha) == nullptr,
           "truncated GIF rejected");

    // Invalid PNG bit-depth/color-type combination.
    const std::vector<unsigned char> bad_png = make_png_with_dimensions(1, 1, 4, 2);
    px = stbi_load_from_memory(bad_png.data(), static_cast<int>(bad_png.size()),
                               &w, &h, &c, STBI_rgb_alpha);
    expect(px == nullptr, "PNG with sub-byte truecolor rejected");
    if (px) stbi_image_free(px);
}

void test_allocation_overflow_guards() {
    // Directly cover the conversion-size overflow guard fixed upstream by cb0ca22.
    expect(stbi__mad4sizes_valid(4, 65536, 32768, 2, 0) == 0,
           "mad4 size validation rejects overflowing conversion dimensions");
    expect(stbi__malloc_mad4(4, 65536, 32768, 2, 0) == nullptr,
           "malloc_mad4 returns null for overflowing conversion dimensions");

    stbi__uint16* input = static_cast<stbi__uint16*>(STBI_MALLOC(sizeof(stbi__uint16)));
    if (!input) {
        expect(false, "test allocation for conversion guard");
        return;
    }
    input[0] = 0x7FFF;
    stbi__uint16* rejected = stbi__convert_format16(input, 1, 4, 65536u, 32768u);
    expect(rejected == nullptr, "stbi__convert_format16 rejects overflowing allocation size");
    if (rejected) stbi_image_free(rejected);

    // Sanity check that the valid conversion path still works.
    stbi__uint16* small = static_cast<stbi__uint16*>(STBI_MALLOC(sizeof(stbi__uint16)));
    if (!small) {
        expect(false, "test allocation for valid conversion");
        return;
    }
    small[0] = 0x1234;
    stbi__uint16* converted = stbi__convert_format16(small, 1, 4, 1u, 1u);
    expect(converted != nullptr, "stbi__convert_format16 accepts valid dimensions");
    if (converted) {
        expect(converted[0] == 0x1234 && converted[1] == 0x1234 && converted[2] == 0x1234 &&
                   converted[3] == 0xFFFF,
               "stbi__convert_format16 grayscale-to-RGBA values preserved");
        stbi_image_free(converted);
    }
}

void test_truncated_robustness() {
    struct Fixture {
        const char* name;
        const unsigned char* data;
        int size;
    };
    const Fixture fixtures[] = {
        {"PNG", kPng2x2Rgba, static_cast<int>(sizeof(kPng2x2Rgba))},
        {"JPEG", kJpeg8x8, static_cast<int>(sizeof(kJpeg8x8))},
        {"16-bit PNG", kPng16Gray2x2, static_cast<int>(sizeof(kPng16Gray2x2))},
        {"16-bit PNM", kPnm16Gray2x2, static_cast<int>(sizeof(kPnm16Gray2x2))},
        {"HDR", kHdr2x2, static_cast<int>(sizeof(kHdr2x2))},
        {"GIF", kGif1x1, static_cast<int>(sizeof(kGif1x1))},
    };

    for (const Fixture& fixture : fixtures) {
        for (int length = 0; length < fixture.size; ++length) {
            int w = 0, h = 0, c = 0;
            stbi_uc* decoded = stbi_load_from_memory(fixture.data, length, &w, &h, &c, STBI_rgb_alpha);
            if (decoded) stbi_image_free(decoded);
            if (std::string(fixture.name) == "HDR") {
                float* decoded_hdr = stbi_loadf_from_memory(fixture.data, length, &w, &h, &c, 4);
                if (decoded_hdr) stbi_image_free(decoded_hdr);
            }
        }
        // Full-size decodes must still succeed after exercising truncation paths.
        int w = 0, h = 0, c = 0;
        stbi_uc* decoded = stbi_load_from_memory(fixture.data, fixture.size, &w, &h, &c, STBI_rgb_alpha);
        if (decoded) stbi_image_free(decoded);
        else if (std::string(fixture.name) != "HDR") {
            expect(false, std::string("fixture remains decodable after truncation sweep: ") + fixture.name);
        }
    }
    expect(true, "truncated-input sweep completed without crashes or sanitizer findings");
}

} // namespace

int main() {
    test_valid_formats();
    test_invalid_inputs();
    test_allocation_overflow_guards();
    test_truncated_robustness();

    if (failures != 0) {
        std::cerr << failures << " stb_image security regression check(s) failed.\n";
        return 1;
    }
    std::cout << "All stb_image security regression checks passed.\n";
    return 0;
}
