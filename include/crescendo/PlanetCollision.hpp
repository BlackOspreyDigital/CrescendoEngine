#pragma once
#include <crescendo/Planet.hpp>
#include <crescendo/PlanetStreaming.hpp>

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace Crescendo {

    class PhysicsServer;

    // Jolt-backed collision sink for streamed planet chunks. Each accepted
    // chunk becomes a static mesh collider placed by the planet reference
    // frame; ReleaseChunk destroys the collider. The owner must keep the
    // PhysicsServer alive and clear the sink before destroying it.
    class PhysicsPlanetChunkCollisionSink final : public PlanetChunkCollisionSink {
    public:
        explicit PhysicsPlanetChunkCollisionSink(PhysicsServer& physics,
                                                 const PlanetReferenceFrame& frame = {},
                                                 float friction = 1.0f);
        ~PhysicsPlanetChunkCollisionSink() override;

        PhysicsPlanetChunkCollisionSink(const PhysicsPlanetChunkCollisionSink&) = delete;
        PhysicsPlanetChunkCollisionSink& operator=(const PhysicsPlanetChunkCollisionSink&) = delete;

        void SetReferenceFrame(const PlanetReferenceFrame& frame) override;
        const PlanetReferenceFrame& ReferenceFrame() const { return frame_; }
        void SetFriction(float friction);

        uint64_t AcquireChunk(const PlanetChunkKey& key, uint64_t revision,
                              const std::vector<Vertex>& vertices,
                              const std::vector<uint32_t>& indices) override;
        void ReleaseChunk(uint64_t handle) override;

        void Clear();
        std::size_t ColliderCount() const override { return colliders_.size(); }

    private:
        PhysicsServer* physics_ = nullptr;
        PlanetReferenceFrame frame_;
        float friction_ = 1.0f;
        uint64_t nextHandle_ = 1;
        std::unordered_map<uint64_t, uint32_t> colliders_;
    };

} // namespace Crescendo
