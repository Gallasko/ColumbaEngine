#pragma once

#include <cmath>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#include "logger.h"

#include "ECS/system.h"
#include "2D/position.h"
#include "Input/inputcomponent.h"
#include "Input/sdlevents.h"
#include "Scene/scenemanager.h"
#include "UI/namedanchor.h"
#include "UI/utils.h"

#include "Core/editorcore.h"
#include "Core/snapping.h"
#include "2D/simple2dobject.h"
#include "Renderer/camera.h"
#include "Renderer/renderer.h"
#include "Input/input.h"
#include "Gui/entitylist.h"

#ifdef __linux__
#include <SDL2/SDL.h>
#else
#include <SDL.h>
#endif

namespace pg
{
namespace editor
{
namespace sceneview
{
    static const char* const DOM = "Scene view";
}


/** @brief Drawn through the scene camera with the scene (the selection outline, the grid, the game frame); never saved */
struct EditorWorldOverlay : public Component
{
    DEFAULT_COMPONENT_MEMBERS(EditorWorldOverlay)
};

/** @brief The game's window size, outlined in the scene view */
struct GameFrameSize { float width, height; };

/** @brief Grid settings changed (View menu) */
struct GridSettings { float step; bool snap; };

/**
 * @brief The scene view's camera: wheel zoom at the mouse, middle-drag pan, Home back to the game frame
 *
 * Scene entities and the overlays draw through its viewport; the editor's panels stay on the screen's.
 * Also draws the game frame and the grid.
 */
struct SceneCameraSystem : public System<
    Listener<OnSDLMouseWheel>, Listener<OnMouseClick>, Listener<OnMouseMove>, Listener<OnMouseRelease>,
    Listener<ResizeEvent>, Listener<OnSDLScanCode>, Listener<GameFrameSize>, Listener<GridSettings>,
    Own<EditorWorldOverlay>, Ref<SceneElement>, Ref<ViewportComponent>, InitSys>
{
    SceneCameraSystem(MasterRenderer* renderer, float screenWidth, float screenHeight) :
        renderer(renderer), screenWidth(screenWidth), screenHeight(screenHeight) {}

    virtual std::string getSystemName() const override { return "Scene Camera"; }

    virtual void init() override
    {
        registerGroup<SceneElement, ViewportComponent>();
        registerGroup<EditorWorldOverlay, ViewportComponent>();

        cameraEntity = ecsRef->createEntity();
        camera = ecsRef->_attach<BaseCamera2D>(cameraEntity).operator->();
        worldViewport = renderer->queueRegisterCamera(cameraEntity.id);

        // The game frame: four thin lines
        for (int i = 0; i < 4; ++i)
            frameLines.push_back(makeOverlayLine({120.0f, 200.0f, 255.0f, 255.0f}, 1.0f));

        applyCamera();
    }

    virtual void execute() override
    {
        // Scene entities (made, loaded or brought back) and overlays draw through the scene camera
        for (const auto& elem : viewGroup<SceneElement, ViewportComponent>())
        {
            auto viewport = elem->get<ViewportComponent>();

            if (viewport->viewport != worldViewport)
                viewport->setViewport(worldViewport);
        }

        for (const auto& elem : viewGroup<EditorWorldOverlay, ViewportComponent>())
        {
            auto viewport = elem->get<ViewportComponent>();

            if (viewport->viewport != worldViewport)
                viewport->setViewport(worldViewport);
        }

        // The lines exist from the pass after they were made: placed once they do
        if (changed and ecsRef->getEntity(frameLines.back().id))
        {
            changed = false;
            applyCamera();
            placeFrame();
            placeGrid();
        }
    }

    virtual void onEvent(const OnSDLMouseWheel& event) override
    {
        if (event.y == 0)
            return;

        view = zoomAt(view, view.zoom * (event.y > 0 ? 1.1f : 1.0f / 1.1f), mouseX, mouseY);
        changed = true;
    }

    virtual void onEvent(const OnMouseClick& event) override
    {
        if (event.button == SDL_BUTTON_MIDDLE)
        {
            panning = true;
            mouseX = event.pos.x;
            mouseY = event.pos.y;
        }
    }

    virtual void onEvent(const OnMouseMove& event) override
    {
        if (panning)
        {
            view.x -= (event.pos.x - mouseX) / view.zoom;
            view.y -= (event.pos.y - mouseY) / view.zoom;
            changed = true;
        }

        mouseX = event.pos.x;
        mouseY = event.pos.y;
    }

    virtual void onEvent(const OnMouseRelease& event) override
    {
        if (event.button == SDL_BUTTON_MIDDLE)
            panning = false;
    }

    virtual void onEvent(const ResizeEvent& event) override
    {
        screenWidth = event.width;
        screenHeight = event.height;
        changed = true;
    }

    virtual void onEvent(const OnSDLScanCode& event) override
    {
        // Home: the game frame at zoom 1, a margin around it
        if (event.key == SDL_SCANCODE_HOME)
        {
            view = homeView;
            changed = true;
        }
    }

    virtual void onEvent(const GameFrameSize& event) override
    {
        frameWidth = event.width;
        frameHeight = event.height;
        changed = true;
    }

    virtual void onEvent(const GridSettings& event) override
    {
        gridStep = event.step;
        gridSnap = event.snap;
        changed = true;

        if (auto core = ecsRef->getSystem<EditorCore>())
            core->duplicateStep = gridSnap and gridStep > 0.0f ? gridStep : 16.0f;
    }

    constant::Vector2D toWorld(float x, float y) const { return screenToWorld(view, x, y); }

    float windowHeight() const { return screenHeight; }

    /** @brief A screen point in the scene view, not on a panel: the left list, the top bar, the right inspector or the asset strip */
    bool inSceneArea(float x, float y) const
    {
        return x >= 200.0f and x <= screenWidth - 300.0f and y >= 40.0f and y <= screenHeight - 90.0f;
    }

    /** @brief A moved or resized edge lands on the grid, unless snapping is off or Alt is held */
    float snapValue(float value, const Input* input) const
    {
        const bool alt = input and (input->isKeyPressed(SDL_SCANCODE_LALT) or input->isKeyPressed(SDL_SCANCODE_RALT));

        return gridSnap and not alt ? snap(value, gridStep) : value;
    }

    // The game frame's top-left just inside the area the panels leave (left list 200 px wide, top bar 40 px)
    static constexpr EditorCameraView homeView{-220.0f, -60.0f, 1.0f};

    EditorCameraView view = homeView;

    float gridStep = 16.0f;
    bool gridSnap = true;

    size_t worldViewport = 1;

private:
    EntityRef makeOverlayLine(const constant::Vector4D& colors, float z)
    {
        auto line = makeSimple2DShape(ecsRef, Shape2D::Square, 1.0f, 1.0f, colors);
        line.get<PositionComponent>()->setZ(z);
        ecsRef->attach<EditorWorldOverlay>(line.entity);

        return line.entity;
    }

    void applyCamera()
    {
        camera->x = view.x;
        camera->y = view.y;
        camera->setWidth(screenWidth / view.zoom);
        camera->setHeight(screenHeight / view.zoom);
        camera->dirty = true;
    }

    void setLine(EntityRef line, float x, float y, float width, float height)
    {
        // By id: the handle made with the entity may not be the one the pool holds
        auto pos = ecsRef->getComponent<PositionComponent>(line.id);

        if (not pos)
            return;

        pos->setX(x);
        pos->setY(y);
        pos->setWidth(width);
        pos->setHeight(height);
        pos->setVisibility(true);
    }

    // The world part of the screen the panels leave free (left list, top bar, right inspector): overlays stay in it
    void freeArea(float& left, float& top, float& right, float& bottom) const
    {
        const auto topLeft = toWorld(200.0f, 40.0f);
        const auto bottomRight = toWorld(std::max(200.0f, screenWidth - 300.0f), screenHeight);

        left = topLeft.x;
        top = topLeft.y;
        right = bottomRight.x;
        bottom = bottomRight.y;
    }

    // A line cut to the free area, hidden when none of it is in
    void setClippedLine(EntityRef line, float x, float y, float width, float height)
    {
        float left, top, right, bottom;
        freeArea(left, top, right, bottom);

        const float x0 = std::max(x, left), y0 = std::max(y, top);
        const float x1 = std::min(x + width, right), y1 = std::min(y + height, bottom);

        if (x1 <= x0 or y1 <= y0)
        {
            if (auto pos = ecsRef->getComponent<PositionComponent>(line.id))
                pos->setVisibility(false);

            return;
        }

        setLine(line, x0, y0, x1 - x0, y1 - y0);
    }

    void placeFrame()
    {
        const float t = 2.0f / view.zoom;

        setClippedLine(frameLines[0], 0.0f, -t, frameWidth, t);
        setClippedLine(frameLines[1], 0.0f, frameHeight, frameWidth, t);
        setClippedLine(frameLines[2], -t, -t, t, frameHeight + 2.0f * t);
        setClippedLine(frameLines[3], frameWidth, -t, t, frameHeight + 2.0f * t);
    }

    // Lines every grid step over what the view shows, reused frame to frame; none when they would be closer than 6 pixels
    void placeGrid()
    {
        size_t used = 0;
        const size_t before = gridLines.size();

        if (gridStep > 0.0f and gridStep * view.zoom >= 6.0f)
        {
            float left, top, right, bottom;
            freeArea(left, top, right, bottom);

            const float t = 1.0f / view.zoom;

            auto line = [&](float x, float y, float width, float height) {
                if (used == gridLines.size())
                    gridLines.push_back(makeOverlayLine({255.0f, 255.0f, 255.0f, 60.0f}, 0.0f));

                setLine(gridLines[used++], x, y, width, height);
            };

            for (float x = std::ceil(left / gridStep) * gridStep; x <= right; x += gridStep)
                line(x, top, t, bottom - top);

            for (float y = std::ceil(top / gridStep) * gridStep; y <= bottom; y += gridStep)
                line(left, y, right - left, t);
        }

        for (size_t i = used; i < gridLines.size(); ++i)
        {
            if (auto pos = ecsRef->getComponent<PositionComponent>(gridLines[i].id))
                pos->setVisibility(false);
        }

        // Lines made now exist from the next pass: placed again then
        if (gridLines.size() != before)
            changed = true;
    }

    MasterRenderer* renderer;
    EntityRef cameraEntity;
    BaseCamera2D* camera = nullptr;

    float screenWidth, screenHeight;
    float frameWidth = 1280.0f, frameHeight = 720.0f;

    float mouseX = 0.0f, mouseY = 0.0f;
    bool panning = false;
    bool changed = true;

    std::vector<EntityRef> frameLines;
    std::vector<EntityRef> gridLines;
};

/** @brief The mouse in the scene's world: through the scene camera when there is one */
inline constant::Vector2D sceneWorld(EntitySystem* ecs, float x, float y)
{
    if (auto camera = ecs->getSystem<SceneCameraSystem>())
        return camera->toWorld(x, y);

    return {x, y};
}

/** @brief Where something placed at a screen point lands: in the world, on the grid when snapping is on */
inline constant::Vector2D scenePlacement(EntitySystem* ecs, float x, float y)
{
    auto world = sceneWorld(ecs, x, y);

    if (auto camera = ecs->getSystem<SceneCameraSystem>())
    {
        world.x = camera->snapValue(world.x, nullptr);
        world.y = camera->snapValue(world.y, nullptr);
    }

    return world;
}

struct SelectedEntity
{
    SelectedEntity() : id(0) {}
    SelectedEntity(_unique_id id) : id(id) {}

