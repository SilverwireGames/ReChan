#include "pc/autotest.h"
#include "ai/generator.h"
#include "ai/player.h"
#include "gen/ai.h"
#include "gen/blockmgr.h"
#include "gen/control.h"
#include "gen/world.h"
#include "gen/game.h"
#include "gen/time.h"
#include "snd/rsevent.h"
#include "p3d/context.h"
#include "pddi/pddidev.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "vendor/stb/stb_image_write.h"

static bool s_enabled = false;
static s32 s_levelIndex = 0;
static s32 s_levelId = -1;
static s32 s_petalIndex = 0;
static s32 s_warpGenerator = -1;
static bool s_traceSpawns = false;
static s32 s_killInterval = 0;
static s32 s_frames = 300;
static s32 s_fps = 60;
static u32 s_heldButtons = 0;
static u32 s_randomInputSeed = 0;
struct AutoTestWarp {
    s32 frame;
    LVector point;
};
static std::vector<AutoTestWarp> s_warps;
struct AutoTestThingWarp {
    s32 frame;
    s32 thingType;
    s32 index;
};
static std::vector<AutoTestThingWarp> s_thingWarps;
static std::vector<s32> s_petalReloads;
struct AutoTestStateChange {
    s32 frame;
    s32 state;
    s32 level;
    s32 petal;
};
static std::vector<AutoTestStateChange> s_stateChanges;
static u32 s_randomInputState = 0;
static u32 s_randomButtons = 0;
static std::string s_screenshotPath;

static s32 s_playFrames = 0;
static bool s_captureRequested = false;
static bool s_captureDone = false;
static bool s_finished = false;
static int s_exitCode = 0;
static f64 s_startTime = 0.0;

static constexpr f64 kReachGameplayTimeoutSec = 180.0;

struct AutoTestButtonName {
    const char* name;
    u32 mask;
};

static const AutoTestButtonName kButtonNames[] = {
    { "up", PsxPad::Up },
    { "down", PsxPad::Down },
    { "left", PsxPad::Left },
    { "right", PsxPad::Right },
    { "cross", PsxPad::Cross },
    { "circle", PsxPad::Circle },
    { "square", PsxPad::Square },
    { "triangle", PsxPad::Triangle },
    { "l1", PsxPad::L1 },
    { "r1", PsxPad::R1 },
    { "l2", PsxPad::L2 },
    { "r2", PsxPad::R2 },
};

static u32 ParseButtons(const char* list) {
    u32 mask = 0;
    std::string token;
    for (const char* c = list;; ++c) {
        if (*c == ',' || *c == '\0') {
            for (const AutoTestButtonName& b : kButtonNames) {
                if (token == b.name) {
                    mask |= b.mask;
                }
            }
            token.clear();
            if (*c == '\0') {
                break;
            }
        }
        else {
            token += *c;
        }
    }
    return mask;
}

static void WarpToThing(s32 thingType, s32 wanted) {
    Player* player = Player::s_player;
    if (!g_ai || !player) {
        return;
    }

    s32 index = 0;
    for (ccMinNode* n = g_ai->moveList.head; n; n = n->next) {
        Thing* thing = static_cast<Thing*>(n);
        if (thing->thingType != thingType) {
            continue;
        }
        if (index++ != wanted) {
            continue;
        }

        player->pos = thing->pos;
        player->homePos = thing->pos;
        player->UpdatePosition();
        if (g_blockManager) {
            const u16 block = g_blockManager->GetBlockNumber(thing->pos);
            player->blockNum = (block != 4096) ? block : thing->blockNum;
        }
        LOG_ALWAYS("[AutoTest] Warped to type %d #%d at (%d,%d,%d) block=%u", thingType, wanted,
                   thing->pos.x, thing->pos.y, thing->pos.z, (u32)player->blockNum);
        return;
    }
    LOG_ALWAYS("[AutoTest] Type %d #%d not found (%d in level)", thingType, wanted, index);
}

