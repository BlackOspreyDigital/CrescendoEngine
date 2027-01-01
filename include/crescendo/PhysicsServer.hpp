#pragma once


#include <crescendo/BaseEntity.hpp>
#include <crescendo/Scene.hpp>
#include <crescendo/Camera.hpp>
#include <crescendo/Vertex.hpp>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <cmath>
#include <iostream>
#include <unordered_map>
#include <utility>


#include <Jolt/Jolt.h>
#include <Jolt/RegisterTypes.h>
#include <Jolt/Core/Factory.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Core/JobSystemThreadPool.h>


#include <Jolt/Math/Float3.h> 
#include <Jolt/Geometry/Triangle.h> 
#include <Jolt/Physics/PhysicsSystem.h>
#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyActivationListener.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h> 
#include <Jolt/Physics/Collision/Shape/OffsetCenterOfMassShape.h>
#include <Jolt/Physics/Collision/Shape/CapsuleShape.h>
#include <Jolt/Physics/Collision/Shape/MeshShape.h>
#include <Jolt/Physics/Collision/Shape/ScaledShape.h>


#include <Jolt/Physics/Vehicle/VehicleConstraint.h>
#include <Jolt/Physics/Vehicle/WheeledVehicleController.h>
#include <Jolt/Physics/Vehicle/VehicleCollisionTester.h>

using namespace JPH;

namespace Crescendo {

namespace Layers {
    static constexpr ObjectLayer NON_MOVING = 0;
    static constexpr ObjectLayer MOVING = 1;
    static constexpr ObjectLayer NUM_LAYERS = 2;
};

namespace BroadPhaseLayers {
    static constexpr BroadPhaseLayer NON_MOVING(0);
    static constexpr BroadPhaseLayer MOVING(1);
    static constexpr uint NUM_LAYERS(2);
};

class ObjectLayerPairFilterImpl : public ObjectLayerPairFilter {
public:
    virtual bool ShouldCollide(ObjectLayer inObject1, ObjectLayer inObject2) const override {
        switch (inObject1) {
            case Layers::NON_MOVING: return inObject2 == Layers::MOVING; 
            case Layers::MOVING:     return true; 
            default:                 return false;
        }
    }
};

class BPLayerInterfaceImpl : public BroadPhaseLayerInterface {
public:
    BPLayerInterfaceImpl() {
        mObjectToBroadPhase[Layers::NON_MOVING] = BroadPhaseLayers::NON_MOVING;
        mObjectToBroadPhase[Layers::MOVING] = BroadPhaseLayers::MOVING;
    }

    virtual uint GetNumBroadPhaseLayers() const override { return BroadPhaseLayers::NUM_LAYERS; }

    virtual BroadPhaseLayer GetBroadPhaseLayer(ObjectLayer inLayer) const override {
        return mObjectToBroadPhase[inLayer];
    }
    
    #if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    virtual const char *GetBroadPhaseLayerName(BroadPhaseLayer inLayer) const override {
        switch ((BroadPhaseLayer::Type)inLayer) {
            case (BroadPhaseLayer::Type)BroadPhaseLayers::NON_MOVING: return "NON_MOVING";
            case (BroadPhaseLayer::Type)BroadPhaseLayers::MOVING: return "MOVING";
            default: return "INVALID";
        }
    }
    #endif

private:
    BroadPhaseLayer mObjectToBroadPhase[Layers::NUM_LAYERS];
};

class ObjectVsBroadPhaseLayerFilterImpl : public ObjectVsBroadPhaseLayerFilter {
public:
    virtual bool ShouldCollide(ObjectLayer inLayer1, BroadPhaseLayer inLayer2) const override {
        switch (inLayer1) {
            case Layers::NON_MOVING: return inLayer2 == BroadPhaseLayers::MOVING;
            case Layers::MOVING:     return true; 
            default:                 return false;
        }
    }
};

class PhysicsServer {
public:
    PhysicsSystem* physicsSystem = nullptr;
    TempAllocatorImpl* tempAllocator = nullptr;
    JobSystemThreadPool* jobSystem = nullptr;
    
