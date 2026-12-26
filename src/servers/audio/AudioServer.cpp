#include "AudioServer.hpp"
#include "SoundSynth.hpp"
#include "IO/VirtualFileSystem.hpp"
#include <iostream>
#include <fstream>
#include <vector>
#include <cmath>
#include <algorithm>
#include <filesystem>

#define MINIAUDIO_IMPLEMENTATION
#include "deps/miniaudio.h" // Adjust this path to wherever you saved miniaudio.h

namespace Crescendo {
    namespace {
        std::string previewFile(const std::string& name) {
#ifdef __EMSCRIPTEN__
            return "assets/audio/" + name;
#else
            return VirtualFileSystem::PrepareCacheFile("audio/" + name).string();
#endif
        }

        std::string resolvedAudioFile(const std::string& filepath) {
            if (filepath.empty()) return {};
            const auto resolved = VirtualFileSystem::Get().ResolveReadPath(filepath);
            return resolved.empty() ? filepath : resolved.string();
        }
    }

    AudioServer* AudioServer::s_instance = nullptr;

    AudioServer::AudioServer() {
        s_instance = this;
    }

    AudioServer::~AudioServer() {
        Shutdown();
        if (s_instance == this) {
            s_instance = nullptr;
        }
    }

    void AudioServer::GenerateProceduralSounds(bool forceOverwrite) {
        if (!VirtualFileSystem::Get().HasProject()) {
            std::cerr << "[Audio] Procedural sound generation requires an active project.\n";
            return;
        }
        auto WritePreset = [&](const std::string& path, const SynthSoundParams& params) {
            if (!forceOverwrite && VirtualFileSystem::Get().Exists(path)) {
                return;
            }
            auto pcm = SoundSynth::GeneratePCM(params);
            SoundSynth::WriteWavFile(path, pcm);
        };

        WritePreset("project://assets/audio/cannon.wav", SoundSynth::GetPresetCannon());
        WritePreset("project://assets/audio/rocket.wav", SoundSynth::GetPresetRocket());
        WritePreset("project://assets/audio/laser.wav", SoundSynth::GetPresetLaser());
        WritePreset("project://assets/audio/turret.wav", SoundSynth::GetPresetTurret());
        WritePreset("project://assets/audio/explosion.wav", SoundSynth::GetPresetExplosion());
        WritePreset("project://assets/audio/shield_hit.wav", SoundSynth::GetPresetShieldHit());
        WritePreset("project://assets/audio/footstep.wav", SoundSynth::GetPresetFootstep());
        WritePreset("project://assets/audio/ui_select.wav", SoundSynth::GetPresetUISelect());
        WritePreset("project://assets/audio/ui_error.wav", SoundSynth::GetPresetUIError());
        WritePreset("project://assets/audio/beam.wav", SoundSynth::GetPresetBeam());
        WritePreset("project://assets/audio/emp.wav", SoundSynth::GetPresetEMP());
    }

    void AudioServer::PlayPcm(const std::vector<int16_t>& pcm, uint32_t sampleRate, float volume) {
        if (!m_engine || pcm.empty()) return;
        const auto previewPath = previewFile(".preview_" + std::to_string(m_previewRingIndex++ % 4) + ".wav");
        if (!previewPath.empty() && SoundSynth::WriteWavFile(previewPath, pcm, sampleRate)) {
            PlayOneShot(previewPath, volume);
        }
    }
    void AudioServer::StopSequencer() {
        if (m_sequencerSound) {
            ma_sound_stop(m_sequencerSound);
            ma_sound_uninit(m_sequencerSound);
            delete m_sequencerSound;
            m_sequencerSound = nullptr;
        }
    }

    void AudioServer::PlaySequencerPcm(const std::vector<int16_t>& pcm, uint32_t sampleRate, float volume) {
        if (!m_engine || pcm.empty()) return;

        StopSequencer();

        const auto sequencePath = previewFile(".sequencer_preview.wav");
        if (sequencePath.empty() || !SoundSynth::WriteWavFile(sequencePath, pcm, sampleRate)) return;

        m_sequencerSound = new ma_sound;
        if (ma_sound_init_from_file(m_engine, sequencePath.c_str(), 0, nullptr, nullptr, m_sequencerSound) != MA_SUCCESS) {
            delete m_sequencerSound;
            m_sequencerSound = nullptr;
            return;
        }

        ma_sound_set_volume(m_sequencerSound, volume);
        ma_sound_start(m_sequencerSound);
    }


    void AudioServer::PlaySynthSound(const SynthSoundParams& params) {
        auto pcm = SoundSynth::GeneratePCM(params);
        PlayPcm(pcm, 44100, params.masterVolume);
    }

    bool AudioServer::Initialize() {
        s_instance = this;
        m_engine = new ma_engine;
        
        ma_result result = ma_engine_init(NULL, m_engine);
        if (result != MA_SUCCESS) {
            std::cerr << "[Audio] Failed to initialize MiniAudio engine!" << std::endl;
            delete m_engine;
            m_engine = nullptr;
            return false;
        }
        ma_engine_set_volume(m_engine, m_masterVolume);
        std::cout << "[Audio] MiniAudio Initialized Successfully (Master Volume: " << (int)(m_masterVolume * 100.0f) << "%)." << std::endl;
        return true;
    }