static void CaptureOverlay() {
    if (!s_captureRequested || s_captureDone) {
        return;
    }
    s_captureDone = true;

    std::vector<unsigned char> rgb;
    int width = 0;
    int height = 0;
    if (!p3d::display->ReadBackBuffer(rgb, width, height)
        || !stbi_write_png(s_screenshotPath.c_str(), width, height, 3, rgb.data(), width * 3)) {
        AutoTest_Fail(12, "screenshot failed");
        return;
    }
    LOG_ALWAYS("[AutoTest] Wrote %s (%dx%d)", s_screenshotPath.c_str(), width, height);
}

void AutoTest_ParseArgs(int argc, char** argv) {
    for (int i = 1; i < argc; ++i) {
        const bool hasValue = (i + 1 < argc);
        if (std::strcmp(argv[i], "--autotest") == 0 && hasValue) {
            s_enabled = true;
            s_levelIndex = std::atoi(argv[++i]);
        }
        else if (std::strcmp(argv[i], "--level-id") == 0 && hasValue) {
            s_levelId = std::atoi(argv[++i]);
        }
        else if (std::strcmp(argv[i], "--warp-generator") == 0 && hasValue) {
            s_warpGenerator = std::atoi(argv[++i]);
        }
        else if (std::strcmp(argv[i], "--kill-interval") == 0 && hasValue) {
            s_killInterval = std::atoi(argv[++i]);
        }
        else if (std::strcmp(argv[i], "--trace-spawns") == 0) {
            s_traceSpawns = true;
        }
        else if (std::strcmp(argv[i], "--petal") == 0 && hasValue) {
            s_petalIndex = std::atoi(argv[++i]);
        }
        else if (std::strcmp(argv[i], "--frames") == 0 && hasValue) {
            s_frames = std::atoi(argv[++i]);
        }
        else if (std::strcmp(argv[i], "--fps") == 0 && hasValue) {
            s_fps = std::atoi(argv[++i]);
        }
        else if (std::strcmp(argv[i], "--hold") == 0 && hasValue) {
            s_heldButtons = ParseButtons(argv[++i]);
        }
        else if (std::strcmp(argv[i], "--screenshot") == 0 && hasValue) {
            s_screenshotPath = argv[++i];
        }
        else if (std::strcmp(argv[i], "--trace-dialog") == 0) {
            jcsSetDialogTrace(true);
        }
        else if (std::strcmp(argv[i], "--warp") == 0 && hasValue) {
            int frame = 30;
            int x = 0;
            int y = 0;
            int z = 0;
            const char* spec = argv[++i];
            if (std::sscanf(spec, "%d:%d,%d,%d", &frame, &x, &y, &z) == 4
                || std::sscanf(spec, "%d,%d,%d", &x, &y, &z) == 3) {
                s_warps.push_back({ frame, { x, y, z } });
            }
        }
        else if (std::strcmp(argv[i], "--warp-thing") == 0 && hasValue) {
            AutoTestThingWarp warp = {};
            if (std::sscanf(argv[++i], "%d:%d,%d", &warp.frame, &warp.thingType, &warp.index) == 3) {
                s_thingWarps.push_back(warp);
            }
        }
        else if (std::strcmp(argv[i], "--reload-petal") == 0 && hasValue) {
            s_petalReloads.push_back(std::atoi(argv[++i]));
        }
        else if (std::strcmp(argv[i], "--set-state") == 0 && hasValue) {
            AutoTestStateChange change = { 0, 0, -1, 0 };
            if (std::sscanf(argv[++i], "%d:%d", &change.frame, &change.state) == 2) {
                s_stateChanges.push_back(change);
            }
        }
        else if (std::strcmp(argv[i], "--goto-level") == 0 && hasValue) {
            AutoTestStateChange change = { 0, (s32)GameState::QueueLevelPetalLoad, 0, 0 };
            if (std::sscanf(argv[++i], "%d:%d,%d", &change.frame, &change.level, &change.petal) == 3) {
                s_stateChanges.push_back(change);
            }
        }
        else if (std::strcmp(argv[i], "--random-input") == 0 && hasValue) {
            s_randomInputSeed = static_cast<u32>(std::strtoul(argv[++i], nullptr, 10));
            s_randomInputState = s_randomInputSeed ? s_randomInputSeed : 1u;
        }
    }

    if (s_fps < 1) {
        s_fps = 60;
    }

    if (s_enabled) {
        LOG_ALWAYS("[AutoTest] level=%d petal=%d frames=%d fps=%d hold=0x%04X screenshot=%s",
                   s_levelIndex, s_petalIndex, s_frames, s_fps, s_heldButtons,
                   s_screenshotPath.empty() ? "none" : s_screenshotPath.c_str());
    }
}

