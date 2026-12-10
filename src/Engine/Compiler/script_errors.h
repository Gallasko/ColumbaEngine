#pragma once

#include <functional>
#include <string>

#include "logger.h"

namespace pg
{
    // What a script tells the host: its errors and its prints. Every seam is off until set.
    //
    // Threads: set the sinks before any script runs; they are not guarded. On desktop scripts run on the
    // ECS worker threads, so a sink may be called from several threads at once. The playground's sinks
    // have no lock and rely on its build having no threads (the same goes for
    // EntitySystem::setHookErrorHandler).
    //
    // Script errors the visitor must see. LOG_ERROR is compiled out of web Release builds, so the
    // script-facing error sites call LOG_SCRIPT_ERROR, which also hands the text to this sink.
    // An empty function means no sink.
    void setScriptErrorSink(std::function<void(const std::string& text)> sink);
    bool hasScriptErrorSink();

    // Does nothing without a sink
    void reportScriptError(const std::string& text);

    // The script's own prints, one call per print with its line (no trailing newline). With a sink
    // the print native hands the line here and writes nothing to stdout, so the host can tell the
    // script's prints from the engine's own stdout lines. An empty function means no sink.
    void setScriptPrintSink(std::function<void(const std::string& line)> sink);
    bool hasScriptPrintSink();

    // Does nothing without a sink
    void reportScriptPrint(const std::string& line);
}

// What LOG_ERROR does, plus the sink when one is set. One expression, like the logger's macros;
// msg is built only when a sink is set (or logging is on, through LOG_ERROR).
#define LOG_SCRIPT_ERROR(scope, msg) \
    (pg::hasScriptErrorSink() ? pg::reportScriptError(std::string(pg::Strfy() << msg)) : (void)0, LOG_ERROR(scope, msg))
