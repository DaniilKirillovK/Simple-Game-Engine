#pragma once

#include "Entity.h"
#include "ISystem.h"

#include <string>
#include <utility>
#include <vector>

class AISystem;

class EvacuationDemo final : public ISystem
{
public:
    void start(World& world);
    void update(World& world, float deltaTime) override;
    void setEnabled(bool enabled) override;
    bool consumeRestartRequest() { return std::exchange(m_restartRequested, false); }
    const std::vector<std::string>& hud() const { return m_hud; }

private:
    void selectDestination(World& world, AISystem& ai, int destination);
    void refreshHud(World& world, const AISystem& ai);

    bool m_ready = false;
    bool m_restartRequested = false;
    int m_destination = 0;
    uint64_t m_group = 0;
    EntityId m_gate = INVALID_ENTITY;
    float m_refreshDelay = 0.0f;
    std::vector<EntityId> m_agents;
    std::vector<EntityId> m_obstacles;
    std::vector<std::string> m_hud;
    std::string m_notice;
    std::string m_lastFailure;
};
