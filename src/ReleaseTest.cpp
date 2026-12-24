#include "Application.h"
#include "Gameplay/EvacuationDemo.h"
#include "Scripting/ScriptEngine.h"
#include "Systems/AISystem.h"
#include "Systems/ScriptSystem.h"
#include "Utils/Serialization/SceneSerializer.h"

#include <filesystem>
#include <stdexcept>

namespace
{
    constexpr char scene[] = "assets/scenes/ai_evacuation.json";
    constexpr char script[] = "scripts/evacuation_agent.py";
    constexpr size_t expectedAgents = 50;

    void require(bool condition, const std::string& message)
    {
        if (!condition)
            throw std::runtime_error("Release test FAILED: " + message);
    }

    size_t countAtNorthField(World& world, const AISystem::GroupInfo& group)
    {
        size_t count = 0;
        for (const auto entity : group.members)
        {
            const auto* transform = world.getComponent<Transform>(entity);
            if (!transform) continue;
            const auto& p = transform->position;
            // The north assembly area occupies cells x=5..9, z=-10..-1.
            if (p.x >= 4.5f && p.x < 9.5f && p.z >= -10.5f && p.z < -0.5f)
                ++count;
        }
        return count;
    }
}

int Application::runReleaseTest()
{
    namespace fs = std::filesystem;
    for (const char* path : {scene, script, "python/python312.zip"})
        require(fs::is_regular_file(path), std::string("missing resource: ") + path);

    auto& python = ScriptEngine::getInstance();
    require(python.initialize(), "cannot start packaged Python");
    require(fs::equivalent(python.getScriptsDir(), "scripts"), "scripts must come from the unpacked package");

    World world;
    require(SceneSerializer::loadScene(nullptr, world, scene), std::string("cannot load ") + scene);
    world.addSystem(std::make_unique<EvacuationDemo>());
    world.addSystem(std::make_unique<AISystem>());
    auto& ai = *world.getSystem<AISystem>();
    ai.setEnabled(true);

    // Keep the world and its AI alive until Python on_destroy callbacks finish.
    ScriptSystem scripts(nullptr, nullptr);
    scripts.start(world);
    world.getSystem<EvacuationDemo>()->start(world);
    const auto groups = ai.groupIds();
    require(groups.size() == 1, std::string("expected one evacuation group; check ") + scene + " and " + script);
    const auto before = ai.groupInfo(world, groups.front());
    require(before && before->members.size() == expectedAgents && before->arrived == 0
        && countAtNorthField(world, *before) == 0, "expected 50 agents outside the north field");
    for (const auto entity : before->members)
        require(!scripts.getBehaviour(entity).is_none(), std::string("agent failed to start: ") + script);

    LOG_INFO("Release test: north field 0/50; pressing 1");
    auto& input = InputHandler::getInstance();
    constexpr float step = 1.0f / 60.0f;
    constexpr int maxFrames = 9000;
    for (int frame = 0; frame < maxFrames; ++frame)
    {
        input.update();
        if (frame < 2)
            input.processKeyEvents({{KeyCode::KEY_1, frame == 0}});
        scripts.update(world, step);
        world.update(step);
        if (ai.stats().states[static_cast<size_t>(AISystem::State::Arrived)] == expectedAgents)
            break;
    }

    const auto after = ai.groupInfo(world, groups.front());
    require(after && after->members == before->members, "evacuation group changed during play");
    const auto atNorth = countAtNorthField(world, *after);
    require(after->arrived == expectedAgents && atNorth == expectedAgents,
        "after key 1: arrived " + std::to_string(after->arrived) + "/50, north field "
        + std::to_string(atNorth) + "/50 within " + std::to_string(maxFrames) + " frames");
    scripts.stop();
    LOG_INFO("Release test PASSED: north field 50/50");
    return 0;
}
