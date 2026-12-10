#pragma once
#include "IRenderAdapter.h"
#define GLFW_INCLUDE_NONE
#include <unordered_map>
class GpuRenderer;
#include <GLFW/glfw3.h>
#include <iostream>
#include <mutex>
#include <glm/glm.hpp>
#include "libs/imgui/imgui.h"
#include "Entity.h"
#include "Components/Script.h"
#include "ComponentPool.h"
#include "Logger.h"
#include "Scripting/ScriptConsole.h"
#include <Utils/Assets/AssetsUtils.h>

class Transform;
class Hierarchy;
class Texture;
struct Mesh;

struct DebugVertex
{
    glm::vec3 position;
    glm::vec4 color;
};

struct ShaderProgram;

class NvrhiRenderAdapter : public IRenderAdapter
{
public:
    explicit NvrhiRenderAdapter(bool vulkan, bool verify);
    void runFrames(const std::function<void()>& frame) override;
    virtual ~NvrhiRenderAdapter();

    virtual bool initialize(int width, int height) override;
    virtual void render(World* world) override;
    virtual void shutdown() override;
    virtual bool shouldClose() const override;
    virtual void clearEvents() override;

    // Headless mode for the automated render test: no window, no ImGui, manual frames.
    bool initializeHeadless(int width, int height);
    void runFramesHeadless(const std::function<void()>& frame, uint32_t frameCount);
    bool readSceneToMemory(std::vector<uint8_t>& rgb, uint32_t& width, uint32_t& height);
    bool isHeadless() const { return m_headless; }

    virtual std::vector<KeyEvent> getKeyEvents() override { return keyEvents; }
    virtual std::vector<MouseButtonEvent> getMouseButtonEvents() override { return mouseButtonEvents; }
    virtual std::vector<MouseMoveEvent> getMouseMoveEvents() override { return mouseMoveEvents; }
    virtual std::vector<MouseScrollEvent> getMouseScrollEvents() override { return mouseScrollEvents; }

    virtual unsigned int compileShaderSource(const std::string& source, ShaderType type) override;

    virtual void initImGui() override;
    virtual void beginImGuiFrame() override;
    virtual void endImGuiFrame() override;
    virtual void shutdownImGui() override;

    virtual void setSelectedEntity(EntityId entity) override { m_selectedEntity = entity; };
    virtual void setPrefabLibrary(PrefabLibrary* library) override { m_prefabLibrary = library; }

    // Callbacks
    virtual void setOnToggleDebugCallback(std::function<void(bool)> callback) override { m_onToggleDebugCallback = callback; }
    virtual void setOnPlayCallback(std::function<void()> callback) { m_onPlayCallback = callback; }
    virtual void setOnStopCallback(std::function<void()> callback) { m_onStopCallback = callback; }

    virtual void setOnCreateCubeCallback(std::function<void()> callback) override { m_onCreateCubeCallback = callback; }
    virtual void setOnCreateSphereCallback(std::function<void()> callback) override { m_onCreateSphereCallback = callback; }
    virtual void setOnCreateEmptyCallback(std::function<void()> callback) override { m_onCreateEmptyCallback = callback; }
    virtual void setOnCreateFromAssetCallback(std::function<void(std::shared_ptr<Mesh>, const std::string&)> callback) override { m_onCreateFromAssetCallback = callback; }

private:
    static void keyCallback(GLFWwindow* window, int key, int scancode, int action, int mods);
    static void mouseButtonCallback(GLFWwindow* window, int button, int action, int mods);
    static void cursorPosCallback(GLFWwindow* window, double xpos, double ypos);
    static void scrollCallback(GLFWwindow* window, double xoffset, double yoffset);

    static void framebufferSizeCallback(GLFWwindow* window, int width, int height);

    virtual void onKey(int key, int action) override;
    virtual void onMouseButton(int button, int action) override;
    virtual void onMouseMove(double x, double y) override;
    virtual void onMouseScroll(double xoffset, double yoffset) override;

    virtual uint32_t createTexture(const TextureData& data) override;
    virtual void destroyTexture(uint32_t handle) override;

    virtual void setModelMatrix(const float* matrix) override;
    virtual void setViewMatrix(const float* matrix) override;
    virtual void setProjectionMatrix(const float* matrix) override;
    virtual void setNormalMatrix(const float* matrix) override;
    virtual float getAspectRatio() override;

