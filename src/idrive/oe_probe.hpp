// Pure x86 instruction decoders for HmiMain3D version differences used by the Online Entertainment row takeover
// (aa_entry_plugin.cpp; host test test_oe_probe_host.cpp).
//
// Two ABI details changed between older NBT builds (e.g. HmiMain3D_B13322A / NBT_3D1309_Release) and newer builds:
//   1. IHmiCommAdapter::m_remoteApplicationIds* moved from +0x88 (136) to +0x98 (152) when a second CHmiString was
//      added and a 12-byte timer block removed; CRemoteHmiIds::addId reads it right before pushing the unique assert
//      string '!"CRemoteHmiIds::addId"': `mov disp(%eax), %eax; sub $-0x80, %eax` (remIds + 128 = state-ID THmiMap).
//   2. CHmiApplicationManager::activateMacroApplication's macro-application enum IDs (PDC, SideView, NightVision)
//      shifted from (12, 13, 14) on B13322A to (10, 11, 12) on newer builds; the function checks `getActiveApp()`
//      against those three constants at the start of its `if (open)` branch.
#ifndef OE_PROBE_HPP
#define OE_PROBE_HPP

#include <stddef.h>

inline unsigned int oeReadU32LE(const unsigned char* p)
{
    return (unsigned int)p[0]
         | ((unsigned int)p[1] << 8)
         | ((unsigned int)p[2] << 16)
         | ((unsigned int)p[3] << 24);
}

// Decode `mov disp(%eax), %eax` immediately followed by `add/sub $imm, %eax` inside the bytes `code[0..len)`
// preceding `push $"!\"CRemoteHmiIds::addId\""`. Scans backward so the closest access before the assert wins.
inline bool oeDecodeRemIdsOffsets(const unsigned char* code, size_t len, long* remIdsOff, long* stateMapOff)
{
    if (!code || len < 9 || !remIdsOff || !stateMapOff)
        return false;
    for (size_t i = len - 6; i > 0; --i) {
        const size_t pos = i - 1;
        long rem = -1;
        size_t next = 0;
        if (pos + 6 <= len && code[pos] == 0x8b && code[pos + 1] == 0x80) {
            rem = (long)(int)oeReadU32LE(code + pos + 2);
            next = pos + 6;
        } else if (pos + 3 <= len && code[pos] == 0x8b && code[pos + 1] == 0x40) {
            rem = (long)(signed char)code[pos + 2];
            next = pos + 3;
        } else {
            continue;
        }
        if ((rem & 3) != 0 || rem < 0x40 || rem > 0x200)
            continue;
        long mapOff = -1;
        if (next + 3 <= len && code[next] == 0x83 && code[next + 1] == 0xe8) {
            mapOff = -(long)(signed char)code[next + 2];   // sub $-0x80, %eax -> +0x80
        } else if (next + 3 <= len && code[next] == 0x83 && code[next + 1] == 0xc0) {
            mapOff = (long)(signed char)code[next + 2];    // add $imm8, %eax
        } else if (next + 5 <= len && code[next] == 0x05) {
            mapOff = (long)(int)oeReadU32LE(code + next + 1);    // add $imm32, %eax
        } else if (next + 5 <= len && code[next] == 0x2d) {
            mapOff = -(long)(int)oeReadU32LE(code + next + 1);   // sub $imm32, %eax
        }
        if ((mapOff & 3) != 0 || mapOff < 0x20 || mapOff > 0x200)
            continue;
        *remIdsOff = rem;
        *stateMapOff = mapOff;
        return true;
    }
    return false;
}

// Extract the 3 macro-application enum IDs (PDC, SideView, NightVision) from CHmiApplicationManager::
// activateMacroApplication: three `call rel32; [add $imm8, %esp]; cmp $imm8, %eax; je ...` checks in `if (open)`.
inline bool oeDecodeMacroAppIds(const unsigned char* fn, size_t len, int out[3])
{
    if (!fn || len < 16 || !out)
        return false;
    int found[3] = { 0, 0, 0 };
    int count = 0;
    for (size_t i = 0; i + 9 <= len && count < 3; ++i) {
        if (fn[i] != 0xe8)
            continue;
        // Look within 0..8 bytes after the 5-byte `call rel32` for `83 f8 <imm8>` (`cmp $imm8, %eax`) + `je`
        for (size_t off = 5; off <= 13 && i + off + 4 <= len; ++off) {
            if (fn[i + off] == 0x83 && fn[i + off + 1] == 0xf8) {
                const int val = (int)(signed char)fn[i + off + 2];
                const unsigned char j0 = fn[i + off + 3];
                const bool isJe = (j0 == 0x74)
                               || (j0 == 0x0f && i + off + 4 < len && fn[i + off + 4] == 0x84);
                if (isJe && val > 0 && val < 64) {
                    bool dup = false;
                    for (int k = 0; k < count; ++k) {
                        if (found[k] == val)
                            dup = true;
                    }
                    if (!dup) {
                        found[count++] = val;
                        i += off + 3;
                        break;
                    }
                }
            }
        }
    }
    if (count != 3)
        return false;
    out[0] = found[0];
    out[1] = found[1];
    out[2] = found[2];
    return true;
}