    _unique_id id;
};

struct EntityFinder : public System<Listener<OnMouseClick>, Listener<EditorHistoryChanged>, Own<SelectedEntity>, Ref<PositionComponent>, Ref<SceneElement>, Ref<ResizeHandleComponent>, Ref<RotationHandleComponent>, InitSys>
{
    EntityRef selectionOutline;

    virtual void init() override
    {
        registerGroup<PositionComponent, SceneElement>();
        registerGroup<PositionComponent, ResizeHandleComponent>();
        registerGroup<PositionComponent, RotationHandleComponent>();

        auto outline = makeResizableSelectionOutline(ecsRef, 2.f, 8.f, {255.0f, 255.0f, 0.0f, 255.0f}, {255.0f, 255.0f, 255.0f, 255.0f}, true);

        outline.get<PositionComponent>()->setZ(25.f);

        selectionOutline = outline.entity;

        // Drawn with the scene it wraps
        ecsRef->attach<EditorWorldOverlay>(selectionOutline);

        for (auto child : outline.get<Prefab>()->childrenIds)
        {
            if (auto entity = ecsRef->getEntity(child))
                ecsRef->attach<EditorWorldOverlay>(entity);
        }
        ecsRef->attach<EntityName>(selectionOutline, "SelectionOutline");
        ecsRef->_attach<SelectedEntity>(selectionOutline);
    }

