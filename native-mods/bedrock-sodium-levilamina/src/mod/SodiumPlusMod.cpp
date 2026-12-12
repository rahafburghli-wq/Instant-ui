#include "mod/SodiumPlusMod.h"
#include "SodiumPlusCore.h"
#include "ll/api/mod/RegisterHelper.h"

namespace sodium_plus {

SodiumPlusMod& SodiumPlusMod::getInstance() {
    static SodiumPlusMod instance;
    return instance;
}

bool SodiumPlusMod::load() {
    getSelf().getLogger().info("Sodium+ 3.0.1 loading for LeviLamina client.");
    // Client mods are loaded before Bedrock starts initializing its renderer.
    // Install D3D12/DXGI interception here; enable() runs too late for device creation.
    const bool started = SodiumPlusStart(
        getSelf().getModDir(),
        getSelf().getConfigDir(),
        reinterpret_cast<void*>(getSelf().getHandle())
    );
    if (!started) {
        getSelf().getLogger().error("Sodium+ failed to arm Windows graphics hooks during pre-start load.");
        return false;
    }
    getSelf().getLogger().info("Sodium+ armed Windows graphics hooks before client renderer startup.");
    return true;
}

bool SodiumPlusMod::enable() {
    getSelf().getLogger().info("Sodium+ Windows startup hooks are already armed.");
    return true;
}

bool SodiumPlusMod::disable() {
    getSelf().getLogger().info("Stopping Sodium+ Windows graphics optimizations.");
    return SodiumPlusStop();
}

} // namespace sodium_plus

LL_REGISTER_MOD(sodium_plus::SodiumPlusMod, sodium_plus::SodiumPlusMod::getInstance());
