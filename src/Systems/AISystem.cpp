#include "Systems/AISystem.h"

#include "Components/AIAgent.h"
#include "Components/Camera.h"
#include "Components/Hierarchy.h"
#include "Components/Transform.h"
#include "IRenderAdapter.h"
#include "Logger.h"
#include "World.h"
#include "tracy/Tracy.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <limits>
#include <queue>
#include <stdexcept>

namespace
{
using Clock = std::chrono::steady_clock;

float millisecondsSince(Clock::time_point start)
{
    return std::chrono::duration<float, std::milli>(Clock::now() - start).count();
}

Transform* rootTransform(World& world, EntityId entity)
{
    if (!world.isValidEntity(entity))
        return nullptr;
    const auto* hierarchy = world.getComponent<Hierarchy>(entity);
    if (hierarchy && hierarchy->parent != INVALID_ENTITY)
        return nullptr;
    return world.getComponent<Transform>(entity);
}

bool finite(glm::vec3 value)
{
    return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

// Берём проекцию камеры на землю, чтобы её высота не влияла на LOD.
std::optional<glm::vec2> activeCameraXZ(World& world)
{
    const auto& cameras = world.getComponentPool<Camera>();
    for (size_t i = 0; i < cameras.size(); ++i)
    {
        if (!cameras.components()[i].isActive)
            continue;
        const auto* transform = world.getComponent<Transform>(cameras.entities()[i]);
        if (transform && finite(transform->position))
            return glm::vec2(transform->position.x, transform->position.z);
        break;
    }
    return std::nullopt;
}

// Распределяем тики по ID, чтобы агенты одного уровня обновлялись в разные кадры.
struct TickWindow
{
    TickWindow(double time, float dt, float hz)
    {
        const double cycles = time * hz;
        begin = cycles - std::floor(cycles);
        end = begin + static_cast<double>(dt) * hz;
    }

    bool due(EntityId entity) const
    {
        double phase = (entity * 2654435761u) / 4294967296.0;
        if (phase <= begin)
            phase += 1.0;
        return phase <= end;
    }

    double begin, end;
};

AISystem::LodLevel distanceLod(float distanceSquared, const AISystem::LodSettings& settings,
                              const AIAgent::Navigation& agent)
{
    using Level = AISystem::LodLevel;
    // При удалении даём запас у границы, чтобы мелкие движения камеры не переключали LOD туда-сюда.
    const float margin = agent.lastPosition ? std::min(0.5f, (settings.mediumRadius - settings.nearRadius) * 0.25f) : 0.0f;
    const float nearLimit = settings.nearRadius + (agent.lod == Level::Near ? margin : 0.0f);
    const float mediumLimit = settings.mediumRadius + (agent.lod == Level::Far ? 0.0f : margin);
    if (distanceSquared <= nearLimit * nearLimit)
        return Level::Near;
    if (distanceSquared <= mediumLimit * mediumLimit)
        return Level::Medium;
    return Level::Far;
}

glm::vec4 stateColor(AIAgent::State state)
{
    using State = AIAgent::State;
    switch (state)
    {
    case State::Hold: return glm::vec4(0.55f, 0.55f, 0.55f, 1.0f);
    case State::Waiting: return glm::vec4(1.0f, 0.85f, 0.15f, 1.0f);
    case State::Moving: return glm::vec4(0.25f, 0.9f, 0.4f, 1.0f);
    case State::Arrived: return glm::vec4(0.3f, 0.6f, 1.0f, 1.0f);
    case State::Failed: return glm::vec4(1.0f, 0.25f, 0.25f, 1.0f);
    default: return glm::vec4(0.8f, 0.2f, 0.8f, 1.0f);
    }
}
}

AISystem::AISystem(IRenderAdapter* renderer)
    : m_renderer(renderer)
{
}

void AISystem::setEnabled(bool enabled)
{
    m_enabled = enabled;
}

void AISystem::stop(World& world)
{
    setEnabled(false);
    for (auto& agent : world.getComponentPool<AIAgent>().components())
        agent.m_navigation = {};
    m_obstacles.clear();
    m_pending.clear();
    m_groups.clear();
    m_gridRevision = 0;
    m_movementFrame = 0;
    m_sequence = 0;
    m_invalidObstacle = INVALID_ENTITY;
    m_lodTime = 0.0;
    m_stats = {};
    configure({-15, -11}, {15, 11}, 0.28f, 4);
}

void AISystem::configure(glm::ivec2 minimum, glm::ivec2 maximum, float clearance, size_t pathsPerFrame)
{
    if (m_stats.agents || !m_pending.empty() || !m_obstacles.empty() || !m_groups.empty())
        throw std::logic_error("Configure navigation before registering agents or obstacles");
    if (minimum.x < -4096 || minimum.y < -4096 || maximum.x > 4096 || maximum.y > 4096 ||
        minimum.x > maximum.x || minimum.y > maximum.y ||
        maximum.x - minimum.x >= 256 || maximum.y - minimum.y >= 256 ||
        !std::isfinite(clearance) || clearance < 0.0f || pathsPerFrame == 0)
        throw std::invalid_argument("Invalid navigation grid bounds, clearance or frame budget");
    m_minimum = minimum;
    m_maximum = maximum;
    m_clearance = clearance;
    m_stats.pathsPerFrame = pathsPerFrame;
    m_blocked.clear();
}

void AISystem::addAgent(World& world, EntityId entity, float speed, AIAgent::Behaviour behaviour, float radius)
{
    const auto* transform = rootTransform(world, entity);
    AIAgent component(speed);
    component.radius = radius;
    if (!transform || !component.hasValidSpeed() || !component.hasValidRadius())
        throw std::invalid_argument("A navigation agent requires a root Transform, positive finite speed and radius below half a cell");
    auto& agents = world.getComponentPool<AIAgent>();
    if (agents.hasComponent(entity))
        throw std::invalid_argument("Entity already has an AI Agent component");
    component.behaviour = behaviour;
    agents.addComponent(entity, component);
}

void AISystem::removeAgent(World& world, EntityId entity)
{
    leaveGroup(world, entity);
    world.getComponentPool<AIAgent>().removeComponent(entity);
    cancelRequest(entity);
}

void AISystem::cancelRequest(EntityId entity)
{
    // The queued search no longer matches the agent's state: it is stale.
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it)
    {
        if (it->entity == entity)
        {
            m_pending.erase(it);
            ++m_stats.cancelled;
            break;
        }
    }
}