    // After an undo or a redo: the outline wraps the selection where it is now, or goes with it
    virtual void onEvent(const EditorHistoryChanged&) override
    {
        auto core = ecsRef->getSystem<EditorCore>();
        auto selected = core ? core->selected : 0;

        auto entity = selected != 0 ? ecsRef->getEntity(selected) : nullptr;

        if (not entity or not entity->has<PositionComponent>())
        {
            selectionOutline.get<PositionComponent>()->setVisibility(false);
            selectionOutline.get<SelectedEntity>()->id = 0;
            return;
        }

        auto pos = entity->get<PositionComponent>();
        auto outlinePos = selectionOutline.get<PositionComponent>();
        outlinePos->setX(pos->x - 2.0f);
        outlinePos->setY(pos->y - 2.0f);
        outlinePos->setZ(pos->z + 1);
        outlinePos->setWidth(pos->width + 4.0f);
        outlinePos->setHeight(pos->height + 4.0f);
        outlinePos->setRotation(pos->rotation);
        outlinePos->setVisibility(true);
        selectionOutline.get<SelectedEntity>()->id = selected;
    }

    virtual void onEvent(const OnMouseClick& event) override
    {
        bool hit = false;

        // A press on a panel is the panel's
        if (auto camera = ecsRef->getSystem<SceneCameraSystem>(); camera and not camera->inSceneArea(event.pos.x, event.pos.y))
            return;

        // The scene, the outline and its handles are in the world the scene camera shows
        const auto world = sceneWorld(ecsRef, event.pos.x, event.pos.y);

        // First, check for rotation handle clicks (highest priority)
        for (const auto& elem : viewGroup<PositionComponent, RotationHandleComponent>())
        {
            if (inClipBound(elem->entity, world.x, world.y))
            {
                hit = true;

                LOG_INFO(sceneview::DOM, "Clicked on rotation handle");

                auto selectedId = selectionOutline.get<SelectedEntity>()->id;
                if (selectedId != 0)
                {
                    // Send rotation start event
                    ecsRef->sendEvent(StartRotation{ selectedId, elem->get<RotationHandleComponent>()->handle, world.x, world.y });
                }

                break;
            }
        }

        // Second, check for resize handle clicks
        if (not hit)
        {
            for (const auto& elem : viewGroup<PositionComponent, ResizeHandleComponent>())
        {
            if (inClipBound(elem->entity, world.x, world.y))
            {
                hit = true;

                LOG_INFO(sceneview::DOM, "Clicked on resize handle: " << static_cast<int>(elem->get<ResizeHandleComponent>()->handle));

                auto selectedId = selectionOutline.get<SelectedEntity>()->id;
                if (selectedId != 0)
                {
                    // Send resize start event
                    ecsRef->sendEvent(StartResize{ selectedId, elem->get<ResizeHandleComponent>()->handle, world.x, world.y });
                }

                break;
            }
        }
        }

        // If no handles were clicked, scan all scene elements under the click
        if (not hit)
        {
            for (const auto& elem : viewGroup<PositionComponent, SceneElement>())
            {
                if (inClipBound(elem->entity, world.x, world.y))
            {
                hit = true;

                LOG_INFO(sceneview::DOM, "Clicked on entity: " << elem->entityId);

                // send inspect event
                ecsRef->sendEvent(InspectEvent{ elem->entityId });

                // send selection event to entity list
                ecsRef->sendEvent(SelectEntityEvent{ elem->entityId });

                // position & size our outline to wrap this entity
                auto pos = elem->get<PositionComponent>();
                auto outlinePos = selectionOutline.get<PositionComponent>();
                outlinePos->setX(pos->x - 2.0f);
                outlinePos->setY(pos->y - 2.0f);
                outlinePos->setZ(pos->z + 1);
                outlinePos->setWidth(pos->width + 4.0f);
                outlinePos->setHeight(pos->height + 4.0f);
                outlinePos->setRotation(pos->rotation);

                // show it
                selectionOutline.get<PositionComponent>()->setVisibility(true);
                selectionOutline.get<SelectedEntity>()->id = elem->entity.id;

                break;
                }
            }
        }

        // If we clicked on empty space, hide the outline (and maybe clear inspect)
        if (not hit)
        {
            selectionOutline.get<PositionComponent>()->setVisibility(false);
            selectionOutline.get<SelectedEntity>()->id = 0;

            // Nothing selected: Delete and Ctrl+D act on nothing
            if (auto core = ecsRef->getSystem<EditorCore>())
                core->selected = 0;
        }
    }
};

struct DragSystem : public System<Listener<OnMouseClick>, Listener<OnMouseMove>, Listener<OnMouseRelease>, Listener<StartResize>, Listener<StartRotation>, Ref<PositionComponent>, Ref<SceneElement>, InitSys>
{
    _unique_id draggingEntity = 0;
    float offsetX = 0.f, offsetY = 0.f;
    bool lockX = false;  // Lock X-axis movement when left/right anchors are set
    bool lockY = false;  // Lock Y-axis movement when top/bottom anchors are set

