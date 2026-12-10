#pragma once

#include "Component.h"

#include <glm/glm.hpp>
#include <cmath>
#include <cstdint>
#include <deque>
#include <optional>

class AISystem;

class AIAgent : public Component
{

public:
    enum class Behaviour 
    { 
        Manual, 
        Evacuation 
    };

    enum class State 
    {
        Hold,
        Waiting, 
        Moving, 
        Arrived, 
        Failed, 
        Count 
    };

    enum class PathResult 
    { 
        Found, 
        InvalidStart, 
        InvalidGoal, 
        BlockedGoal, 
        Unreachable, 
        Count 
    };

    enum class LodLevel { Near, Medium, Far, Count };

    struct Navigation
    {
        State state = State::Hold;
        std::optional<glm::ivec2> goal;
        std::deque<glm::ivec2> path;
        std::optional<PathResult> lastResult;
        std::optional<glm::vec2> lastPosition;
        LodLevel lod = LodLevel::Near;
        // Копим время между тиками, чтобы дальний агент сохранял скорость движения.
        float pendingMovementSeconds = 0.0f;
        // Разрешает шаг вне расписания LOD при изменении маршрута.
        bool wake = true;
        // Monotonic version of the newest navigation request: queue entries
        // carrying an older version are stale and get cancelled.
        uint64_t requestVersion = 0;
    };

    AIAgent() = default;
    explicit AIAgent(float movementSpeed) : speed(movementSpeed) {}

    bool hasValidSpeed() const { return std::isfinite(speed) && speed > 0.0f; }
    const Navigation& navigation() const { return m_navigation; }

    float speed = 3.0f;
    Behaviour behaviour = Behaviour::Manual;

private:
    friend class AISystem;
    Navigation m_navigation;
};
