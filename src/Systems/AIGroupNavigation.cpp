#include "Systems/AISystem.h"

#include "Components/Hierarchy.h"
#include "Components/Transform.h"
#include "World.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace
{
constexpr std::array<glm::ivec2, 4> directions{{{1, 0}, {0, 1}, {-1, 0}, {0, -1}}};

bool validMember(World& world, EntityId entity)
{
    const auto* agent = world.getComponent<AIAgent>(entity);
    const auto* hierarchy = world.getComponent<Hierarchy>(entity);
    const auto* transform = world.getComponent<Transform>(entity);
    return world.isValidEntity(entity) && agent && agent->hasValidSpeed() && agent->hasValidRadius()
        && transform && std::isfinite(transform->position.x) && std::isfinite(transform->position.z)
        && (!hierarchy || hierarchy->parent == INVALID_ENTITY);
}
}

AISystem::GroupId AISystem::createGroup(World& world, const std::vector<EntityId>& members)
{
    if (members.empty())
        throw std::invalid_argument("A navigation group requires at least one agent");
    std::vector<EntityId> sorted = members;
    std::sort(sorted.begin(), sorted.end());
    if (std::adjacent_find(sorted.begin(), sorted.end()) != sorted.end())
        throw std::invalid_argument("A navigation group cannot contain duplicate agents");
    for (const EntityId entity : sorted)
        if (!validMember(world, entity) || world.getComponent<AIAgent>(entity)->navigation().group)
            throw std::invalid_argument("Group members require ungrouped AI agents with valid root transforms, speeds and radii");
    if (m_nextGroupId == (std::numeric_limits<GroupId>::max)())
        throw std::overflow_error("Navigation group identifiers exhausted");
    const GroupId id = m_nextGroupId++;
    Group group;
    group.members = std::move(sorted);
    m_groups.emplace(id, std::move(group));
    for (const EntityId entity : members)
    {
        cancelRequest(entity);
        auto& navigation = world.getComponent<AIAgent>(entity)->m_navigation;
        navigation = {};
        navigation.group = id;
    }
    return id;
}

void AISystem::cancelGroupRequest(GroupId id)
{
    const auto previous = m_pending.size();
    m_pending.erase(std::remove_if(m_pending.begin(), m_pending.end(),
        [id](const Request& request) { return request.group == id; }), m_pending.end());
    m_stats.cancelled += previous - m_pending.size();
}

bool AISystem::removeGroup(World& world, GroupId id)
{
    const auto it = m_groups.find(id);
    if (it == m_groups.end())
        return false;
    for (const EntityId entity : it->second.members)
        if (auto* agent = world.getComponent<AIAgent>(entity); agent && agent->navigation().group == id)
            agent->m_navigation = {};
    cancelGroupRequest(id);
    m_groups.erase(it);
    return true;
}

bool AISystem::leaveGroup(World& world, EntityId entity)
{
    auto* agent = world.getComponent<AIAgent>(entity);
    if (!agent || !agent->navigation().group)
        return false;
    const GroupId id = agent->navigation().group;
    agent->m_navigation = {};
    const auto it = m_groups.find(id);
    if (it != m_groups.end())
    {
        auto& members = it->second.members;
        members.erase(std::remove(members.begin(), members.end(), entity), members.end());
        if (members.empty())
            removeGroup(world, id);
        else if (it->second.minimum)
            requestGroup(world, id, RequestPriority::Normal);
    }
    return true;
}

bool AISystem::clearGroupGoal(World& world, GroupId id)
{
    const auto it = m_groups.find(id);
    if (it == m_groups.end())
        return false;
    auto& group = it->second;
    cancelGroupRequest(id);
    group.minimum.reset();
    group.maximum.reset();
    group.distance.clear();
    group.parent.clear();
    group.roots.clear();
    group.waiting = false;
    group.preserveSlots = false;
    for (const EntityId entity : group.members)
        if (auto* agent = world.getComponent<AIAgent>(entity); agent && agent->navigation().group == id)
        {
            agent->m_navigation = {};
            agent->m_navigation.group = id;
        }
    return true;
}

bool AISystem::setGroupGoal(World& world, GroupId id, glm::ivec2 goal, int arrivalRadius)
{
    if (arrivalRadius < 0 || arrivalRadius > 255 || goal.x < -4096 || goal.x > 4096
        || goal.y < -4096 || goal.y > 4096)
        throw std::invalid_argument("Invalid group goal or arrival radius");
    const auto minimum = goal - glm::ivec2(arrivalRadius);
    const auto maximum = goal + glm::ivec2(arrivalRadius);
    return setGroupDestination(world, id, contains(goal) ? glm::max(minimum, m_minimum) : minimum,
        contains(goal) ? glm::min(maximum, m_maximum) : maximum);
}