    void AudioServer::SetMasterVolume(float volume) {
        m_masterVolume = std::clamp(volume, 0.0f, 1.0f);
        if (m_engine) {
            ma_engine_set_volume(m_engine, m_masterVolume);
        }
    }

    void AudioServer::Shutdown() {
        StopVehicleEngine();
        StopTireScrub();
        ClearAmbientSound();
        StopSequencer();
        
        // Wipe all 3D emitters before killing the engine!
        ClearSpatialEmitters();

        if (m_engine) {
            ma_engine_uninit(m_engine);
            delete m_engine;
            m_engine = nullptr;
        }
    }

    bool AudioServer::LoadAmbientSound(const std::string& filepath, float volume) {
        if (!m_engine || filepath.empty()) return false;
        const std::string path = resolvedAudioFile(filepath);
        auto* sound = new ma_sound;
        if (ma_sound_init_from_file(m_engine, path.c_str(), 0, nullptr, nullptr, sound) != MA_SUCCESS) {
            delete sound;
            std::cerr << "[Audio] Failed to load ambient sound: " << filepath << '\n';
            return false;
        }

        ma_sound_set_volume(sound, volume);
        ma_sound_set_looping(sound, MA_TRUE);
        ClearAmbientSound();
        m_ambientSound = sound;
        return true;
    }

    void AudioServer::ClearAmbientSound() {
        if (!m_ambientSound) return;
        ma_sound_uninit(m_ambientSound);
        delete m_ambientSound;
        m_ambientSound = nullptr;
    }

    void AudioServer::PlayAmbientSound() {
        if (m_ambientSound) ma_sound_start(m_ambientSound);
    }

    void AudioServer::StopAmbientSound() {
        if (m_ambientSound) ma_sound_stop(m_ambientSound);
    }

    // --- ONE SHOT SOUNDS (Footsteps, Impacts) ---
    void AudioServer::PlayOneShot(const std::string& filepath, float volume) {
        if (!m_engine) return;
        const std::string path = resolvedAudioFile(filepath);
        if (path.empty()) return;
        // We will wire the volume parameter up later when we build sound groups,
        // but this fires the sound immediately in MiniAudio!
        ma_engine_play_sound(m_engine, path.c_str(), NULL);
    }

    ma_sound* AudioServer::StartSpatialLoop(const std::string& filepath, glm::vec3 position, float pitch, float volume) {
        if (!m_engine) return nullptr;
        const auto path = resolvedAudioFile(filepath);
        auto* sound = new ma_sound;
        if (ma_sound_init_from_file(m_engine, path.c_str(), 0, nullptr, nullptr, sound) != MA_SUCCESS) {
            std::cerr << "[Audio] Failed to load spatial loop: " << filepath << '\n';
            delete sound;
            return nullptr;
        }
        ma_sound_set_looping(sound, MA_TRUE);
        ma_sound_set_min_distance(sound, 10.0f);
        ma_sound_set_max_distance(sound, 55.0f);
        ma_sound_set_rolloff(sound, 1.0f);
        UpdateSpatialLoop(sound, position, pitch, volume);
        if (ma_sound_start(sound) != MA_SUCCESS) StopSpatialLoop(sound);
        return sound;
    }

    void AudioServer::UpdateSpatialLoop(ma_sound* sound, glm::vec3 position, float pitch, float volume) {
        if (!sound) return;
        ma_sound_set_position(sound, position.x, position.y, position.z);
        ma_sound_set_pitch(sound, pitch);
        ma_sound_set_volume(sound, volume);
    }

    void AudioServer::StopSpatialLoop(ma_sound*& sound) {
        if (!sound) return;
        ma_sound_uninit(sound);
        delete sound;
        sound = nullptr;
    }

    void AudioServer::StartVehicleEngine(const std::string& filepath, float idlePitch) {
        if (!m_engine || m_vehicleEngineSound) return;
        const std::string path = resolvedAudioFile(filepath);
        auto* sound = new ma_sound;
        if (ma_sound_init_from_file(m_engine, path.c_str(), MA_SOUND_FLAG_NO_SPATIALIZATION,
                                    nullptr, nullptr, sound) != MA_SUCCESS) {
            std::cerr << "[Audio] Failed to load vehicle engine loop: " << filepath << '\n';
            delete sound;
            return;
        }
        m_vehicleEngineSound = sound;
        m_vehiclePitch = idlePitch;
        m_vehicleVolume = 0.14f;
        ma_sound_set_looping(sound, MA_TRUE);
        ma_sound_set_pitch(sound, m_vehiclePitch);
        ma_sound_set_volume(sound, m_vehicleVolume);
        ma_sound_set_fade_in_milliseconds(sound, 0.0f, 1.0f, 80);
        if (ma_sound_start(sound) != MA_SUCCESS) StopVehicleEngine();
    }

