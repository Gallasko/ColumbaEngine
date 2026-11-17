#pragma once

#include "ECS/entitysystem.h"
#include "pgconstant.h"

#include <string>
#include <unordered_map>
#include <unordered_set>

// The window's shapes and texts, made once by name and placed again on each layout: a layout
// places what it shows, and what it did not place this time is emptied (no size, no text), never
// destroyed. The window is updated in place, not rebuilt
namespace writer
{
    using Colour = pg::constant::Vector4D;

    // Text drawn as written through TTFText's markup: the colour as a tag, each backslash followed
    // by the tag again (TTFText keeps the backslash and eats the tag, so "\n" or "\c{" stay text)
    std::string coloured(const std::string& text, const Colour& colour);

    class Painter
    {
    public:
        explicit Painter(pg::EntitySystem* ecs) : ecs(ecs) {}

        void begin();
        // False when a piece made this layout could not be placed yet (an entity made while the
        // ECS runs exists from the next pass): lay out again next frame
        bool end();

        // z: whole numbers only; the renderer sorts by an int depth, so 2 and 2.5 tie and draw in any order
        void rect(const std::string& key, float x, float y, float w, float h, const Colour& colour, float z, pg::_unique_id clip = 0);
        void text(const std::string& key, float x, float y, const std::string& text, const Colour& colour, float z,
                  const std::string& font = "ui", float scale = UiScale, pg::_unique_id clip = 0);

        float width(const std::string& text, const std::string& font = "ui", float scale = UiScale) const;
        float lineHeight(const std::string& font = "ui", float scale = UiScale) const;
        // `text` cut with "…" to fit `maxWidth`
        std::string fit(const std::string& text, float maxWidth, const std::string& font = "ui", float scale = UiScale) const;

        static constexpr float UiScale = 0.36f;
        static constexpr float SmallScale = 0.3f;

    private:
        struct Piece
        {
            pg::_unique_id id = 0;
            bool isText = false;
            std::string shown;          // the text set last
            bool empty = true;
        };

        Piece& piece(const std::string& key, bool isText, float z, const std::string& font, float scale, pg::_unique_id clip);
        void empty(Piece& p);

        pg::EntitySystem* ecs;
        std::unordered_map<std::string, Piece> pieces;
        std::unordered_set<std::string> placed;
        bool complete = true;
    };
}