bool AISystem::setGroupDestination(World& world, GroupId id, glm::ivec2 minimum, glm::ivec2 maximum)
{
    if (minimum.x > maximum.x || minimum.y > maximum.y)
        throw std::invalid_argument("Invalid group destination bounds");
    const auto it = m_groups.find(id);
    if (!m_enabled || it == m_groups.end())
        return false;
    auto& group = it->second;
    if (group.minimum == minimum && group.maximum == maximum)
        return true;
    group.minimum = minimum;
    group.maximum = maximum;
    group.distance.clear();
    group.parent.clear();
    group.roots.clear();
    group.preserveSlots = false;
    for (const EntityId entity : group.members)
        if (auto* component = world.getComponent<AIAgent>(entity))
            component->m_navigation.goal.reset();
    requestGroup(world, id, RequestPriority::Goal);
    return true;
}

void AISystem::requestGroup(World& world, GroupId id, RequestPriority priority)
{
    const auto it = m_groups.find(id);
    if (it == m_groups.end() || !it->second.minimum)
        return;
    auto& group = it->second;
    if (group.waiting)
    {
        for (auto& queued : m_pending)
            if (queued.group == id)
            {
                queued.priority = std::min(queued.priority, priority);
                return;
            }
    }
    ++group.requestVersion;
    cancelGroupRequest(id);
    group.waiting = true;
    m_pending.push_back({INVALID_ENTITY, group.requestVersion, priority, m_sequence++, id});
    for (const EntityId entity : group.members)
        if (auto* component = world.getComponent<AIAgent>(entity))
        {
            auto& agent = component->m_navigation;
            if (agent.path.size() > 1)
                agent.path.resize(1);
            agent.state = State::Waiting;
            agent.lastResult.reset();
            agent.pendingMovementSeconds = 0.0f;
            agent.blockedSeconds = 0.0f;
            agent.yielding = false;
            agent.wake = true;
        }
}

void AISystem::pruneGroups(World& world)
{
    for (auto it = m_groups.begin(); it != m_groups.end();)
    {
        const GroupId id = it->first;
        auto& members = it->second.members;
        const auto previous = members.size();
        members.erase(std::remove_if(members.begin(), members.end(), [&](EntityId entity)
        {
            auto* component = world.getComponent<AIAgent>(entity);
            if (validMember(world, entity) && component->navigation().group == id)
                return false;
            if (component && component->navigation().group == id)
                component->m_navigation = {};
            return true;
        }), members.end());
        if (members.empty())
        {
            cancelGroupRequest(id);
            it = m_groups.erase(it);
        }
        else
        {
            if (members.size() != previous && it->second.minimum)
                requestGroup(world, id, RequestPriority::Normal);
            ++it;
        }
    }
}

std::vector<AISystem::GroupId> AISystem::groupIds() const
{
    std::vector<GroupId> ids;
    ids.reserve(m_groups.size());
    for (const auto& entry : m_groups)
        ids.push_back(entry.first);
    return ids;
}

std::optional<AISystem::GroupInfo> AISystem::groupInfo(World& world, GroupId id) const
{
    const auto it = m_groups.find(id);
    if (it == m_groups.end())
        return std::nullopt;
    GroupInfo info;
    info.id = id;
    info.minimum = it->second.minimum;
    info.maximum = it->second.maximum;
    info.waiting = it->second.waiting;
    for (const EntityId entity : it->second.members)
        if (validMember(world, entity))
        {
            const auto& agent = world.getComponent<AIAgent>(entity)->navigation();
            if (agent.group != id)
                continue;
            info.members.push_back(entity);
            info.moving += agent.state == State::Moving;
            info.arrived += agent.state == State::Arrived;
            info.failed += agent.state == State::Failed;
        }
    return info;
}

bool AISystem::groupPath(GroupId id, glm::ivec2 start, glm::ivec2 goal, std::deque<glm::ivec2>& path) const
{
    path.clear();
    const auto it = m_groups.find(id);
    if (it == m_groups.end() || !contains(start) || !contains(goal))
        return false;
    const auto& group = it->second;
    if (group.distance.size() != m_blocked.size())
        return false;
    int from = index(start);
    int to = index(goal);
    if (group.roots[from] < 0 || group.roots[from] != group.roots[to])
        return false;
    std::vector<int> tail;
    while (from != to)
    {
        if (group.distance[from] >= group.distance[to])
        {
            path.push_back(cellAt(from));
            from = group.parent[from];
        }
        else
        {
            tail.push_back(to);
            to = group.parent[to];
        }
    }
    path.push_back(cellAt(from));
    for (auto tailIt = tail.rbegin(); tailIt != tail.rend(); ++tailIt)
        path.push_back(cellAt(*tailIt));
    return true;
}

