#include "Gameplay/EvacuationDemo.h"

#include "Components/AIAgent.h"
#include "Components/Tag.h"
#include "Components/Transform.h"
#include "InputHandler.h"
#include "Logger.h"
#include "Systems/AISystem.h"
#include "World.h"

#include <algorithm>
#include <iomanip>
#include <sstream>

constexpr const char* controls = "1 North field | 2 South field | 3 Sealed shelter | G Slide wall | B Budget | R Restart";

void EvacuationDemo::start(World& world)
{
    const auto& tags = world.getComponentPool<Tag>();
    bool evacuationScene = false;
    bool groupNavigation = false;
    size_t shelterWallCount = 0;
    for (size_t i = 0; i < tags.size(); ++i)
    {
        const auto& name = tags.components()[i].name;
        const EntityId entity = tags.entities()[i];
        if (name == "Evacuation")
        {
            evacuationScene = true;
            groupNavigation = true;
        }
        else if (name == "Evacuation Individual")
            evacuationScene = true;
        else if (name == "Sliding Wall")
            m_gate = entity;
        else if (name == "Sealed Shelter Wall")
        {
            ++shelterWallCount;
            m_obstacles.push_back(entity);
        }
        else if (name == "Corridor Wall")
            m_obstacles.push_back(entity);
    }
    if (!evacuationScene)
    {
        setEnabled(false);
        return;
    }
    const auto& agents = world.getComponentPool<AIAgent>();
    for (size_t i = 0; i < agents.size(); ++i)
        if (agents.components()[i].behaviour == AIAgent::Behaviour::Evacuation)
            m_agents.push_back(agents.entities()[i]);

    if (m_gate == INVALID_ENTITY || m_agents.size() != 50 || shelterWallCount != 4)
    {
        m_hud = {controls, "Evacuation requires 50 agents, a sliding wall and four shelter walls."};
        LOG_ERROR(m_hud.back());
        return;
    }

    auto& ai = *world.getSystem<AISystem>();
    m_obstacles.push_back(m_gate);
    std::sort(m_agents.begin(), m_agents.end());
    try
    {
        ai.configure({-15, -11}, {15, 11}, 0.25f, 4);
        for (const EntityId obstacle : m_obstacles)
            ai.addObstacle(world, obstacle);
        if (groupNavigation)
            m_group = ai.createGroup(world, m_agents);
        m_ready = true;
    }
    catch (const std::exception& error)
    {
        for (const EntityId obstacle : m_obstacles)
            ai.removeObstacle(obstacle);
        m_hud = {controls, error.what()};
        LOG_ERROR(m_hud.back());
    }
}

void EvacuationDemo::setEnabled(bool enabled)
{
    if (enabled)
        return;
    m_ready = m_restartRequested = false;
    m_gate = INVALID_ENTITY;
    m_destination = 0;
    m_group = 0;
    m_refreshDelay = 0.0f;
    m_agents.clear();
    m_obstacles.clear();
    m_hud.clear();
    m_notice.clear();
    m_lastFailure.clear();
}

void EvacuationDemo::selectDestination(World& world, AISystem& ai, int destination)
{
    if (destination == m_destination)
        return;
    m_destination = destination;
    m_notice.clear();
    m_lastFailure.clear();
    ai.resetMeasurements();
    const glm::ivec2 minimum = destination == 3 ? glm::ivec2(12, 0) :
        glm::ivec2(5, destination == 1 ? -10 : 1);
    if (m_group)
    {
        const glm::ivec2 maximum = destination == 3 ? minimum : minimum + glm::ivec2(4, 9);
        if (!ai.setGroupDestination(world, m_group, minimum, maximum))
            LOG_WARNING("Evacuation group is unavailable");
        return;
    }

    for (size_t index = 0; index < m_agents.size(); ++index)
    {
        const EntityId entity = m_agents[index];
        const auto* agent = world.getComponent<AIAgent>(entity);
        if (!agent || agent->behaviour != AIAgent::Behaviour::Evacuation)
            continue;
        const glm::ivec2 goal = destination == 3 ? minimum :
            minimum + glm::ivec2(static_cast<int>(index / 10), static_cast<int>(index % 10));
        if (!ai.setGoal(world, entity, goal))
            LOG_WARNING("Could not set a route for evacuation agent " + std::to_string(entity));
    }
}

