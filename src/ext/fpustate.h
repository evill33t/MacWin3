// The 94 byte FSAVE image (16-bit protected mode layout), shared by SYSTEM and WIN87EM.
#pragma once
#include "core/fpu.h"

namespace fpustate {
constexpr u16 kSize = 94;

inline void save(const Fpu& f, u8* p) {
    u16 env[7] = {f.cw, f.status(), f.tagWord(), u16(f.ip), f.cs, u16(f.dp), f.ds};
    std::memcpy(p, env, sizeof env);
    for (int i = 0; i < 8; i++) {
        std::memcpy(p + 14 + i * 10, &f.st(i).m, 8);
        std::memcpy(p + 22 + i * 10, &f.st(i).se, 2);
    }
}
inline void restore(Fpu& f, const u8* p) {
    u16 env[7];
    std::memcpy(env, p, sizeof env);
    f.setStatus(env[1]);                 // also sets TOP, which the registers below depend on
    f.setTagWord(env[2]);
    f.ip = env[3]; f.cs = env[4]; f.dp = env[5]; f.ds = env[6];
    for (int i = 0; i < 8; i++) {
        std::memcpy(&f.st(i).m, p + 14 + i * 10, 8);
        std::memcpy(&f.st(i).se, p + 22 + i * 10, 2);
    }
    f.setControl(env[0]);                // last: may make a pending exception visible
}
}  // namespace fpustate