void AISystem::buildGroup(World& world, GroupId id)
{
    auto& group = m_groups.at(id);
    group.waiting = false;
    const auto finish = [&](EntityId entity, PathResult result)
    {
        auto& agent = world.getComponent<AIAgent>(entity)->m_navigation;
        agent.path.clear();
        agent.reservedCell.reset();
        agent.lastResult = result;
        agent.state = result == PathResult::Found ? State::Moving : State::Failed;
        agent.pendingMovementSeconds = 0.0f;
        agent.blockedSeconds = 0.0f;
        agent.yielding = false;
        agent.wake = true;
        ++m_stats.results[static_cast<size_t>(result)];
    };
    const auto failAll = [&](PathResult result)
    {
        for (const EntityId entity : group.members)
            finish(entity, result);
    };
    if (!group.minimum || !group.maximum || !contains(*group.minimum) || !contains(*group.maximum))
    {
        failAll(PathResult::InvalidGoal);
        return;
    }
    const glm::vec2 center = (glm::vec2(*group.minimum) + glm::vec2(*group.maximum)) * 0.5f;
    std::vector<int> destinations;
    for (int z = group.minimum->y; z <= group.maximum->y; ++z)
        for (int x = group.minimum->x; x <= group.maximum->x; ++x)
            if (!m_blocked[index({x, z})])
                destinations.push_back(index({x, z}));
    std::sort(destinations.begin(), destinations.end(), [&](int a, int b)
    {
        const glm::vec2 da = glm::vec2(cellAt(a)) - center;
        const glm::vec2 db = glm::vec2(cellAt(b)) - center;
        const float ca = glm::dot(da, da);
        const float cb = glm::dot(db, db);
        return ca != cb ? ca < cb : a < b;
    });
    if (destinations.empty())
    {
        failAll(PathResult::BlockedGoal);
        return;
    }
    if (group.distance.empty() || group.gridRevision != m_gridRevision)
    {
        group.distance.assign(m_blocked.size(), -1);
        group.parent.assign(m_blocked.size(), -1);
        group.roots.assign(m_blocked.size(), -1);
        std::vector<int> frontier;
        frontier.reserve(m_blocked.size());
        for (const int destination : destinations)
        {
            if (group.distance[destination] >= 0)
                continue;
            frontier.clear();
            frontier.push_back(destination);
            group.distance[destination] = 0;
            group.roots[destination] = destination;
            for (size_t head = 0; head < frontier.size(); ++head)
            {
                const int current = frontier[head];
                ++m_stats.fieldCellsVisited;
                for (const auto direction : directions)
                {
                    const auto next = cellAt(current) + direction;
                    if (!contains(next))
                        continue;
                    const int nextIndex = index(next);
                    if (m_blocked[nextIndex] || group.distance[nextIndex] >= 0)
                        continue;
                    group.distance[nextIndex] = group.distance[current] + 1;
                    group.parent[nextIndex] = current;
                    group.roots[nextIndex] = destination;
                    frontier.push_back(nextIndex);
                }
            }
        }
        group.gridRevision = m_gridRevision;
        ++m_stats.fieldBuilds;
    }

    std::vector<bool> unavailable(m_blocked.size());
    const auto& components = world.getComponentPool<AIAgent>();
    for (size_t i = 0; i < components.size(); ++i)
    {
        const auto& agent = components.components()[i].navigation();
        if (agent.group == id)
            continue;
        if (agent.goal && contains(*agent.goal))
            unavailable[index(*agent.goal)] = true;
        if (agent.state == State::Hold || agent.state == State::Arrived || agent.state == State::Failed)
            if (const auto* transform = world.getComponent<Transform>(components.entities()[i]))
                if (const auto cell = locate(transform->position))
                    unavailable[index(*cell)] = true;
    }

    struct Member
    {
        EntityId entity;
        glm::ivec2 start;
        std::optional<glm::ivec2> previousGoal;
    };
    std::map<int, std::vector<Member>> partitions;
    for (const EntityId entity : group.members)
    {
        auto& agent = world.getComponent<AIAgent>(entity)->m_navigation;
        const auto* transform = world.getComponent<Transform>(entity);
        auto cell = locate(transform->position);
        if (cell && !agent.path.empty() && contains(agent.path.front()) && !m_blocked[index(agent.path.front())])
            cell = agent.path.front();
        const auto previousGoal = group.preserveSlots ? agent.goal : std::nullopt;
        if (!cell || m_blocked[index(*cell)])
            finish(entity, PathResult::InvalidStart);
        else if (group.roots[index(*cell)] < 0)
            finish(entity, PathResult::Unreachable);
        else
            partitions[group.roots[index(*cell)]].push_back({entity, *cell, previousGoal});
    }
    for (auto& partition : partitions)
    {
        auto& members = partition.second;
        std::vector<int> candidates;
        for (const int destination : destinations)
            if (group.roots[destination] == partition.first && !unavailable[destination])
                candidates.push_back(destination);
        if (candidates.size() < members.size())
        {
            for (const auto& member : members)
                finish(member.entity, PathResult::NotEnoughSpace);
            continue;
        }
        std::map<EntityId, glm::ivec2> assignments;
        for (const auto& member : members)
            if (member.previousGoal && contains(*member.previousGoal))
            {
                const int previous = index(*member.previousGoal);
                const auto found = std::find(candidates.begin(), candidates.end(), previous);
                if (found != candidates.end())
                {
                    assignments.emplace(member.entity, *member.previousGoal);
                    candidates.erase(found);
                }
            }
        candidates.resize(members.size() - assignments.size());
        glm::vec2 centroid(0.0f);
        for (const auto& member : members)
            centroid += glm::vec2(member.start);
        centroid /= static_cast<float>(members.size());
        std::sort(candidates.begin(), candidates.end(), [&](int a, int b)
        {
            const glm::vec2 da = glm::vec2(cellAt(a)) - centroid;
            const glm::vec2 db = glm::vec2(cellAt(b)) - centroid;
            const float ca = glm::dot(da, da);
            const float cb = glm::dot(db, db);
            return ca != cb ? ca > cb : a < b;
        });
        for (const int destination : candidates)
        {
            const glm::ivec2 slot = cellAt(destination);
            const Member* best = nullptr;
            int bestCost = (std::numeric_limits<int>::max)();
            for (const auto& member : members)
            {
                if (assignments.count(member.entity))
                    continue;
                const auto delta = member.start - slot;
                const int cost = delta.x * delta.x + delta.y * delta.y;
                if (!best || cost < bestCost || (cost == bestCost && member.entity < best->entity))
                {
                    best = &member;
                    bestCost = cost;
                }
            }
            assignments.emplace(best->entity, slot);
        }
        for (const auto& member : members)
        {
            finish(member.entity, PathResult::Found);
            auto& agent = world.getComponent<AIAgent>(member.entity)->m_navigation;
            agent.goal = assignments.at(member.entity);
            groupPath(id, member.start, *agent.goal, agent.path);
            const auto* transform = world.getComponent<Transform>(member.entity);
            const glm::vec2 position(transform->position.x, transform->position.z);
            if (glm::length(position - glm::vec2(member.start)) > 0.0001f)
                agent.reservedCell = member.start;
            ++m_stats.sharedPaths;
        }
    }
    group.preserveSlots = true;
}

