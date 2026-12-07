#pragma once

#include "Components/AIAgent.h"
#include "Entity.h"
#include "ISystem.h"

#include <array>
#include <cstddef>
#include <unordered_set>
#include <vector>

class Transform;
class IRenderAdapter;

class AISystem final : public ISystem
{
public:
    using State = AIAgent::State;
    using PathResult = AIAgent::PathResult;

    // Toggleable debug visualization layers: perception, states and paths.
    struct DebugLayers
    {
        bool navGrid = true;    // arena bounds + blocked navigation cells
        bool perception = true; // per-obstacle rasterization + agent start cells
        bool states = true;     // state markers above agents + goal cells
        bool paths = true;      // remaining route of every agent
    };

    explicit AISystem(IRenderAdapter* renderer = nullptr);

    struct Stats
    {
        std::array<unsigned, static_cast<size_t>(State::Count)> states{};
        std::array<unsigned, static_cast<size_t>(PathResult::Count)> results{};
        size_t agents = 0;
        size_t pending = 0;
        size_t firstProcessed = 0;
        size_t firstQueued = 0;
        float firstSearchMs = 0.0f;
        float updateMs = 0.0f;
        float peakMs = 0.0f;
        bool budgetEnabled = true;
        size_t pathsPerFrame = 4;
    };

    void setEnabled(bool enabled) override;
    void stop(World& world);
    void update(World& world, float deltaTime) override;

    // The grid describes flat XZ navigation for root entities.
    void configure(glm::ivec2 minimum, glm::ivec2 maximum, float clearance, size_t pathsPerFrame);
    void addAgent(World& world, EntityId entity, float speed);
    void removeAgent(World& world, EntityId entity);
    void addObstacle(World& world, EntityId entity);
    void removeObstacle(EntityId entity);
    bool tryMoveObstacle(World& world, EntityId entity, glm::vec3 position) const;
    bool setGoal(World& world, EntityId entity, glm::ivec2 goal);
    void clearGoal(World& world, EntityId entity);
    void setBudgetEnabled(bool enabled);
    void resetMeasurements();
    const Stats& stats() const { return m_stats; }
    std::optional<State> agentState(World& world, EntityId entity) const;
    static const char* stateName(State state);
    static const char* resultName(PathResult result);

    // Draws the toggleable debug layers. Called from the render phase AFTER the
    // scene mesh pass so that depth testing keeps the overlay correctly
    // occluded by world geometry (lines drawn during update get painted over).
    void debugDraw(World& world);

    DebugLayers& debugLayers() { return m_debugLayers; }
    const DebugLayers& debugLayers() const { return m_debugLayers; }

private:
    bool perceive(World& world, std::vector<EntityId>& agents);
    void decide(World& world);
    void act(World& world, const std::vector<EntityId>& agents, float deltaTime);
    void cancelRequest(EntityId entity);
    void request(EntityId entity, AIAgent::Navigation& agent, bool keepCurrentLeg = false);
    PathResult search(glm::ivec2 start, glm::ivec2 goal, std::deque<glm::ivec2>& path) const;
    void rasterize(const Transform& transform, glm::vec3 position, std::vector<bool>& blocked) const;
    bool contains(glm::ivec2 cell) const;
    int index(glm::ivec2 cell) const;
    glm::ivec2 cellAt(int index) const;
    std::optional<glm::ivec2> locate(glm::vec3 position) const;

    bool m_enabled = false;
    glm::ivec2 m_minimum{-15, -11};
    glm::ivec2 m_maximum{15, 11};
    float m_clearance = 0.28f;
    std::unordered_set<EntityId> m_obstacles;
    std::deque<EntityId> m_pending;
    std::unordered_set<EntityId> m_queued;
    std::vector<bool> m_blocked;
    EntityId m_invalidObstacle = INVALID_ENTITY;
    IRenderAdapter* m_renderer = nullptr;
    DebugLayers m_debugLayers;
    Stats m_stats;
};
