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

using sceneview::DOM;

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

        // First, check for rotation handle clicks (highest priority)
        for (const auto& elem : viewGroup<PositionComponent, RotationHandleComponent>())
        {
            if (inClipBound(elem->entity, event.pos.x, event.pos.y))
            {
                hit = true;

                LOG_INFO(DOM, "Clicked on rotation handle");

                auto selectedId = selectionOutline.get<SelectedEntity>()->id;
                if (selectedId != 0)
                {
                    // Send rotation start event
                    ecsRef->sendEvent(StartRotation{ selectedId, elem->get<RotationHandleComponent>()->handle, event.pos.x, event.pos.y });
                }

                break;
            }
        }

        // Second, check for resize handle clicks
        if (not hit)
        {
            for (const auto& elem : viewGroup<PositionComponent, ResizeHandleComponent>())
        {
            if (inClipBound(elem->entity, event.pos.x, event.pos.y))
            {
                hit = true;

                LOG_INFO(DOM, "Clicked on resize handle: " << static_cast<int>(elem->get<ResizeHandleComponent>()->handle));

                auto selectedId = selectionOutline.get<SelectedEntity>()->id;
                if (selectedId != 0)
                {
                    // Send resize start event
                    ecsRef->sendEvent(StartResize{ selectedId, elem->get<ResizeHandleComponent>()->handle, event.pos.x, event.pos.y });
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
                if (inClipBound(elem->entity, event.pos.x, event.pos.y))
            {
                hit = true;

                LOG_INFO(DOM, "Clicked on entity: " << elem->entityId);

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
        LOG_INFO(DOM, "Starting resize on entity: " << e.entityId << " with handle: " << static_cast<int>(e.handle));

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
        LOG_INFO(DOM, "Starting rotation on entity: " << e.entityId);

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

        // find topmost element under cursor
        for (const auto& elem : viewGroup<PositionComponent, SceneElement>())
        {
            auto pos = elem->get<PositionComponent>();
            if (inClipBound(elem->entity, e.pos.x, e.pos.y))
            {
                LOG_INFO(DOM, "Dragging entity: " << elem->entityId);
                draggingEntity = elem->entity.id;

                startX = pos->x;
                startY = pos->y;

                // remember offset so entity doesn't jump under cursor
                offsetX = e.pos.x - pos->x;
                offsetY = e.pos.y - pos->y;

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
                        LOG_INFO(DOM, "Y-axis locked due to top/bottom anchor");
                    }

                    // If left or right anchor is set, lock X movement
                    if (anchor->hasLeftAnchor or anchor->hasRightAnchor)
                    {
                        lockX = true;
                        LOG_INFO(DOM, "X-axis locked due to left/right anchor");
                    }

                    if (lockX && lockY)
                    {
                        LOG_INFO(DOM, "Entity fully constrained - no dragging allowed");
                    }
                }

                break;
            }
        }
    }

    virtual void onEvent(const OnMouseMove& e) override
    {
        if (isResizing)
        {
            performResize(e.pos.x, e.pos.y);
            return;
        }

        if (isRotating)
        {
            performRotation(e.pos.x, e.pos.y);
            return;
        }

        if (draggingEntity == 0)
            return;

        // update position each frame
        auto pos = ecsRef->getComponent<PositionComponent>(draggingEntity);
        if (not pos)
            return;

        // Apply movement constraints based on UiAnchor settings
        float newX = lockX ? pos->x : (e.pos.x - offsetX);
        float newY = lockY ? pos->y : (e.pos.y - offsetY);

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