void AISystem::addObstacle(World& world, EntityId entity)
{
    if (!rootTransform(world, entity))
        throw std::invalid_argument("A navigation obstacle requires a root Transform");
    m_obstacles.insert(entity);
}

void AISystem::removeObstacle(EntityId entity)
{
    m_obstacles.erase(entity);
}

bool AISystem::tryMoveObstacle(World& world, EntityId entity, glm::vec3 position) const
{
    auto* transform = rootTransform(world, entity);
    if (!transform || !m_obstacles.count(entity) || !finite(position))
        throw std::invalid_argument("Expected a registered obstacle and finite destination");
    std::vector<bool> blocked(index(m_maximum) + 1);
    rasterize(*transform, position, blocked);
    for (const EntityId agent : world.getComponentPool<AIAgent>().entities())
    {
        const auto* body = rootTransform(world, agent);
        const auto cell = body ? locate(body->position) : std::nullopt;
        if (cell && blocked[index(*cell)])
            return false;
    }
    transform->position = position;
    transform->markDirty();
    return true;
}

bool AISystem::setGoal(World& world, EntityId entity, glm::ivec2 goal)
{
    auto* component = world.getComponent<AIAgent>(entity);
    if (!m_enabled || !component || !component->hasValidSpeed() || !component->hasValidRadius() || !rootTransform(world, entity))
        return false;
    leaveGroup(world, entity);
    auto& agent = component->m_navigation;
    if (agent.goal != goal)
    {
        agent.goal = goal;
        request(entity, agent, RequestPriority::Goal, true);
    }
    return true;
}

void AISystem::clearGoal(World& world, EntityId entity)
{
    leaveGroup(world, entity);
    if (auto* agent = world.getComponent<AIAgent>(entity))
        agent->m_navigation = {};
    cancelRequest(entity);
}

std::optional<AISystem::State> AISystem::agentState(World& world, EntityId entity) const
{
    const auto* agent = world.getComponent<AIAgent>(entity);
    if (!m_enabled || !agent || !agent->hasValidSpeed() || !rootTransform(world, entity))
        return std::nullopt;
    return agent->navigation().state;
}

void AISystem::setBudgetEnabled(bool enabled)
{
    m_stats.budgetEnabled = enabled;
    m_stats.peakMs = 0.0f;
}

void AISystem::setLodSettings(const LodSettings& settings)
{
    if (!std::isfinite(settings.nearRadius) || !std::isfinite(settings.mediumRadius) ||
        settings.nearRadius <= 0.0f || settings.mediumRadius <= settings.nearRadius ||
        !std::isfinite(settings.mediumHz) || !std::isfinite(settings.farHz) ||
        settings.farHz <= 0.0f || settings.mediumHz < settings.farHz)
        throw std::invalid_argument("Invalid AI LOD distances or update rates");
    m_lodSettings = settings;
    m_stats.peakMs = 0.0f;
}