    virtual void setShaderProgram(const ShaderProgram* shaderProgram) override;
    virtual void setMaterial(const Material* material) override;
    virtual void setLights(const std::vector<Light*>& lights) override;

    virtual void beginDebugDraw() override;
    virtual void endDebugDraw() override;
    virtual void drawDebugLine(const glm::vec3& start, const glm::vec3& end, const glm::vec4& color) override;
    virtual void drawDebugAABB(const glm::vec3& min, const glm::vec3& max, const glm::vec4& color) override;
    virtual void drawDebugSphere(const glm::vec3& center, float radius, const glm::vec4& color, int segments = 16) override;

    void withSceneMeshPass(const std::function<void()>& draw) override;
    virtual void drawMesh(const Mesh* mesh) override;

    virtual void drawMeshInstanced(const Mesh* mesh, const std::vector<InstanceData>& instances, bool indirect) override;
    virtual void setInstancingEnabled(bool enabled) override;
    virtual void setIndirectDrawEnabled(bool enabled) override;
    virtual bool isInstancingEnabled() const override { return m_instancingEnabled; }
    virtual bool isIndirectDrawEnabled() const override { return m_indirectDrawEnabled; }
    virtual RenderStats getRenderStats() const override;
    virtual bool loadScene(const std::string& path) override;
    virtual void setScenePath(const std::string& path) override { m_currentScenePath = path; }

    virtual void loadAssetIcons() override;

    // Callbacks
    std::function<void(bool)> m_onToggleDebugCallback;
    std::function<void()> m_onPlayCallback;
    std::function<void()> m_onStopCallback;

    std::function<void()> m_onCreateCubeCallback;
    std::function<void()> m_onCreateSphereCallback;
    std::function<void()> m_onCreateEmptyCallback;
    std::function<void(std::shared_ptr<Mesh>, const std::string&)> m_onCreateFromAssetCallback;

    void renderUI();
    void renderUIViewport();
    void selectEntityAt(ImVec2 imagePos, ImVec2 imageSize);
    void applyCursorLock();
    void drawCrosshair(ImVec2 imagePos, ImVec2 imageSize);
    void drawScreenFlash(const glm::vec3& color, float alpha, ImVec2 imagePos, ImVec2 imageSize);
    void drawCenterMessage(const std::string& message, ImVec2 imagePos, ImVec2 imageSize);
    bool m_cursorLockApplied = false;
    bool m_stopRequested = false;
    void renderSceneHierarchy();
    void renderInspector();
    void renderStatistics();
    void renderAiDebug();
    void renderTransformEditor(Transform& transform);
    void renderToolbar(ImVec2 position, ImVec2 size);
    static constexpr float TOOLBAR_OFFSET = 20.0f;
    static constexpr float TOOLBAR_HEIGHT = 40.0f;
    void renderLogPanel();
    void renderScriptConsole();
    static int scriptConsoleInputCallback(ImGuiInputTextCallbackData* data);
    void renderAssetBrowser();

    void renderMainMenuBar();
    void renderAboutWindow();
    void renderSaveSceneAsPanel();
    void renderLoadScenePanel();

    static void SizeCallback(ImGuiSizeCallbackData* data);

    void addLogEntry(LogLevel level, const std::string& message);

    void renderHierarchyNode(ComponentPool<Hierarchy>& hierarchies, ComponentPool<Transform>& transforms, EntityId entity, int depth);

    // Entity deletion: requested from the UI, applied after all panels are drawn
    bool canDeleteEntity(EntityId entity) const;
    void requestDeleteEntity(EntityId entity);
    void applyPendingDelete();
    EntityId m_pendingDeleteEntity = INVALID_ENTITY;

    void onFramebufferResize(int width, int height);
    void flushDebugDraw();
    std::unique_ptr<GpuRenderer> gpu;

    // Scene
    void setCurrentScenePath(const std::string& path) { m_currentScenePath = path; }
    const std::string& getCurrentScenePath() const { return m_currentScenePath; }
    void saveCurrentScene();
    void loadLastScene();
    void setAutoSaveEnabled(bool enabled) { m_autoSaveEnabled = enabled; }
    std::string m_currentScenePath = "assets\\scenes\\lava_platformer.json";
    bool m_autoSaveEnabled = true;