    // Resize-related fields
    bool isResizing = false;
    _unique_id resizingEntity = 0;
    ResizeHandle activeHandle = ResizeHandle::None;
    float resizeStartWidth = 0.f, resizeStartHeight = 0.f, resizeStartX = 0.f, resizeStartY = 0.f;
    float initialMouseX = 0.f, initialMouseY = 0.f;

    // Rotation-related fields
    bool isRotating = false;
    _unique_id rotatingEntity = 0;
    RotationHandle activeRotationHandle = RotationHandle::None;
    float rotationStartAngle = 0.f;
    float entityCenterX = 0.f, entityCenterY = 0.f;

    float startX = 0.f, startY = 0.f;  // For dragging

    // The input of the last mouse move: Alt held turns snapping off
    const Input* lastInput = nullptr;

    virtual std::string getSystemName() const override { return "Drag System"; }

    // The outline wrapping the selection; none without an entity finder
    Entity* selectionOutline()
    {
        auto finder = ecsRef->getSystem<EntityFinder>();

        return finder ? ecsRef->getEntity(finder->selectionOutline.id) : nullptr;
    }

    virtual void init() override
    {
        // we'll want to query all draggable scene elements
        registerGroup<PositionComponent, SceneElement>();
    }

    virtual void onEvent(const StartResize& e) override
    {
        LOG_INFO(sceneview::DOM, "Starting resize on entity: " << e.entityId << " with handle: " << static_cast<int>(e.handle));

        isResizing = true;
        resizingEntity = e.entityId;
        activeHandle = e.handle;
        initialMouseX = e.startX;
        initialMouseY = e.startY;

        // Store initial dimensions
        auto pos = ecsRef->getComponent<PositionComponent>(e.entityId);
        if (pos)
        {
            resizeStartWidth = pos->width;
            resizeStartHeight = pos->height;
            resizeStartX = pos->x;
            resizeStartY = pos->y;
        }
    }