void AISystem::resetMeasurements()
{
    m_stats.results.fill(0);
    m_stats.searchesByPriority.fill(0);
    m_stats.cancelled = m_stats.staleSkipped = 0;
    m_stats.firstProcessed = m_stats.firstQueued = 0;
    m_stats.firstSearchMs = m_stats.peakMs = 0.0f;
    m_stats.fieldBuilds = m_stats.fieldCellsVisited = m_stats.sharedPaths = 0;
    m_stats.groupDetours = m_stats.avoidedMoves = 0;
}

const char* AISystem::stateName(State state)
{
    switch (state)
    {
    case State::Hold: return "Holding";
    case State::Waiting: return "Waiting for a route";
    case State::Moving: return "Moving";
    case State::Arrived: return "Arrived";
    case State::Failed: return "Route failed";
    default: return "Unknown";
    }
}

const char* AISystem::resultName(PathResult result)
{
    switch (result)
    {
    case PathResult::Found: return "route found";
    case PathResult::InvalidStart: return "start outside navigable area";
    case PathResult::InvalidGoal: return "target outside arena";
    case PathResult::BlockedGoal: return "target blocked";
    case PathResult::Unreachable: return "no route to target";
    case PathResult::NotEnoughSpace: return "not enough free destination cells";
    default: return "unknown path result";
    }
}

const char* AISystem::priorityName(RequestPriority priority)
{
    switch (priority)
    {
    case RequestPriority::Blocked: return "blocked route";
    case RequestPriority::Goal: return "goal change";
    case RequestPriority::Normal: return "normal";
    default: return "unknown priority";
    }
}

void AISystem::request(EntityId entity, AIAgent::Navigation& agent, RequestPriority priority, bool keepCurrentLeg)
{
    // Every new request supersedes the previous one: bump the version so that
    // any older queue entry becomes stale, then remove that entry eagerly —
    // stale requests must not consume the per-frame search budget.
    ++agent.requestVersion;
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it)
    {
        if (it->entity == entity)
        {
            m_pending.erase(it);
            ++m_stats.cancelled;
            break;
        }
    }

    if (!keepCurrentLeg)
        agent.path.clear();
    else if (agent.path.size() > 1)
        agent.path.resize(1);

    m_pending.push_back({entity, agent.requestVersion, priority, m_sequence++});
    agent.lastResult.reset();
    agent.state = State::Waiting;
    // Сбрасываем остаток времени старого маршрута при запросе нового.
    agent.pendingMovementSeconds = 0.0f;
    agent.wake = true;
}

bool AISystem::contains(glm::ivec2 cell) const
{
    return cell.x >= m_minimum.x && cell.x <= m_maximum.x &&
           cell.y >= m_minimum.y && cell.y <= m_maximum.y;
}

int AISystem::index(glm::ivec2 cell) const
{
    const int width = m_maximum.x - m_minimum.x + 1;
    return (cell.y - m_minimum.y) * width + cell.x - m_minimum.x;
}

glm::ivec2 AISystem::cellAt(int indexValue) const
{
    const int width = m_maximum.x - m_minimum.x + 1;
    return m_minimum + glm::ivec2(indexValue % width, indexValue / width);
}

std::optional<glm::ivec2> AISystem::locate(glm::vec3 position) const
{
    const float x = std::floor(position.x + 0.5f);
    const float z = std::floor(position.z + 0.5f);
    if (!(x >= m_minimum.x && x <= m_maximum.x && z >= m_minimum.y && z <= m_maximum.y))
        return std::nullopt;
    return glm::ivec2(static_cast<int>(x), static_cast<int>(z));
}

void AISystem::rasterize(const Transform& transform, glm::vec3 position, std::vector<bool>& blocked) const
{
    const auto matrix = transform.getLocalMatrix();
    const glm::vec3 extents = (glm::abs(glm::vec3(matrix[0])) + glm::abs(glm::vec3(matrix[1])) +
                               glm::abs(glm::vec3(matrix[2]))) * 0.5f;
    if (!finite(extents) || !finite(position))
        throw std::invalid_argument("Navigation obstacle has a non-finite transform");

    const float padding = m_clearance + 0.5f;
    const float minX = std::max(static_cast<float>(m_minimum.x), std::ceil(position.x - extents.x - padding));
    const float maxX = std::min(static_cast<float>(m_maximum.x), std::floor(position.x + extents.x + padding));
    const float minZ = std::max(static_cast<float>(m_minimum.y), std::ceil(position.z - extents.z - padding));
    const float maxZ = std::min(static_cast<float>(m_maximum.y), std::floor(position.z + extents.z + padding));
    if (minX > maxX || minZ > maxZ)
        return;
    for (int z = static_cast<int>(minZ); z <= maxZ; ++z)
        for (int x = static_cast<int>(minX); x <= maxX; ++x)
            blocked[index({x, z})] = true;
}