bool AutoTest_IsEnabled() {
    return s_enabled;
}

s32 AutoTest_GetLevelIndex() {
    if (s_levelId >= 0 && g_game && g_game->GetWorld()) {
        const s32 index = g_game->GetWorld()->LevelIDToIndex(s_levelId);
        if (index >= 0) {
            return index;
        }
    }
    return s_levelIndex;
}

bool AutoTest_TraceSpawns() {
    return s_enabled && s_traceSpawns;
}

s32 AutoTest_GetPetalIndex() {
    return s_petalIndex;
}

s32 AutoTest_GetFps() {
    return s_fps;
}

f32 AutoTest_GetFixedDeltaTime() {
    return 1.0f / (f32)s_fps;
}

// Own xorshift so the game's RNG sequence is untouched.
static u32 NextRandomInput() {
    u32 x = s_randomInputState;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s_randomInputState = x;
    return x;
}

static void UpdateRandomButtons() {
    static const u32 kDirections[] = { 0, PsxPad::Up, PsxPad::Down, PsxPad::Left, PsxPad::Right,
                                       PsxPad::Up | PsxPad::Left, PsxPad::Up | PsxPad::Right };
    static const u32 kActions[] = { 0, 0, PsxPad::Cross, PsxPad::Square, PsxPad::Triangle,
                                    PsxPad::Circle, PsxPad::R1, PsxPad::L1 };
    if ((s_playFrames % 8) != 0) {
        return;
    }
    const u32 r = NextRandomInput();
    s_randomButtons = kDirections[r % 7] | kActions[(r >> 8) % 8];
}

u32 AutoTest_GetHeldButtons() {
    if (!s_enabled || s_playFrames <= 0) {
        return 0;
    }
    return s_heldButtons | s_randomButtons;
}

void AutoTest_Fail(int exitCode, const char* reason) {
    LOG_ALWAYS("[AutoTest] FAILED: %s", reason);
    s_exitCode = exitCode;
    s_finished = true;
}

