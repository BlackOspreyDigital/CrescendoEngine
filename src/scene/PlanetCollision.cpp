#include <crescendo/PlanetCollision.hpp>
#include <crescendo/PhysicsServer.hpp>

#include <cmath>
#include <glm/gtc/quaternion.hpp>

namespace Crescendo {
    namespace {
        glm::quat PlanetRotation(const PlanetReferenceFrame& frame) {
            glm::quat rotation(static_cast<float>(frame.orientation.w),
                static_cast<float>(frame.orientation.x),
                static_cast<float>(frame.orientation.y),
                static_cast<float>(frame.orientation.z));
            const float length = glm::length(rotation);
            if (!std::isfinite(length) || length <= 1e-6f) return glm::quat(1.0f, 0.0f, 0.0f, 0.0f);
            return rotation / length;
        }
    }

    PhysicsPlanetChunkCollisionSink::PhysicsPlanetChunkCollisionSink(
        PhysicsServer& physics, const PlanetReferenceFrame& frame, float friction)
        : physics_(&physics), frame_(frame),
          friction_(std::isfinite(friction) && friction >= 0.0f ? friction : 1.0f) {}

    PhysicsPlanetChunkCollisionSink::~PhysicsPlanetChunkCollisionSink() {
        Clear();
    }

    void PhysicsPlanetChunkCollisionSink::SetReferenceFrame(const PlanetReferenceFrame& frame) {
        if (frame_.origin == frame.origin && frame_.orientation == frame.orientation &&
            frame_.scale == frame.scale)
            return;
        const bool scaleChanged = frame_.scale != frame.scale;
        frame_ = frame;
        if (!physics_ || !physics_->bodyInterface) return;
        const glm::quat rotation = PlanetRotation(frame_);
        for (const auto& [handle, body] : colliders_) {
            (void)handle;
            physics_->SetStaticColliderTransform(body, frame_.origin, rotation);
            if (scaleChanged)
                physics_->SetStaticColliderScale(body, glm::vec3(frame_.scale));
        }
    }

    void PhysicsPlanetChunkCollisionSink::SetFriction(float friction) {
        if (std::isfinite(friction) && friction >= 0.0f) friction_ = friction;
    }

    uint64_t PhysicsPlanetChunkCollisionSink::AcquireChunk(
        const PlanetChunkKey& key, uint64_t revision,
        const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices) {
        (void)key;
        (void)revision;
        if (!physics_ || !physics_->bodyInterface || vertices.empty() || indices.size() < 3)
            return 0;
        const uint32_t body = physics_->CreatePlanetChunkCollider(vertices, indices,
            frame_.origin, PlanetRotation(frame_), glm::vec3(frame_.scale), friction_);
        if (body == 0) return 0;
        const uint64_t handle = nextHandle_++;
        colliders_.emplace(handle, body);
        return handle;
    }

    void PhysicsPlanetChunkCollisionSink::ReleaseChunk(uint64_t handle) {
        if (handle == 0) return;
        const auto it = colliders_.find(handle);
        if (it == colliders_.end()) return;
        if (physics_ && physics_->bodyInterface && it->second != 0)
            physics_->DestroyCollider(it->second);
        colliders_.erase(it);
    }

    void PhysicsPlanetChunkCollisionSink::Clear() {
        if (physics_ && physics_->bodyInterface) {
            for (const auto& [handle, body] : colliders_) {
                (void)handle;
                if (body != 0) physics_->DestroyCollider(body);
            }
        }
        colliders_.clear();
    }

} // namespace Crescendo