bool AISystem::perceive(World& world, std::vector<FrameAgent>& agents, float deltaTime)
{
    pruneGroups(world);
    auto& components = world.getComponentPool<AIAgent>();
    auto& transforms = world.getComponentPool<Transform>();
    auto& hierarchies = world.getComponentPool<Hierarchy>();
    const auto camera = m_lodSettings.enabled ? activeCameraXZ(world) : std::nullopt;
    const TickWindow mediumTicks(m_lodTime, deltaTime, m_lodSettings.mediumHz);
    const TickWindow farTicks(m_lodTime, deltaTime, m_lodSettings.farHz);
    agents.reserve(components.size());
    for (size_t i = 0; i < components.size(); ++i)
    {
        const EntityId entity = components.entities()[i];
        auto& component = components.components()[i];
        auto& agent = component.m_navigation;
        auto* transform = transforms.getComponent(entity);
        const auto* hierarchy = hierarchies.getComponent(entity);
        if (!transform || (hierarchy && hierarchy->parent != INVALID_ENTITY) || !component.hasValidSpeed() || !component.hasValidRadius() || !world.isValidEntity(entity))
        {
            if (agent.goal || agent.lastPosition)
                agent = {};
            continue;
        }
        const glm::vec2 xz(transform->position.x, transform->position.z);
        // Без активной камеры или при выключенном LOD обновляем всех каждый кадр.
        LodLevel level = LodLevel::Near;
        if (camera)
        {
            const glm::vec2 offset = xz - *camera;
            level = distanceLod(glm::dot(offset, offset), m_lodSettings, agent);
        }
        const bool tickDue = agent.wake || level != agent.lod || level == LodLevel::Near ||
                       (level == LodLevel::Medium ? mediumTicks.due(entity) : farTicks.due(entity));
        agent.lod = level;
        ++m_stats.lodAgents[static_cast<size_t>(level)];
        agents.push_back({entity, component, *transform, tickDue});
        // После телепорта проверяем маршрут сразу, даже между тиками агента.
        if (!tickDue && agent.lastPosition && *agent.lastPosition == xz)
            continue;
        std::optional<glm::vec2> position;
        if (locate(transform->position))
            position.emplace(transform->position.x, transform->position.z);
        if (agent.lastPosition != position)
        {
            if (agent.group)
            {
                agent.path.clear();
                agent.reservedCell.reset();
                requestGroup(world, agent.group, RequestPriority::Normal);
            }
            else if (agent.goal)
                request(entity, agent, RequestPriority::Normal);
        }
        agent.lastPosition = position;
    }
    // ECS destruction may remove a queued component between updates: drop the
    // entry, it is stale. A version mismatch is handled at processing time.
    const auto isStale = [&](const Request& queued)
    {
        if (queued.group)
        {
            const auto group = m_groups.find(queued.group);
            const bool stale = group == m_groups.end() || !group->second.waiting
                || group->second.requestVersion != queued.version;
            m_stats.cancelled += stale;
            return stale;
        }
        const auto* component = components.getComponent(queued.entity);
        if (component && component->navigation().state == State::Waiting
            && component->navigation().requestVersion == queued.version)
            return false;
        ++m_stats.cancelled;
        return true;
    };
    m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(), isStale), m_pending.end());

    std::vector<bool> blocked(index(m_maximum) + 1);
    for (auto it = m_obstacles.begin(); it != m_obstacles.end();)
    {
        if (const auto* transform = rootTransform(world, *it))
        {
            try
            {
                rasterize(*transform, transform->position, blocked);
            }
            catch (const std::invalid_argument& error)
            {
                if (m_invalidObstacle != *it)
                    LOG_WARNING(std::string(error.what()) + " (entity " + std::to_string(*it) + "). Navigation paused.");
                m_invalidObstacle = *it;
                return false;
            }
            ++it;
        }
        else
        {
            it = m_obstacles.erase(it);
        }
    }
    m_invalidObstacle = INVALID_ENTITY;
    if (blocked != m_blocked)
    {
        bool opened = false;
        if (blocked.size() == m_blocked.size())
        {
            for (size_t i = 0; i < blocked.size() && !opened; ++i)
                opened = m_blocked[i] && !blocked[i];
        }
        const bool hadGrid = !m_blocked.empty();
        m_blocked.swap(blocked);
        ++m_gridRevision;
        for (const auto& entry : m_groups)
            if (entry.second.minimum)
                requestGroup(world, entry.first, hadGrid ? RequestPriority::Blocked : RequestPriority::Normal);
        const auto isBlocked = [this](glm::ivec2 cell) { return m_blocked[index(cell)]; };
        // Проверяем путь даже у дальних агентов, если стена перекрыла проход.
        for (const auto& entry : agents)
        {
            const EntityId entity = entry.entity;
            auto& agent = entry.component.m_navigation;
            if (agent.group)
            {
                const auto cell = locate(entry.transform.position);
                if (!cell || isBlocked(*cell) || (!agent.path.empty() && isBlocked(agent.path.front())))
                {
                    agent.path.clear();
                    agent.reservedCell.reset();
                }
                continue;
            }
            if (!agent.goal)
                continue;

            const auto cell = locate(entry.transform.position);
            const bool startFree = cell && !isBlocked(*cell);
            // While moving between centers, the current cell is part of the swept leg
            // even though the path deque already contains only future waypoints.
            if (agent.state == State::Waiting)
            {
                if (!startFree || (!agent.path.empty() && isBlocked(agent.path.front())))
                    agent.path.clear();
            }
            else if (agent.state == State::Failed)
            {
                if (opened && startFree && contains(*agent.goal) && !isBlocked(*agent.goal))
                    request(entity, agent, RequestPriority::Normal);
            }
            else if (!startFree || std::any_of(agent.path.begin(), agent.path.end(), isBlocked))
            {
                const bool keepCurrentLeg = startFree && !agent.path.empty() && !isBlocked(agent.path.front());
                // The agent is stuck on its route: process it ahead of routine work.
                request(entity, agent, RequestPriority::Blocked, keepCurrentLeg);
            }
        }
    }
    return true;
}