    virtual void onEvent(const StartRotation& e) override
    {
        LOG_INFO(sceneview::DOM, "Starting rotation on entity: " << e.entityId);

        isRotating = true;
        rotatingEntity = e.entityId;
        activeRotationHandle = e.handle;
        initialMouseX = e.startX;
        initialMouseY = e.startY;

        // Store initial rotation and entity center
        auto pos = ecsRef->getComponent<PositionComponent>(e.entityId);
        if (pos)
        {
            rotationStartAngle = pos->rotation;
            entityCenterX = pos->x + pos->width / 2.0f;
            entityCenterY = pos->y + pos->height / 2.0f;
        }
    }

    virtual void onEvent(const OnMouseClick& e) override
    {
        // only start drag on left button
        if (e.button != SDL_BUTTON_LEFT)
            return;

        // Skip dragging if we're already resizing
        if (isResizing)
            return;

        // A press on a panel is the panel's
        if (auto camera = ecsRef->getSystem<SceneCameraSystem>(); camera and not camera->inSceneArea(e.pos.x, e.pos.y))
            return;

        const auto world = sceneWorld(ecsRef, e.pos.x, e.pos.y);

        // find topmost element under cursor
        for (const auto& elem : viewGroup<PositionComponent, SceneElement>())
        {
            auto pos = elem->get<PositionComponent>();
            if (inClipBound(elem->entity, world.x, world.y))
            {
                LOG_INFO(sceneview::DOM, "Dragging entity: " << elem->entityId);
                draggingEntity = elem->entity.id;

                startX = pos->x;
                startY = pos->y;

                // remember offset so entity doesn't jump under cursor
                offsetX = world.x - pos->x;
                offsetY = world.y - pos->y;

                // Check for UiAnchor constraints
                lockX = false;
                lockY = false;

                auto anchor = elem->entity->get<UiAnchor>();
                if (anchor)
                {
                    // If top or bottom anchor is set, lock Y movement
                    if (anchor->hasTopAnchor or anchor->hasBottomAnchor)
                    {
                        lockY = true;
                        LOG_INFO(sceneview::DOM, "Y-axis locked due to top/bottom anchor");
                    }

                    // If left or right anchor is set, lock X movement
                    if (anchor->hasLeftAnchor or anchor->hasRightAnchor)
                    {
                        lockX = true;
                        LOG_INFO(sceneview::DOM, "X-axis locked due to left/right anchor");
                    }

                    if (lockX && lockY)
                    {
                        LOG_INFO(sceneview::DOM, "Entity fully constrained - no dragging allowed");
                    }
                }

                break;
            }
        }
    }

