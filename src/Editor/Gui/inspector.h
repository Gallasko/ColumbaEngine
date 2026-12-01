#pragma once

#include <array>

#include "serialization.h"
#include "ECS/system.h"
#include "UI/sizer.h"
#include "UI/textinput.h"
#include "UI/prefab.h"
#include "Input/keyconfig.h"
#include "Compiler/componentproxy.h"

#include "Core/editorcore.h"

namespace pg
{
    struct NewSceneLoaded;

    namespace editor
    {
        struct ToggleInspectorEvent {};

        struct ValueChanged { std::string valueName; std::string value; };

        struct InspectedText
        {
            InspectedText(const std::string& name, std::string *valuePointer, _unique_id id) : name(name), valuePointer(valuePointer), id(id) {}
            InspectedText(const InspectedText& rhs) : name(rhs.name), valuePointer(rhs.valuePointer), id(rhs.id) {}

            std::string name;
            std::string *valuePointer = nullptr;
            _unique_id id;
        };

        struct InspectorPropertyWidget
        {
            std::string propertyName;
            PropertyType type;

            std::vector<_unique_id> inputIds;
        };

        struct InspectorComponentPanel
        {
            std::string typeName;

            EntityRef foldCard;                        // foldable card root
            CompRef<VerticalLayout> layout;            // inner layout

            std::vector<InspectorPropertyWidget> widgets;
            bool initialized = false;
        };

        struct ActiveBinding
        {
            std::string componentType;
            std::string propertyName;

            PropertyType type;

            std::vector<_unique_id> inputIds;

            void* componentPtr;
        };

        struct InspectorSystem : public System<Listener<InspectEvent>, Listener<StandardEvent>, Listener<NewSceneLoaded>, QueuedListener<PositionComponentChangedEvent>, Listener<EditorHistoryChanged>, Listener<ToggleInspectorEvent>, InitSys>
        {
            virtual void onEvent(const StandardEvent& event) override;

            virtual void init() override;

            CompRef<VerticalLayout> addNewText(const std::string& text, CompRef<VerticalLayout> currentView);

            virtual void onProcessEvent(const PositionComponentChangedEvent& event) override;

            virtual void onEvent(const InspectEvent& event) override;

            virtual void onEvent(const NewSceneLoaded& event) override;

            // An undo or a redo may have changed what is shown
            virtual void onEvent(const EditorHistoryChanged&) override { eventRequested = true; }

            virtual void onEvent(const ToggleInspectorEvent&) override
            {
                toggleInspectorVisibility();
            }

            template <typename Comp>
            void registerCustomDrawer(std::function<void(InspectorSystem*, SerializedInfoHolder&, CompRef<VerticalLayout>)> drawer)
            {
                if constexpr(HasStaticName<Comp>::value)
                {
                    registerCustomDrawer(Comp::getType(), drawer);
                }
                else
                {
                    LOG_ERROR("InspectorSystem", "Can't register custom drawer for non-named component: " << typeid(Comp).name());
                }
            }

            void registerCustomDrawer(const std::string& type, std::function<void(InspectorSystem*, SerializedInfoHolder&, CompRef<VerticalLayout>)> drawer)
            {
                customDrawers.emplace(type, drawer);
            }

            // Todo maybe add a function to add special detach function for certain type of components
            // Or maybe move this to the component registry
            template <typename Comp, typename... Args>
            void registerAttachableComponent(const std::string& name, Args&&... args)
            {
                attachableComponentMap.emplace(name, [this, args...](EntityRef ent) {
                    ecsRef->template attach<Comp>(ent, args...);
                });
            }

            template <typename Comp, typename... Args>
            void registerAttachableComponent(Args&&... args)
            {
                const std::string& name = Comp::getType();

                registerAttachableComponent<Comp>(name, args...);
            }

            virtual void execute() override;

            void processEntityChanged(const PositionComponentChangedEvent& event);

            void toggleInspectorVisibility();

            CompList<PositionComponent, Prefab, UiAnchor, VerticalLayout> getOrBuildPanel(const std::string& typeName);
            void showPanel (const std::string& typeName, void* componentPtr);
            void hideAllPanels();


            std::map<std::string, InspectorComponentPanel> componentPanels;
            std::vector<ActiveBinding> activeBindings;

            CompRef<VerticalLayout> mainView;
            CompRef<VerticalLayout> compView;
            CompRef<VerticalLayout> addView;

            bool eventRequested = false;

            bool needClear = false;

            bool dontClear = false;

            std::map<std::string, std::function<void(InspectorSystem*, SerializedInfoHolder&, CompRef<VerticalLayout>)>> customDrawers;

            std::map<std::string, std::function<void(EntityRef)>> attachableComponentMap;
            bool showAttachMenu = false;
            std::vector<EntityRef> attachMenuItems;

            _unique_id currentId = 0;
            EntityRef currentEnt;

            size_t nbEntity = 0;

            // Inspector visibility state
            bool isInspectorVisible = true;
            EntityRef inspectorPanel;
            EntityRef toggleButton;
            EntityRef toggleButtonText;
        };

        void defaultInspectWidget(InspectorSystem* sys, SerializedInfoHolder& parent, CompRef<VerticalLayout> currentView);

        /**
         * Helper functions for building common Inspector UI widgets as prefabs.
         */
        class InspectorWidgets
        {
        public:
            static _unique_id makeScalarInput(EntitySystem* ecs, BaseLayout* parentLayout, const std::string& labelText, const std::string& key, const std::string& baseValue);
            static std::array<_unique_id, 3> makeVec3Input(EntitySystem* ecs, BaseLayout* parentLayout, const std::string& labelText, const std::string& baseKey, const std::string& baseValue);
        };
    }

}