AISystem::PathResult AISystem::search(glm::ivec2 start, glm::ivec2 goal, std::deque<glm::ivec2>& path) const
{
    if (!contains(start) || m_blocked[index(start)])
        return PathResult::InvalidStart;
    if (!contains(goal))
        return PathResult::InvalidGoal;
    if (m_blocked[index(goal)])
        return PathResult::BlockedGoal;

    struct Node
    {
        int estimate;
        int cost;
        int index;
        bool operator>(const Node& other) const
        {
            if (estimate != other.estimate)
                return estimate > other.estimate;
            if (cost != other.cost)
                return cost < other.cost;
            return index > other.index;
        }
    };
    const auto distance = [goal](glm::ivec2 cell)
    {
        return std::abs(cell.x - goal.x) + std::abs(cell.y - goal.y);
    };
    std::priority_queue<Node, std::vector<Node>, std::greater<Node>> frontier;
    std::vector<int> costs(m_blocked.size(), (std::numeric_limits<int>::max)());
    std::vector<int> parents(m_blocked.size(), -1);
    costs[index(start)] = 0;
    frontier.push({distance(start), 0, index(start)});
    const std::array<glm::ivec2, 4> offsets{{{-1, 0}, {1, 0}, {0, -1}, {0, 1}}};
    const int target = index(goal);
    while (!frontier.empty())
    {
        const Node node = frontier.top();
        frontier.pop();
        if (node.cost != costs[node.index])
            continue;
        if (node.index == target)
        {
            for (int step = target; step != -1; step = parents[step])
                path.push_front(cellAt(step));
            return PathResult::Found;
        }
        for (const glm::ivec2 offset : offsets)
        {
            const glm::ivec2 next = cellAt(node.index) + offset;
            if (!contains(next))
                continue;
            const int nextIndex = index(next);
            const int cost = node.cost + 1;
            if (m_blocked[nextIndex] || cost >= costs[nextIndex])
                continue;
            costs[nextIndex] = cost;
            parents[nextIndex] = node.index;
            frontier.push({cost + distance(next), cost, nextIndex});
        }
    }
    return PathResult::Unreachable;
}