bool AISystem::cellAvailable(const FrameAgent& entry, glm::ivec2 cell, const std::vector<FrameAgent>& agents) const
{
    if (!contains(cell) || m_blocked[index(cell)])
        return false;
    for (const auto& other : agents)
    {
        if (other.entity == entry.entity)
            continue;
        const auto& navigation = other.component.navigation();
        const auto occupied = locate(other.transform.position);
        if ((occupied && *occupied == cell) || (navigation.reservedCell && *navigation.reservedCell == cell))
            return false;
    }
    return true;
}

bool AISystem::segmentAvailable(const FrameAgent& entry, glm::vec2 start, glm::vec2 end,
    const std::vector<FrameAgent>& agents) const
{
    const glm::vec2 delta = end - start;
    const float lengthSquared = glm::dot(delta, delta);
    for (const auto& other : agents)
    {
        if (other.entity == entry.entity || (!entry.component.navigation().group && !other.component.navigation().group))
            continue;
        const glm::vec2 position(other.transform.position.x, other.transform.position.z);
        const float time = lengthSquared > 0.0f ? glm::clamp(glm::dot(position - start, delta) / lengthSquared, 0.0f, 1.0f) : 0.0f;
        const glm::vec2 nearest = start + delta * time - position;
        const float radius = entry.component.radius + other.component.radius;
        if (glm::dot(nearest, nearest) + 0.00001f < radius * radius)
            return false;
    }
    const int steps = std::max(1, static_cast<int>(std::ceil(glm::length(delta) * 4.0f)));
    for (int step = 0; step <= steps; ++step)
    {
        const glm::vec2 position = start + delta * (static_cast<float>(step) / steps);
        const auto cell = locate({position.x, 0.0f, position.y});
        if (!cell || m_blocked[index(*cell)])
            return false;
    }
    return true;
}