    BPLayerInterfaceImpl broad_phase_layer_interface;
    ObjectVsBroadPhaseLayerFilterImpl object_vs_broadphase_layer_filter;
    ObjectLayerPairFilterImpl object_vs_object_layer_filter;

    // 3. PHYSICS Add planetOrigin to the signature
    uint32_t CreateTerrainCollider(const std::vector<float>& verts, const std::vector<uint32_t>& inds, const glm::vec3& chunkOrigin, const glm::vec3& planetOrigin, int stride) {

        // 1. Calculate the exact number of valid vertices
        size_t numVertices = verts.size() / stride;
        
        JPH::VertexList joltVerts;
        joltVerts.reserve(numVertices);
        
        for(size_t i = 0; i < verts.size(); i += stride) {
            // Keep the + chunkOrigin removed!
            joltVerts.push_back(JPH::Float3(verts[i], verts[i+1], verts[i+2]));
        }

        JPH::IndexedTriangleList joltInds;
        joltInds.reserve(inds.size() / 3);
        
        for (size_t i = 0; i + 2 < inds.size(); i += 3) {
            uint32_t i0 = inds[i];
            uint32_t i1 = inds[i+1];
            uint32_t i2 = inds[i+2];

            if (i0 < numVertices && i1 < numVertices && i2 < numVertices) {
                if (i0 != i1 && i1 != i2 && i0 != i2) {
                    // Jolt expects counter-clockwise winding order, so we swap i1 and i2
                    joltInds.push_back(JPH::IndexedTriangle(i0, i2, i1));
                }
            }
        }

        if (joltInds.empty()) return 0;

        JPH::MeshShapeSettings meshSettings(joltVerts, joltInds);
        JPH::ShapeSettings::ShapeResult result = meshSettings.Create();
        
        if (result.HasError()) {
            std::cerr << "[Physics] Failed: " << result.GetError().c_str() << std::endl;
            return 0;
        }
    
        // Teleport the collision mesh to align with the Vulkan visual mesh
        BodyCreationSettings settings(result.Get(), ToJolt(planetOrigin), JPH::Quat::sIdentity(), EMotionType::Static, Layers::NON_MOVING);
        
        settings.mFriction = 0.0f;     
        settings.mRestitution = 0.0f;  
    
        Body* body = bodyInterface->CreateBody(settings);
        
        if (body) {
            bodyInterface->AddBody(body->GetID(), EActivation::DontActivate);
            return body->GetID().GetIndexAndSequenceNumber();
        }
        return 0;
    }

    void DestroyCollider(uint32_t bodyID_raw) {
        if (!bodyInterface || bodyID_raw == 0) return;
        
        // Reconstruct the JPH::BodyID from the raw uint32_t index
        JPH::BodyID id(bodyID_raw);
        
        // Must remove from the active simulation BEFORE destroying the memory
        bodyInterface->RemoveBody(id);
        bodyInterface->DestroyBody(id);
    }

    // Static trunk capsule. The caller owns the returned untracked body handle.
    uint32_t CreateStaticCapsuleBody(glm::dvec3 center, float halfHeight, float radius,
                                     const glm::quat& rotation, float friction = 0.0f) {
        if (!bodyInterface || !std::isfinite(center.x) || !std::isfinite(center.y) || !std::isfinite(center.z) ||
            !std::isfinite(halfHeight) || halfHeight < 0.0f || !std::isfinite(radius) || radius <= 0.0f) {
            return 0;
        }
        JPH::CapsuleShapeSettings capsuleSettings(halfHeight, radius);
        auto shapeResult = capsuleSettings.Create();
        if (shapeResult.HasError()) {
            std::cerr << "[Physics] Failed to create capsule shape: " << shapeResult.GetError() << '\n';
            return 0;
        }
        JPH::BodyCreationSettings bodySettings(
            shapeResult.Get(),
            JPH::RVec3(center.x, center.y, center.z),
            JPH::Quat(rotation.x, rotation.y, rotation.z, rotation.w),
            JPH::EMotionType::Static,
            Layers::NON_MOVING);
        bodySettings.mFriction = friction;
        bodySettings.mRestitution = 0.0f;
        const JPH::BodyID id = bodyInterface->CreateAndAddBody(bodySettings, JPH::EActivation::DontActivate);
        return id.IsInvalid() ? 0 : id.GetIndexAndSequenceNumber();
    }

