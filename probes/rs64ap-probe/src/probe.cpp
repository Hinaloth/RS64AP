// RS64AP probe: logs game facts the randomizer's data needs, and changes nothing.
//
// Every line goes to mod_data/rs64ap-probe/probe.log (beside the game's settings) and to stderr, as
//   probe <event> key=value key=value ...
// tools/probe.py reads that log: `collect` drives the game through every mission to get objective counts, `parse`
// turns any log (also one from normal play) into a per-mission report and, with --write, into data/rs64ap.json.
//
// Events:
//   start            host API version, log path
//   mission_ready    level objectives done hidden lives          (the mission is up)
//   objective        level objectives done hidden new_done new_hidden t   (any change of the objective bytes)
//   mission_end      level result objectives done hidden          (result: 1 success, 2 failure, 3 abort/game over)
//   medal            level saved live where                       (any change, after the first look)
//   powerup          level object record                          (a pickup was collected)
//   upgrade_gained   level bits                                   (upgrade bits that appeared during the mission)
//   craft_masks      consider=... ignore=...                      (per level, once per SELECT LEVEL visit)
//   hangar           level allowed                                (craft-select allowed mask, once per visit)
//   mission_init     level lives                                  (also fires when a crash restarts the mission)
//   hull_zero        level lives t                                (player 1's hull reached 0)
//   lives            level lives was t                            (lives changed during the mission)
//   front_end        overlay_state menu_state level result        (mainGameLoop is starting the front end)
//   state            id was                                       (the recomp's classified game state changed)
//   screen           overlay screen state                         (the loaded overlay or the menu screen id changed)
//   alive            frames menu_frames pad_reads state           (every ~5 s of wall time: which callbacks still run)
//   transition       mode                                         (a mission transition mode was requested)
//   win_key          level                                        (End was pressed in a mission: success requested)
//   credits          start|dump|end seconds file                  (the end credits: menu overlay screen 8)
//
// After 5 s of flying it writes mission_dump.bin once, the same way.
// After 3 s on the main menu, the probe writes menu_dump.bin once: RDRAM 0x80000000-0x80140000 (code included).
// While the credits run, the probe writes two memory dumps beside the log (credits_start.bin and credits_10s.bin):
// the menu overlay (0x800A0000-0x800D8000) and the game's globals (0x80100000-0x80140000), as big-endian words.
//
// Test key: End during a mission requests mission success, to reach a mission's ending without flying it.

#include <cstdarg>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <string>

#include "rs64/host_api.h"

#include "addresses.h"
#include "rdram.h"

#ifdef _WIN32
#define MOD_EXPORT extern "C" __declspec(dllexport)
#else
#define MOD_EXPORT extern "C" __attribute__((visibility("default")))
#endif

using namespace rs64ap;
namespace a = rs64ap::addr;

#ifdef _WIN32
extern "C" { __declspec(dllexport) uint32_t recomp_api_version = 1; }
#else
extern "C" { __attribute__((visibility("default"))) uint32_t recomp_api_version = 1; }
#endif