bool AISystem::detour(const FrameAgent& entry, const std::vector<FrameAgent>& agents)
{
    auto& agent = entry.component.m_navigation;
    const auto start = locate(entry.transform.position);
    if (!start || !agent.goal || !contains(*agent.goal) || m_remainingSearchBudget == 0)
        return false;
    --m_remainingSearchBudget;
    ++m_stats.groupDetours;
    std::vector<bool> blocked = m_blocked;
    for (const auto& other : agents)
    {
        if (other.entity == entry.entity)
            continue;
        if (const auto cell = locate(other.transform.position))
            blocked[index(*cell)] = true;
        if (const auto cell = other.component.navigation().reservedCell; cell && contains(*cell))
            blocked[index(*cell)] = true;
    }
    const int source = index(*start);
    const int target = index(*agent.goal);
    blocked[source] = false;
    std::vector<int> parent(m_blocked.size(), -1);
    std::vector<int> frontier{source};
    parent[source] = source;
    for (size_t head = 0; head < frontier.size() && parent[target] < 0; ++head)
        for (const auto direction : directions)
        {
            const auto next = cellAt(frontier[head]) + direction;
            if (!contains(next))
                continue;
            const int nextIndex = index(next);
            if (blocked[nextIndex] || parent[nextIndex] >= 0)
                continue;
            parent[nextIndex] = frontier[head];
            frontier.push_back(nextIndex);
        }
    if (parent[target] >= 0)
    {
        agent.path.clear();
        for (int current = target; current != source; current = parent[current])
            agent.path.push_front(cellAt(current));
        agent.yielding = false;
        agent.blockedSeconds = 0.0f;
        return !agent.path.empty();
    }
    std::vector<EntityId> parked(m_blocked.size(), INVALID_ENTITY);
    for (const auto& other : agents)
    {
        const auto& navigation = other.component.navigation();
        const auto cell = locate(other.transform.position);
        if (other.entity != entry.entity && navigation.group == agent.group && navigation.state == State::Arrived
            && cell && navigation.goal == cell)
            parked[index(*cell)] = other.entity;
    }
    if (!blocked[target])
    {
        std::vector<int> shifts(m_blocked.size(), -1);
        std::vector<int> holes{target};
        shifts[target] = target;
        int accessible = -1;
        for (size_t head = 0; head < holes.size() && accessible < 0; ++head)
        {
            const int current = holes[head];
            for (const auto direction : directions)
            {
                const auto next = cellAt(current) + direction;
                if (!contains(next))
                    continue;
                const int nextIndex = index(next);
                if (parked[current] && parent[nextIndex] >= 0)
                {
                    accessible = current;
                    break;
                }
                if (parked[nextIndex] && shifts[nextIndex] < 0)
                {
                    shifts[nextIndex] = current;
                    holes.push_back(nextIndex);
                }
            }
        }
        if (accessible >= 0)
        {
            for (int current = accessible; current != target; current = shifts[current])
                for (const auto& other : agents)
                    if (other.entity == parked[current])
                    {
                        auto& navigation = other.component.m_navigation;
                        navigation.goal = cellAt(shifts[current]);
                        navigation.path = {cellAt(current), *navigation.goal};
                        navigation.state = State::Moving;
                        navigation.pendingMovementSeconds = 0.0f;
                        navigation.reservedCell.reset();
                        navigation.blockedSeconds = 0.0f;
                        navigation.wake = true;
                        break;
                    }
            agent.goal = cellAt(accessible);
            groupPath(agent.group, *start, *agent.goal, agent.path);
            agent.blockedSeconds = 0.0f;
            return !agent.path.empty();
        }
    }
    if (agent.blockedSeconds < 0.75f)
        return false;
    bool shouldYield = false;
    for (const auto& other : agents)
    {
        if (other.entity == entry.entity || other.entity > entry.entity)
            continue;
        const auto& navigation = other.component.navigation();
        if (navigation.group && navigation.state == State::Moving && !navigation.path.empty()
            && navigation.path.front() == *start)
            shouldYield = true;
    }
    if (!shouldYield)
        return false;
    for (size_t i = 0; i < directions.size(); ++i)
    {
        const auto next = *start + directions[(i + entry.entity) % directions.size()];
        if (!cellAvailable(entry, next, agents))
            continue;
        agent.path = {next};
        agent.yielding = true;
        agent.blockedSeconds = 0.0f;
        return true;
    }
    return false;
}
