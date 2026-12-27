// Phase 4 Miniaudio validation: deterministic decoding/playback tests using
// ma_engine_config.noDevice and in-memory decoders (no audio device required).

#define MINIAUDIO_IMPLEMENTATION
#include "deps/miniaudio.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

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

thread_local size_t g_testAllocationLimit = static_cast<size_t>(-1);

struct TestAllocationState {
    size_t failMallocSize = 0;
    size_t liveAllocations = 0;
    bool injectedFailure = false;
};

void* test_alloc(size_t size, void* userData) {
    auto* state = static_cast<TestAllocationState*>(userData);
    if (state && state->failMallocSize != 0 && size == state->failMallocSize) {
        state->injectedFailure = true;
        return nullptr;
    }
    if (size > g_testAllocationLimit)
        return nullptr;
    void* ptr = std::malloc(size);
    if (state && ptr)
        ++state->liveAllocations;
    return ptr;
}

void test_free(void* ptr, void* userData) {
    auto* state = static_cast<TestAllocationState*>(userData);
    if (state && ptr)
        --state->liveAllocations;
    std::free(ptr);
}

void* test_realloc(void* ptr, size_t size, void* userData) {
    if (size == 0) {
        test_free(ptr, userData);
        return nullptr;
    }
    if (size > g_testAllocationLimit)
        return nullptr;
    auto* state = static_cast<TestAllocationState*>(userData);
    const bool newAllocation = ptr == nullptr;
    void* resized = std::realloc(ptr, size);
    if (state && newAllocation && resized)
        ++state->liveAllocations;
    return resized;
}

ma_allocation_callbacks make_test_callbacks(TestAllocationState* state = nullptr) {
    ma_allocation_callbacks callbacks{};
    callbacks.pUserData = state;
    callbacks.onMalloc = test_alloc;
    callbacks.onRealloc = test_realloc;
    callbacks.onFree = test_free;
    return callbacks;
}

void test_node_process(ma_node*, const float**, ma_uint32*, float**, ma_uint32*) {}

const ma_node_vtable g_test_node_vtable = {
    test_node_process,
    nullptr,
    1,
    1,
    0,
};

void silent_data_callback(ma_device*, void*, const void*, ma_uint32) {}

// Valid 0.10s 44.1 kHz mono 64 kbps MP3 fixture with Info/Xing header.
const char* kMp3FixtureBase64 =
    "SUQzAwAAAAAAI1RTU0UAAAAPAAAATGF2ZjYzLjE2LjEwMAAAAAAAAAAAAAAA//tQxAAAAAAAAAAAAAAAAAAAAAAASW5mbwAAAA8A"
    "AAAFAAAE5ABVVVVVVVVVVVVVVVVVVVVVVVVVf39/f39/f39/f39/f39/f39/f3+qqqqqqqqqqqqqqqqqqqqqqqqqqtXV1dXV1dXV"
    "1dXV1dXV1dXV1dXV//////////////////////////8AAAAATGF2YzYzLjI0AAAAAAAAAAAAAAAAJAMGAAAAAAAABOTiej5kAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAP/7UMQAAAdMAWW0MIAxvZolmzsAAAAAU5LLvtbcD58QAgcLg+D58EAQBBzi4Pn8"
    "QBjWD79Ryjw/wcdlA/rBw5iAH9YEOZAH9YEOaAf6Pf0AQAIAAIAQGJpQGLPkAwDjHW/BICDJVDjeQtTAcHDpQUk/zyYLECJiWExh"
    "GEiTXX62FiINsfBtUR0Hzfh8Q5IuUVr/jlC5hWxDRzf/ICZEWIsYl3/8umReLyJdLv/+ZF4vImoSBr/iUJA0V//LFTp5AFA5gEgC"
    "OYBMAjmBbAa5gCz/+1LECIILTCUOvfEAAUuEoeW/7EgFwYCqCCGaBsiplHQwOYY4D9mC9AhZgVYG0YGKBfGBrgUBgHoBpA0jf2zk"
    "M1ZmnX6naOS7Mq3/rXb8nHaOpP3ptG7L3L+vqv6dIEBAqoFATJio1tnO45jBwwucy9hajMuRC6TBygQA8+nNndTXGY127MzLUBj/"
    "0lPYBOjhRnXVi3vyVHfh+7tyLj2zos9dy/0Jf0SqDD3E0VlaaHJVgEwEkBSMBQAcTAcwLgwMgFvMHdEgDMuIzgzGMRmMG//7UsQP"
    "ggv8Vwov7EbBQgRh5b/sSEBOzZUoyQxNzXjlsk2A1DBZpsus9VNvpCraicijaJP3Vooesx3iD0b05BX362Oazko9t+tdVrBz3Pc8"
    "8PVGc03QBCSoKBgAykpNcYjv90wcwLKMwdVyjL0gswwdUD5PQpDZnY1tpNYwDMC5Dd/KfAH016svoy4vTuIV/Wjtsb/xlP/tpyxu"
    "xiYzvI6k5RHpuuHKANCKVGTF5lqIaA7m8+hglgYqZB+wqmQCBgZgiIGkbJeZUkcZmd/wbssg//tSxBUCCdAjEM3/QkD2A6U2uhAE"
    "bA1nsTbpffo8h+Uercmdcj093++0ffZIHEfJtGUF7UtX+W0CYKeB6yyRylVcwHAMwCCowuHY625E5bRsyNFsw/A8wBBswVBEwTBF"
    "TO2BDDNmz7t3+R+7DH/u3fb/V/L+22sAADRQCNWEdBoNgjgAAssYpLwYnDkY0SwYNBSYHjIEe8xg2JAcxYDwyJJAtyChPlxjALBh"
    "4CCELAbeAKOoPm/vMNhwwUhTRiMBLu/uuMEUvl+bOoi5Lk///7//+1LELQAS4MczudwAASwOnsOy8AAqnbdIRAJEn+dqUxn///+W"
    "P+/8vfyMRnLLL8v////lkP09ukwwy3S0tamlXpicCBgShIGu7g+BHP+v//2LArB26HrUAshQc0kRo0wWDlmDFQSUaJgKOd8v6W1T"
    "pkKlJSJqQlUwlczbs+fPt/2hV/tv1evbZrWvs+fatCseBUNgqGlA0oGv/v4lTEFNRTQuMKqqqqqqqqqqqqqqqqqqqqqqqqqqqqqq"
    "qqqqqqqqqqqqqqqqqqqqqqqqqqqqqg==";

