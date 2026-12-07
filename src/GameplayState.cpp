#include "GameplayState.h"
#include "Logger.h"
#include "IRenderAdapter.h"

#include "Systems/RenderSystem.h"
#include "Systems/MovementSystem.h"
#include "Systems/CameraSystem.h"
#include "Systems/PhysicsSystem.h"
#include "Systems/TransformSystem.h"
#include "Systems/ScriptSystem.h"
#include "Systems/AISystem.h"
#include "Gameplay/EvacuationDemo.h"
#include "InputHandler.h"

#include <filesystem>
#include <cstdlib>
#include "Utils/Serialization/SceneSerializer.h"
#include "Resources/ResourceManager.h"
#include "MeshFactory.h"
#include "Components/MeshRenderer.h"

#include "JobSystem/JobSystem.h"

#include "tracy/Tracy.hpp"

GameplayState::GameplayState(IRenderAdapter& renderer, bool verify)
: m_renderer(renderer),
  m_verify(verify),
  m_prefabs(std::make_unique<PrefabLibrary>(renderer))
{
    setupEditorCallbacks();
}

void GameplayState::onEnter()
{
    ZoneScopedN("GameplayState::onEnter");

    m_world = new World();

    m_world->addSystem(std::make_unique<PhysicsSystem>(&m_renderer));
    m_world->addSystem(std::make_unique<CameraSystem>());
    m_world->addSystem(std::make_unique<MovementSystem>());
    m_world->addSystem(std::make_unique<ScriptSystem>(
        [this](const std::string& primitive, const glm::vec3& position) {
            return spawnPrimitive(primitive, position);
        },
        [this](const std::string& prefab, const glm::vec3& position, const nlohmann::json& fieldOverrides) {
            return m_prefabs->instantiate(*m_world, prefab, position, fieldOverrides);
        }));
    m_world->addSystem(std::make_unique<EvacuationDemo>());
    m_world->addSystem(std::make_unique<AISystem>(&m_renderer));
    m_world->addSystem(std::make_unique<TransformSystem>());
    // The instancing equivalence check uses the original per-object submission order.
    m_world->addSystem(std::make_unique<RenderSystem>(&m_renderer, !m_verify));

    if (m_verify)
    {
        // Verification renders the scene twice (batching on/off) and compares the
        // frames pixel for pixel: time-based animation must not run.
        if (MovementSystem* movement = m_world->getSystem<MovementSystem>())
        {
            movement->setEnabled(false);
        }
        if (ScriptSystem* scripts = m_world->getSystem<ScriptSystem>())
        {
            scripts->setEnabled(false);
        }
        if (PhysicsSystem* physics = m_world->getSystem<PhysicsSystem>())
        {
            physics->setEnabled(false);
        }
    }

	setupTestScene();

	LOG_INFO("Enter Gameplay State");
}

void GameplayState::onExit()
{
    if (m_playModeActive)
    {
        exitPlayMode();
        return;
    }

    if (ScriptSystem* scriptSystem = m_world->getSystem<ScriptSystem>())
    {
        scriptSystem->stop();
    }
}

void GameplayState::update(float deltaTime)
{
    ZoneScoped;

    ScriptSystem* scriptSystem = m_world->getSystem<ScriptSystem>();
    const bool scriptRestart = scriptSystem && scriptSystem->consumeRestartRequest();
    const bool evacuationRestart = m_world->getSystem<EvacuationDemo>()->consumeRestartRequest();
    if (m_playModeActive && (scriptRestart || evacuationRestart))
    {
        LOG_INFO("Gameplay restart requested");
        exitPlayMode();
        enterPlayMode();
    }

    m_world->update(deltaTime);
}

void GameplayState::render()
{
    m_renderer.render(m_world);
}

void GameplayState::setupEditorCallbacks()
{
    m_renderer.setOnPlayCallback([this]() {
        enterPlayMode();
        });

    m_renderer.setOnStopCallback([this]() {
        exitPlayMode();
        });

    m_renderer.setOnCreateEmptyCallback([this]() {
        createEmptyEntity();
        });

    m_renderer.setOnCreateCubeCallback([this]() {
        createCubeEntity();
        });

    m_renderer.setOnCreateSphereCallback([this]() {
        createSphereEntity();
        });

    m_renderer.setOnCreateFromAssetCallback([this](std::shared_ptr<Mesh> mesh, const std::string& path) {
        createFromAsset(mesh, path);
        });

    m_renderer.setPrefabLibrary(m_prefabs.get());
}

void GameplayState::enterPlayMode()
{
    LOG_INFO("Entering PLAY mode");

    saveSceneState();

    if (PhysicsSystem* physicsSystem = m_world->getSystem<PhysicsSystem>())
    {
        physicsSystem->setEnabled(true);
    }

    m_playModeActive = true;
    m_world->getSystem<AISystem>()->setEnabled(true);
    m_world->getSystem<EvacuationDemo>()->start(*m_world);

    if (ScriptSystem* scriptSystem = m_world->getSystem<ScriptSystem>())
    {
        scriptSystem->start(*m_world);
    }
}

void GameplayState::exitPlayMode()
{
    LOG_INFO("Exiting PLAY mode, restoring scene state");

    if (ScriptSystem* scriptSystem = m_world->getSystem<ScriptSystem>())
    {
        scriptSystem->stop();
    }

    m_world->getSystem<EvacuationDemo>()->setEnabled(false);
    m_world->getSystem<AISystem>()->stop(*m_world);

    if (PhysicsSystem* physicsSystem = m_world->getSystem<PhysicsSystem>())
    {
        physicsSystem->setEnabled(false);
    }

    if (CameraSystem* cameraSystem = m_world->getSystem<CameraSystem>())
    {
        cameraSystem->setEnabled(true);
    }

    InputHandler::getInstance().setCursorLocked(false);

    m_playModeActive = false;
    restoreSceneState();
}