    BodyInterface* bodyInterface = nullptr;
    std::unordered_map<int, BodyID> entityBodyMap;

    void Initialize() {
        std::cout << "[Physics] Initializing Jolt (Z-Up Mode)..." << std::endl;
        RegisterDefaultAllocator();
        Factory::sInstance = new Factory();
        RegisterTypes();

        tempAllocator = new TempAllocatorImpl(10 * 1024 * 1024);
        
        jobSystem = new JobSystemThreadPool(cMaxPhysicsJobs, cMaxPhysicsBarriers, 4);

        physicsSystem = new PhysicsSystem();
        physicsSystem->Init(1024, 0, 1024, 1024, broad_phase_layer_interface, object_vs_broadphase_layer_filter, object_vs_object_layer_filter);

        physicsSystem->SetGravity(Vec3(0, 0, -9.81f)); 

        bodyInterface = &physicsSystem->GetBodyInterface();
        std::cout << "[Physics] Initialization Complete." << std::endl;
    }

    void Cleanup() {
        if (physicsSystem) delete physicsSystem;
        if (jobSystem) delete jobSystem;
        if (tempAllocator) delete tempAllocator;
        // Clean up the Jolt Physics Factory
        if (JPH::Factory::sInstance) {
            delete JPH::Factory::sInstance;
            JPH::Factory::sInstance = nullptr;
        }
    }

    static constexpr float MinimumMeshScale = 0.0001f;

    static glm::vec3 NonSingularScale(glm::vec3 scale) {
        for (int axis = 0; axis < 3; ++axis) {
            if (std::abs(scale[axis]) < MinimumMeshScale)
                scale[axis] = std::copysign(MinimumMeshScale, scale[axis]);
        }
        return scale;
    }

    // Creates a double-sided static planet chunk collider in planet-local mesh
    // space and places it with the planet reference frame transform. The
    // returned raw id is owned by the caller and released with DestroyCollider.
    uint32_t CreatePlanetChunkCollider(const std::vector<Vertex>& vertices,
        const std::vector<uint32_t>& indices, const glm::dvec3& origin,
        const glm::quat& rotation, glm::vec3 scale, float friction = 1.0f) {
        const JPH::BodyID body = CreateStaticMeshBody(vertices, indices, origin, rotation, scale,
            true, friction);
        return body.IsInvalid() ? 0 : body.GetIndexAndSequenceNumber();
    }

    // Moves an existing static collider without activating nearby bodies.
    void SetStaticColliderTransform(uint32_t bodyID_raw, glm::dvec3 position,
        const glm::quat& rotation) {
        if (!bodyInterface || bodyID_raw == 0) return;
        const JPH::BodyID id(bodyID_raw);
        bodyInterface->SetPositionAndRotation(id,
            JPH::RVec3(position.x, position.y, position.z),
            JPH::Quat(rotation.x, rotation.y, rotation.z, rotation.w),
            JPH::EActivation::DontActivate);
    }

    void SetStaticColliderScale(uint32_t bodyID_raw, glm::vec3 scale) {
        if (!bodyInterface || bodyID_raw == 0) return;
        SetMeshColliderScale(JPH::BodyID(bodyID_raw), scale);
    }