// Valid 0.04s 8 kHz mono 16-bit FLAC fixture (320 samples).
const char* kFlacFixtureBase64 =
    "ZkxhQwAAACIAQABAAABIAABIAfQA8AAAAUCjj3zO7Mccw5CXuzyL+KiQhAAALg0AAABMYXZmNjMuMTYuMTAwAQAAABUAAABlbmNv"
    "ZGVyPUxhdmY2My4xNi4xMDD/+GQIAD9eQgAABPHmvE3AygKudOnDRJtNf2rbt2rFDnHl8udOnDRJtNf2rbt2rFDnHl8udOnDRJtN"
    "f2rbt2rFDnHl8udA8Cn/+GQIAT9LQg83D//mvDrA/gKu8uj5RsXbdir5rm8TNHzpou8uj5RsXbdir5rm8TNHzpou8uj5RsXbdir5"
    "rm8TNHzpou8AIJX/+GQIAj90QglnBPLmvFHAvgLbypbt2rNHvLh4sdOnDZN1Rbypbt2rNHvLh4sdOnDZN1Rbypbt2rNHvLh4sdOn"
    "DZN1RbyAmQ3/+GQIAz9hQvaa8w/mvD7A8gK3Zre7ZOEjJ46bMPsIdUK9y3Zre7ZOEjJ46bMPsIdUK9y3Zre7ZOEjJ46bMPsIdUK9"
    "y3ZghwH/+GQIBD8KQvDJ8w/mvEbA3gLjBsiYPHTZki0iz/WuW7Nf/jBsiYPHTZki0iz/WuW7Nf/jBsiYPHTZki0iz/WuW7Nf/jAA"
    "97c=";

std::vector<unsigned char> decode_base64(const char* text) {
    auto value = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return c - 'a' + 26;
        if (c >= '0' && c <= '9') return c - '0' + 52;
        if (c == '+') return 62;
        if (c == '/') return 63;
        return -1;
    };
    std::vector<unsigned char> out;
    uint32_t accumulator = 0;
    int bit_count = 0;
    for (const char* p = text; *p != '\0'; ++p) {
        if (*p == '=') break;
        const int v = value(*p);
        if (v < 0) continue;
        accumulator = (accumulator << 6) | static_cast<uint32_t>(v);
        bit_count += 6;
        if (bit_count >= 8) {
            bit_count -= 8;
            out.push_back(static_cast<unsigned char>((accumulator >> bit_count) & 0xFF));
        }
    }
    return out;
}

