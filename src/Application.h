#pragma once

#include <chrono>
#include <memory>
#include <thread>
#include "Logger.h"
#include "IGameState.h"
#include "InputHandler.h"
#include "IRenderAdapter.h"
#include "JobSystem/JobSystem.h"
#include "World.h"

class Application
{
public:
    Application();
    ~Application();
    bool initialize(int width, int height, bool vulkan, bool verify);
    void run();
    int runReleaseTest();
    void shutdown();

private:
    void bindActions();
    void handleEvents();
    void update(float deltaTime);
    void render();
    void changeState(std::unique_ptr<IGameState> newState);

    std::unique_ptr<IRenderAdapter> renderer;
    std::unique_ptr<IGameState> currentState;
    bool running = false;
    std::chrono::high_resolution_clock::time_point lastTime;
};