    virtual void onEvent(const OnMouseMove& e) override
    {
        const auto world = sceneWorld(ecsRef, e.pos.x, e.pos.y);
        lastInput = e.inputHandler;

        if (isResizing)
        {
            performResize(world.x, world.y);
            return;
        }

        if (isRotating)
        {
            performRotation(world.x, world.y);
            return;
        }

        if (draggingEntity == 0)
            return;

        // update position each frame
        auto pos = ecsRef->getComponent<PositionComponent>(draggingEntity);
        if (not pos)
            return;

        // Apply movement constraints based on UiAnchor settings
        float newX = lockX ? pos->x : (world.x - offsetX);
        float newY = lockY ? pos->y : (world.y - offsetY);

        // On the grid, unless it is off or Alt is held
        if (auto camera = ecsRef->getSystem<SceneCameraSystem>())
        {
            if (not lockX)
                newX = camera->snapValue(newX, e.inputHandler);

            if (not lockY)
                newY = camera->snapValue(newY, e.inputHandler);
        }

        pos->setX(newX);
        pos->setY(newY);

        auto ent = selectionOutline();
        if (not ent)
            return;

        if (ent->get<SelectedEntity>()->id == draggingEntity)
        {
            auto outlinePos = ent->get<PositionComponent>();

            outlinePos->setX(pos->x - 2.f);
            outlinePos->setY(pos->y - 2.f);
            outlinePos->setWidth(pos->width + 4.f);
            outlinePos->setHeight(pos->height + 4.f);
            // Maintain rotation during drag
            outlinePos->setRotation(pos->rotation);
        }

        ecsRef->sendEvent(EntityChangedEvent{ draggingEntity });
    }

    void performResize(float mouseX, float mouseY)
    {
        auto pos = ecsRef->getComponent<PositionComponent>(resizingEntity);
        if (not pos)
            return;

        float deltaX = mouseX - initialMouseX;
        float deltaY = mouseY - initialMouseY;

        float newX = resizeStartX;
        float newY = resizeStartY;
        float newWidth = resizeStartWidth;
        float newHeight = resizeStartHeight;

        // Apply resize based on handle type
        switch (activeHandle)
        {
            case ResizeHandle::TopLeft:
                newX = resizeStartX + deltaX;
                newY = resizeStartY + deltaY;
                newWidth = resizeStartWidth - deltaX;
                newHeight = resizeStartHeight - deltaY;
                break;
            case ResizeHandle::Top:
                newY = resizeStartY + deltaY;
                newHeight = resizeStartHeight - deltaY;
                break;
            case ResizeHandle::TopRight:
                newY = resizeStartY + deltaY;
                newWidth = resizeStartWidth + deltaX;
                newHeight = resizeStartHeight - deltaY;
                break;
            case ResizeHandle::Left:
                newX = resizeStartX + deltaX;
                newWidth = resizeStartWidth - deltaX;
                break;
            case ResizeHandle::Right:
                newWidth = resizeStartWidth + deltaX;
                break;
            case ResizeHandle::BottomLeft:
                newX = resizeStartX + deltaX;
                newWidth = resizeStartWidth - deltaX;
                newHeight = resizeStartHeight + deltaY;
                break;
            case ResizeHandle::Bottom:
                newHeight = resizeStartHeight + deltaY;
                break;
            case ResizeHandle::BottomRight:
                newWidth = resizeStartWidth + deltaX;
                newHeight = resizeStartHeight + deltaY;
                break;
            default:
                return;
        }

        // The moved edges on the grid, unless it is off or Alt is held
        if (auto camera = ecsRef->getSystem<SceneCameraSystem>())
        {
            const float right = camera->snapValue(newX + newWidth, lastInput);
            const float bottom = camera->snapValue(newY + newHeight, lastInput);

            newX = camera->snapValue(newX, lastInput);
            newY = camera->snapValue(newY, lastInput);
            newWidth = right - newX;
            newHeight = bottom - newY;
        }

        // Enforce minimum size
        constexpr float minSize = 10.0f;
        if (newWidth < minSize or newHeight < minSize)
            return;

        pos->setX(newX);
        pos->setY(newY);
        pos->setWidth(newWidth);
        pos->setHeight(newHeight);

        // Update selection outline
        auto ent = selectionOutline();
        if (ent and ent->get<SelectedEntity>()->id == resizingEntity)
        {
            auto outlinePos = ent->get<PositionComponent>();
            outlinePos->setX(newX - 2.f);
            outlinePos->setY(newY - 2.f);
            outlinePos->setWidth(newWidth + 4.f);
            outlinePos->setHeight(newHeight + 4.f);
            // Maintain rotation during resize
            outlinePos->setRotation(pos->rotation);
        }

        ecsRef->sendEvent(EntityChangedEvent{ resizingEntity });
    }

