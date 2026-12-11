#include "mod/SodiumPlusMod.h"
#include "SodiumPlusCore.h"
#include "ll/api/mod/RegisterHelper.h"
namespace sodium_plus {
SodiumPlusMod& SodiumPlusMod::getInstance() {
    static SodiumPlusMod instance;
    return instance;
}
bool SodiumPlusMod::load() {
    getSelf().getLogger().info("Sodium+ 2.1.9 loading for LeviLamina client.");
    return true;
}
bool SodiumPlusMod::enable() {
    getSelf().getLogger().info("Starting Sodium+ Windows graphics optimizations.");
    const bool started = SodiumPlusStart(getSelf().getModDir(), getSelf().getConfigDir(),
                                         reinterpret_cast<void*>(getSelf().getHandle()));
    if (!started) getSelf().getLogger().error("Sodium+ failed to start its Windows optimization worker.");
    return started;
}
bool SodiumPlusMod::disable() {
    getSelf().getLogger().info("Stopping Sodium+ Windows graphics optimizations.");
    return SodiumPlusStop();
}
}
LL_REGISTER_MOD(sodium_plus::SodiumPlusMod, sodium_plus::SodiumPlusMod::getInstance());
