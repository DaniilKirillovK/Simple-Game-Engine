#include "Components/Camera.h"
#include "Systems/AISystem.h"
#include "World.h"

#include <cmath>
#include <cstdio>
#include <stdexcept>

namespace
{
void check(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

EntityId place(World& world, float x, float z)
{
    const auto entity = world.createEntity();
    Transform transform;
    transform.position = {x, 0.0f, z};
    world.getComponentPool<Transform>().addComponent(entity, transform);
    return entity;
}

void checkDistanceLod()
{
    World world;
    AISystem ai;
    ai.setEnabled(true);
    auto settings = ai.lodSettings();
    settings.nearRadius = 3.0f;
    settings.mediumRadius = 8.0f;
    ai.setLodSettings(settings);
    const auto camera = place(world, 0, 0);
    world.getComponentPool<Camera>().addComponent(camera, Camera{});
    world.getComponent<Transform>(camera)->position.y = 35.0f;

    // Ставим по агенту в каждую зону и сравниваем число шагов за секунду.
    const std::array<int, 3> lanes{0, 5, 10};
    std::array<EntityId, 3> agents{};
    for (size_t i = 0; i < agents.size(); ++i)
    {
        agents[i] = place(world, 0, static_cast<float>(lanes[i]));
        ai.addAgent(world, agents[i], 1.0f);
        check(ai.setGoal(world, agents[i], {12, lanes[i]}), "goal rejected");
    }

    ai.update(world, 0.0f);
    check(ai.stats().lodAgents == std::array<unsigned, 3>{1, 1, 1}, "wrong XZ distance tiers");
    constexpr float dt = 1.0f / 60.0f;
    std::array<int, 3> steps{};
    std::array<float, 3> previous{};
    size_t ticks = 0;
    for (int frame = 0; frame < 60; ++frame)
    {
        ai.update(world, dt);
        ticks += ai.stats().agentTicks;
        for (size_t i = 0; i < agents.size(); ++i)
        {
            const float x = world.getComponent<Transform>(agents[i])->position.x;
            steps[i] += x > previous[i];
            previous[i] = x;
        }
    }
    check(steps == std::array<int, 3>{60, 15, 5} && ticks == 80, "incorrect tick rates");
    check(previous[2] >= 0.79f, "far agent lost simulated time");
    world.getComponent<Transform>(camera)->position.z = 10.0f;
    ai.update(world, dt);
    check(std::abs(world.getComponent<Transform>(agents[2])->position.x - 61 * dt) < 0.001f,
          "promotion did not consume accumulated movement");

    settings.enabled = false;
    ai.setLodSettings(settings);
    ai.update(world, dt);
    check(ai.stats().agentTicks == 3 && ai.stats().lodAgents[0] == 3, "LOD off should update all agents");
    settings.enabled = true;
    ai.setLodSettings(settings);
    world.destroyEntity(camera);
    ai.update(world, dt);
    check(ai.stats().agentTicks == 3 && ai.stats().lodAgents[0] == 3, "missing camera fallback failed");
    ai.stop(world);
    check(ai.stats().agentTicks == 0 && ai.lodSettings().nearRadius == 3.0f, "stop did not preserve global settings");
}

void checkFarAgentEvents()
{
    World world;
    AISystem ai;
    ai.configure({0, 0}, {10, 0}, 0.0f, 1);
    ai.setEnabled(true);
    const auto camera = place(world, 100, 0);
    world.getComponentPool<Camera>().addComponent(camera, Camera{});
    const auto moving = place(world, 0, 0);
    ai.addAgent(world, moving, 1.0f);
    ai.setGoal(world, moving, {10, 0});
    ai.update(world, 0.01f);
    ai.update(world, 0.01f);
    const auto wall = place(world, 5, 0);
    ai.addObstacle(world, wall);
    ai.update(world, 0.01f);
    check(ai.agentState(world, moving) == AISystem::State::Failed, "blocked route not invalidated");
    // После открытия прохода агент должен продолжить путь без скачка за три секунды простоя.
    ai.update(world, 3.0f);
    const float stopped = world.getComponent<Transform>(moving)->position.x;
    check(ai.tryMoveObstacle(world, wall, {5.0f, 0.0f, 8.0f}), "wall could not move");
    ai.update(world, 0.01f);
    check(ai.agentState(world, moving) == AISystem::State::Moving, "agent did not wake when passage opened");
    check(std::abs(world.getComponent<Transform>(moving)->position.x - stopped) <= 0.011f,
          "agent used time accumulated while blocked");

    world.getComponent<Transform>(moving)->position.x = 8.0f;
    ai.setGoal(world, moving, {9, 0});
    ai.update(world, 0.01f);
    check(world.getComponent<Transform>(moving)->position.x >= 8.0f, "teleport used stale route");
    ai.update(world, 2.0f);
    check(ai.agentState(world, moving) == AISystem::State::Arrived, "long frame failed to reach new goal");
    ai.setGoal(world, moving, {3, 0});
    world.destroyEntity(moving);
    ai.update(world, 0.01f);
    check(ai.stats().pending == 0 && ai.stats().agents == 0, "destroyed agent left a queued request");
}
}

int main()
try
{
    checkDistanceLod();
    checkFarAgentEvents();
    return 0;
}
catch (const std::exception& error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
