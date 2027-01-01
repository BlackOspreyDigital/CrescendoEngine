#include "Scene.hpp"
#include "modules/voxel/VoxelPlanetComponent.hpp"
#include "servers/physics/PhysicsServer.hpp"

namespace Crescendo {
    void Scene::RefreshPlanetCache() {
        planets.clear();
        for (CBaseEntity* entity : entities) {
            if (entity && entity->GetComponent<Voxel::VoxelPlanetComponent>())
                planets.push_back(entity);
        }
    }

    void Scene::DeleteEntity(int index) {
        if (index < 0 || static_cast<size_t>(index) >= entities.size()) return;
        CBaseEntity* target = entities[index];
        if (!target) return;

        for (CBaseEntity* ent : entities) {
            if (!ent) continue;
            if (ent->moveParent == target) ent->moveParent = nullptr;
            ent->children.erase(
                std::remove(ent->children.begin(), ent->children.end(), target),
                ent->children.end()
            );
        }

        if (physics) {
            auto& bodies = physics->entityBodyMap;
            const auto body = bodies.find(index);
            if (body != bodies.end()) {
                physics->bodyInterface->RemoveBody(body->second);
                physics->bodyInterface->DestroyBody(body->second);
                bodies.erase(body);
            }
        }

        delete target;
        entities.erase(entities.begin() + index);

        // Shift in ascending order so each destination body key has already been vacated.
        for (size_t i = index; i < entities.size(); ++i) {
            const int newIndex = static_cast<int>(i);
            if (physics) {
                auto& bodies = physics->entityBodyMap;
                auto body = bodies.extract(newIndex + 1);
                if (body) {
                    body.key() = newIndex;
                    bodies.insert(std::move(body));
                }
            }
            entities[i]->index = newIndex;
        }
        RefreshCaches();
    }

}
