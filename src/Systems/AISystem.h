#pragma once

#include "Components/AIAgent.h"
#include "Entity.h"
#include "ISystem.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <unordered_set>
#include <vector>

class Transform;
class IRenderAdapter;

class AISystem final : public ISystem
{
public:
    using State = AIAgent::State;
    using PathResult = AIAgent::PathResult;
    using LodLevel = AIAgent::LodLevel;

    // Общие радиусы и частоты для всех агентов мира сохраняются между запусками Play.
    struct LodSettings
    {
        bool enabled = true;
        float nearRadius = 18.0f;
        float mediumRadius = 23.0f;
        float mediumHz = 15.0f;
        float farHz = 5.0f;
    };

    // Processing order for queued navigation requests. Lower value = earlier.
    enum class RequestPriority : uint8_t
    {
        Blocked = 0, // the agent's route or start cell became blocked — it is stuck
        Goal = 1,    // explicit goal change from gameplay code
        Normal = 2,  // teleport re-request, retry after the goal opened, initial fill
        Count = 3
    };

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
        std::array<unsigned, static_cast<size_t>(RequestPriority::Count)> searchesByPriority{};
        size_t agents = 0;
        std::array<unsigned, static_cast<size_t>(LodLevel::Count)> lodAgents{};
        size_t agentTicks = 0;
        size_t pending = 0;
        uint64_t cancelled = 0;    // queued requests removed as stale before processing
        uint64_t staleSkipped = 0; // entries invalid at processing time (defense in depth)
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
    void addAgent(World& world, EntityId entity, float speed,
        AIAgent::Behaviour behaviour = AIAgent::Behaviour::Manual);
    void removeAgent(World& world, EntityId entity);
    void addObstacle(World& world, EntityId entity);
    void removeObstacle(EntityId entity);
    bool tryMoveObstacle(World& world, EntityId entity, glm::vec3 position) const;
    bool setGoal(World& world, EntityId entity, glm::ivec2 goal);
    void clearGoal(World& world, EntityId entity);
    void setBudgetEnabled(bool enabled);
    const LodSettings& lodSettings() const { return m_lodSettings; }
    void setLodSettings(const LodSettings& settings);
    void resetMeasurements();
    const Stats& stats() const { return m_stats; }
    std::optional<State> agentState(World& world, EntityId entity) const;
    static const char* stateName(State state);
    static const char* resultName(PathResult result);
    static const char* priorityName(RequestPriority priority);

    // Draws the toggleable debug layers. Called from the render phase AFTER the
    // scene mesh pass so that depth testing keeps the overlay correctly
    // occluded by world geometry (lines drawn during update get painted over).
    void debugDraw(World& world);

    DebugLayers& debugLayers() { return m_debugLayers; }
    const DebugLayers& debugLayers() const { return m_debugLayers; }

private:
    // Передаём компоненты из perceive в act, чтобы не искать их повторно в этом кадре.
    struct FrameAgent
    {
        EntityId entity;
        AIAgent& component;
        Transform& transform;
        bool tickDue;
    };
    bool perceive(World& world, std::vector<FrameAgent>& agents, float deltaTime);
    void decide(World& world);
    void act(const std::vector<FrameAgent>& agents, float deltaTime);
    void cancelRequest(EntityId entity);
    void request(EntityId entity, AIAgent::Navigation& agent, RequestPriority priority,
        bool keepCurrentLeg = false);
    PathResult search(glm::ivec2 start, glm::ivec2 goal, std::deque<glm::ivec2>& path) const;
    void rasterize(const Transform& transform, glm::vec3 position, std::vector<bool>& blocked) const;
    bool contains(glm::ivec2 cell) const;
    int index(glm::ivec2 cell) const;
    glm::ivec2 cellAt(int index) const;
    std::optional<glm::ivec2> locate(glm::vec3 position) const;

    // One queued path search. `version` must equal Navigation::requestVersion to
    // be processed; otherwise the request was superseded and is cancelled.
    struct Request
    {
        EntityId entity = INVALID_ENTITY;
        uint64_t version = 0;
        RequestPriority priority = RequestPriority::Normal;
        uint64_t sequence = 0; // global enqueue order: deterministic tie-break
    };

    bool m_enabled = false;
    LodSettings m_lodSettings;
    double m_lodTime = 0.0;
    glm::ivec2 m_minimum{-15, -11};
    glm::ivec2 m_maximum{15, 11};
    float m_clearance = 0.28f;
    std::unordered_set<EntityId> m_obstacles;
    std::vector<Request> m_pending;
    uint64_t m_sequence = 0;
    std::vector<bool> m_blocked;
    EntityId m_invalidObstacle = INVALID_ENTITY;
    IRenderAdapter* m_renderer = nullptr;
    DebugLayers m_debugLayers;
    Stats m_stats;
};
