#pragma once

#include <functional>
#include <string>

#include "logger.h"

namespace pg
{
    // Script errors the visitor must see. LOG_ERROR is compiled out of web Release builds, so the
    // script-facing error sites call LOG_SCRIPT_ERROR, which also hands the text to this sink.
    // An empty function means no sink.
    void setScriptErrorSink(std::function<void(const std::string& text)> sink);
    bool hasScriptErrorSink();

    // Does nothing without a sink
    void reportScriptError(const std::string& text);
}

// What LOG_ERROR does, plus the sink when one is set. One expression, like the logger's macros;
// msg is built only when a sink is set (or logging is on, through LOG_ERROR).
#define LOG_SCRIPT_ERROR(scope, msg) \
    (pg::hasScriptErrorSink() ? pg::reportScriptError(std::string(pg::Strfy() << msg)) : (void)0, LOG_ERROR(scope, msg))
