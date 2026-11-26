#pragma once

namespace pg
{
    class PrefabFactoryRegistry;

    /**
     * Register the engine's built-in prefab factories with the given registry.
     * Should be called once during application startup, after the registry
     * itself has been created.
     *
     * Currently registers:
     *   "Text"      — a single TTFText entity at (x, y, z).
     *   "Panel"     — backdrop rectangle, optionally centered in a target.
     *   "TitleBar"  — backdrop with a title text anchored top-left.
     *   "Button"    — backdrop with a centred label; a click sends StandardEvent(event, "name", <node name>).
     *
     * Games are free to override any of these by re-registering under the same
     * name with a different schema/factory.
     */
    void registerEnginePrefabFactories(PrefabFactoryRegistry* registry);
}