void EvacuationDemo::refreshHud(World& world, const AISystem& ai)
{
    using State = AISystem::State;
    using Result = AISystem::PathResult;
    const auto& stats = ai.stats();
    std::array<unsigned, static_cast<size_t>(State::Count)> states{};
    unsigned total = 0;
    for (const EntityId entity : m_agents)
    {
        if (const auto state = ai.agentState(world, entity))
        {
            ++states[static_cast<size_t>(*state)];
            ++total;
        }
    }
    const auto arrived = states[static_cast<size_t>(State::Arrived)];
    std::ostringstream status;
    if (m_destination == 0)
        status << "EVACUATION | Select an assembly point";
    else if (total && arrived == total)
        status << "EVACUATION COMPLETE | " << arrived << '/' << total << " safe";
    else
    {
        static constexpr const char* destinations[] = {"North field", "South field", "Sealed shelter"};
        status << destinations[m_destination - 1] << " | Safe " << arrived << '/' << total
               << " | Moving " << states[static_cast<size_t>(State::Moving)]
               << " | Stranded " << states[static_cast<size_t>(State::Failed)];
    }

    std::ostringstream metrics;
    metrics << std::fixed << std::setprecision(2) << "AI " << stats.updateMs << " ms | Peak " << stats.peakMs
            << " ms | Agents " << stats.agents << " | Pending " << stats.pending
            << " | Cancelled " << stats.cancelled << " | Budget ";
    if (stats.budgetEnabled)
        metrics << stats.pathsPerFrame << "/frame";
    else
        metrics << "OFF";
    if (stats.firstProcessed)
        metrics << " | First search " << stats.firstProcessed << '/' << stats.firstQueued
                << " in " << stats.firstSearchMs << " ms";

    std::string failure;
    for (size_t i = static_cast<size_t>(Result::InvalidStart); i < stats.results.size(); ++i)
    {
        if (!stats.results[i])
            continue;
        if (!failure.empty())
            failure += " | ";
        failure += std::string(AISystem::resultName(static_cast<Result>(i))) + ": " + std::to_string(stats.results[i]);
    }
    if (!failure.empty() && failure != m_lastFailure)
    {
        LOG_WARNING("Evacuation navigation: " + failure);
        m_lastFailure = failure;
    }
    m_hud = {controls, status.str(), metrics.str()};
    if (m_group)
    {
        std::ostringstream groupMetrics;
        groupMetrics << "Group " << m_group << " | Fields " << stats.fieldBuilds
            << " | Shared routes " << stats.sharedPaths << " | Local detours " << stats.groupDetours
            << " | Avoided collisions " << stats.avoidedMoves;
        m_hud.push_back(groupMetrics.str());
    }
    else
    {
        m_hud.push_back("Individual navigation | A* per agent");
    }
    if (!m_notice.empty())
        m_hud.push_back(m_notice);
    if (!failure.empty())
        m_hud.push_back(failure);
}

void EvacuationDemo::update(World& world, float deltaTime)
{
    if (m_hud.empty() && !m_ready)
        return;
    const auto& input = InputHandler::getInstance();
    if (input.isKeyJustPressed(KeyCode::KEY_R))
    {
        m_restartRequested = true;
        return;
    }
    if (!m_ready)
        return;
    auto& ai = *world.getSystem<AISystem>();
    if (std::any_of(m_obstacles.begin(), m_obstacles.end(), [&world](EntityId entity)
        { return !world.getComponent<Transform>(entity); }))
    {
        for (const EntityId entity : m_agents)
            ai.clearGoal(world, entity);
        m_ready = false;
        m_hud = {controls, "Evacuation navigation geometry was removed. Press R to restart."};
        LOG_ERROR(m_hud.back());
        return;
    }
    if (input.isKeyJustPressed(KeyCode::KEY_B))
        ai.setBudgetEnabled(!ai.stats().budgetEnabled);
    if (input.isKeyJustPressed(KeyCode::KEY_1))
        selectDestination(world, ai, 1);
    if (input.isKeyJustPressed(KeyCode::KEY_2))
        selectDestination(world, ai, 2);
    if (input.isKeyJustPressed(KeyCode::KEY_3))
        selectDestination(world, ai, 3);
    if (input.isKeyJustPressed(KeyCode::KEY_G))
    {
        auto position = world.getComponent<Transform>(m_gate)->position;
        position.z = position.z > 0.0f ? -4.0f : 4.0f;
        if (ai.tryMoveObstacle(world, m_gate, position))
        {
            ai.resetMeasurements();
            m_lastFailure.clear();
            m_notice = "Wall moved. Obstructed routes are recalculated.";
        }
        else
        {
            m_notice = "Wall held open by evacuees. Press G again when the crossing clears.";
        }
    }

    m_refreshDelay -= deltaTime;
    if (m_refreshDelay <= 0.0f)
    {
        refreshHud(world, ai);
        m_refreshDelay = 0.15f;
    }
}
