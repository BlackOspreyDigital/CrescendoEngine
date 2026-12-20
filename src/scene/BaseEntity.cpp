#include "BaseEntity.hpp"
#include "servers/networking/NetworkingServer.hpp"

namespace Crescendo {
    CBaseEntity::~CBaseEntity() {
        delete netServer;
    }
}
