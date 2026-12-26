#pragma once
#include <vector>
#include <string>

#include <glm/glm.hpp>

struct ma_engine; 
struct ma_sound; 

namespace Crescendo {
    struct SynthSoundParams;

    class AudioServer {
    public:
        AudioServer();
        ~AudioServer();

        static AudioServer* Get() { return s_instance; }

        bool Initialize();
        void Shutdown();

        void UpdateListener(const glm::vec3& position, const glm::vec3& forward, const glm::vec3& up);
        void SetMasterVolume(float volume);
        float GetMasterVolume() const { return m_masterVolume; }

        // --- AMBIENT SOUND CONTROLS ---
        bool LoadAmbientSound(const std::string& filepath, float volume = 1.0f);
        void PlayAmbientSound();
        void StopAmbientSound();
        void ClearAmbientSound();

        // --- 3D SPATIAL EMITTERS ---
        bool LoadSpatialEmitter(const std::string& filepath, glm::vec3 position, float volume = 1.0f);
        void PlaySpatialEmitters();
        void StopSpatialEmitters();
        void ClearSpatialEmitters(); 

        // One-shot playback
        void PlayOneShot(const std::string& filepath, float volume = 1.0f);

        // Caller stops the loop before the audio server shuts down.
        ma_sound* StartSpatialLoop(const std::string& filepath, glm::vec3 position, float pitch, float volume);
        void UpdateSpatialLoop(ma_sound* sound, glm::vec3 position, float pitch, float volume);
        void StopSpatialLoop(ma_sound*& sound);

        void StartVehicleEngine(const std::string& filepath, float idlePitch);
        void UpdateVehicleEngine(float pitch, float load, float delta);
        void StopVehicleEngine();
        void StartTireScrub(const std::string& filepath);
        void UpdateTireScrub(float intensity, float delta);
        void StopTireScrub();
        bool HasAmbientSound() const { return m_ambientSound != nullptr; }
        bool HasVehicleEngineSound() const { return m_vehicleEngineSound != nullptr; }
        bool HasTireScrubSound() const { return m_tireScrubSound != nullptr; }
        bool HasSpatialEmitters() const { return !m_spatialEmitters.empty(); }

        // --- SYNTHESIS & AUDITIONING ---
        void PlaySynthSound(const SynthSoundParams& params);
        void PlayPcm(const std::vector<int16_t>& pcm, uint32_t sampleRate = 44100, float volume = 1.0f);
        void PlaySequencerPcm(const std::vector<int16_t>& pcm, uint32_t sampleRate = 44100, float volume = 1.0f);
        void StopSequencer();
        static void GenerateProceduralSounds(bool forceOverwrite = false);

    private:
        static AudioServer* s_instance;
        ma_engine* m_engine = nullptr;
        ma_sound* m_ambientSound = nullptr;
        ma_sound* m_sequencerSound = nullptr;
        ma_sound* m_vehicleEngineSound = nullptr;
        ma_sound* m_tireScrubSound = nullptr;
        float m_tireScrubVolume = 0.0f;
        float m_vehiclePitch = 1.0f;
        float m_vehicleVolume = 0.0f;
        
        std::vector<ma_sound*> m_spatialEmitters; 
        float m_masterVolume = 0.65f;
        uint32_t m_previewRingIndex = 0;
    };
}