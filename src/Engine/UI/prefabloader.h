#pragma once

#include "prefabspec.h"

#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "Compiler/value_nanbox.h"

namespace pg
{
    class EntitySystem;
    struct VM;

    /**
     * Load a NodeSpec tree from a YAML-like text file.
     *
     * The file is parsed by the PgScript parser (`tools/yaml_parser.pg`), run through the
     * loader script (`res/scripts/ui_loader.pg` by default) on a throwaway VM set up by the
     * EntitySystem; the resulting table is then mapped onto a NodeSpec:
     *
     *   reserved keys      -> NodeSpec fields
     *     kind, name, theme       strings (theme: the element key the leaf is painted with)
     *     x, y                    kept in props (the builder positions the wrap with them)
     *     anchors                 list of {side, target, targetSide?, margin?}
     *     children                list of nodes (recursive)
     *     flow                    "horizontal" | "vertical" | "none"
     *     padding, spacing        numbers (also copied into props for Layout:* kinds)
     *   other scalars      -> props (int / double / bool / string)
     *   list of maps       -> records[key] (each item a flat map of scalars)
     *   list of scalars    -> rejected with a log (not needed by any factory)
     *
     * Returns nullopt when the file cannot be read or does not hold a map. Every problem is
     * reported through the logger; `errors` (when given) receives the same messages.
     */
    struct PrefabLoadOptions
    {
        std::string loaderScript = "res/scripts/ui_loader.pg";
        std::vector<std::string>* errors = nullptr;
    };

    std::optional<NodeSpec> loadNodeSpec(EntitySystem* ecs, const std::string& yamlPath,
                                         const PrefabLoadOptions& options = PrefabLoadOptions{});

    /**
     * Map a script table onto a NodeSpec tree: the mapping loadNodeSpec does, without the file.
     *
     * Every problem goes into `errors` (not to the log), each naming its path from the root,
     * "tree" (e.g. "tree.children[2]: a node must be a map"). With `knownKind`, a node must have
     * a kind it accepts. Returns false when anything was wrong: `out` is then not to be built.
     */
    bool nodeSpecFromTable(VM* vm, Value table, NodeSpec& out, std::vector<std::string>& errors,
                           const std::function<bool(const std::string&)>& knownKind = {});
}
