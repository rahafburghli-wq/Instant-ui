#pragma once
#include "ll/api/mod/NativeMod.h"
namespace sodium_plus {
class SodiumPlusMod {
public:
    static SodiumPlusMod& getInstance();
    SodiumPlusMod() : mSelf(*ll::mod::NativeMod::current()) {}
    [[nodiscard]] ll::mod::NativeMod& getSelf() const { return mSelf; }
    bool load();
    bool enable();
    bool disable();
private:
    ll::mod::NativeMod& mSelf;
};
}
