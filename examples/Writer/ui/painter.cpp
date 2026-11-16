#include "painter.h"

#include "2D/position.h"
#include "2D/simple2dobject.h"
#include "UI/ttftext.h"

using namespace pg;

namespace writer
{
    namespace
    {
        std::string tag(const Colour& c)
        {
            return "\\c{" + std::to_string(static_cast<int>(c.x)) + "," + std::to_string(static_cast<int>(c.y)) + ","
                + std::to_string(static_cast<int>(c.z)) + "," + std::to_string(static_cast<int>(c.w)) + "}";
        }
    }

    std::string coloured(const std::string& text, const Colour& colour)
    {
        const std::string t = tag(colour);
        std::string out = t;
        for (char c : text)
        {
            if (c == '\n' or c == '\r' or c == '\t')
            {
                out += ' ';
                continue;
            }
            out += c;
            if (c == '\\')
                out += t;
        }
        return out;
    }

    void Painter::begin()
    {
        placed.clear();
        complete = true;
    }

    bool Painter::end()
    {
        for (auto& [key, p] : pieces)
            if (placed.count(key) == 0 and not p.empty)
                empty(p);
        return complete;
    }

    Painter::Piece& Painter::piece(const std::string& key, bool isText, float z, const std::string& font, float scale, _unique_id clip)
    {
        auto it = pieces.find(key);
        if (it != pieces.end())
            return it->second;

        Piece p;
        p.isText = isText;
        if (isText)
        {
            auto made = makeTTFText(ecs, 0.0f, 0.0f, z, font, "", scale);
            if (clip)
                ecs->attach<ClippedTo>(made.entity, clip);
            p.id = made.entity.id;
        }
        else
        {
            auto made = makeSimple2DShape(ecs, Shape2D::Square, 0.0f, 0.0f, Colour{0.0f, 0.0f, 0.0f, 0.0f});
            made.get<PositionComponent>()->setZ(z);
            if (clip)
                ecs->attach<ClippedTo>(made.entity, clip);
            p.id = made.entity.id;
        }
        return pieces.emplace(key, p).first->second;
    }

    void Painter::empty(Piece& p)
    {
        auto ent = ecs->getEntity(p.id);
        if (not ent)
            return;
        if (p.isText)
        {
            if (auto ttf = ent->get<TTFText>(); ttf and not p.shown.empty())
                ttf->setText("");
            p.shown.clear();
        }
        else if (auto pos = ent->get<PositionComponent>())
        {
            if (pos->width != 0.0f) pos->setWidth(0.0f);
            if (pos->height != 0.0f) pos->setHeight(0.0f);
        }
        p.empty = true;
    }

    void Painter::rect(const std::string& key, float x, float y, float w, float h, const Colour& colour, float z, _unique_id clip)
    {
        placed.insert(key);
        Piece& p = piece(key, false, z, "", 1.0f, clip);
        auto ent = ecs->getEntity(p.id);
        PositionComponent* pos = ent ? static_cast<PositionComponent*>(ent->get<PositionComponent>()) : nullptr;
        if (not pos)
        {
            complete = false;
            return;
        }
        if (pos->x != x) pos->setX(x);
        if (pos->y != y) pos->setY(y);
        if (pos->width != w) pos->setWidth(w);
        if (pos->height != h) pos->setHeight(h);
        if (pos->z != z) pos->setZ(z);
        if (auto shape = ent->get<Simple2DObject>())
        {
            const auto c = shape->getColors();
            if (c.x != colour.x or c.y != colour.y or c.z != colour.z or c.w != colour.w)
                shape->setColors(colour);
        }
        p.empty = false;
    }

    void Painter::text(const std::string& key, float x, float y, const std::string& text, const Colour& colour, float z,
                       const std::string& font, float scale, _unique_id clip)
    {
        placed.insert(key);
        Piece& p = piece(key, true, z, font, scale, clip);
        auto ent = ecs->getEntity(p.id);
        PositionComponent* pos = ent ? static_cast<PositionComponent*>(ent->get<PositionComponent>()) : nullptr;
        TTFText* ttf = ent ? static_cast<TTFText*>(ent->get<TTFText>()) : nullptr;
        if (not pos or not ttf)
        {
            complete = false;
            return;
        }
        if (pos->x != x) pos->setX(x);
        if (pos->y != y) pos->setY(y);
        if (pos->z != z) pos->setZ(z);
        const std::string shown = text.empty() ? std::string() : coloured(text, colour);
        if (p.shown != shown)
        {
            ttf->setText(shown);
            p.shown = shown;
        }
        p.empty = shown.empty();
    }

    float Painter::width(const std::string& text, const std::string& font, float scale) const
    {
        auto* ttf = ecs->getSystem<TTFTextSystem>();
        if (not ttf or text.empty())
            return 0.0f;
        return ttf->measureText(font, coloured(text, {255.0f, 255.0f, 255.0f, 255.0f}), scale).penEnd;
    }

    float Painter::lineHeight(const std::string& font, float scale) const
    {
        auto* ttf = ecs->getSystem<TTFTextSystem>();
        if (not ttf)
            return 16.0f;
        const float h = ttf->measureText(font, "Ag", scale).lineHeight;
        return h > 0.0f ? h : 16.0f;
    }

    std::string Painter::fit(const std::string& text, float maxWidth, const std::string& font, float scale) const
    {
        if (width(text, font, scale) <= maxWidth)
            return text;
        // Cut on code point boundaries, shortest first to longest that fits
        std::string best;
        size_t at = 0;
        while (at < text.size())
        {
            size_t next = at + 1;
            while (next < text.size() and (static_cast<unsigned char>(text[next]) & 0xC0) == 0x80)
                ++next;
            const std::string candidate = text.substr(0, next) + "…";
            if (width(candidate, font, scale) > maxWidth)
                break;
            best = candidate;
            at = next;
        }
        return best.empty() ? "…" : best;
    }
}
