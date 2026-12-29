#pragma once

// Control ABI between the emulator (RobloxPlayerBeta.dll) and the module
// (Module.dll). The emulator owns one static instance and hands the pointer to
// the module right after LoadLibraryW, so the module never resolves the
// emulator through the loader: stealth wipes the PE headers and the LDR entry,
// which makes GetModuleHandleW / GetProcAddress useless for it.
//
// The emulator build reads this header from module/src/core/emulator; keep the
// struct layout and the export name stable, both sides are compiled apart.

#include <cstdint>

namespace forma::emu_api
{

inline constexpr uint32_t VERSION = 1;
inline constexpr uint32_t VERSION_V2 = 2;
inline constexpr const char* ATTACH_EXPORT = "forma_emu_attach";
inline constexpr const char* ATTACH_EXPORT_V2 = "forma_emu_attach_v2";

// When a flag actually changes behaviour.
enum class Effect : int32_t
{
    Live = 0,       // takes effect the moment it is set
    NextAttach = 1, // stored now, applied when the client is launched again
};

// Return codes of Api::flag_set.
enum FlagResult : int32_t
{
    FLAG_LIVE = 1,
    FLAG_NEXT_ATTACH = 0,
    FLAG_UNKNOWN = -1,
    FLAG_REJECTED = -2,
};

struct FlagInfo
{
    const char* name;
    uint32_t mask;
    Effect effect;
    const char* note;
};

struct Api
{
    uint32_t version;
    uint32_t flag_count;
    const FlagInfo* flags;

    // 1 or 0, FLAG_UNKNOWN when the name is not in flags.
    int (*flag_get)(const char* name);
    // FlagResult. Never throws, never blocks on the console thread.
    int (*flag_set)(const char* name, int value);

    uint32_t (*seed)(void);
    // -1 when the profile string is empty or longer than 255 bytes.
    int (*seed_set)(const char* profile);

    // open: 1 show, 0 hide, -1 query. Returns 1 open, 0 closed, -2 when the
    // console driver is unavailable.
    int (*console)(int open);

    // Snapshot of forma_status.txt as text. Returns bytes written, -1 on overflow
    // or when no snapshot can be produced.
    int (*status)(char* out, uint32_t cap);

    const char* build;
    const char* (*module_status)(void);
};

using AttachFn = void (*)(const Api*);

// v2 keeps the v1 table as its prefix and appends discovery, trust, selftest
// and console-action accessors. A v1 module ignores it; a v2 module exports
// forma_emu_attach_v2 and receives this table right after the v1 call.
struct ApiV2
{
    Api base;
    uint32_t (*discovered_mask)(void);
    const char* (*module_trust_state)(void);
    int (*selftest)(char* out, uint32_t cap);
    int (*console_action)(int action);
    // Registers a thread as hidden from introspection. Returns 1 when the
    // emulator accepted the TID, 0 when stealth is off or the table is full.
    int (*hide_thread)(uint32_t tid);
};

using AttachV2Fn = void (*)(const ApiV2*);

} // namespace forma::emu_api