void GameplayState::setupTestScene()
{
    std::string scenePath = "assets\\scenes\\lava_platformer.json";
    const bool overridden = std::getenv("ENGINE_SCENE") != nullptr;

    // Test hook: run a different scene without touching the editor defaults.
    if (overridden)
    {
        scenePath = std::getenv("ENGINE_SCENE");
    }

    // Log the exact scene file being used: an ENGINE_SCENE left over from a previous
    // command silently substitutes the scene, so it must be visible in every log.
    LOG_INFO("setupTestScene: scene path = " + scenePath + (overridden ? " (ENGINE_SCENE override)" : " (default)"));

    if (std::filesystem::exists(scenePath)) 
    {
        // Track the loaded path in the renderer so the editor autosave writes back
        // to this file instead of clobbering the default scene.
        m_renderer.setScenePath(scenePath);

        if (SceneSerializer::loadScene(m_renderer, *m_world, scenePath))
        {
            LOG_INFO("Scene loaded successfully from: " + scenePath);
        }
    }
    else
    {
        LOG_WARNING("setupTestScene: scene file not found: " + scenePath);
    }

    LOG_INFO("3D scene setup complete");
}

void GameplayState::saveSceneState()
{
    m_savedScenePath = "assets\\scenes\\temp_save.json";
    SceneSerializer::saveScene(*m_world, m_savedScenePath);
    LOG_INFO("Scene state saved");
}

void GameplayState::restoreSceneState()
{
    if (std::filesystem::exists(m_savedScenePath))
    {
        m_world->clear();
        SceneSerializer::loadScene(m_renderer, *m_world, m_savedScenePath);
        LOG_INFO("Scene state restored");
    }
}

void GameplayState::createEmptyEntity()
{
    EntityId newEntity = m_world->createEntity();
    m_world->getComponentPool<Transform>().addComponent(newEntity, Transform{});
    m_world->getComponentPool<Tag>().addComponent(newEntity, Tag{ "Empty" });
    m_renderer.setSelectedEntity(newEntity);
    LOG_INFO("Created empty entity: " + std::to_string(newEntity));
}

void GameplayState::createCubeEntity()
{
    EntityId e = createMeshEntity(MeshFactory::createCube(), "Cube",
        glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), true);
    if (e != INVALID_ENTITY) m_renderer.setSelectedEntity(e);
}

void GameplayState::createSphereEntity()
{
    EntityId e = createMeshEntity(MeshFactory::createSphere(0.5f, 36, 18), "Sphere",
        glm::vec4(0.8f, 0.6f, 0.2f, 1.0f), true);
    if (e != INVALID_ENTITY) m_renderer.setSelectedEntity(e);
}

void GameplayState::createFromAsset(std::shared_ptr<Mesh> mesh, const std::string& path)
{
    if (!mesh) return;
    std::string name = std::filesystem::path(path).stem().string();
    EntityId e = createMeshEntity(mesh, name, glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), false);
    if (e != INVALID_ENTITY) m_renderer.setSelectedEntity(e);
}

EntityId GameplayState::createMeshEntity(std::shared_ptr<Mesh> mesh, const std::string& tagName, const glm::vec4& color, bool withPhysics)
{
    if (!mesh) return INVALID_ENTITY;

    auto vertShader = RESOURCE_MANAGER.load<Shader>("Shaders/Default.vert");
    auto fragShader = RESOURCE_MANAGER.load<Shader>("Shaders/Default.frag");

    if (!vertShader || !fragShader) return INVALID_ENTITY;

    auto material = std::make_shared<Material>(
        color,
        vertShader->get(),
        fragShader->get()
    );

    const EntityId e = m_world->createEntity();

    auto& tPool = m_world->getComponentPool<Transform>();
    auto& mrPool = m_world->getComponentPool<MeshRenderer>();
    auto& tagPool = m_world->getComponentPool<Tag>();
    auto& rbPool = m_world->getComponentPool<Rigidbody>();
    auto& cPool = m_world->getComponentPool<Collider>();

    tPool.addComponent(e, Transform{});
    mrPool.addComponent(e, MeshRenderer{ std::move(mesh), std::move(material) });
    tagPool.addComponent(e, Tag{ tagName });

    if (withPhysics)
    {
        rbPool.addComponent(e, Rigidbody{ 1.0f, true, false });
        cPool.addComponent(e, Collider{ 0.5f });
    }

    LOG_INFO("Created entity: " + std::to_string(e) + " (" + tagName + ")");
    return e;
}

EntityId GameplayState::spawnPrimitive(const std::string& primitive, const glm::vec3& position)
{
    EntityId e = INVALID_ENTITY;
    if (primitive == "cube")
    {
        e = createMeshEntity(MeshFactory::createCube(), "Cube",
            glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), true);
    }
    else if (primitive == "sphere")
    {
        e = createMeshEntity(MeshFactory::createSphere(0.5f, 36, 18), "Sphere",
            glm::vec4(0.8f, 0.6f, 0.2f, 1.0f), true);
    }

    if (Transform* transform = m_world->getComponent<Transform>(e))
    {
        transform->position = position;
    }
    return e;
}