void AISystem::decide(World& world)
{
    const auto start = Clock::now();
    const size_t queued = m_pending.size();
    const size_t budget = m_stats.budgetEnabled ? m_stats.pathsPerFrame : (std::numeric_limits<size_t>::max)();
    m_remainingSearchBudget = budget;
    size_t processed = 0;
    while (processed < budget && !m_pending.empty())
    {
        // Highest priority first (Blocked < Goal < Normal); equal priorities
        // keep enqueue order, so the drain stays deterministic.
        size_t best = 0;
        for (size_t i = 1; i < m_pending.size(); ++i)
        {
            if (m_pending[i].priority < m_pending[best].priority ||
                (m_pending[i].priority == m_pending[best].priority
                    && m_pending[i].sequence < m_pending[best].sequence))
                best = i;
        }
        const Request queued = m_pending[best];
        m_pending.erase(m_pending.begin() + best);

        if (queued.group)
        {
            const auto group = m_groups.find(queued.group);
            if (group == m_groups.end() || !group->second.waiting || group->second.requestVersion != queued.version)
            {
                ++m_stats.staleSkipped;
                continue;
            }
            ++processed;
            --m_remainingSearchBudget;
            ++m_stats.searchesByPriority[static_cast<size_t>(queued.priority)];
            buildGroup(world, queued.group);
            continue;
        }
        auto* component = world.getComponent<AIAgent>(queued.entity);
        // Lazy cancellation: an entry superseded between enqueue and processing
        // must not consume the search budget.
        if (!component)
        {
            ++m_stats.staleSkipped;
            continue;
        }
        auto& agent = component->m_navigation;
        if (!agent.goal || agent.state != State::Waiting || agent.requestVersion != queued.version)
        {
            ++m_stats.staleSkipped;
            continue;
        }

        ++processed;
        --m_remainingSearchBudget;
        auto cell = locate(world.getComponent<Transform>(queued.entity)->position);
        if (cell && !agent.path.empty())
            cell = agent.path.front();
        agent.path.clear();
        const auto result = cell ? search(*cell, *agent.goal, agent.path) : PathResult::InvalidStart;
        agent.lastResult = result;
        ++m_stats.results[static_cast<size_t>(result)];
        ++m_stats.searchesByPriority[static_cast<size_t>(queued.priority)];
        agent.state = result == PathResult::Found ? State::Moving : State::Failed;
        // Начинаем шаг по новому пути в этом кадре, исключая время ожидания в очереди.
        agent.pendingMovementSeconds = 0.0f;
        agent.wake = true;
    }
    if (processed && !m_stats.firstProcessed)
    {
        m_stats.firstProcessed = processed;
        m_stats.firstQueued = queued;
        m_stats.firstSearchMs = millisecondsSince(start);
    }
}

void AISystem::act(const std::vector<FrameAgent>& agents, float deltaTime)
{
    std::vector<size_t> order;
    order.reserve(agents.size());
    for (size_t i = 0; i < agents.size(); ++i)
        order.push_back(i);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b)
    {
        const auto& left = agents[a].component.navigation();
        const auto& right = agents[b].component.navigation();
        if (left.group && right.group && left.path.size() != right.path.size())
            return left.path.size() < right.path.size();
        if (static_cast<bool>(left.group) != static_cast<bool>(right.group))
            return !left.group;
        return agents[a].entity < agents[b].entity;
    });
    if (!order.empty())
    {
        const size_t offset = m_movementFrame++ % order.size();
        std::rotate(order.begin(), order.begin() + offset, order.end());
    }
    for (const size_t i : order)
    {
        const auto& entry = agents[i];
        auto& component = entry.component;
        auto& agent = component.m_navigation;
        if (agent.path.empty())
            agent.pendingMovementSeconds = 0.0f;
        else
            agent.pendingMovementSeconds += deltaTime;
        if (!entry.tickDue && !agent.wake)
            continue;
        agent.wake = false;
        ++m_stats.agentTicks;
        if (!agent.path.empty() && agent.lastPosition)
        {
            auto& transform = entry.transform;
            glm::vec2 position = *agent.lastPosition;
            const float elapsed = agent.pendingMovementSeconds;
            float remaining = component.speed * elapsed;
            agent.pendingMovementSeconds = 0.0f;
            bool blocked = false;
            while (!agent.path.empty())
            {
                glm::vec2 target(agent.path.front());
                glm::vec2 offset = target - position;
                float distance = glm::length(offset);
                if (distance < 0.00001f)
                {
                    position = target;
                    agent.path.pop_front();
                    agent.reservedCell.reset();
                    continue;
                }
                const auto current = locate({position.x, 0.0f, position.y});
                const bool centered = current && glm::length(position - glm::vec2(*current)) < 0.0001f;
                if (agent.group && centered && !cellAvailable(entry, agent.path.front(), agents))
                {
                    agent.blockedSeconds += elapsed;
                    if (agent.state == State::Moving && agent.blockedSeconds >= 0.25f && detour(entry, agents))
                    {
                        target = glm::vec2(agent.path.front());
                        offset = target - position;
                        distance = glm::length(offset);
                    }
                    else
                    {
                        blocked = true;
                        break;
                    }
                }
                const float travel = std::min(distance, remaining);
                if (travel <= 0.0f)
                    break;
                const glm::vec2 next = position + offset * (travel / distance);
                if (!m_groups.empty() && !segmentAvailable(entry, position, next, agents))
                {
                    blocked = true;
                    agent.blockedSeconds += elapsed;
                    break;
                }
                if (agent.group)
                    agent.reservedCell = agent.path.front();
                position = next;
                transform.position.x = position.x;
                transform.position.z = position.y;
                transform.markDirty();
                agent.lastPosition = position;
                remaining -= travel;
                agent.blockedSeconds = 0.0f;
                if (travel + 0.00001f < distance)
                    break;
                position = target;
                agent.path.pop_front();
                agent.reservedCell.reset();
            }
            if (blocked)
                ++m_stats.avoidedMoves;
            if (agent.path.empty() && agent.state == State::Moving)
            {
                if (agent.yielding && agent.goal)
                {
                    agent.yielding = false;
                    const auto cell = locate(transform.position);
                    if (cell)
                        groupPath(agent.group, *cell, *agent.goal, agent.path);
                }
                if (agent.path.empty())
                    agent.state = State::Arrived;
            }
        }
    }
}