namespace {

constexpr int kLevels = 19;
const rs64_host_api* g_api = nullptr;
FILE* g_file = nullptr;

int g_level = -1;
bool g_in_mission = false;
uint8_t g_done = 0, g_hidden = 0, g_count = 0;
uint32_t g_upgrades_at_start = 0;
int g_seen_saved[kLevels], g_seen_live[kLevels];
bool g_seen_init = false;
int g_hangar_logged = -1;
int g_frame = 0;
float g_hull = 0.0f;
uint8_t g_lives = 0;
// Credits investigation: what runs while the end credits roll, and how the front end starts after them.
uint32_t g_overlay = 0xFFFFFFFFu, g_screen = 0xFFFFFFFFu;
std::string g_state;
unsigned g_frames = 0, g_menu_frames = 0, g_pad_reads = 0;
std::chrono::steady_clock::time_point g_alive_at;
bool g_win_held = false;
constexpr uint32_t kLoadedOverlay = 0x800375B0u;  // u32: 0 mission, 1 menu, 2 cinematic
constexpr uint32_t kMenuScreen = 0x800CFF50u;     // u16: 2 menu tree, 1 SELECT LEVEL, 0 hangar, ...
constexpr uint32_t kRequestMissionSuccess = 0x800C776Cu;
constexpr uint32_t kCreditsScreen = 8;
std::string g_dir;
bool g_in_credits = false;
bool g_menu_dumped = false;
bool g_mission_dumped = false;
std::chrono::steady_clock::time_point g_mission_at;
bool g_in_mission_state = false;
std::chrono::steady_clock::time_point g_main_menu_at;
bool g_in_main_menu = false;
int g_credits_dumps = 0;
std::chrono::steady_clock::time_point g_credits_at;

void probe(const char* fmt, ...);

// The whole of RDRAM's first 1.25 MB, code included: main code, the loaded overlay and the game's globals.
void dump_all(const uint8_t* rdram, const char* name) {
    const std::string path = g_dir + name;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        probe("menu_dump failed file=%s", path.c_str());
        return;
    }
    for (uint32_t addr = 0x80000000u; addr < 0x80140000u; addr += 4) {
        const uint32_t w = rw(rdram, addr);
        const uint8_t be[4] = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w};
        std::fwrite(be, 1, 4, f);
    }
    std::fclose(f);
    probe("menu_dump written file=%s", path.c_str());
}

void dump(const uint8_t* rdram, const char* name) {
    const std::string path = g_dir + name;
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) {
        probe("credits dump_failed file=%s", path.c_str());
        return;
    }
    const uint32_t ranges[2][2] = {{0x800A0000u, 0x800D8000u}, {0x80100000u, 0x80140000u}};
    for (const auto& r : ranges) {
        for (uint32_t addr = r[0]; addr < r[1]; addr += 4) {
            const uint32_t w = rw(rdram, addr);
            const uint8_t be[4] = {(uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w};
            std::fwrite(be, 1, 4, f);
        }
    }
    std::fclose(f);
    probe("credits dump t=%.1f file=%s", std::chrono::duration<double>(std::chrono::steady_clock::now() - g_credits_at).count(), path.c_str());
}