    // Asset Browser
    void assetBrowserNavigateUp();

    // Prefabs
    void renderPrefabPanel();
    PrefabLibrary* m_prefabLibrary = nullptr;
    std::vector<std::string> m_prefabNames;
    bool m_prefabListDirty = true;
    char m_prefabSaveName[128] = "";
    EntityId m_prefabSaveNameEntity = INVALID_ENTITY;

    // Template opened for field editing in the Prefabs panel
    void renderPrefabFieldsEditor();
    std::string m_editedPrefab;
    Script m_editedPrefabScript;
    bool m_editedPrefabDirty = false;

    World* m_world;
    bool m_headless = false;
    bool m_isPlaying = false;

    // Panels
    bool m_showHierarchy = true;
    bool m_showInspector = true;
    bool m_showStatistics = true;
    bool m_showViewport = true;
    bool m_showLogPanel = true;
    bool m_showScriptConsole = true;
    bool m_showAbout = false;
    bool m_showAssetBrowser = true;
    bool m_showPrefabs = true;

    bool m_showLoadScenePanel = false;
    bool m_showSaveAsScenePanel = false;

    // Key Events
    std::vector<KeyEvent> keyEvents;
    std::vector<MouseButtonEvent> mouseButtonEvents;
    std::vector<MouseMoveEvent> mouseMoveEvents;
    std::vector<MouseScrollEvent> mouseScrollEvents;

    glm::mat4 currentModelMatrix = glm::mat4(1.0f);
    glm::mat4 currentViewMatrix = glm::mat4(1.0f);
    glm::mat4 currentProjectionMatrix = glm::mat4(1.0f);
    glm::mat4 currentNormalMatrix = glm::mat4(1.0f);

    const Material* currentMaterial = nullptr;
    std::vector<Light*> currentLights;

    // ShaderLoader & buffers
    const ShaderProgram* m_shaderProgram;

    GLFWwindow* m_window;
    int m_width;
    int m_height;

    int m_fpsCounter = 0;
    float m_fpsAccumulator = 0.0f;
    int m_currentFPS = 0;

    EntityId m_selectedEntity = -1;

    // Instancing / indirect draw feature switches
    bool m_instancingEnabled = true;
    bool m_indirectDrawEnabled = true;

    // Verify mode (--verify) and its two-pass equivalence check
    bool m_verify = false;
    bool m_verifySinglePass = false;

    // Debug/testing hook: console commands from ENGINE_CONSOLE_CMD, one per frame.
    std::vector<std::string> m_pendingConsoleCommands;

    int m_gizmoOperation = 0;
    bool m_gizmoLocalSpace = false;

    // Debug
    bool m_showDebugColliders = true;
    bool m_showAiDebug = false;
    std::vector<DebugVertex> m_debugVertices;

    // Log
    std::vector<LogEntry> m_logEntries;
    std::mutex m_logMutex;
    int m_maxLogEntries = 2000;
    bool m_autoScrollLogs = true;

    ScriptConsole m_scriptConsole;
    char m_scriptConsoleInput[1024] = "";
    int m_scriptConsoleHistoryPos = -1;
    bool m_scriptConsoleScrollToBottom = false;
    bool m_scriptConsoleFocused = false;
    int m_scriptConsoleFocusChange = 0;
    bool m_consoleToggleRequested = false;
    bool m_relockCursorAfterConsole = false;
    void toggleScriptConsoleFocus();
    bool m_showInfo = true;
    bool m_showWarning = true;
    bool m_showError = true;
    bool m_showResourceManager = true;

    // AssetBrowser
    std::vector<AssetInfo> m_currentDirectoryContent;
    std::string m_currentDirectory = "assets";
    std::string m_currentAssetPath = "";
    ImTextureID m_folderIcon = nullptr;
    ImTextureID m_modelIcon = nullptr;
    ImTextureID m_sceneIcon = nullptr;
    std::shared_ptr<Mesh> m_selectedMesh;
    Texture* m_selectedTexture = nullptr;

    ImVec2 m_sceneImageSize{};
    ImVec2 m_viewportSize = ImVec2(0, 0);
    bool m_viewportHovered = false;

    static constexpr unsigned int DEFAULT_WIDTH = 1920;
    static constexpr unsigned int DEFAULT_HEIGHT = 1080;
};