void AISystem::update(World& world, float deltaTime)
{
    ZoneScopedN("AISystem::update");
    if (!m_enabled || (m_pending.empty() && m_obstacles.empty() && m_stats.agents == 0
                       && world.getComponentPool<AIAgent>().size() == 0))
        return;
    const auto start = Clock::now();
    m_stats.states.fill(0);
    m_stats.lodAgents.fill(0);
    m_stats.agentTicks = 0;
    deltaTime = std::isfinite(deltaTime) ? std::max(0.0f, deltaTime) : 0.0f;
    std::vector<FrameAgent> agents;
    if (perceive(world, agents, deltaTime))
    {
        decide(world);
        act(agents, deltaTime);
        m_stats.states.fill(0);
        for (const auto& entry : agents)
            ++m_stats.states[static_cast<size_t>(entry.component.navigation().state)];
        m_lodTime += deltaTime;
    }
    else
    {
        for (const auto& entry : agents)
            ++m_stats.states[static_cast<size_t>(entry.component.navigation().state)];
    }
    m_stats.agents = agents.size();
    m_stats.groups = m_groups.size();
    m_stats.groupedAgents = 0;
    for (const auto& group : m_groups)
        m_stats.groupedAgents += group.second.members.size();
    m_stats.pending = m_pending.size();
    m_stats.updateMs = millisecondsSince(start);
    m_stats.peakMs = std::max(m_stats.peakMs, m_stats.updateMs);
}

