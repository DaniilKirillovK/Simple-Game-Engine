#include "Components/Camera.h"
#include "Components/Tag.h"
#include "Gameplay/EvacuationDemo.h"
#include "InputHandler.h"
#include "Systems/AISystem.h"
#include "Utils/json.hpp"
#include "World.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <set>
#include <stdexcept>
#include <string>

namespace
{
void check(bool condition, const std::string& message)
{
    if (!condition)
        throw std::runtime_error(message);
}

EntityId place(World& world, float x, float z, glm::vec3 scale = glm::vec3(1.0f))
{
    const auto entity = world.createEntity();
    Transform transform;
    transform.position = {x, 0.0f, z};
    transform.scale = scale;
    world.getComponentPool<Transform>().addComponent(entity, transform);
    return entity;
}

EntityId agent(World& world, AISystem& ai, float x, float z, float speed = 3.0f)
{
    const auto entity = place(world, x, z);
    ai.addAgent(world, entity, speed);
    return entity;
}

void separated(World& world, const std::vector<EntityId>& agents)
{
    for (size_t i = 0; i < agents.size(); ++i)
        for (size_t j = 0; j < i; ++j)
        {
            const auto* a = world.getComponent<Transform>(agents[i]);
            const auto* b = world.getComponent<Transform>(agents[j]);
            const auto delta = a->position - b->position;
            check(glm::dot(delta, delta) >= 0.48f * 0.48f - 0.0001f, "agents overlap");
        }
}

void runUntilArrived(World& world, AISystem& ai, AISystem::GroupId group,
    const std::vector<EntityId>& members, int frames = 6000, float dt = 1.0f / 60.0f)
{
    for (int frame = 0; frame < frames; ++frame)
    {
        ai.update(world, dt);
        separated(world, members);
        const auto info = ai.groupInfo(world, group);
        check(info.has_value(), "group disappeared");
        if (info->arrived == members.size())
            return;
    }
    const auto info = ai.groupInfo(world, group);
    for (const auto entity : members)
    {
        const auto& navigation = world.getComponent<AIAgent>(entity)->navigation();
        const auto position = world.getComponent<Transform>(entity)->position;
        std::fprintf(stderr, "agent %u: state %d at %.3f %.3f goal %d %d path %zu blocked %.2f\n", entity,
            static_cast<int>(navigation.state), position.x, position.z,
            navigation.goal ? navigation.goal->x : -999, navigation.goal ? navigation.goal->y : -999,
            navigation.path.size(), navigation.blockedSeconds);
    }
    throw std::runtime_error("group did not arrive: " + std::to_string(info->arrived) + "/" + std::to_string(members.size()));
}

void sharedField()
{
    World world;
    AISystem ai;
    ai.configure({-15, -11}, {15, 11}, 0.28f, 4);
    ai.setEnabled(true);
    std::vector<EntityId> members;
    for (int column = 0; column < 5; ++column)
        for (int row = 0; row < 10; ++row)
            members.push_back(agent(world, ai, -12.0f + column, -5.0f + row, 3.0f + row * 0.05f));
    const auto group = ai.createGroup(world, members);
    check(ai.setGroupDestination(world, group, {5, -10}, {9, -1}), "group goal rejected");
    ai.update(world, 0.0f);
    check(ai.stats().fieldBuilds == 1 && ai.stats().sharedPaths == 50, "group did not share one field");
    check(ai.stats().firstProcessed == 1 && ai.stats().pending == 0, "group consumed individual budgets");
    std::set<std::pair<int, int>> slots;
    for (const auto entity : members)
    {
        const auto& navigation = world.getComponent<AIAgent>(entity)->navigation();
        check(navigation.goal.has_value(), "missing assigned slot");
        slots.emplace(navigation.goal->x, navigation.goal->y);
    }
    check(slots.size() == members.size(), "duplicate group slots");
    runUntilArrived(world, ai, group, members);
    check(ai.stats().fieldBuilds == 1, "field rebuilt without terrain change");
    check(ai.setGroupDestination(world, group, {5, 1}, {9, 10}), "second group goal rejected");
    runUntilArrived(world, ai, group, members);
    check(ai.stats().fieldBuilds == 2, "new goal did not build one field");
}

void obstaclesAndLifecycle()
{
    World world;
    AISystem ai;
    ai.configure({0, 0}, {12, 4}, 0.0f, 1);
    ai.setEnabled(true);
    std::vector<EntityId> members{agent(world, ai, 0, 1), agent(world, ai, 0, 3)};
    const auto group = ai.createGroup(world, members);
    ai.setGroupDestination(world, group, {10, 1}, {10, 3});
    const auto wall = place(world, 6, 2, {0.1f, 1.0f, 9.0f});
    ai.addObstacle(world, wall);
    ai.update(world, 0.0f);
    check(ai.groupInfo(world, group)->failed == 2, "unreachable group did not fail");
    check(world.getComponent<AIAgent>(members[0])->navigation().lastResult == AISystem::PathResult::Unreachable,
        "wrong unreachable result");
    check(ai.tryMoveObstacle(world, wall, {6, 0, 20}), "could not open passage");
    ai.update(world, 0.0f);
    check(ai.stats().fieldBuilds == 2 && ai.groupInfo(world, group)->moving == 2, "group did not rebuild after opening");
    runUntilArrived(world, ai, group, members);
    world.getComponent<Transform>(members[0])->position = {2, 0, 1};
    ai.update(world, 0.0f);
    check(ai.stats().fieldBuilds == 2, "teleport rebuilt unchanged field");
    runUntilArrived(world, ai, group, members);
    check(ai.setGoal(world, members[0], {1, 1}), "individual takeover rejected");
    check(world.getComponent<AIAgent>(members[0])->navigation().group == 0, "individual takeover retained group");
    check(ai.groupInfo(world, group)->members.size() == 1, "group retained detached member");
    world.destroyEntity(members[1]);
    ai.update(world, 0.0f);
    check(!ai.groupInfo(world, group) && ai.stats().pending == 0, "destroyed group retained requests");
    check(!ai.removeGroup(world, group), "removed unknown group");
    const auto group2 = ai.createGroup(world, {members[0]});
    ai.setGroupGoal(world, group2, {4, 2}, 0);
    check(ai.clearGroupGoal(world, group2), "clear group failed");
    ai.update(world, 0.0f);
    check(ai.agentState(world, members[0]) == AISystem::State::Hold, "clear group kept moving");
    check(ai.removeGroup(world, group2), "remove group failed");
    check(world.getComponent<AIAgent>(members[0])->navigation().group == 0, "remove group retained membership");
}

void errorsAndBudget()
{
    World world;
    AISystem ai;
    ai.configure({0, 0}, {10, 4}, 0.0f, 1);
    ai.setEnabled(true);
    const auto a = agent(world, ai, 0, 0);
    const auto b = agent(world, ai, 0, 2);
    const auto group = ai.createGroup(world, {a, b});
    ai.setGroupGoal(world, group, {9, 1}, 0);
    ai.update(world, 0.0f);
    check(ai.groupInfo(world, group)->failed == 2, "insufficient space accepted");
    check(world.getComponent<AIAgent>(a)->navigation().lastResult == AISystem::PathResult::NotEnoughSpace,
        "wrong capacity result");
    ai.setGroupGoal(world, group, {100, 1}, 0);
    ai.update(world, 0.0f);
    check(world.getComponent<AIAgent>(a)->navigation().lastResult == AISystem::PathResult::InvalidGoal,
        "outside group goal accepted");
    ai.setGroupDestination(world, group, {7, 0}, {8, 2});
    ai.setGroupDestination(world, group, {8, 0}, {9, 2});
    const auto c = agent(world, ai, 0, 4);
    const auto group2 = ai.createGroup(world, {c});
    ai.setGroupGoal(world, group2, {9, 4}, 0);
    ai.update(world, 0.0f);
    check(ai.stats().pending == 1 && ai.groupInfo(world, group)->moving == 2, "group frame budget broken");
    ai.update(world, 0.0f);
    check(ai.stats().pending == 0 && ai.groupInfo(world, group2)->moving == 1, "queued group not processed");
    bool rejected = false;
    try { ai.createGroup(world, {a, a}); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "duplicate group members accepted");
    rejected = false;
    try { ai.createGroup(world, {a}); } catch (const std::invalid_argument&) { rejected = true; }
    check(rejected, "agent joined multiple groups");
    ai.stop(world);
    check(ai.groupIds().empty() && ai.stats().groups == 0, "stop retained groups");
}

void corridorAndLod()
{
    World world;
    AISystem ai;
    ai.configure({0, 0}, {15, 0}, 0.0f, 4);
    ai.setEnabled(true);
    const auto camera = place(world, 100, 100);
    world.getComponentPool<Camera>().addComponent(camera, Camera{});
    std::vector<EntityId> members;
    for (int i = 0; i < 5; ++i)
        members.push_back(agent(world, ai, static_cast<float>(i), 0));
    const auto group = ai.createGroup(world, members);
    ai.setGroupDestination(world, group, {11, 0}, {15, 0});
    runUntilArrived(world, ai, group, members, 1000, 0.2f);
    check(ai.stats().lodAgents[2] == 5, "group ignored distance LOD");
}

void disconnectedDestination()
{
    World world;
    AISystem ai;
    ai.configure({0, 0}, {8, 2}, 0.0f, 4);
    ai.setEnabled(true);
    const auto wall = place(world, 4, 1, {0.1f, 1.0f, 7.0f});
    ai.addObstacle(world, wall);
    std::vector<EntityId> members{agent(world, ai, 0, 0), agent(world, ai, 8, 0)};
    const auto group = ai.createGroup(world, members);
    ai.setGroupDestination(world, group, {2, 1}, {6, 2});
    runUntilArrived(world, ai, group, members);
    check(ai.stats().fieldBuilds == 1, "disconnected destination built individual fields");
}

void crossingGroups()
{
    World world;
    AISystem ai;
    ai.configure({0, 0}, {12, 4}, 0.0f, 4);
    ai.setEnabled(true);
    std::vector<EntityId> left;
    std::vector<EntityId> right;
    for (int z = 1; z <= 3; ++z)
    {
        left.push_back(agent(world, ai, 0, static_cast<float>(z)));
        right.push_back(agent(world, ai, 12, static_cast<float>(z)));
    }
    const auto a = ai.createGroup(world, left);
    const auto b = ai.createGroup(world, right);
    ai.setGroupDestination(world, a, {12, 1}, {12, 3});
    ai.setGroupDestination(world, b, {0, 1}, {0, 3});
    std::vector<EntityId> all = left;
    all.insert(all.end(), right.begin(), right.end());
    for (int frame = 0; frame < 3000; ++frame)
    {
        ai.update(world, 0.1f);
        separated(world, all);
        if (ai.groupInfo(world, a)->arrived == left.size() && ai.groupInfo(world, b)->arrived == right.size())
            return;
    }
    throw std::runtime_error("crossing groups did not arrive");
}

void evacuationScene(const char* scenePath, bool grouped)
{
    std::ifstream input(scenePath);
    check(input.good(), std::string("evacuation scene unavailable: ") + scenePath);
    const auto scene = nlohmann::json::parse(input);
    World world;
    world.addSystem(std::make_unique<AISystem>());
    auto& ai = *world.getSystem<AISystem>();
    ai.setEnabled(true);
    std::vector<EntityId> members;
    EntityId wall = INVALID_ENTITY;
    for (const auto& source : scene.at("entities"))
    {
        const auto& position = source.at("transform").at("position");
        const auto& scale = source.at("transform").at("scale");
        const auto entity = place(world, position[0], position[2], {scale[0], scale[1], scale[2]});
        const auto name = source.at("tag").at("name").get<std::string>();
        Tag tag;
        tag.name = name;
        world.getComponentPool<Tag>().addComponent(entity, tag);
        if (source.contains("camera"))
        {
            Camera camera;
            camera.isActive = source.at("camera").at("is_active");
            world.getComponentPool<Camera>().addComponent(entity, camera);
        }
        if (name == "Evacuee")
        {
            ai.addAgent(world, entity, source.at("script").at("fields").at("speed"), AIAgent::Behaviour::Evacuation);
            members.push_back(entity);
        }
        if (name == "Sliding Wall")
            wall = entity;
    }
    EvacuationDemo demo;
    demo.start(world);
    const auto groups = ai.groupIds();
    check(members.size() == 50 && groups.size() == (grouped ? 1u : 0u), "wrong evacuation navigation mode");
    auto& inputHandler = InputHandler::getInstance();
    const auto press = [&](KeyCode key)
    {
        inputHandler.update();
        inputHandler.processKeyEvents({{key, true}});
        demo.update(world, 0.0f);
        inputHandler.processKeyEvents({{key, false}});
        inputHandler.update();
    };
    const auto awaitArrival = [&]
    {
        if (grouped)
        {
            runUntilArrived(world, ai, groups.front(), members, 9000);
            return;
        }

        for (int frame = 0; frame < 9000; ++frame)
        {
            ai.update(world, 1.0f / 60.0f);
            if (ai.stats().states[static_cast<size_t>(AISystem::State::Arrived)] == members.size())
                return;
        }
        throw std::runtime_error("individual evacuation did not arrive");
    };
    press(KeyCode::KEY_1);
    ai.update(world, 0.0f);
    check(ai.stats().firstQueued == (grouped ? 1u : members.size()), "wrong number of evacuation requests");
    check(ai.stats().fieldBuilds == (grouped ? 1u : 0u), "wrong number of evacuation fields");
    if (grouped)
        for (const EntityId entity : members)
        {
            const auto& path = world.getComponent<AIAgent>(entity)->navigation().path;
            size_t corridorCells = 0;
            for (const auto cell : path)
                if (cell.x == -4 || cell.x == -3)
                {
                    check(cell.y == 0, "group route bypassed the narrow passage");
                    ++corridorCells;
                }
            check(corridorCells == 2, "group route did not go through the narrow passage");
        }
    for (int frame = 0; frame < 15; ++frame)
    {
        ai.update(world, 1.0f / 60.0f);
        if (grouped)
            separated(world, members);
    }
    if (grouped)
        awaitArrival();
    press(KeyCode::KEY_G);
    check(world.getComponent<Transform>(wall)->position.z == -4.0f, "demo did not move its wall");
    awaitArrival();
    press(KeyCode::KEY_2);
    awaitArrival();
    press(KeyCode::KEY_3);
    for (size_t frame = 0; frame < members.size(); ++frame)
    {
        ai.update(world, 0.0f);
        if (!ai.stats().pending)
            break;
    }
    check(ai.stats().states[static_cast<size_t>(AISystem::State::Failed)] == members.size(), "sealed shelter was reachable");
    press(KeyCode::KEY_1);
    awaitArrival();
}

void goalChangesAndLongFrames()
{
    World world;
    AISystem ai;
    ai.configure({0, 0}, {12, 4}, 0.0f, 4);
    ai.setEnabled(true);
    const std::vector<EntityId> members{agent(world, ai, 0, 0), agent(world, ai, 0, 2)};
    const auto group = ai.createGroup(world, members);
    ai.setGroupDestination(world, group, {10, 0}, {10, 2});
    ai.update(world, 0.13f);
    ai.setGroupDestination(world, group, {2, 3}, {4, 3});
    ai.update(world, 0.13f);
    separated(world, members);
    runUntilArrived(world, ai, group, members, 100, 2.0f);
    ai.setGroupGoal(world, group, {12, 4}, 2);
    runUntilArrived(world, ai, group, members, 100, 2.0f);
    check(ai.stats().fieldBuilds == 3, "long frames or changed goals rebuilt fields repeatedly");
}
}

int main()
try
{
    sharedField();
    obstaclesAndLifecycle();
    errorsAndBudget();
    corridorAndLod();
    disconnectedDestination();
    crossingGroups();
    goalChangesAndLongFrames();
    evacuationScene("assets/scenes/ai_evacuation.json", true);
    evacuationScene("assets/scenes/ai_evacuation_individual.json", false);
    std::puts("Group navigation checks passed");
    return 0;
}
catch (const std::exception& error)
{
    std::fprintf(stderr, "%s\n", error.what());
    return 1;
}