#if defined(__GNUC__)
void probe(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
#endif
void probe(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    const std::string line = std::string("[rs64ap-probe] probe ") + buf;
    g_api->log(line.c_str());
    if (g_file) {
        std::fprintf(g_file, "probe %s\n", buf);
        std::fflush(g_file);
    }
}

uint32_t call(uint8_t* rdram, void* ctx, uint32_t vram, uint32_t a0) {
    const uint32_t av[4] = {a0, 0, 0, 0};
    return g_api->call(rdram, ctx, vram, av, 4, nullptr, 0, 0.0f, 0.0f, nullptr);
}

int pilot() { return g_api->save_slot(); }

void log_medals(const uint8_t* rdram, const char* where) {
    const int slot = pilot();
    if (slot < 0) return;
    const uint32_t acct = a::account(slot);
    for (int lv = 0; lv < kLevels; ++lv) {
        const int saved = (rb(rdram, acct + a::kAcctMedals + (uint32_t)(lv >> 2)) >> ((lv & 3) * 2)) & 3;
        const int live = rb(rdram, a::kBestMedals + (uint32_t)lv);
        if (!g_seen_init) {
            g_seen_saved[lv] = saved;
            g_seen_live[lv] = live;
        } else if (saved != g_seen_saved[lv] || live != g_seen_live[lv]) {
            probe("medal level=%d saved=%d live=%d where=%s", lv, saved, live, where);
            g_seen_saved[lv] = saved;
            g_seen_live[lv] = live;
        }
    }
    g_seen_init = true;
}

const char* state_name() {
    const char* id = g_api->state_id ? g_api->state_id() : nullptr;
    return id ? id : "unknown";
}

int on_frame(uint32_t, uint8_t* rdram, void*, void*) {
    ++g_frames;
    const uint32_t overlay = rw(rdram, kLoadedOverlay);
    const uint32_t screen = rw(rdram, kMenuScreen) >> 16;
    // The cinematic overlay leaves junk in the menu screen word, so only log it with a menu or mission overlay.
    if (overlay != g_overlay || (overlay != 2 && screen != g_screen)) {
        probe("screen overlay=%u screen=0x%X state=%s", overlay, screen, state_name());
        g_overlay = overlay;
        g_screen = screen;
    }
    const auto now = std::chrono::steady_clock::now();
    // Once per run, after 3 s on the main menu (menu overlay loaded): dump code and data for reading the post-mission
    // and credits logic offline.
    const bool main_menu = overlay == 1 && screen == 2 && std::strcmp(state_name(), "menu.main") == 0;
    if (main_menu && !g_in_main_menu) g_main_menu_at = now;
    g_in_main_menu = main_menu;
    if (main_menu && !g_menu_dumped && now - g_main_menu_at >= std::chrono::seconds(3)) {
        dump_all(rdram, "menu_dump.bin");
        g_menu_dumped = true;
    }
    // Once per run, after 5 s of flying (mission overlay loaded): the same dump, for the mission-side code.
    const bool flying = overlay == 0 && std::strcmp(state_name(), "mission") == 0;
    if (flying && !g_in_mission_state) g_mission_at = now;
    g_in_mission_state = flying;
    if (flying && !g_mission_dumped && now - g_mission_at >= std::chrono::seconds(5)) {
        dump_all(rdram, "mission_dump.bin");
        g_mission_dumped = true;
    }
    const bool credits = overlay == 1 && screen == kCreditsScreen;
    if (credits && !g_in_credits) {
        g_credits_at = now;
        g_credits_dumps = 0;
        probe("credits start");
        dump(rdram, "credits_start.bin");
        g_credits_dumps = 1;
    } else if (credits && g_credits_dumps == 1 && now - g_credits_at >= std::chrono::seconds(10)) {
        dump(rdram, "credits_10s.bin");
        g_credits_dumps = 2;
    } else if (!credits && g_in_credits) {
        probe("credits end seconds=%.1f", std::chrono::duration<double>(now - g_credits_at).count());
    }
    g_in_credits = credits;
    if (now - g_alive_at >= std::chrono::seconds(5)) {
        probe("alive frames=%u menu_frames=%u pad_reads=%u state=%s", g_frames, g_menu_frames, g_pad_reads,
              state_name());
        g_frames = g_menu_frames = g_pad_reads = 0;
        g_alive_at = now;
    }
    return RS64_HOOK_CONTINUE;
}

int on_state_changed(uint32_t, uint8_t*, void*, void*) {
    const std::string now = state_name();
    if (now != g_state) {
        probe("state id=%s was=%s", now.c_str(), g_state.empty() ? "-" : g_state.c_str());
        g_state = now;
    }
    return RS64_HOOK_CONTINUE;
}

int on_front_end(uint32_t, uint8_t* rdram, void* ctx, void*) {
    probe("front_end overlay_state=%u menu_state=%u level=%u result=%u", (unsigned)(uint32_t)regs(ctx)->r[kA1],
          (unsigned)(uint32_t)regs(ctx)->r[kA2], rb(rdram, a::kCurrentLevel), rb(rdram, a::kMissionResult));
    return RS64_HOOK_CONTINUE;
}

int on_transition(uint32_t, uint8_t*, void* ctx, void*) {
    probe("transition mode=%u", (unsigned)(uint32_t)regs(ctx)->r[kA0]);
    return RS64_HOOK_CONTINUE;
}

void on_pad(int port, uint16_t*, float*, float*, void*) {
    if (port == 0) ++g_pad_reads;
}

int on_menu_frame(uint32_t, uint8_t* rdram, void*, void*) {
    ++g_menu_frames;
    if (++g_frame % 15 == 0) log_medals(rdram, "menu");
    return RS64_HOOK_CONTINUE;
}

int on_debrief(uint32_t, uint8_t* rdram, void*, void*) {
    log_medals(rdram, "debrief");
    return RS64_HOOK_CONTINUE;
}

int on_mission_init(uint32_t, uint8_t* rdram, void*, void*) {
    g_level = rb(rdram, a::kCurrentLevel);
    g_in_mission = false;
    probe("mission_init level=%d lives=%u", g_level, rb(rdram, a::kLives));
    return RS64_HOOK_CONTINUE;
}

int on_mission_ready(uint32_t, uint8_t* rdram, void*, void*) {
    g_in_mission = true;
    g_count = rb(rdram, a::kObjectiveCount);
    g_done = rb(rdram, a::kObjectivesDone);
    g_hidden = rb(rdram, a::kObjectivesHidden);
    g_upgrades_at_start = rw(rdram, a::kSettingsWord) & a::kUpgradeMask;
    g_hull = rf(rdram, a::kPlayerHealth);
    g_lives = rb(rdram, a::kLives);
    probe("mission_ready level=%d objectives=%u done=0x%02X hidden=0x%02X lives=%u", g_level, g_count, g_done,
          g_hidden, rb(rdram, a::kLives));
    return RS64_HOOK_CONTINUE;
}

int on_mission_frame(uint32_t, uint8_t* rdram, void* ctx, void*) {
    if (!g_in_mission) return RS64_HOOK_CONTINUE;
    const bool win = g_api->key_down && g_api->key_down("End");
    if (win && !g_win_held) {
        probe("win_key level=%d", g_level);
        call(rdram, ctx, kRequestMissionSuccess, 0);
    }
    g_win_held = win;
    const uint8_t count = rb(rdram, a::kObjectiveCount);
    const uint8_t done = rb(rdram, a::kObjectivesDone);
    const uint8_t hidden = rb(rdram, a::kObjectivesHidden);
    if (done != g_done || hidden != g_hidden || count != g_count) {
        probe("objective level=%d objectives=%u done=0x%02X hidden=0x%02X new_done=0x%02X new_hidden=0x%02X t=%.1f",
              g_level, count, done, hidden, (uint8_t)(done & ~g_done), (uint8_t)(hidden & ~g_hidden),
              g_api->mission_seconds());
        g_done = done;
        g_hidden = hidden;
        g_count = count;
    }
    const float hull = rf(rdram, a::kPlayerHealth);
    if (g_hull > 0.0f && hull <= 0.0f)
        probe("hull_zero level=%d lives=%u t=%.1f", g_level, rb(rdram, a::kLives), g_api->mission_seconds());
    g_hull = hull;
    const uint8_t lives = rb(rdram, a::kLives);
    if (lives != g_lives) {
        probe("lives level=%d lives=%u was=%u t=%.1f", g_level, lives, g_lives, g_api->mission_seconds());
        g_lives = lives;
    }
    const uint32_t upgrades = rw(rdram, a::kSettingsWord) & a::kUpgradeMask;
    if (upgrades & ~g_upgrades_at_start) {
        probe("upgrade_gained level=%d bits=0x%X", g_level, upgrades & ~g_upgrades_at_start);
        g_upgrades_at_start = upgrades;
    }
    return RS64_HOOK_CONTINUE;
}

int on_mission_end(uint32_t, uint8_t* rdram, void*, void*) {
    probe("mission_end level=%d result=%u objectives=%u done=0x%02X hidden=0x%02X", g_level,
          rb(rdram, a::kMissionResult), rb(rdram, a::kObjectiveCount), rb(rdram, a::kObjectivesDone),
          rb(rdram, a::kObjectivesHidden));
    g_in_mission = false;
    return RS64_HOOK_CONTINUE;
}

int on_powerup(uint32_t, uint8_t* rdram, void* ctx, void*) {
    const uint32_t object = (uint32_t)regs(ctx)->r[kS1];
    probe("powerup level=%d object=0x%08X record=0x%08X", g_level, object, object ? rw(rdram, object + 4) : 0u);
    return RS64_HOOK_CONTINUE;
}

int on_mission_select_init(uint32_t, uint8_t* rdram, void* ctx, void*) {
    std::string c, i;
    for (int lv = 0; lv < kLevels; ++lv) {
        char part[16];
        std::snprintf(part, sizeof part, "%s0x%X", lv ? "," : "", call(rdram, ctx, a::kFnCraftMaskConsiderUnlocks, (uint32_t)lv));
        c += part;
        std::snprintf(part, sizeof part, "%s0x%X", lv ? "," : "", call(rdram, ctx, a::kFnCraftMaskIgnoreUnlocks, (uint32_t)lv));
        i += part;
    }
    probe("craft_masks consider=%s ignore=%s", c.c_str(), i.c_str());
    return RS64_HOOK_CONTINUE;
}

int on_craft_select_init(uint32_t, uint8_t*, void*, void*) {
    g_hangar_logged = -1;
    return RS64_HOOK_CONTINUE;
}

int on_craft_select_tick(uint32_t, uint8_t* rdram, void*, void*) {
    const int level = rb(rdram, a::kCurrentLevel);
    if (g_hangar_logged != level) {
        probe("hangar level=%d allowed=0x%X", level, rw(rdram, a::kHangarAllowed));
        g_hangar_logged = level;
    }
    return RS64_HOOK_CONTINUE;
}

}  // namespace