inline bool oeIsMacroApp(int app, const int macroApps[3])
{
    return macroApps && (app == macroApps[0] || app == macroApps[1] || app == macroApps[2]);
}

// Older HmiMain3D (e.g. F31 NBT_B13185A): CMultimediaActivitySelection's provisioning traces are only
// "[CMultimediaActivitySelection::%s] OE provisioned" / "... OE NOT provisioned", without the "-> addMainTableState(%d,
// ...)" part, so oeCmdIdByTrace finds nothing. Right after each trace the call still carries the command id:
//   6a XX           push XX                (command id, 4)
//   8d 83 <disp32>  lea eax,[ebx+selBase]  (CHmiSelectionActivityBase subobject, +0x90 on B13185A)
//   50              push eax
//   e8 <rel32>      call addMainTableState / removeMainTableState
// wantAdd: the call target must equal addAddr (add side) or differ from it (remove side). Returns XX or -1.
inline int oeDecodeShortTraceCmdId(const unsigned char* code, size_t len, unsigned long codeAddr,
                                   unsigned long addAddr, long selBase, bool wantAdd)
{
    if (!code || len < 14 || !addAddr || selBase < 0)
        return -1;
    for (size_t k = 0; k + 14 <= len; ++k) {
        if (code[k] != 0x6a || code[k + 2] != 0x8d || code[k + 3] != 0x83 ||
            code[k + 8] != 0x50 || code[k + 9] != 0xe8)
            continue;
        const long disp = (long)(int)oeReadU32LE(code + k + 4);
        if (disp != selBase)
            continue;
        const int rel = (int)oeReadU32LE(code + k + 10);
        const unsigned long target = codeAddr + (unsigned long)(k + 14) + (unsigned long)(long)rel;
        if ((target == addAddr) != wantAdd)
            continue;
        return (int)(signed char)code[k + 1];
    }
    return -1;
}

// Extract the Multimedia source list's StateId (0x269) from the two tiny getters `55 89 e5 b8 <imm32> 5d c3`
// immediately following CMultimediaActivitySelection's name getter (first returns 0x6d39/0x6d44, second returns 0x269).
inline int oeDecodeSelGettersStateId(const unsigned char* code, size_t len)
{
    if (!code || len < 20)
        return -1;
    int found = 0;
    unsigned int imm = 0;
    for (size_t k = 0; k + 10 <= len && found < 2; ++k) {
        if (code[k] == 0x55 && code[k + 1] == 0x89 && code[k + 2] == 0xe5 &&
            code[k + 3] == 0xb8 && code[k + 8] == 0x5d && code[k + 9] == 0xc3) {
            imm = oeReadU32LE(code + k + 4);
            ++found;
            k += 9;
        }
    }
    return (found == 2 && imm > 0 && imm < 0x10000) ? (int)imm : -1;
}

// Extract the Multimedia source list's StateId compared against `lastState` in CMultimediaMainController::getEntryState
// right after `push $"[CMultimediaMainController::%s] last state is [StateId] %d"`:
//   - `81 f8..ff <imm32>`      cmp $imm32, %reg          (B13185A, B13322A: cmp $0x269, %ebx)
//   - `81 7d <disp8> <imm32>`  cmpl $imm32, disp8(%ebp)  (newer HmiMain3D: cmpl $0x269, -0x30(%ebp))
//   - `3d <imm32>`             cmp $imm32, %eax
// When `expected > 0`, returns `expected` if any matching comparison equals it (avoiding false-break on a stray 0x3d
// byte inside an earlier call/push operand); otherwise returns the first 2-byte `81 ...` comparison immediate found.
inline int oeDecodeEntryStateId(const unsigned char* code, size_t len, int expected = -1)
{
    if (!code || len < 5)
        return -1;
    int firstCmp = -1;
    for (size_t k = 0; k < len; ++k) {
        unsigned int imm = 0;
        bool isTwoByte = false;
        if (k + 6 <= len && code[k] == 0x81 && code[k + 1] >= 0xf8) {
            imm = oeReadU32LE(code + k + 2);
            isTwoByte = true;
        } else if (k + 7 <= len && code[k] == 0x81 && code[k + 1] == 0x7d) {
            imm = oeReadU32LE(code + k + 3);
            isTwoByte = true;
        } else if (k + 5 <= len && code[k] == 0x3d) {
            imm = oeReadU32LE(code + k + 1);
        } else {
            continue;
        }
        if (imm > 0 && imm < 0x10000) {
            if (expected > 0 && (int)imm == expected)
                return expected;
            if (isTwoByte && firstCmp < 0)
                firstCmp = (int)imm;
        }
    }
    return firstCmp;
}

#endif
