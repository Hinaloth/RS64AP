// Loads rs64ap.so/.dll the way the game does, with a fake host API and RDRAM, connects it to a real Archipelago
// server and drives a scripted session: bind a pilot, receive the start items, check enforcement, fly one mission,
// collect its pickup, earn a medal. Exit code 0 = every check passed.
//
//   rs64ap_harness <path to rs64ap.so> <server> <slot> <mission level to fly> <data dir>
//
// tools/e2e.py generates a seed, hosts it with MultiServer.py and runs this against it.
#include <algorithm>
#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "rs64/host_api.h"
#include "addresses.h"
#include "generated/rs64ap_data.h"
#include "rdram.h"

using namespace rs64ap;
namespace a = rs64ap::addr;
namespace d = rs64ap::data;

namespace {

std::vector<uint8_t> g_ram(8u << 20);
uint8_t* RAM = g_ram.data();
std::map<uint32_t, std::vector<std::pair<rs64_hook_fn, void*>>> g_hooks;
std::map<std::string, std::pair<rs64_text_fn, void*>> g_texts;
std::map<std::string, std::pair<rs64_action_fn, void*>> g_actions;
std::map<std::string, std::pair<rs64_condition_fn, void*>> g_conditions;
std::map<std::string, int> g_flags;
std::map<std::string, std::string> g_config;
std::vector<std::string> g_rule_lines;
std::vector<std::string> g_status_lines;
std::string g_data_dir;
int g_save_slot = -1;
uint32_t g_alloc = 0x80700000u;
int g_failures = 0;
uint32_t g_craft_mask = 0x7Fu;
std::vector<uint32_t> g_damage_calls;

int g_log_deathlink_sent = 0;
void hlog(const char* line) {
    if (std::strstr(line, "DeathLink sent (")) ++g_log_deathlink_sent;  // not the network thread's "sent:" echo
    std::fprintf(stderr, "%s\n", line);
}
int add_hook(uint32_t hook, rs64_hook_fn fn, void* user) { g_hooks[hook].push_back({fn, user}); return 0; }
int add_text(const char* n, rs64_text_fn fn, void* u) { g_texts[n] = {fn, u}; return 0; }
int add_input(rs64_input_fn, void*) { return 0; }
void set_flag(const char* n, int v) { g_flags[n] = v; }
int get_flag(const char* n) { auto it = g_flags.find(n); return it == g_flags.end() ? 0 : it->second; }
uint32_t call(uint8_t*, void*, uint32_t vram, const uint32_t* args, uint32_t, const uint32_t*, uint32_t, float, float, float*) {
    if (vram == a::kFnCraftMaskConsiderUnlocks || vram == a::kFnCraftMaskIgnoreUnlocks) return g_craft_mask;
    if (vram == a::kFnApplyPlayerCraftDamage) g_damage_calls.push_back(args[1]);
    if (vram == a::kFnSetFontTextSlot) {  // the menu status line: keep its text
        std::string t;
        for (uint32_t at = args[1]; at && t.size() < 64; ++at) {
            const char c = (char)RAM[(at - 0x80000000u) ^ 3];
            if (!c) break;
            t += c;
        }
        g_status_lines.push_back(t);
    }
    return 0;
}
uint32_t alloc(uint8_t*, uint32_t size) { const uint32_t r = g_alloc; g_alloc += (size + 15u) & ~15u; return r; }
const char* state_id() { return "menu.level_select"; }
int in_cutscene() { return 0; }
int add_action(const char* n, rs64_action_fn fn, void* u) { g_actions[n] = {fn, u}; return 0; }
int add_condition(const char* n, rs64_condition_fn fn, void* u) { g_conditions[n] = {fn, u}; return 0; }
int add_quit(rs64_event_fn, void*) { return 0; }
int run_rule_line(uint8_t*, void*, const char* line) { g_rule_lines.push_back(line); return 0; }
const char* config_string(const char*, const char* opt) {
    static std::string s;
    auto it = g_config.find(opt);
    s = it == g_config.end() ? std::string() : it->second;
    return s.c_str();
}
const char* mod_data_dir(const char*) { return g_data_dir.c_str(); }
int save_slot() { return g_save_slot; }
float g_mission_time = 0.0f;
float mission_seconds() { return g_mission_time; }

void fire(uint32_t hook, Regs* regs = nullptr) {
    Regs local{};
    for (auto& [fn, user] : g_hooks[hook]) fn(hook, RAM, regs ? regs : &local, user);
}

void frames(int n, uint32_t hook = RS64_HOOK_MENU_FRAME) {
    for (int i = 0; i < n; ++i) {
        fire(RS64_HOOK_FRAME);
        fire(hook);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

std::string text(const char* name) {
    auto it = g_texts.find(name);
    return it == g_texts.end() ? std::string("?") : std::string(it->second.first(it->second.second));
}

void expect(bool ok, const char* what, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, what);
    std::vsnprintf(buf, sizeof buf, what, ap);
    va_end(ap);
    std::fprintf(stderr, "%s %s\n", ok ? "[PASS]" : "[FAIL]", buf);
    if (!ok) ++g_failures;
}

std::string slurp(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool wait_ready(int seconds) {
    for (int i = 0; i < seconds * 50; ++i) {
        frames(1);
        auto& c = g_conditions["ap_ready"];
        if (c.first && c.first(c.second)) return true;
    }
    return false;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 7) {
        std::fprintf(stderr, "usage: %s <rs64ap library> <server> <slot> <level> <data dir> <locked level>\n", argv[0]);
        return 2;
    }
    const int level = std::atoi(argv[4]);
    const int locked = std::atoi(argv[6]);  // a mission without a pass at the start
    g_data_dir = std::string(argv[5]) + "/";
    g_config["server"] = argv[2];
    g_config["slot"] = argv[3];

#ifdef _WIN32
    HMODULE lib = LoadLibraryA(argv[1]);
    auto init = lib ? (void (*)(uint8_t*, void*))GetProcAddress(lib, "rs64_mod_init") : nullptr;
#else
    void* lib = dlopen(argv[1], RTLD_NOW | RTLD_LOCAL);
    if (!lib) std::fprintf(stderr, "%s\n", dlerror());
    auto init = lib ? (void (*)(uint8_t*, void*))dlsym(lib, "rs64_mod_init") : nullptr;
#endif
    if (!init) return 2;

    static rs64_host_api api{};
    api.version = RS64_HOST_API_VERSION;
    api.size = sizeof(rs64_host_api);
    api.log = hlog;
    api.add_hook = add_hook;
    api.add_text_source = add_text;
    api.add_input_filter = add_input;
    api.set_flag = set_flag;
    api.get_flag = get_flag;
    api.call = call;
    api.alloc = alloc;
    api.state_id = state_id;
    api.in_cutscene = in_cutscene;
    api.add_action = add_action;
    api.add_condition = add_condition;
    api.add_quit_handler = add_quit;
    api.run_rule_line = run_rule_line;
    api.config_string = config_string;
    api.mod_data_dir = mod_data_dir;
    api.save_slot = save_slot;
    api.mission_seconds = mission_seconds;

    Regs r{};
    r.r[kA0] = (uint64_t)(uintptr_t)&api;
    r.r[kA1] = RS64_HOST_API_VERSION;
    init(RAM, &r);
    expect(r.r[kV0] == 0, "mod init accepted (r2=%llu)", (unsigned long long)r.r[kV0]);

    // A non-AP pilot's unlocks are left alone.
    g_save_slot = 1;
    ww(RAM, a::account(1) + a::kAcctUnlockWord, 0x1FE00u);
    ww(RAM, a::kCheatFlags, a::kCheatFarmboy);
    frames(5);
    expect(rw(RAM, a::account(1) + a::kAcctUnlockWord) == 0x1FE00u, "unbound pilot untouched");

    // Bind pilot 1 (slot 0) through the ARCHIPELAGO page.
    g_save_slot = 0;
    frames(2);
    g_actions["ap_connect"].first(nullptr);
    const bool ready = wait_ready(20);
    expect(ready, "connected and bound (status: %s)", text("ap_status").c_str());
    if (!ready) return 1;
    frames(20);
    expect(text("ap_pilot").find("SLOT") != std::string::npos, "pilot label: %s", text("ap_pilot").c_str());

    // Enforcement in menus.
    const uint32_t acct = a::account(0);
    expect(rb(RAM, acct + a::kAcctCurrentLevel) == 16, "goal missions: pilot current_level 16");
    wb(RAM, a::kSessionProgress, 3);
    wb(RAM, a::kMedalCeremony, 1);
    frames(2);
    expect(rb(RAM, a::kSessionProgress) >= 16, "goal missions: session progress past Calamari, so no ending or credits");
    expect(rb(RAM, a::kMedalCeremony) == 0, "medal ceremony flag cleared");
    expect((rw(RAM, a::kCheatFlags) & a::kCheatFarmboy) == 0, "FARMBOY cleared (no Falcon received)");
    expect((rw(RAM, a::kSettingsWord) & a::kUpgradeMask) == 0, "no upgrades before any are received");
    expect((rw(RAM, a::kSettingsWord) & 0x80000u) != 0, "all-craft unlock bit set");

    // Mission select: the flown mission is owned, mission 0 is locked unless it was a starting mission.
    Regs ms{};
    ms.r[kA2] = 0;  // a fresh pilot: the game lists only level 0
    fire(RS64_HOOK_MISSION_SELECT_INIT, &ms);
    expect((uint32_t)ms.r[kA2] >= (uint32_t)level, "mission list raised to reach owned mission %d (a2=%u)", level,
           (uint32_t)ms.r[kA2]);
    ww(RAM, a::kMsUnlocked, 0x1u);
    fire(RS64_HOOK_MISSION_SELECT_TICK, &ms);
    expect((rw(RAM, a::kMsUnlocked) >> level) & 1u, "cursor can reach mission %d (mask 0x%X)", level, rw(RAM, a::kMsUnlocked));
    {
        // The start items arrived in menus: the status line shows them before the lock reasons.
        bool fed = false;
        for (const auto& l : g_status_lines)
            fed = fed || (!l.empty() && l != "NO MISSION PASS" && l != "NO SHIP FOR THIS MISSION" && l != "AP OFFLINE");
        expect(fed, "menu feed on the mission select status line (last: %s)",
               g_status_lines.empty() ? "-" : g_status_lines.back().c_str());
    }
    ms.r[kA2] = 0;
    wb(RAM, a::kMsCursor, (uint8_t)level);
    ww(RAM, a::kPressedWords, 0x8000u);
    fire(RS64_HOOK_MISSION_SELECT_TICK, &ms);
    expect((rw(RAM, a::kPressedWords) & 0x8000u) != 0, "A passes on owned mission %d", level);
    wb(RAM, a::kMsCursor, (uint8_t)locked);
    ww(RAM, a::kPressedWords, 0x8000u);
    fire(RS64_HOOK_MISSION_SELECT_TICK, &ms);
    expect((rw(RAM, a::kPressedWords) & 0x8000u) == 0, "A blocked on locked mission %d", locked);

    // Hangar: only owned ships stay in the allowed mask.
    Regs confirm{};
    confirm.r[kS0] = (uint64_t)level;
    fire(RS64_HOOK_MISSION_CONFIRMED, &confirm);
    ww(RAM, a::kHangarAllowed, 0x7Fu);
    fire(RS64_HOOK_CRAFT_SELECT_TICK, &ms);
    const uint32_t hangar = rw(RAM, a::kHangarAllowed);
    expect(hangar != 0 && (hangar & ~0x7Fu) == 0, "hangar mask narrowed to owned ships (0x%X)", hangar);
    // The seed starts with the TIE (and default_only logic, where the Falcon is never needed): the TIE is reached
    // from the Falcon's stop, so that stop opens, but the Falcon itself can't launch.
    expect(rb(RAM, a::kHangarFalconUnlocked) == 1, "owning the TIE opens the Falcon's hangar stop");
    expect((hangar & (1u << 5)) == 0, "the Falcon can't launch without its item (mask 0x%X)", hangar);

    // Fly the mission: a pickup, a stray upgrade bit that must be reverted, success.
    wb(RAM, a::kCurrentLevel, (uint8_t)level);
    wb(RAM, a::kLives, 3);
    wb(RAM, a::kSecondary, 0);
    wb(RAM, a::kSecondaryMax, 4);
    g_mission_time = 0.0f;
    fire(RS64_HOOK_MISSION_INIT);
    fire(RS64_HOOK_MISSION_READY);
    frames(3, RS64_HOOK_MISSION_FRAME_NPCS);

    // Replenishing Secondaries (start inventory): +1 after 15 s, none before.
    g_mission_time = 14.0f;
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    expect(rb(RAM, a::kSecondary) == 0, "no secondary regen before 15 s");
    g_mission_time = 15.5f;
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    expect(rb(RAM, a::kSecondary) == 1, "secondary regen +1 at 15 s (count %u)", rb(RAM, a::kSecondary));
    wb(RAM, a::kSecondary, 0xFF);
    g_mission_time = 31.0f;
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    expect(rb(RAM, a::kSecondary) == 0xFF, "unlimited (0xFF) secondaries left alone");

    // Temporary Invincibility (start inventory, filler): applied from the queue, then damage is zeroed for 15 s.
    auto damage = [&](float dmg) {
        Regs dr{};
        dr.r[kA0] = a::kPlayerCraft;
        dr.r[kA1] = float_bits(dmg);
        fire(RS64_HOOK_PLAYER_DAMAGE, &dr);
        return (uint32_t)dr.r[kA1];
    };
    expect(damage(5.0f) == float_bits(5.0f), "damage passes before invincibility");
    auto subtitles = [&]() {
        std::vector<std::string> out;
        for (const auto& l : g_rule_lines) if (l.rfind("message ", 0) == 0) out.push_back(l);
        return out;
    };
    const size_t subs_before = subtitles().size();
    ww(RAM, a::kSoundOptions, 0x11u);  // a new pilot: subtitles off
    g_mission_time = 40.0f;
    bool invincible = false;
    for (int i = 0; i < 400 && !invincible; ++i) {
        frames(1, RS64_HOOK_MISSION_FRAME_NPCS);
        invincible = damage(5.0f) == 0;
    }
    expect(invincible, "Temporary Invincibility zeroes player damage");
    g_mission_time = 54.0f;
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    expect(damage(5.0f) == 0, "still invincible at 14 s");
    g_mission_time = 56.0f;
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    expect(damage(5.0f) == float_bits(5.0f), "invincibility over after 15 s");
    // Subtitles keep coming after the first: one when the filler lands, "ended" 15 s later.
    {
        const auto subs = subtitles();
        bool applied = false, ended = false;
        for (size_t i = subs_before; i < subs.size(); ++i) {
            applied = applied || subs[i].find("INVINCIBLE FOR 15 SECONDS") != std::string::npos;
            ended = ended || subs[i].find("INVINCIBILITY ENDED") != std::string::npos;
        }
        expect((rw(RAM, a::kSoundOptions) & a::kDisableSubtitles) == 0, "subtitles on while the client's message shows");
        g_mission_time = 70.0f;
        frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
        expect(rw(RAM, a::kSoundOptions) == 0x11u, "player's subtitle setting back after it (0x%X)", rw(RAM, a::kSoundOptions));
        expect(applied && ended, "in-mission subtitles keep showing (%zu new: %s)", subs.size() - subs_before,
               subs.empty() ? "-" : subs.back().c_str());
    }
    ww(RAM, a::kSettingsWord, rw(RAM, a::kSettingsWord) | 0x10000u);  // the pickup's own grant
    Regs pick{};
    pick.r[kS1] = 0x80600000u;
    fire(RS64_HOOK_POWERUP_COLLECT, &pick);
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    expect((rw(RAM, a::kSettingsWord) & 0x10000u) == 0, "picked-up upgrade bit reverted");
    // Medal Leniency (start inventory): a fake medal table the debrief would read.
    const uint32_t table = 0x80650000u;
    for (uint32_t lv = 0; lv < 19; ++lv) {
        for (uint32_t t = 0; t < 3; ++t) {
            const uint32_t rec = table + lv * 0x24u + t * 0xCu;
            wf(RAM, rec, 10.0f);
            const uint16_t v[4] = {30, 60, 9, 1};
            for (int k = 0; k < 4; ++k) { wb(RAM, rec + 4 + 2 * k, (uint8_t)(v[k] >> 8)); wb(RAM, rec + 5 + 2 * k, (uint8_t)v[k]); }
        }
    }
    ww(RAM, a::kMedalInfoPtr, table);

    // DeathLink out (the e2e seed has death_link on with the game_over trigger): only the hull reaching 0 on the
    // last life sends; an abort-style life loss and a death with lives to spare don't.
    wf(RAM, a::kPlayerHealth, 100.0f);
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    g_log_deathlink_sent = 0;
    wb(RAM, a::kLives, 2);
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    expect(g_log_deathlink_sent == 0, "a life lost without the hull at 0 sends no DeathLink");
    wf(RAM, a::kPlayerHealth, 0.0f);
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    expect(g_log_deathlink_sent == 0, "game_over trigger: a death with lives to spare sends nothing");
    wf(RAM, a::kPlayerHealth, 100.0f);
    wb(RAM, a::kLives, 1);
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    wf(RAM, a::kPlayerHealth, 0.0f);
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);
    expect(g_log_deathlink_sent == 1, "game_over trigger: the death on the last life sends (%d sent)",
           g_log_deathlink_sent);
    wf(RAM, a::kPlayerHealth, 100.0f);
    wb(RAM, a::kLives, 3);
    frames(2, RS64_HOOK_MISSION_FRAME_NPCS);

    // Objectives (the e2e seed has objective_checks on): objective 1 done, plus a stray bit past the count.
    {
        const int count = d::kObjectiveCount[level];
        wb(RAM, a::kObjectiveCount, (uint8_t)count);
        wb(RAM, a::kObjectivesDone, (uint8_t)(0x01u | (1u << count)));
        frames(3, RS64_HOOK_MISSION_FRAME_NPCS);
    }

    // A scripted end: the result byte says success, no success request.
    wb(RAM, a::kMissionResult, 1);
    fire(RS64_HOOK_MISSION_END);
    frames(1);
    const uint32_t eased = rw(RAM, a::kMedalInfoPtr);
    expect(eased != table, "debrief medal table swapped for the leniency copy");
    {
        const uint32_t rec = eased + (uint32_t)level * 0x24u + 0xCu;  // silver
        auto u16 = [&](uint32_t at) { return (rb(RAM, at) << 8) | rb(RAM, at + 1); };
        expect(rf(RAM, rec) == 15.0f && u16(rec + 4) == 20 && u16(rec + 6) == 40 && u16(rec + 8) == 6 && u16(rec + 10) == 1,
               "silver eased: %.1f min, kills %d, acc %d, friendlies %d, bonus %d", rf(RAM, rec), u16(rec + 4),
               u16(rec + 6), u16(rec + 8), u16(rec + 10));
        const uint32_t other = eased + (uint32_t)((level + 1) % 19) * 0x24u;
        expect(rf(RAM, other) == 10.0f && u16(other + 4) == 30, "other levels untouched");
    }
    Regs back{};
    fire(RS64_HOOK_MISSION_SELECT_INIT, &back);
    expect(rw(RAM, a::kMedalInfoPtr) == table, "medal table pointer restored at mission select");

    // In play the debrief's scan can see a lower medal than the one earned, and MENU_FRAME doesn't run at mission
    // select or in the hangar. Here the debrief sees silver, gold lands in the live array after it (the saved record
    // is left as it was), and only mission select runs: it has to send gold.
    wb(RAM, a::kBestMedals + (uint32_t)level, 2);
    fire(RS64_HOOK_DEBRIEF_PAD);
    wb(RAM, a::kBestMedals + (uint32_t)level, 3);
    {
        Regs ms_back{};
        fire(RS64_HOOK_MISSION_SELECT_INIT, &ms_back);
        frames(100, RS64_HOOK_MISSION_SELECT_TICK);
    }

    const std::string pilot = slurp(g_data_dir + "pilot_0.json");
    auto has = [&](int64_t id) { return pilot.find(std::to_string(id)) != std::string::npos; };
    expect(has(d::location_id(level, d::kSlotComplete)), "complete check recorded");
    expect(has(d::location_id(level, d::kSlotBronze)), "bronze check recorded");
    expect(has(d::location_id(level, d::kSlotSilver)), "silver check recorded");
    expect(has(d::location_id(level, d::kSlotGold)), "gold check recorded");
    expect(has(d::location_id(level, d::kSlotObjective0)), "objective 1 check recorded");
    expect(!has(d::location_id(level, d::kSlotObjective0 + d::kObjectiveCount[level])),
           "bit past the objective count ignored");
    expect(!d::kMissionPickup[level] || has(d::location_id(level, d::kSlotPickup)), "pickup check recorded");
    expect(pilot.find("\"unsent\": []") != std::string::npos, "nothing left unsent");
    std::fprintf(stderr, "last message: %s\n", text("ap_last").c_str());
    {
        // Items that arrive back at mission select after the mission (the checks just sent hold this world's own
        // items) show on its status line.
        const size_t from = g_status_lines.size();
        frames(400, RS64_HOOK_MISSION_SELECT_TICK);
        std::string seen;
        for (size_t i = from; i < g_status_lines.size(); ++i) seen += "[" + g_status_lines[i] + "]";
        std::fprintf(stderr, "status lines after the mission: %s\n", seen.c_str());
        expect(seen.find("[FOUND ") != std::string::npos || seen.find(" FROM ") != std::string::npos,
               "items received at mission select show on its status line");
    }

    // Reconnect: the item list must not grow (resync is skipped).
    const size_t items_before = std::count(pilot.begin(), pilot.end(), ',');
    g_actions["ap_disconnect"].first(nullptr);
    frames(5);
    g_actions["ap_connect"].first(nullptr);
    expect(wait_ready(20), "reconnected");
    frames(50);
    const std::string pilot2 = slurp(g_data_dir + "pilot_0.json");
    expect(std::count(pilot2.begin(), pilot2.end(), ',') == (long)items_before, "reconnect did not duplicate items");

    // Back on the ARCHIPELAGO page with the same server: reconnects and continues without CONNECT.
    Regs ms2{};
    fire(RS64_HOOK_MISSION_SELECT_INIT, &ms2);
    g_actions["ap_disconnect"].first(nullptr);
    frames(5);
    expect(wait_ready(20), "same server: auto-reconnected without CONNECT");
    // A different server (a new room): the page waits.
    fire(RS64_HOOK_MISSION_SELECT_INIT, &ms2);
    g_actions["ap_disconnect"].first(nullptr);
    const std::string real_server = g_config["server"];
    g_config["server"] = "ws://127.0.0.1:1";
    bool moved_on = wait_ready(2);
    expect(!moved_on, "different server: waits for CONNECT (status %s)", text("ap_status").c_str());
    g_config["server"] = real_server;

    // The pilot is deleted and a new one created in the same slot: a new pilot, so the binding is dropped.
    wb(RAM, a::account(0) + a::kAcctPilotId, 7);
    wb(RAM, a::account(0) + a::kAcctName, 'N');
    frames(5);
    expect(text("ap_pilot").find("NOT BOUND") != std::string::npos, "recreated pilot is unbound (%s)", text("ap_pilot").c_str());
    expect(!g_conditions["ap_ready"].first(g_conditions["ap_ready"].second), "recreated pilot no longer ready");

    std::fprintf(stderr, "%d failure(s)\n", g_failures);
    g_actions["ap_disconnect"].first(nullptr);
    std::fflush(stderr);
    std::_Exit(g_failures ? 1 : 0);
}