    void AudioServer::UpdateVehicleEngine(float pitch, float load, float delta) {
        if (!m_vehicleEngineSound) return;
        const float blend = -std::expm1(-14.0f * delta);
        m_vehiclePitch += (pitch - m_vehiclePitch) * blend;
        m_vehicleVolume += (0.14f + 0.17f * load - m_vehicleVolume) * blend;
        ma_sound_set_pitch(m_vehicleEngineSound, m_vehiclePitch);
        ma_sound_set_volume(m_vehicleEngineSound, m_vehicleVolume);
    }

    void AudioServer::StopVehicleEngine() {
        if (!m_vehicleEngineSound) return;
        ma_sound_stop(m_vehicleEngineSound);
        ma_sound_uninit(m_vehicleEngineSound);
        delete m_vehicleEngineSound;
        m_vehicleEngineSound = nullptr;
    }

    void AudioServer::StartTireScrub(const std::string& filepath) {
        if (!m_engine || m_tireScrubSound) return;
        const std::string path = resolvedAudioFile(filepath);
        auto* sound = new ma_sound;
        if (ma_sound_init_from_file(m_engine, path.c_str(), MA_SOUND_FLAG_NO_SPATIALIZATION,
                                    nullptr, nullptr, sound) != MA_SUCCESS) {
            std::cerr << "[Audio] Failed to load tire scrub loop: " << filepath << '\n';
            delete sound;
            return;
        }
        m_tireScrubSound = sound;
        m_tireScrubVolume = 0.0f;
        ma_sound_set_looping(sound, MA_TRUE);
        ma_sound_set_volume(sound, 0.0f);
        if (ma_sound_start(sound) != MA_SUCCESS) StopTireScrub();
    }

    void AudioServer::UpdateTireScrub(float intensity, float delta) {
        if (!m_tireScrubSound) return;
        const float target = intensity * 0.55f;
        const float rate = target > m_tireScrubVolume ? 28.0f : 14.0f;
        m_tireScrubVolume += (target - m_tireScrubVolume) * -std::expm1(-rate * delta);
        if (intensity == 0.0f && m_tireScrubVolume < 0.001f) m_tireScrubVolume = 0.0f;
        ma_sound_set_volume(m_tireScrubSound, m_tireScrubVolume);
        ma_sound_set_pitch(m_tireScrubSound, 0.85f + 0.30f * (m_tireScrubVolume / 0.55f));
    }

    void AudioServer::StopTireScrub() {
        if (!m_tireScrubSound) return;
        ma_sound_uninit(m_tireScrubSound);
        delete m_tireScrubSound;
        m_tireScrubSound = nullptr;
    }

    // --- 3D SPATIAL AUDIO ---
    void AudioServer::UpdateListener(const glm::vec3& position, const glm::vec3& forward, const glm::vec3& up) {
        if (!m_engine) return;
        ma_engine_listener_set_position(m_engine, 0, position.x, position.y, position.z);
        ma_engine_listener_set_direction(m_engine, 0, forward.x, forward.y, forward.z);
        ma_engine_listener_set_world_up(m_engine, 0, up.x, up.y, up.z);
    }

    bool AudioServer::LoadSpatialEmitter(const std::string& filepath, glm::vec3 position, float volume) {
        if (!m_engine) return false;
        const std::string path = resolvedAudioFile(filepath);
        
        // Allocate a brand new sound for this specific entity
        ma_sound* newEmitter = new ma_sound;

        if (ma_sound_init_from_file(m_engine, path.c_str(), 0, NULL, NULL, newEmitter) != MA_SUCCESS) {
            std::cerr << "[Audio] Failed to load spatial emitter: " << filepath << std::endl;
            delete newEmitter; // Clean up if it fails!
            return false;
        }

        ma_sound_set_volume(newEmitter, volume);
        ma_sound_set_looping(newEmitter, MA_TRUE);
        ma_sound_set_spatialization_enabled(newEmitter, MA_TRUE);
        ma_sound_set_position(newEmitter, position.x, position.y, position.z);
        ma_sound_set_rolloff(newEmitter, 2.0f);
        ma_sound_set_min_distance(newEmitter, 5.0f);
        ma_sound_set_max_distance(newEmitter, 40.0f);

        // Store it in our active roster
        m_spatialEmitters.push_back(newEmitter);
        return true;
    }

    void AudioServer::PlaySpatialEmitters() {
        for (auto* emitter : m_spatialEmitters) {
            ma_sound_start(emitter);
        }
    }

    void AudioServer::StopSpatialEmitters() {
        for (auto* emitter : m_spatialEmitters) {
            ma_sound_stop(emitter);
        }
    }

    void AudioServer::ClearSpatialEmitters() {
        for (auto* emitter : m_spatialEmitters) {
            ma_sound_stop(emitter);
            ma_sound_uninit(emitter);
            delete emitter;
        }
        m_spatialEmitters.clear();
    }
}