    // The caller owns the added body; it is not tracked in entityBodyMap.
    JPH::BodyID CreateStaticMeshBody(const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices,
        glm::dvec3 position, const glm::quat& rotation, glm::vec3 scale, bool doubleSided, float friction) {
        if (!bodyInterface) {
            std::cerr << "!! CRITICAL: BodyInterface is NULL" << std::endl;
            return {};
        }
        if (indices.size() < 3) return {};

        // Keep the mesh in local space so resizing can reuse its cooked triangles.
        JPH::VertexList joltVertices;
        joltVertices.reserve(vertices.size());
        for (const auto& v : vertices) {
            joltVertices.emplace_back(v.pos.x, v.pos.y, v.pos.z);
        }

        JPH::IndexedTriangleList joltIndices;
        joltIndices.reserve((indices.size() / 3) * (doubleSided ? 2 : 1));
        for (size_t i = 0; i + 2 < indices.size(); i += 3) {
            const auto a = indices[i];
            const auto b = indices[i + 1];
            const auto c = indices[i + 2];
            if (a >= vertices.size() || b >= vertices.size() || c >= vertices.size()) {
                std::cerr << "[Physics] Mesh collider index is out of range\n";
                return {};
            }
            joltIndices.emplace_back(a, b, c);
            // Jolt mesh triangles collide from the front. Reverse the winding for double-sided collision.
            if (doubleSided) joltIndices.emplace_back(a, c, b);
        }

        // 3. Bake the Mesh Shape
        JPH::MeshShapeSettings meshSettings(std::move(joltVertices), std::move(joltIndices));
        JPH::ShapeSettings::ShapeResult result = meshSettings.Create();
        
        if (result.HasError()) {
            std::cerr << "[Physics] Failed to create Mesh Collider: " << result.GetError().c_str() << std::endl;
            return {};
        }

        const auto shape = MeshShapeAtScale(result.Get(), scale);
        BodyCreationSettings settings(
            shape.GetPtr(),
            JPH::RVec3(position.x, position.y, position.z),
            JPH::Quat(rotation.x, rotation.y, rotation.z, rotation.w),
            EMotionType::Static,
            Layers::NON_MOVING
        );

        settings.mFriction = friction;
        settings.mRestitution = 0.0f;

        const JPH::BodyID body = bodyInterface->CreateAndAddBody(settings, EActivation::DontActivate);
        if (body.IsInvalid()) std::cerr << "[Physics] Failed to create Mesh Body\n";
        return body;
    }

    void CreateMeshCollider(int entityID, const std::vector<Vertex>& vertices, const std::vector<uint32_t>& indices,
        glm::vec3 pos, const glm::quat& rotation, glm::vec3 scale, bool doubleSided) {
        const JPH::BodyID body = CreateStaticMeshBody(vertices, indices, pos, rotation, scale, doubleSided, 0.0f);
        if (body.IsInvalid()) return;

        entityBodyMap[entityID] = body;
        const size_t triangleCount = (indices.size() / 3) * (doubleSided ? 2 : 1);
        std::cout << "[Physics] Mesh Collider generated for Entity " << entityID << " (" << triangleCount << " triangles)" << std::endl;
    }

    void SetMeshColliderScale(JPH::BodyID body, glm::vec3 scale) {
        const auto current = bodyInterface->GetShape(body);
        const JPH::Shape* mesh = current.GetPtr();
        if (mesh->GetSubType() == JPH::EShapeSubType::Scaled)
            mesh = static_cast<const JPH::ScaledShape*>(mesh)->GetInnerShape();
        if (mesh->GetSubType() != JPH::EShapeSubType::Mesh) return;

        const auto shape = MeshShapeAtScale(mesh, scale);
        bodyInterface->SetShape(body, shape.GetPtr(), false, JPH::EActivation::DontActivate);
    }

    void CreateBox(int entityID, glm::vec3 position, glm::vec3 scale, bool isDynamic) {
        if (!bodyInterface) { std::cerr << "!! CRITICAL: BodyInterface is NULL" << std::endl; return; }

        BoxShapeSettings* boxShape = new BoxShapeSettings(ToJolt(scale / 2.0f)); 

        BodyCreationSettings settings(
            boxShape, 
            ToJolt(position), 
            Quat::sIdentity(), 
            isDynamic ? EMotionType::Dynamic : EMotionType::Static, 
            isDynamic ? Layers::MOVING : Layers::NON_MOVING
        );

        Body* body = bodyInterface->CreateBody(settings);
        if (!body) {
            std::cerr << "!! CRITICAL: Failed to create Box Body for ID " << entityID << std::endl;
            return;
        }
        
        bodyInterface->AddBody(body->GetID(), EActivation::Activate);
        entityBodyMap[entityID] = body->GetID();
    }

    static constexpr float chassisMassKg = 250.0f;