void AISystem::debugDraw(World& world)
{
    if (!m_enabled || !m_renderer)
        return;

    m_renderer->beginDebugDraw();

    const auto drawCell = [this](glm::ivec2 cell, float lowY, float highY, const glm::vec4& color)
    {
        m_renderer->drawDebugAABB(
            glm::vec3(cell.x - 0.5f, lowY, cell.y - 0.5f),
            glm::vec3(cell.x + 0.5f, highY, cell.y + 0.5f),
            color);
    };

    // Layer 1: navigation grid — arena bounds and blocked cells.
    if (m_debugLayers.navGrid)
    {
        m_renderer->drawDebugAABB(
            glm::vec3(m_minimum.x - 0.5f, 0.01f, m_minimum.y - 0.5f),
            glm::vec3(m_maximum.x + 0.5f, 0.01f, m_maximum.y + 0.5f),
            glm::vec4(0.45f, 0.45f, 0.55f, 1.0f));
        for (int cellIndex = 0; cellIndex < static_cast<int>(m_blocked.size()); ++cellIndex)
        {
            if (m_blocked[cellIndex])
                drawCell(cellAt(cellIndex), 0.01f, 0.06f, glm::vec4(1.0f, 0.55f, 0.1f, 0.85f));
        }
    }

    // Layer 2: perception — what each obstacle contributes to the grid
    // (rasterization includes the clearance padding) and every agent's start cell.
    if (m_debugLayers.perception)
    {
        std::vector<bool> footprint(index(m_maximum) + 1);
        for (const EntityId obstacle : m_obstacles)
        {
            const auto* transform = rootTransform(world, obstacle);
            if (!transform)
                continue;
            std::fill(footprint.begin(), footprint.end(), false);
            try
            {
                rasterize(*transform, transform->position, footprint);
            }
            catch (const std::invalid_argument&)
            {
                continue;
            }
            for (int cellIndex = 0; cellIndex < static_cast<int>(footprint.size()); ++cellIndex)
            {
                if (footprint[cellIndex])
                    drawCell(cellAt(cellIndex), 0.07f, 0.12f, glm::vec4(0.9f, 0.25f, 0.25f, 0.55f));
            }
        }

        auto& components = world.getComponentPool<AIAgent>();
        for (size_t i = 0; i < components.size(); ++i)
        {
            const auto* transform = rootTransform(world, components.entities()[i]);
            if (!transform)
                continue;
            if (const auto cell = locate(transform->position))
                drawCell(*cell, 0.13f, 0.18f, glm::vec4(0.2f, 0.85f, 1.0f, 0.7f));
        }
    }

    auto& components = world.getComponentPool<AIAgent>();
    const size_t agentCount = components.size();
    for (size_t i = 0; i < agentCount; ++i)
    {
        const EntityId entity = components.entities()[i];
        const auto* transform = rootTransform(world, entity);
        if (!transform)
            continue;
        const auto& agent = components.components()[i].navigation();

        // Layer 3: state marker above the agent and its goal cell.
        if (m_debugLayers.states)
        {
            m_renderer->drawDebugSphere(
                glm::vec3(transform->position.x, 0.85f, transform->position.z),
                0.14f, stateColor(agent.state));
            if (agent.goal)
                drawCell(*agent.goal, 0.19f, 0.24f, glm::vec4(0.2f, 0.95f, 0.4f, 0.9f));
        }

        // Layer 4: remaining route as a polyline from the current position.
        if (m_debugLayers.paths && !agent.path.empty())
        {
            constexpr float pathY = 0.26f;
            glm::vec3 previous(transform->position.x, pathY, transform->position.z);
            const float hue = static_cast<float>((agent.group * 47) % 100) / 100.0f;
            const glm::vec4 color = agent.group ? glm::vec4(0.3f + hue * 0.6f, 0.85f - hue * 0.35f, 0.9f, 0.9f)
                : glm::vec4(0.5f, 0.85f, 1.0f, 0.9f);
            for (const glm::ivec2 waypoint : agent.path)
            {
                const glm::vec3 point(waypoint.x, pathY, waypoint.y);
                m_renderer->drawDebugLine(previous, point, color);
                previous = point;
            }
            if (agent.goal)
            {
                const glm::vec3 goal(agent.goal->x, pathY, agent.goal->y);
                m_renderer->drawDebugLine(previous, goal, color);
            }
        }
    }

    for (const auto& entry : m_groups)
    {
        const auto& group = entry.second;
        if (!group.minimum || !group.maximum)
            continue;
        const float hue = static_cast<float>((entry.first * 47) % 100) / 100.0f;
        const glm::vec4 color(0.3f + hue * 0.6f, 0.85f - hue * 0.35f, 0.9f, 0.85f);
        if (m_debugLayers.groups)
        {
            m_renderer->drawDebugAABB(
                {group.minimum->x - 0.5f, 0.3f, group.minimum->y - 0.5f},
                {group.maximum->x + 0.5f, 0.35f, group.maximum->y + 0.5f}, color);
            for (const EntityId entity : group.members)
                if (const auto* component = world.getComponent<AIAgent>(entity))
                {
                    const auto& navigation = component->navigation();
                    if (navigation.goal)
                        drawCell(*navigation.goal, 0.31f, 0.36f, color);
                    if (const auto* transform = world.getComponent<Transform>(entity))
                        m_renderer->drawDebugSphere({transform->position.x, 1.1f, transform->position.z}, 0.09f, color);
                }
        }
        if (m_debugLayers.flowFields && !group.waiting && group.gridRevision == m_gridRevision)
            for (size_t i = 0; i < group.parent.size(); ++i)
            {
                if (group.parent[i] < 0)
                    continue;
                const auto cell = cellAt(static_cast<int>(i));
                const glm::vec2 direction = glm::normalize(glm::vec2(cellAt(group.parent[i]) - cell));
                const glm::vec2 side(-direction.y, direction.x);
                const glm::vec2 tip = glm::vec2(cell) + direction * 0.3f;
                const glm::vec2 tail = glm::vec2(cell) - direction * 0.2f;
                m_renderer->drawDebugLine({tail.x, 0.4f, tail.y}, {tip.x, 0.4f, tip.y}, color);
                for (const float sign : {-1.0f, 1.0f})
                {
                    const auto wing = tip - direction * 0.14f + side * (0.1f * sign);
                    m_renderer->drawDebugLine({tip.x, 0.4f, tip.y}, {wing.x, 0.4f, wing.y}, color);
                }
            }
    }

    m_renderer->endDebugDraw();
}