std::vector<unsigned char> make_wav(uint32_t sampleRate, uint32_t frameCount, double frequency) {
    const uint32_t dataBytes = frameCount * 2;
    std::vector<unsigned char> wav(44 + dataBytes);
    auto put16 = [&](size_t offset, uint16_t v) {
        wav[offset] = static_cast<unsigned char>(v & 0xFF);
        wav[offset + 1] = static_cast<unsigned char>((v >> 8) & 0xFF);
    };
    auto put32 = [&](size_t offset, uint32_t v) {
        for (int i = 0; i < 4; ++i)
            wav[offset + static_cast<size_t>(i)] = static_cast<unsigned char>((v >> (8 * i)) & 0xFF);
    };
    std::memcpy(wav.data(), "RIFF", 4);
    put32(4, 36 + dataBytes);
    std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
    put32(16, 16);
    put16(20, 1); // PCM
    put16(22, 1); // mono
    put32(24, sampleRate);
    put32(28, sampleRate * 2);
    put16(32, 2);
    put16(34, 16);
    std::memcpy(wav.data() + 36, "data", 4);
    put32(40, dataBytes);
    const double twoPi = 2.0 * std::acos(-1.0);
    for (uint32_t i = 0; i < frameCount; ++i) {
        const double sample = std::sin(twoPi * frequency * static_cast<double>(i) / sampleRate) * 0.4;
        const auto value = static_cast<int16_t>(std::lround(sample * 32767.0));
        put16(44 + i * 2, static_cast<uint16_t>(value));
    }
    return wav;
}

struct TemporaryDirectory {
    fs::path path;

    TemporaryDirectory() {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() / ("crescendo-miniaudio-test-" + std::to_string(stamp));
        std::error_code error;
        fs::remove_all(path, error);
        fs::create_directories(path);
    }

    ~TemporaryDirectory() {
        std::error_code error;
        fs::remove_all(path, error);
    }
};

void write_bytes(const fs::path& path, const std::vector<unsigned char>& bytes) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
}

size_t find_bytes(const std::vector<unsigned char>& data, const char* needle, size_t start = 0) {
    const size_t needleLen = std::strlen(needle);
    if (needleLen == 0 || data.size() < needleLen) return std::string::npos;
    for (size_t i = start; i + needleLen <= data.size(); ++i) {
        if (std::memcmp(data.data() + i, needle, needleLen) == 0) return i;
    }
    return std::string::npos;
}

void put_be32(std::vector<unsigned char>& data, size_t offset, uint32_t value) {
    data[offset] = static_cast<unsigned char>((value >> 24) & 0xFF);
    data[offset + 1] = static_cast<unsigned char>((value >> 16) & 0xFF);
    data[offset + 2] = static_cast<unsigned char>((value >> 8) & 0xFF);
    data[offset + 3] = static_cast<unsigned char>(value & 0xFF);
}

size_t mp3_first_frame_offset(const std::vector<unsigned char>& mp3) {
    if (mp3.size() >= 10 && mp3[0] == 'I' && mp3[1] == 'D' && mp3[2] == '3') {
        const uint32_t size =
            ((static_cast<uint32_t>(mp3[6]) & 0x7F) << 21) |
            ((static_cast<uint32_t>(mp3[7]) & 0x7F) << 14) |
            ((static_cast<uint32_t>(mp3[8]) & 0x7F) << 7) |
            (static_cast<uint32_t>(mp3[9]) & 0x7F);
        return 10u + size + ((mp3[5] & 0x10) ? 10u : 0u);
    }
    return 0;
}

void test_decoders_and_seeking() {
    const std::vector<unsigned char> wav = make_wav(44100, 4410, 440.0);
    const std::vector<unsigned char> mp3 = decode_base64(kMp3FixtureBase64);
    const std::vector<unsigned char> flac = decode_base64(kFlacFixtureBase64);
    expect(mp3.size() == 1297, "embedded MP3 fixture size");
    expect(flac.size() == 452, "embedded FLAC fixture size");

    struct Fixture {
        const char* name;
        const std::vector<unsigned char>* bytes;
        ma_uint64 expectedLength; // 0 = format-dependent / metadata-derived
    };
    const Fixture fixtures[] = {
        {"WAV", &wav, 4410},
        {"MP3", &mp3, 0},
        {"FLAC", &flac, 320},
    };

    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 1, 0);
    for (const Fixture& fixture : fixtures) {
        ma_decoder decoder{};
        ma_result result = ma_decoder_init_memory(fixture.bytes->data(), fixture.bytes->size(), &config, &decoder);
        expect(result == MA_SUCCESS, std::string(fixture.name) + " decoder initializes from memory");
        if (result != MA_SUCCESS) continue;

        ma_uint64 length = 0;
        result = ma_decoder_get_length_in_pcm_frames(&decoder, &length);
        expect(result == MA_SUCCESS && length > 0, std::string(fixture.name) + " length query succeeds");
        if (fixture.expectedLength != 0) {
            expect(length == fixture.expectedLength, std::string(fixture.name) + " length matches fixture");
        }

        const ma_uint64 framesToRead = std::min<ma_uint64>(length, 512);
        std::vector<float> samples(static_cast<size_t>(framesToRead));
        ma_uint64 framesRead = 0;
        result = ma_decoder_read_pcm_frames(&decoder, samples.data(), framesToRead, &framesRead);
        expect(result == MA_SUCCESS && framesRead == framesToRead,
               std::string(fixture.name) + " decodes requested frames");
        bool finite = true;
        bool nonZero = false;
        for (ma_uint64 i = 0; i < framesRead; ++i) {
            finite = finite && std::isfinite(samples[static_cast<size_t>(i)]);
            nonZero = nonZero || samples[static_cast<size_t>(i)] != 0.0f;
        }
        expect(finite, std::string(fixture.name) + " decoded samples are finite");
        expect(nonZero, std::string(fixture.name) + " decoded tone has signal");

        // Seek to start, then to the midpoint.
        result = ma_decoder_seek_to_pcm_frame(&decoder, 0);
        expect(result == MA_SUCCESS, std::string(fixture.name) + " seeks to start");
        ma_uint64 cursor = 123;
        if (ma_decoder_get_cursor_in_pcm_frames(&decoder, &cursor) == MA_SUCCESS) {
            expect(cursor == 0, std::string(fixture.name) + " cursor resets at start");
        }
        if (length > 2) {
            const ma_uint64 target = length / 2;
            result = ma_decoder_seek_to_pcm_frame(&decoder, target);
            expect(result == MA_SUCCESS, std::string(fixture.name) + " seeks to midpoint");
            const ma_uint64 postSeekWant = std::min<ma_uint64>(64, length - target);
            framesRead = 0;
            result = ma_decoder_read_pcm_frames(&decoder, samples.data(), postSeekWant, &framesRead);
            expect(result == MA_SUCCESS && framesRead > 0,
                   std::string(fixture.name) + " decodes after midpoint seek");
        }
        ma_decoder_uninit(&decoder);
    }
}

