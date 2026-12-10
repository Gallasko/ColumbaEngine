#include "stdafx.h"

#include "script_errors.h"

namespace pg
{
    namespace
    {
        std::function<void(const std::string&)> errorSink;
    }

    void setScriptErrorSink(std::function<void(const std::string& text)> sink)
    {
        errorSink = std::move(sink);
    }

    bool hasScriptErrorSink()
    {
        return static_cast<bool>(errorSink);
    }

    void reportScriptError(const std::string& text)
    {
        if (errorSink)
            errorSink(text);
    }
}