    // The driving controller owns the untracked chassis and its vehicle constraint.
    JPH::Body* CreateChassisBody(glm::dvec3 position, Vec3 halfExtent = Vec3(0.6f, 1.3f, 0.1f),
                                 float massKg = chassisMassKg, Vec3 centerOfMassOffset = Vec3(0, 0, -0.2f)) {
        std::cout << "[Physics] Creating Car Chassis Body (Z-Up)..." << std::endl;
        if (!bodyInterface) return nullptr;

        Ref<BoxShape> chassisShape = new BoxShape(halfExtent);
        
        Ref<OffsetCenterOfMassShape> offsetShape = new OffsetCenterOfMassShape(chassisShape, centerOfMassOffset);

        BodyCreationSettings carBodySettings(offsetShape, RVec3(position.x, position.y, position.z),
                                             Quat::sIdentity(), EMotionType::Dynamic, Layers::MOVING);
        carBodySettings.mOverrideMassProperties = EOverrideMassProperties::CalculateInertia;
        carBodySettings.mMassPropertiesOverride.mMass = massKg;
        
        Body* carBody = bodyInterface->CreateBody(carBodySettings);
        if (!carBody) return nullptr;
        
        bodyInterface->AddBody(carBody->GetID(), EActivation::Activate);
        return carBody;
    }

    void ClearEntityBodies() {
        for (const auto& entry : entityBodyMap) {
            bodyInterface->RemoveBody(entry.second);
            bodyInterface->DestroyBody(entry.second);
        }
        entityBodyMap.clear();
    }

    void ResetBody(int entityID, glm::vec3 pos, glm::vec3 rot) {
        if (!bodyInterface) return;
        
        if (entityBodyMap.find(entityID) != entityBodyMap.end()) {
            JPH::BodyID id = entityBodyMap[entityID];
            
            // 1. Stop all movement
            bodyInterface->SetLinearAndAngularVelocity(id, JPH::Vec3::sZero(), JPH::Vec3::sZero());
            
            // 2. Teleport back to spawn
            glm::quat q = glm::quat(glm::radians(rot)); // Convert Euler angles to Quaternion
            bodyInterface->SetPositionAndRotation(id, ToJolt(pos), JPH::Quat(q.x, q.y, q.z, q.w), JPH::EActivation::Activate);
        }
    }

    void Update(float deltaTime, std::vector<class CBaseEntity*>& entityList) {
        if (!physicsSystem) return;
        physicsSystem->Update(deltaTime, 1, tempAllocator, jobSystem);

        for (auto& pair : entityBodyMap) {
            int entID = pair.first;
            BodyID bodyID = pair.second;
            
            if (entID < (int)entityList.size() && entityList[entID]) {
                
                
                if (bodyInterface->GetMotionType(bodyID) == EMotionType::Static) {
                    continue; // NEVER move static objects
                }
                

                if (bodyInterface->IsActive(bodyID)) {
                    Vec3 pos = bodyInterface->GetPosition(bodyID);
                    entityList[entID]->origin = ToGlm(pos);
                    
                    Quat rot = bodyInterface->GetRotation(bodyID);
                    glm::quat glmRot(rot.GetW(), rot.GetX(), rot.GetY(), rot.GetZ());
                    entityList[entID]->angles = glm::degrees(glm::eulerAngles(glmRot));
                }
            }
        }
    }

    void UpdateCameraPhysics(Crescendo::Camera& cam, Crescendo::Scene* scene) {
        cam.MovementSpeed = 50.0f;
        cam.WorldUp = glm::vec3(0.0f, 0.0f, 1.0f); // Default Z-Up
    }

    static inline JPH::Vec3 ToJolt(glm::vec3 v) { return JPH::Vec3(v.x, v.y, v.z); }
    static inline glm::vec3 ToGlm(JPH::Vec3 v) { return glm::vec3(v.GetX(), v.GetY(), v.GetZ()); }

private:
    static JPH::RefConst<JPH::Shape> MeshShapeAtScale(const JPH::Shape* mesh, glm::vec3 scale) {
        if (scale == glm::vec3(1.0f)) return mesh;
        // Jolt's scale decorator handles mirrored winding without recooking the mesh.
        scale = NonSingularScale(scale);
        return new JPH::ScaledShape(mesh, JPH::Vec3(scale.x, scale.y, scale.z));
    }
};
}