void test_sample_rate_conversion() {
    const std::vector<unsigned char> wav = make_wav(44100, 4410, 440.0); // 0.10 s
    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 1, 22050);
    ma_decoder decoder{};
    ma_result result = ma_decoder_init_memory(wav.data(), wav.size(), &config, &decoder);
    expect(result == MA_SUCCESS, "WAV decoder initializes with 22050 Hz output");
    if (result == MA_SUCCESS) {
        ma_uint64 length = 0;
        result = ma_decoder_get_length_in_pcm_frames(&decoder, &length);
        expect(result == MA_SUCCESS && length >= 2203 && length <= 2207,
               "WAV resampled length scales 44100 -> 22050 Hz");
        ma_uint64 totalRead = 0;
        std::vector<float> buffer(441);
        while (true) {
            ma_uint64 got = 0;
            result = ma_decoder_read_pcm_frames(&decoder, buffer.data(), 441, &got);
            if (result != MA_SUCCESS || got == 0) break;
            totalRead += got;
            if (totalRead > length + 441) break;
        }
        expect(totalRead > 2000 && totalRead + 32 >= length && totalRead <= length + 32,
               "WAV resampled read count matches reported length within resampler tolerance");
        ma_decoder_uninit(&decoder);
    }

    const std::vector<unsigned char> mp3 = decode_base64(kMp3FixtureBase64);
    const ma_decoder_config mp3Config = ma_decoder_config_init(ma_format_f32, 1, 48000);
    ma_decoder mp3Decoder{};
    result = ma_decoder_init_memory(mp3.data(), mp3.size(), &mp3Config, &mp3Decoder);
    expect(result == MA_SUCCESS, "MP3 decoder initializes with 48000 Hz output");
    if (result == MA_SUCCESS) {
        ma_uint64 length = 0;
        expect(ma_decoder_get_length_in_pcm_frames(&mp3Decoder, &length) == MA_SUCCESS && length > 0,
               "MP3 resampled length query succeeds");
        std::vector<float> buffer(256);
        ma_uint64 got = 0;
        expect(ma_decoder_read_pcm_frames(&mp3Decoder, buffer.data(), 256, &got) == MA_SUCCESS && got == 256,
               "MP3 resampled decode succeeds");
        ma_decoder_uninit(&mp3Decoder);
    }
}

