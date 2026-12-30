// Follow Chapter 3's water-gate route, shoot the balcony axes, then let both
// throwers jump down and finish the encounter. Previously the jump setup hung.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <map>
#include <set>

#include "game/world.h"
#include "route_planner.h"

static void Require(bool ok, const char* message, int frame) {
    if (!ok) { std::fprintf(stderr, "FAIL frame %d: %s\n", frame, message); std::exit(1); }
}

static void CheckBoat(const char* directory, bool original, bool coop, int delay) {
    game::World world;
    std::string error;
    game::WorldConfig cfg;
    cfg.eventMode = 2; cfg.scene = 0; cfg.gameMode = 6; cfg.seedCounter = 12345;
    cfg.portFeatures = cfg.portTyping = cfg.freePlay = true;
    cfg.typingOriginal = original; cfg.portNetworkRoom = cfg.portTypingRoom = coop;
    cfg.playerState[0] = 0; cfg.playerState[1] = coop ? 0 : 9; cfg.livesSetting = 5;
    Require(world.Load(directory, 2, &error), "load Chapter 3", 0);
    world.Boot(cfg);
    Require(world.StartStage(cfg, &error), "start Typing Chapter 3", 0);
    int first = -1;
    bool stopped = false;
    for (int frame = 0; frame < 7000; ++frame) {
        int rescued, met;
        world.Civilians(&rescued, &met);
        const auto& events = world.Events();
        if (met && world.LiveEnemies() && first < 0) first = frame;
        if (first >= 0 && events.scene == 0 && events.camera.tick == 1350 && events.camera.ticksRemaining <= 0)
            stopped = true;
        if (events.scene == 4) {
            Require(first >= 0 && met == 1 && rescued == 1, "boatman survives and releases water gate", frame);
            Require(!delay || stopped, "delayed rescue exercises the stopped rail", frame);
            std::printf("PASS Typing %s %s, boat delay %d, scene 4 at %d\n",
                        original ? "Original" : "Arcade", coop ? "co-op" : "solo", delay, frame);
            return;
        }
        for (int player = 0; player < (coop ? 2 : 1); ++player) {
            game::WorldInput input;
            if (first < 0 || frame >= first + delay) {
                auto prompts = world.PortTypingPrompts(player);
                auto it = std::find_if(prompts.begin(), prompts.end(), [](const auto& p) { return p.selected && !p.waiting; });
                if (it == prompts.end())
                    it = std::find_if(prompts.begin(), prompts.end(), [](const auto& p) { return !p.waiting; });
                if (it != prompts.end()) input.typingText = it->text.substr(it->progress);
            }
            world.SetInput(player, input);
        }
        world.Step();
    }
    Require(false, "Typing boat encounter releases the route", world.Frame());
}

static void Check(const char* directory, int difficulty, bool coop, const char* scriptPath) {
    game::World world;
    std::string error;
    Require(world.Load(directory, 2, &error), error.c_str(), 0);
    game::WorldConfig cfg;
    cfg.eventMode = 2; cfg.scene = 0; cfg.gameMode = 6;
    cfg.portFeatures = true; cfg.playerState[0] = 0; cfg.playerState[1] = coop ? 0 : 9;
    cfg.livesSetting = 99; cfg.seedCounter = 12345; cfg.difficulty = difficulty;
    Require(world.StartStage(cfg, &error), error.c_str(), 0);
    plan::Planner planner;
    planner.Init();
    planner.prefer.push_back(plan::Planner::ParseFilter("45a4f0"));
    std::set<uint32_t> throwers, jumped, landed, shotAxes;
    bool finishing = false;
    for (int frame = 0; frame < 9000; ++frame) {
        for (const auto& enemy : world.Enemies(true)) {
            if (world.Events().scene == 3 && enemy.kind == 0x14 && enemy.pos[1] > 35)
                throwers.insert(enemy.serial);
            if (!throwers.count(enemy.serial)) continue;
            for (float value : enemy.pos) Require(std::isfinite(value), "thrower position remains finite", frame);
            if (enemy.behaviour == 26) jumped.insert(enemy.serial);
            if (jumped.count(enemy.serial) && enemy.pos[1] < 0) landed.insert(enemy.serial);
            if (!finishing) planner.blocked[enemy.serial] = frame + 100;
        }
        if (!finishing && throwers.size() == 2 && landed.size() == 2) {
            finishing = true;
            planner.blocked.clear(); planner.misses.clear();
        }
        if (finishing && world.Events().scene == 4) {
            int rescued, met;
            world.Civilians(&rescued, &met);
            Require(met == 1 && rescued == 1, "waterway opens with the boatman saved", frame);
            Require(shotAxes.size() >= 2, "multiple real axes were shot down", frame);
            Require(jumped.size() == 2, "both unarmed throwers completed their authored jump", frame);
            if (scriptPath) {
                std::ofstream output(scriptPath);
                for (const auto& line : planner.lines) output << line << '\n';
            }
            std::printf("PASS Chapter 3 difficulty %d %s: %zu axes shot, both throwers landed, scene 4 at %d\n",
                        difficulty, coop ? "co-op" : "solo", shotAxes.size(), frame);
            return;
        }
        const uint8_t previous = planner.held;
        plan::Line line{};
        planner.Decide(world, frame + 1, &line);
        if (planner.held == 1) for (const auto& target : world.ShotTargets())
            if (target.serial == planner.shotSerial && target.fn == 0x0045A4F0) shotAxes.insert(target.serial);
        world.SetInput(0, game::MakeWorldInput(planner.x, planner.y, planner.held, previous));
        world.Step();
    }
    Require(false, "water-gate encounter finishes and releases the route", world.Frame());
}

int main(int argc, char** argv) {
    if (argc < 2 || argc > 3) { std::fprintf(stderr, "usage: chapter3_projectile_test <game dir> [script output]\n"); return 2; }
    for (int difficulty = 0; difficulty < 5; ++difficulty)
        for (bool coop : {false, true}) Check(argv[1], difficulty, coop, argc == 3 && difficulty == 2 && !coop ? argv[2] : nullptr);
    for (bool original : {false, true})
        for (bool coop : {false, true})
            for (int delay : {0, 320, 400}) CheckBoat(argv[1], original, coop, delay);
}
