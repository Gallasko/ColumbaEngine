#pragma once

#include "ECS/entitysystem.h"
#include "ECS/entitysystem_fwd.h"
#include "Input/inputcomponent.h"
#include "Input/sdlevents.h"
#include "UI/texteditor/texteditor.h"

#include "model/console.h"
#include "model/files.h"
#include "model/preview.h"
#include "model/runner.h"
#include "model/screen.h"
#include "painter.h"

#include <deque>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace writer
{
    struct WriterPaths
    {
        std::string engine;     // the repository: release/PgCompilerBootstrap, tools/writer/article.pg
        std::string site;       // $ARTICLE_SITE or the author's site
        std::string writer;     // <site>/writer
    };

    // Layout B over the `article` tool: the pipeline strip and its main button on top, the files on
    // the left, the editor in the middle with its status line, the log at the bottom
    struct WriterSystem : public pg::System<pg::InitSys, pg::Listener<pg::OnMouseClick>, pg::Listener<pg::OnMouseMove>,
        pg::Listener<pg::OnSDLMouseWheel>, pg::Listener<pg::ResizeEvent>, pg::Listener<pg::TextEditorChanged>,
        pg::Listener<pg::TextEditorSaveRequested>, pg::Listener<pg::TextEditorSubmitted>, pg::Listener<pg::OnFocus>,
        pg::Listener<pg::OnSDLScanCode>>
    {
        WriterSystem(WriterPaths paths, float width, float height);

        std::string getSystemName() const override { return "Writer System"; }

        void init() override;
        void execute() override;
        // The open file's unsaved edits written before the window goes (<path>.unsaved when the
        // file changed on disk meanwhile)
        void onShutdown() override;

        void onEvent(const pg::OnMouseClick& event) override;
        void onEvent(const pg::OnMouseMove& event) override;
        void onEvent(const pg::OnSDLMouseWheel& event) override;
        void onEvent(const pg::ResizeEvent& event) override;
        void onEvent(const pg::TextEditorChanged& event) override;
        void onEvent(const pg::TextEditorSaveRequested& event) override;
        void onEvent(const pg::TextEditorSubmitted& event) override;
        // The keyboard stays in a text field: a click on a button or on nothing gives the focus to
        // the window, and it comes back to the field that had it
        void onEvent(const pg::OnFocus& event) override;
        // Ctrl+L in the editor: the keyboard to the console (the selection kept); Escape there: back
        void onEvent(const pg::OnSDLScanCode& event) override;

    protected:
        enum class LogKind { Plain, Err, Command, Done, Failed };
        struct LogLine { std::string text; LogKind kind; };
        struct Hit { float x, y, w, h; std::function<void()> action; };
        struct Confirm { std::string question; std::vector<std::string> args; };

        // Articles and files
        void loadArticles();
        void openArticle(const std::string& slug);
        void refreshState();
        void openRel(const std::string& rel);
        // By value: saving the open file first can list the files again, and `entry` is often one of them
        void openEntry(FileEntry entry, const std::optional<std::string>& text = std::nullopt);
        void openPosts();
        bool save();
        void checkDisk();

        // The screens: the home (its Articles and Ideas tabs) and an article. showScreen saves the
        // open file first (refused: nothing changes), shows the editor or the tab's fields, and
        // sends the keyboard to the screen's text field (none on the Articles tab)
        enum class Mode { Home, Article };
        enum class Tab { Articles, Ideas };
        bool showScreen(Mode next, Tab nextTab);
        void layoutHome(float y0, float y1);
        void layoutArticles(float y0, float y1);

        // The Ideas tab, the preview
        void loadIdeas();
        void reloadArticles();
        void scan(bool again);
        void addIdea();
        void openPreview();
        std::string fieldText(pg::_unique_id id);
        void placeField(pg::_unique_id id, float x, float y, float w, float h);
        void layoutIdeas(float y0, float y1);
        void layoutIdeaPanel(float x, float y0, float y1);
        // The idea read in the right column (0: back to My idea); false when its unsaved notes
        // cannot be sent now (a command runs), and nothing changes
        bool readIdea(int id);
        // Sends the read idea's notes when changed; false when they cannot be sent now
        bool leaveReadNotes();
        void saveReadNotes();
        void refreshReading();
        // The idea read has a story.md: its panel edits that file instead of the notes
        const Idea* readIdeaEntry() const;
        bool readingStory() const;
        // story.md written from the panel, never over a file changed since it was loaded (the text
        // then goes to story-unsaved.md beside it); now: at shutdown, the window waits
        bool saveStoryPanel(const std::string& text, bool now);
        void showIdeaFields(bool ideasTab);
        bool isTextField(pg::_unique_id id) const;

        // The article's right column: the outline (its chapters, what each answers, plan changed)
        // and the console (the conversation with Claude, the proposal, the request)
        void loadConversation();
        // The pending proposal as it would make each file (asked of the tool), and the editor
        // showing the open file as a diff of it, read-only, while it is pending and shown
        void loadProposalView();
        void refreshEditorView();
        void sendAsk();
        // The editor's selection when it is in a file of the article, for a request about it
        std::optional<Selection> currentSelection();
        // The file a request is about: the open file of the article, "" for none
        std::string consoleFile() const;
        void showConsoleFields(bool article);
        // The author's change to a saved or opened file, recorded in the history (never while a
        // command runs: the command records it first)
        void recordEdit(bool outside);
        // The figure of the visual marker the editor's cursor is in (a chapter's own file only)
        struct FigureHere { int chapter = 0; std::string marker; const Figure* figure = nullptr; };
        std::optional<FigureHere> figureHere();
        // The Figures card above the request, from `bottom` up; returns its top
        float layoutFigureCard(const FigureHere& here, float x0, float w, float bottom);
        void layoutOutline(float x, float y0, float y1);
        void layoutConsole(float x, float y0, float y1);

        // Commands
        void requestRun(const std::vector<std::string>& args, const std::string& question);
        // The instructions bar a draft asks through: run with what the author wrote, or close it
        void startDraft();
        void closeInstructions();
        void run(const std::vector<std::string>& args);
        void onFinished(const RunnerEvent& event);
        void addLog(const std::string& text, LogKind kind);

        // Drawing
        void layout();
        void layoutTop(float y, float h);
        void layoutStrip(float y, float h);
        void layoutFiles(float y0, float y1);
        void layoutEditor(float y0, float y1);
        void layoutLog(float y0, float y1);
        void button(const std::string& key, float x, float y, float w, float h, const std::string& label, bool enabled, std::function<void()> action, float z = 2.0f);
        void link(const std::string& key, float x, float y, const std::string& label, bool enabled, std::function<void()> action, float* advance);
        void hit(float x, float y, float w, float h, std::function<void()> action) { hits.push_back({x, y, w, h, std::move(action)}); }

        pg::TextEditorComponent* editor();
        double nowMs() const;
        std::string articleDir() const { return paths.writer + "/articles/" + slug; }

        WriterPaths paths;
        float width, height;
        Painter painter{nullptr};
        std::unique_ptr<CommandRunner> runner;
        std::unique_ptr<PreviewLauncher> preview;

        AppState app;
        std::string slug;
        std::vector<ArticleEntry> articles;
        std::vector<FileEntry> files;

        bool hasOpen = false;
        FileEntry open;
        std::string known;              // the open file's text as last read or saved
        int markers = 0;
        size_t cursorLine = 0;

        pg::_unique_id editorId = 0;
        pg::_unique_id typingField = 0;     // the text field the keyboard goes to
        bool refocus = false;               // the window took the focus: give it back
        Autosave autosave;
        Autosave liveMirror;                // the unsaved text copied for the preview, 0.3 s after a change
        double lastDiskCheck = 0.0;
        bool diskBar = false;
        bool savedDuringCommand = false;    // the open file saved while a command ran
        std::optional<Confirm> confirm;
        std::optional<Confirm> instructions;     // a draft waiting for the author's instructions

        std::deque<LogLine> log;
        std::vector<Hit> hits;
        float filesScroll = 0.0f, filesContent = 0.0f;
        float mouseX = 0.0f, mouseY = 0.0f;
        bool hoverTitle = false;
        Mode mode = Mode::Home;
        Tab tab = Tab::Articles;
        float articlesScroll = 0.0f, articlesContent = 0.0f;
        std::vector<Idea> ideas;
        float ideasScroll = 0.0f, ideasContent = 0.0f;
        pg::_unique_id daysField = 0, directionField = 0, noteField = 0;
        // The Ideas tab's right column: My idea (a title, notes), or the idea read (its text, its notes)
        pg::_unique_id titleField = 0, notesField = 0, readInfoField = 0, readNotesField = 0;
        int readingId = 0;                  // the idea read, 0 for My idea
        bool readNotesDirty = false;        // its notes changed and not sent yet
        Autosave notesAutosave;             // they are sent 2 s after the last change
        bool panelStory = false;            // the panel was filled with the idea's story.md, not its notes
        std::string panelSlug, panelLoaded; // that story's article, and the text it was filled with
        std::vector<std::string> afterNotes;    // a command waiting for the notes to be sent first
        float listW = 0.0f;                 // the Ideas list's width
        // The console: the conversation shown, the proposal's box, the request typed
        pg::_unique_id conversationField = 0, proposalField = 0, consoleInput = 0;
        pg::_unique_id figurePathField = 0;     // the file "Use a file" takes
        std::string drawAfterSave;          // a figure's description saved: drawn again when idle
        Conversation conversation;
        std::optional<ProposalView> proposalView;
        bool diffShown = true;              // the author's choice: the proposal shown in the editor
        bool showingDiff = false;           // the editor holds the diff now, not the file
        size_t diffAt = 0;                  // the diff's first changed line, kept in view
        std::string shownConversation, shownProposal;
        std::string lastRequest;            // put back in the input when its turn failed
        std::pair<pg::texteditor::TextPos, pg::texteditor::TextPos> lastSelection;
        float outlineScroll = 0.0f, outlineContent = 0.0f, outlineTop = 0.0f, outlineBottom = 0.0f;
        bool started = false;
        bool needsLayout = true;
        std::string lastStateError;

        static constexpr float ConsoleW = 380.0f;
        static constexpr float TopH = 40.0f, StripH = 60.0f, FilesW = 260.0f, StatusH = 22.0f, LogH = 130.0f, BarH = 30.0f;
        static constexpr size_t LogKept = 200, LogShown = 6;
    };
}