void test_engine_playback_looping_seeking() {
    TemporaryDirectory temp;
    const std::vector<unsigned char> wav = make_wav(44100, 4410, 440.0); // 0.10 s tone
    const std::vector<unsigned char> mp3 = decode_base64(kMp3FixtureBase64);
    const std::vector<unsigned char> flac = decode_base64(kFlacFixtureBase64);
    const fs::path wavPath = temp.path / "tone.wav";
    const fs::path mp3Path = temp.path / "tone.mp3";
    const fs::path flacPath = temp.path / "tone.flac";
    write_bytes(wavPath, wav);
    write_bytes(mp3Path, mp3);
    write_bytes(flacPath, flac);

    ma_engine_config engineConfig = ma_engine_config_init();
    engineConfig.noDevice = MA_TRUE;
    engineConfig.channels = 2;
    engineConfig.sampleRate = 48000;
    ma_engine engine{};
    ma_result result = ma_engine_init(&engineConfig, &engine);
    expect(result == MA_SUCCESS, "headless engine initializes with noDevice=TRUE");
    if (result != MA_SUCCESS) return;

    ma_sound wavSound{};
    result = ma_sound_init_from_file(&engine, wavPath.string().c_str(), 0, nullptr, nullptr, &wavSound);
    expect(result == MA_SUCCESS, "WAV sound initializes from file");
    if (result == MA_SUCCESS) {
        ma_uint64 length = 0;
        result = ma_sound_get_length_in_pcm_frames(&wavSound, &length);
        expect(result == MA_SUCCESS && length > 0, "WAV sound length query succeeds");

        ma_sound_set_looping(&wavSound, MA_TRUE);
        expect(ma_sound_is_looping(&wavSound) != 0, "WAV sound looping enabled");
        expect(ma_sound_start(&wavSound) == MA_SUCCESS && ma_sound_is_playing(&wavSound) != 0,
               "WAV sound starts playing");

        std::vector<float> buffer(1024 * 2);
        ma_uint64 produced = 0;
        bool readOk = true;
        bool finite = true;
        bool signalEarly = false;
        bool signalAfterLoopPoint = false;
        const ma_uint64 targetFrames = (length > 0 ? length * 2 : 20000) + 2048;
        while (produced < targetFrames) {
            ma_uint64 got = 0;
            result = ma_engine_read_pcm_frames(&engine, buffer.data(), 1024, &got);
            if (result != MA_SUCCESS || got == 0) {
                readOk = false;
                break;
            }
            for (ma_uint64 i = 0; i < got * 2; ++i) {
                const float sample = buffer[static_cast<size_t>(i)];
                finite = finite && std::isfinite(sample);
                if (sample != 0.0f) {
                    if (produced < (length > 0 ? length : 1)) signalEarly = true;
                    else signalAfterLoopPoint = true;
                }
            }
            produced += got;
        }
        expect(readOk, "headless engine renders frames");
        expect(finite, "headless engine rendered samples are finite");
        expect(signalEarly, "WAV playback produces non-silent samples");
        expect(signalAfterLoopPoint, "WAV looping continues past source length");

        result = ma_sound_seek_to_pcm_frame(&wavSound, 0);
        expect(result == MA_SUCCESS, "WAV sound seeks to start");
        ma_uint64 cursor = 123;
        if (ma_sound_get_cursor_in_pcm_frames(&wavSound, &cursor) == MA_SUCCESS) {
            expect(cursor == 0, "WAV sound cursor reset after seek");
        }
        expect(ma_sound_stop(&wavSound) == MA_SUCCESS, "WAV sound stops");
        ma_sound_uninit(&wavSound);
    }

    const std::string mp3PathString = mp3Path.string();
    const std::string flacPathString = flacPath.string();
    const char* otherPaths[] = {mp3PathString.c_str(), flacPathString.c_str()};
    const char* otherNames[] = {"MP3", "FLAC"};
    for (int i = 0; i < 2; ++i) {
        ma_sound sound{};
        result = ma_sound_init_from_file(&engine, otherPaths[i], 0, nullptr, nullptr, &sound);
        expect(result == MA_SUCCESS, std::string(otherNames[i]) + " sound initializes from file");
        if (result != MA_SUCCESS) continue;
        ma_uint64 length = 0;
        expect(ma_sound_get_length_in_pcm_frames(&sound, &length) == MA_SUCCESS && length > 0,
               std::string(otherNames[i]) + " sound length query succeeds");
        expect(ma_sound_start(&sound) == MA_SUCCESS, std::string(otherNames[i]) + " sound starts");
        std::vector<float> buffer(256 * 2);
        ma_uint64 got = 0;
        expect(ma_engine_read_pcm_frames(&engine, buffer.data(), 256, &got) == MA_SUCCESS && got == 256,
               std::string(otherNames[i]) + " sound renders through engine");
        expect(ma_sound_seek_to_pcm_frame(&sound, 0) == MA_SUCCESS,
               std::string(otherNames[i]) + " sound seeks to start");
        ma_sound_uninit(&sound);
    }

    ma_sound badSound{};
    result = ma_sound_init_from_file(&engine, (temp.path / "missing.mp3").string().c_str(),
                                     0, nullptr, nullptr, &badSound);
    expect(result != MA_SUCCESS, "missing audio file rejected without crash");
    if (result == MA_SUCCESS) ma_sound_uninit(&badSound);

    ma_engine_uninit(&engine);

    // Repeated init/uninit exercises cleanup (leak checking under sanitizers).
    result = ma_engine_init(&engineConfig, &engine);
    expect(result == MA_SUCCESS, "headless engine reinitializes cleanly");
    if (result == MA_SUCCESS) ma_engine_uninit(&engine);
}

