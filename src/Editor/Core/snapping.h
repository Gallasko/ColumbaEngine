#pragma once

#include <algorithm>
#include <cmath>

#include "pgconstant.h"

namespace pg
{
    namespace editor
    {
        /** @brief The nearest multiple of `step`; a step of 0 or less leaves the value */
        inline float snap(float value, float step)
        {
            if (step <= 0.0f)
                return value;

            return std::round(value / step) * step;
        }

        /** @brief What the scene view shows: the world point at its top-left, and how many screen pixels a world pixel takes */
        struct EditorCameraView
        {
            float x = 0.0f;
            float y = 0.0f;
            float zoom = 1.0f;
        };

        constexpr float minZoom = 0.25f;
        constexpr float maxZoom = 8.0f;

        inline constant::Vector2D screenToWorld(const EditorCameraView& camera, float sx, float sy)
        {
            return {camera.x + sx / camera.zoom, camera.y + sy / camera.zoom};
        }

        inline constant::Vector2D worldToScreen(const EditorCameraView& camera, float wx, float wy)
        {
            return {(wx - camera.x) * camera.zoom, (wy - camera.y) * camera.zoom};
        }

        /** @brief The camera at `zoom` (clamped), the world point under (sx, sy) staying under it */
        inline EditorCameraView zoomAt(const EditorCameraView& camera, float zoom, float sx, float sy)
        {
            const auto anchor = screenToWorld(camera, sx, sy);

            EditorCameraView result;
            result.zoom = std::clamp(zoom, minZoom, maxZoom);
            result.x = anchor.x - sx / result.zoom;
            result.y = anchor.y - sy / result.zoom;

            return result;
        }
    }
}