MOD_EXPORT void rs64_mod_init(uint8_t*, void* ctx) {
    Regs* r = regs(ctx);
    g_api = (const rs64_host_api*)(uintptr_t)r->r[kA0];
    r->r[kV1] = RS64_HOST_API_VERSION;
    if ((uint32_t)r->r[kA1] < 12u || !g_api || g_api->size < sizeof(rs64_host_api)) {
        r->r[kV0] = 1;
        return;
    }
    const char* dir = g_api->mod_data_dir("rs64ap-probe");
    g_dir = dir ? dir : "";
    const std::string path = g_dir + "probe.log";
    if (dir && *dir) g_file = std::fopen(path.c_str(), "a");

    g_api->add_hook(RS64_HOOK_MENU_FRAME, on_menu_frame, nullptr);
    g_api->add_hook(RS64_HOOK_DEBRIEF_PAD, on_debrief, nullptr);
    g_api->add_hook(RS64_HOOK_MISSION_INIT, on_mission_init, nullptr);
    g_api->add_hook(RS64_HOOK_MISSION_READY, on_mission_ready, nullptr);
    g_api->add_hook(RS64_HOOK_MISSION_FRAME_NPCS, on_mission_frame, nullptr);
    g_api->add_hook(RS64_HOOK_MISSION_END, on_mission_end, nullptr);
    g_api->add_hook(RS64_HOOK_POWERUP_COLLECT, on_powerup, nullptr);
    g_api->add_hook(RS64_HOOK_MISSION_SELECT_INIT, on_mission_select_init, nullptr);
    g_api->add_hook(RS64_HOOK_CRAFT_SELECT_INIT, on_craft_select_init, nullptr);
    g_api->add_hook(RS64_HOOK_CRAFT_SELECT_TICK, on_craft_select_tick, nullptr);
    g_api->add_hook(RS64_HOOK_FRAME, on_frame, nullptr);
    g_api->add_hook(RS64_HOOK_STATE_CHANGED, on_state_changed, nullptr);
    g_api->add_hook(RS64_HOOK_FRONT_END, on_front_end, nullptr);
    g_api->add_hook(RS64_HOOK_TRANSITION_REQUEST, on_transition, nullptr);
    g_api->add_input_filter(on_pad, nullptr);
    g_alive_at = std::chrono::steady_clock::now();

    probe("start host_api=%u log=%s", (unsigned)r->r[kA1], g_file ? path.c_str() : "(stderr only)");
    r->r[kV0] = 0;
}