void test_malformed_metadata_and_frame_count() {
    std::vector<unsigned char> mp3 = decode_base64(kMp3FixtureBase64);
    const size_t tag = find_bytes(mp3, "Info");
    expect(tag != std::string::npos, "MP3 fixture contains Info tag");
    if (tag == std::string::npos) return;

    // Replace the Info frame count with a value whose 32-bit product overflows.
    std::vector<unsigned char> crafted = mp3;
    crafted[tag + 7] = 0x01; // frames field only
    put_be32(crafted, tag + 8, 0x80000000u);
    crafted[tag + 12] = 0x00; // skip optional LAME delay/padding block

    const ma_decoder_config config = ma_decoder_config_init(ma_format_f32, 1, 0);
    ma_decoder decoder{};
    ma_result result = ma_decoder_init_memory(crafted.data(), crafted.size(), &config, &decoder);
    expect(result == MA_SUCCESS, "crafted MP3 with large Info frame count initializes");
    if (result == MA_SUCCESS) {
        ma_uint64 length = 0;
        result = ma_decoder_get_length_in_pcm_frames(&decoder, &length);
        const ma_uint64 expected = static_cast<ma_uint64>(0x80000000u) * 1152u;
        expect(result == MA_SUCCESS, "large MP3 frame-count length query succeeds");
        expect(length == expected, "MP3 frame-count arithmetic preserves full 64-bit product");
        expect(length > 0xFFFFFFFFull, "MP3 frame-count result is not truncated to 32 bits");
        std::vector<float> buffer(64);
        ma_uint64 got = 0;
        expect(ma_decoder_read_pcm_frames(&decoder, buffer.data(), 64, &got) == MA_SUCCESS && got == 64,
               "crafted large-count MP3 still decodes audio frames");
        ma_decoder_uninit(&decoder);
    }

    // Downstream sound length conversion should also retain 64-bit range.
    TemporaryDirectory temp;
    const fs::path craftedPath = temp.path / "large_count.mp3";
    write_bytes(craftedPath, crafted);
    ma_engine_config engineConfig = ma_engine_config_init();
    engineConfig.noDevice = MA_TRUE;
    engineConfig.channels = 2;
    engineConfig.sampleRate = 48000;
    ma_engine engine{};
    result = ma_engine_init(&engineConfig, &engine);
    expect(result == MA_SUCCESS, "headless engine initializes for large-count MP3");
    if (result == MA_SUCCESS) {
        ma_sound sound{};
        result = ma_sound_init_from_file(&engine, craftedPath.string().c_str(), 0, nullptr, nullptr, &sound);
        expect(result == MA_SUCCESS, "large-count MP3 sound initializes");
        if (result == MA_SUCCESS) {
            ma_uint64 soundLength = 0;
            expect(ma_sound_get_length_in_pcm_frames(&sound, &soundLength) == MA_SUCCESS &&
                       soundLength > 0xFFFFFFFFull,
                   "sound length keeps 64-bit frame count");
            ma_sound_uninit(&sound);
        }
        ma_engine_uninit(&engine);
    }

    // Malformed short first frame with a Xing field block extending past the buffer.
    const size_t frameStart = mp3_first_frame_offset(mp3);
    expect(frameStart + 4 <= mp3.size() && mp3[frameStart] == 0xFF &&
               (mp3[frameStart + 1] & 0xE0) == 0xE0,
           "MP3 fixture has a valid first frame header");
    if (frameStart + 104 <= mp3.size()) {
        std::vector<unsigned char> shortFrame = mp3;
        shortFrame[frameStart + 2] = static_cast<unsigned char>((shortFrame[frameStart + 2] & 0x0F) | 0x10); // 32 kbps
        shortFrame.resize(frameStart + 104); // one 32 kbps MPEG1 Layer III frame
        ma_decoder shortDecoder{};
        result = ma_decoder_init_memory(shortFrame.data(), shortFrame.size(), &config, &shortDecoder);
        expect(result == MA_SUCCESS, "short MP3 metadata frame initializes without out-of-bounds reads");
        if (result == MA_SUCCESS) {
            std::vector<float> buffer(32);
            ma_uint64 got = 0;
            expect(ma_decoder_read_pcm_frames(&shortDecoder, buffer.data(), 32, &got) == MA_SUCCESS && got == 32,
                   "short MP3 metadata frame remains decodable after skipping oversized tag");
            ma_decoder_uninit(&shortDecoder);
        }
    }

    // Truncation sweep over the MP3 metadata region and small FLAC/WAV fixtures.
    for (size_t length = 0; length <= std::min<size_t>(mp3.size(), tag + 140); ++length) {
        ma_decoder probe{};
        result = ma_decoder_init_memory(mp3.data(), length, &config, &probe);
        if (result == MA_SUCCESS) {
            ma_uint64 frames = 0;
            float sample = 0.0f;
            ma_decoder_read_pcm_frames(&probe, &sample, 1, &frames);
            ma_decoder_uninit(&probe);
        }
    }
    expect(true, "MP3 truncation sweep completed without sanitizer findings");

    const std::vector<unsigned char> flac = decode_base64(kFlacFixtureBase64);
    for (size_t length = 0; length < flac.size(); ++length) {
        ma_decoder probe{};
        result = ma_decoder_init_memory(flac.data(), length, &config, &probe);
        if (result == MA_SUCCESS) {
            float sample = 0.0f;
            ma_uint64 frames = 0;
            ma_decoder_read_pcm_frames(&probe, &sample, 1, &frames);
            ma_decoder_uninit(&probe);
        }
    }
    expect(true, "FLAC truncation sweep completed without sanitizer findings");

    const std::vector<unsigned char> smallWav = make_wav(8000, 64, 440.0);
    for (size_t length = 0; length < smallWav.size(); ++length) {
        ma_decoder probe{};
        result = ma_decoder_init_memory(smallWav.data(), length, &config, &probe);
        if (result == MA_SUCCESS) {
            float sample = 0.0f;
            ma_uint64 frames = 0;
            ma_decoder_read_pcm_frames(&probe, &sample, 1, &frames);
            ma_decoder_uninit(&probe);
        }
    }
    expect(true, "WAV truncation sweep completed without sanitizer findings");

    // Garbage and malformed headers must not initialize a decoder.
    const unsigned char junk[] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77, 0x88, 0x99, 0xAA, 0xBB};
    ma_decoder junkDecoder{};
    result = ma_decoder_init_memory(junk, sizeof(junk), &config, &junkDecoder);
    expect(result != MA_SUCCESS, "garbage input rejected by decoder");
    if (result == MA_SUCCESS) ma_decoder_uninit(&junkDecoder);

    ma_decoder truncatedWavDecoder{};
    result = ma_decoder_init_memory(smallWav.data(), 20, &config, &truncatedWavDecoder);
    expect(result != MA_SUCCESS, "truncated WAV header rejected by decoder");
    if (result == MA_SUCCESS) ma_decoder_uninit(&truncatedWavDecoder);

    // WAV header advertising a huge data chunk with only a few bytes present.
    std::vector<unsigned char> hugeDataWav = smallWav;
    hugeDataWav[40] = 0xFF;
    hugeDataWav[41] = 0xFF;
    hugeDataWav[42] = 0xFF;
    hugeDataWav[43] = 0xFF;
    ma_decoder hugeWavDecoder{};
    result = ma_decoder_init_memory(hugeDataWav.data(), hugeDataWav.size(), &config, &hugeWavDecoder);
    if (result == MA_SUCCESS) {
        std::vector<float> buffer(64);
        ma_uint64 got = 0;
        result = ma_decoder_read_pcm_frames(&hugeWavDecoder, buffer.data(), 64, &got);
        expect(result == MA_SUCCESS && got <= 64,
               "huge WAV data-chunk size does not over-read available bytes");
        ma_decoder_uninit(&hugeWavDecoder);
    } else {
        expect(true, "WAV with huge data chunk rejected");
    }
}