    void performRotation(float mouseX, float mouseY)
    {
        auto pos = ecsRef->getComponent<PositionComponent>(rotatingEntity);
        if (not pos)
            return;

        // Calculate angle from entity center to mouse position
        float deltaX = mouseX - entityCenterX;
        float deltaY = mouseY - entityCenterY;
        float currentAngle = std::atan2(deltaY, deltaX) * 180.0f / M_PI;  // Convert to degrees

        // Calculate initial angle from entity center to initial mouse position
        float initialDeltaX = initialMouseX - entityCenterX;
        float initialDeltaY = initialMouseY - entityCenterY;
        float initialAngle = std::atan2(initialDeltaY, initialDeltaX) * 180.0f / M_PI;  // Convert to degrees

        // Calculate rotation difference and apply to entity
        float angleDelta = currentAngle - initialAngle;
        float newRotation = rotationStartAngle + angleDelta;

        // Normalize rotation to 0-360 degrees
        while (newRotation < 0.0f)
            newRotation += 360.0f;
        while (newRotation >= 360.0f)
            newRotation -= 360.0f;

        pos->setRotation(newRotation);

        // Update selection outline rotation
        auto ent = selectionOutline();
        if (ent and ent->get<SelectedEntity>()->id == rotatingEntity)
        {
            auto outlinePos = ent->get<PositionComponent>();
            outlinePos->setRotation(newRotation);
        }

        ecsRef->sendEvent(EntityChangedEvent{ rotatingEntity });
    }

    virtual void onEvent(const OnMouseRelease& e) override
    {
        // only stop drag on left button
        if (e.button != SDL_BUTTON_LEFT)
            return;

        if (isResizing)
        {
            auto pos = ecsRef->getComponent<PositionComponent>(resizingEntity);
            if (pos)
            {
                // send event to notify that resizing has ended
                ecsRef->sendEvent(EndResize{ resizingEntity, activeHandle,
                    resizeStartWidth, resizeStartHeight, resizeStartX, resizeStartY,
                    pos->width, pos->height, pos->x, pos->y });
            }

            isResizing = false;
            resizingEntity = 0;
            activeHandle = ResizeHandle::None;
        }

        if (isRotating)
        {
            auto pos = ecsRef->getComponent<PositionComponent>(rotatingEntity);
            if (pos)
            {
                // send event to notify that rotation has ended
                ecsRef->sendEvent(EndRotation{ rotatingEntity, activeRotationHandle,
                    rotationStartAngle, pos->rotation });
            }

            isRotating = false;
            rotatingEntity = 0;
            activeRotationHandle = RotationHandle::None;
        }

        if (draggingEntity != 0)
        {
            auto pos = ecsRef->getComponent<PositionComponent>(draggingEntity);
            if (not pos)
                return;

            // send event to notify that dragging has ended
            ecsRef->sendEvent(EndDragging{ draggingEntity, startX, startY, pos->x, pos->y });
        }

        draggingEntity = 0;
    }
};

}
}