bool AutoTest_Step(GameState state) {
    if (!s_enabled) {
        return true;
    }
    if (s_finished) {
        return false;
    }

    if (s_startTime == 0.0) {
        s_startTime = Time::GetTimeInSeconds();
        p3d::display->AddOverlayCallback(CaptureOverlay);
    }

    static GameState s_lastLoggedState = GameState::Play;
    static f64 s_lastStateChange = 0.0;
    if (state != s_lastLoggedState) {
        s_lastLoggedState = state;
        s_lastStateChange = Time::GetTimeInSeconds();
    }
    else if (state != GameState::Play && Time::GetTimeInSeconds() - s_lastStateChange > 30.0) {
        LOG_ALWAYS("[AutoTest] Ended in state %d after %d gameplay frames", (s32)state, s_playFrames);
        s_finished = true;
        return false;
    }

    if (state != GameState::Play) {
        if (s_randomInputSeed != 0 && (state == GameState::EndLevelLoop || state == GameState::EndGameLoop)) {
            static s32 s_screenFrames = 0;
            s_randomButtons = ((++s_screenFrames / 8) % 2) ? PsxPad::Cross : 0;
        }
        if (s_playFrames == 0 && Time::GetTimeInSeconds() - s_startTime > kReachGameplayTimeoutSec) {
            AutoTest_Fail(11, "never reached gameplay");
            return false;
        }
        return true;
    }

    ++s_playFrames;
    if (s_randomInputSeed != 0) {
        UpdateRandomButtons();
    }
    if ((s_playFrames % 600) == 0 && Player::s_player) {
        const Player* player = Player::s_player;
        LOG_ALWAYS("[AutoTest] frame=%d pos=(%d,%d,%d) health=%d state=%d", s_playFrames,
                   player->pos.x, player->pos.y, player->pos.z, (s32)player->health, player->actionState);
    }
    if (s_playFrames == 30 && s_warpGenerator >= 0) {
        WarpToThing(AITypes::TT_ENEMYGENERATOR, s_warpGenerator);
    }
    for (const AutoTestWarp& warp : s_warps) {
        if (warp.frame != s_playFrames || !Player::s_player) {
            continue;
        }
        Player* player = Player::s_player;
        player->pos = warp.point;
        player->homePos = warp.point;
        player->UpdatePosition();
        if (g_blockManager) {
            const u16 block = g_blockManager->GetBlockNumber(warp.point);
            if (block != 4096) {
                player->blockNum = block;
            }
        }
        LOG_ALWAYS("[AutoTest] Warped to (%d,%d,%d) block=%u", warp.point.x, warp.point.y, warp.point.z,
                   (u32)player->blockNum);
    }
    for (const AutoTestThingWarp& warp : s_thingWarps) {
        if (warp.frame == s_playFrames) {
            WarpToThing(warp.thingType, warp.index);
        }
    }
    for (s32 frame : s_petalReloads) {
        if (frame == s_playFrames) {
            LOG_ALWAYS("[AutoTest] Reloading petal at frame %d", frame);
            g_game->SetState(GameState::QueuePetalLoad);
            return true;
        }
    }
    for (const AutoTestStateChange& change : s_stateChanges) {
        if (change.frame == s_playFrames) {
            LOG_ALWAYS("[AutoTest] State %d at frame %d (level %d petal %d)", change.state, change.frame,
                       change.level, change.petal);
            if (change.level >= 0) {
                g_game->GetWorld()->SetTargetLevelPetal((u32)change.level, (u32)change.petal);
            }
            g_game->SetState((GameState)change.state);
            return true;
        }
    }
    if (s_killInterval > 0 && s_playFrames > 30 && (s_playFrames % s_killInterval) == 0 && g_ai) {
        for (ccMinNode* n = g_ai->humanoidList.head; n; n = n->next) {
            Thing* thing = static_cast<Thing*>(n);
            if (thing != Player::s_player && (thing->flags & TF_ACTIVATED) && !(thing->flags & TF_DEAD)) {
                LOG_ALWAYS("[AutoTest] Killing enemy %p", (void*)thing);
                thing->Kill();
                break;
            }
        }
    }
    if (s_playFrames < s_frames) {
        return true;
    }

    if (!s_screenshotPath.empty() && !s_captureDone) {
        s_captureRequested = true;
        return true;
    }

    if (Player::s_player) {
        const Player* player = Player::s_player;
        LOG_ALWAYS("[AutoTest] Player pos=(%d,%d,%d) health=%d lives=%d state=%d",
                   player->pos.x, player->pos.y, player->pos.z, (s32)player->health,
                   player->livesLeft, player->actionState);
    }
    LOG_ALWAYS("[AutoTest] Finished after %d gameplay frames", s_playFrames);
    s_finished = true;
    return false;
}

int AutoTest_GetExitCode() {
    return s_exitCode;
}