void test_device_failed_init_cleanup() {
    TestAllocationState allocations;
    ma_context_config contextConfig = ma_context_config_init();
    contextConfig.allocationCallbacks = make_test_callbacks(&allocations);
    const ma_backend backend = ma_backend_null;
    ma_context context{};
    const ma_result contextResult = ma_context_init(&backend, 1, &contextConfig, &context);
    expect(contextResult == MA_SUCCESS, "null audio context initializes for allocation-failure test");
    if (contextResult != MA_SUCCESS)
        return;

    ma_device_config config = ma_device_config_init(ma_device_type_duplex);
    config.capture.format = ma_format_f32;
    config.capture.channels = 1;
    config.playback.format = ma_format_f32;
    config.playback.channels = 2;
    config.sampleRate = 48000;
    config.periodSizeInFrames = 257;
    config.dataCallback = silent_data_callback;

    // Fail the playback intermediary malloc, after the backend thread, duplex
    // input cache (realloc), and smaller capture intermediary buffer exist.
    const size_t baselineAllocations = allocations.liveAllocations;
    allocations.failMallocSize = config.periodSizeInFrames * config.playback.channels * sizeof(float);
    ma_device device{};
    const ma_result result = ma_device_init(&context, &config, &device);
    expect(allocations.injectedFailure && result == MA_OUT_OF_MEMORY,
           "duplex playback buffer allocation failure reaches the caller");
    if (result == MA_SUCCESS)
        ma_device_uninit(&device);
    expect(allocations.liveAllocations == baselineAllocations,
           "failed duplex initialization releases device allocations before returning");

    ma_context_uninit(&context);
}

