// The home screen: the Articles tab (the Ideas tab is in ideasview.cpp)
#include "writerview.h"
#include "common.h"

#include "model/home.h"

#include <algorithm>

using namespace pg;

namespace writer
{
    using namespace view;

    void WriterSystem::layoutHome(float y0, float y1)
    {
        if (tab == Tab::Ideas)
            layoutIdeas(y0, y1);
        else
            layoutArticles(y0, y1);
    }

    // One row an article: its title, then how far it is; a click opens it
    void WriterSystem::layoutArticles(float y0, float y1)
    {
        painter.rect("articles.bg", 0.0f, y0, width, y1 - y0, Panel, 1.0f);
        const float lh = painter.lineHeight("ui-bold");
        const float slh = painter.lineHeight("ui", Painter::SmallScale);
        const float rowH = lh + slh + 20.0f;
        const float top = y0 + 8.0f;
        float y = top - articlesScroll;

        if (articles.empty())
            painter.text("articles.none", 16.0f, top + 8.0f, "No article yet: accept an idea and Plan it in Ideas.", Dim, 3.0f);

        int row = 0;
        for (const auto& a : articles)
        {
            const std::string key = "articles.row." + std::to_string(row++);
            // Rows out of the list are not drawn (the pieces are hidden, not clipped)
            if (y >= top and y + rowH <= y1)
            {
                if (a.slug == slug)
                    painter.rect(key + ".sel", 0.0f, y, width, rowH, Selected, 2.0f);
                painter.rect(key + ".edge", 16.0f, y + rowH - 1.0f, width - 32.0f, 1.0f, Grey, 3.0f);
                painter.text(key + ".title", 16.0f, y + 6.0f, painter.fit(a.title, width - 32.0f, "ui-bold"), Ink, 4.0f, "ui-bold");
                painter.text(key + ".row", 16.0f, y + lh + 10.0f, painter.fit(articleRowText(a), width - 32.0f, "ui", Painter::SmallScale), Dim, 4.0f, "ui", Painter::SmallScale);
                hit(0.0f, y, width, rowH, [this, target = a.slug]() { openArticle(target); });
            }
            y += rowH;
        }
        articlesContent = y + articlesScroll - top;
    }
}