void test_extreme_configuration_guards() {
    ma_allocation_callbacks callbacks = make_test_callbacks();
    const size_t limit = 32u * 1024u * 1024u;
    auto reset_allocator = [&]() {
        g_testAllocationLimit = limit;
    };

    // Node graph processing cache: previously wrapped the 32-bit product before allocation.
    reset_allocator();
    {
        ma_node_graph_config graphConfig = ma_node_graph_config_init(2);
        graphConfig.processingSizeInFrames = 0x80000001u;
        ma_node_graph graph{};
        ma_result result = ma_node_graph_init(&graphConfig, &callbacks, &graph);
        expect(result == MA_OUT_OF_MEMORY, "extreme node-graph processing size is rejected");
        if (result == MA_SUCCESS)
            ma_node_graph_uninit(&graph, &callbacks);
    }

    // Invalid channel counts must be rejected before node sizing arithmetic.
    reset_allocator();
    {
        ma_node_graph_config graphConfig = ma_node_graph_config_init(MA_MAX_CHANNELS + 1);
        ma_node_graph graph{};
        ma_result result = ma_node_graph_init(&graphConfig, &callbacks, &graph);
        expect(result == MA_INVALID_ARGS, "node-graph channel count above MA_MAX_CHANNELS is rejected");
        if (result == MA_SUCCESS)
            ma_node_graph_uninit(&graph, &callbacks);
    }
    reset_allocator();
    {
        ma_node_graph_config graphConfig = ma_node_graph_config_init(2);
        ma_node_graph graph{};
        ma_result result = ma_node_graph_init(&graphConfig, &callbacks, &graph);
        expect(result == MA_SUCCESS, "baseline node graph initializes for node bus validation");
        if (result == MA_SUCCESS) {
            ma_uint32 hugeChannels = MA_MAX_CHANNELS + 1;
            ma_uint32 outputChannels = 2;
            ma_node_config nodeConfig = ma_node_config_init();
            nodeConfig.vtable = &g_test_node_vtable;
            nodeConfig.pInputChannels = &hugeChannels;
            nodeConfig.pOutputChannels = &outputChannels;
            size_t heapSizeInBytes = 0;
            result = ma_node_get_heap_size(&graph, &nodeConfig, &heapSizeInBytes);
            expect(result == MA_INVALID_ARGS, "node bus channel count above MA_MAX_CHANNELS is rejected");
            ma_node_graph_uninit(&graph, &callbacks);
        }
    }

    // Engine period size flows into the node-graph processing cache.
    reset_allocator();
    {
        ma_engine_config engineConfig = ma_engine_config_init();
        engineConfig.noDevice = MA_TRUE;
        engineConfig.channels = 2;
        engineConfig.sampleRate = 48000;
        engineConfig.periodSizeInFrames = 0x80000001u;
        engineConfig.allocationCallbacks = callbacks;
        ma_engine engine{};
        ma_result result = ma_engine_init(&engineConfig, &engine);
        expect(result == MA_OUT_OF_MEMORY, "extreme engine period size is rejected");
        if (result == MA_SUCCESS)
            ma_engine_uninit(&engine);
    }

    // Device intermediary buffer sizing for capture, playback, and duplex.
    reset_allocator();
    {
        ma_context_config contextConfig = ma_context_config_init();
        contextConfig.allocationCallbacks = callbacks;
        ma_context context{};
        ma_backend backend = ma_backend_null;
        ma_result result = ma_context_init(&backend, 1, &contextConfig, &context);
        expect(result == MA_SUCCESS, "null audio context initializes for extreme-configuration tests");
        if (result == MA_SUCCESS) {
            const ma_device_type types[] = {ma_device_type_playback, ma_device_type_capture, ma_device_type_duplex};
            const char* names[] = {"playback", "capture", "duplex"};
            for (size_t i = 0; i < 3; ++i) {
                reset_allocator();
                ma_device_config deviceConfig = ma_device_config_init(types[i]);
                deviceConfig.playback.format = ma_format_f32;
                deviceConfig.playback.channels = 2;
                deviceConfig.capture.format = ma_format_f32;
                deviceConfig.capture.channels = 2;
                deviceConfig.sampleRate = 48000;
                deviceConfig.periodSizeInFrames = 0x80000001u;
                deviceConfig.dataCallback = silent_data_callback;
                ma_device device{};
                result = ma_device_init(&context, &deviceConfig, &device);
                expect(result == MA_OUT_OF_MEMORY,
                       std::string("extreme ") + names[i] + " device period is rejected");
                if (result == MA_SUCCESS)
                    ma_device_uninit(&device);
            }
            ma_context_uninit(&context);
        }
    }

    g_testAllocationLimit = static_cast<size_t>(-1);
}

} // namespace

int main() {
    test_decoders_and_seeking();
    test_sample_rate_conversion();
    test_malformed_metadata_and_frame_count();
    test_engine_playback_looping_seeking();
    test_device_failed_init_cleanup();
    test_extreme_configuration_guards();

    if (failures != 0) {
        std::cerr << failures << " miniaudio regression check(s) failed.\n";
        return 1;
    }
    std::cout << "All miniaudio regression checks passed.\n";
    return 0;
}
