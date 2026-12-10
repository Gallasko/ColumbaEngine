#include "stdafx.h"

#include "script_errors.h"

namespace pg
{
    namespace
    {
        std::function<void(const std::string&)> errorSink;
        std::function<void(const std::string&)> printSink;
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

    void setScriptPrintSink(std::function<void(const std::string& line)> sink)
    {
        printSink = std::move(sink);
    }

    bool hasScriptPrintSink()
    {
        return static_cast<bool>(printSink);
    }

    void reportScriptPrint(const std::string& line)
    {
        if (printSink)
            printSink(line);
    }
}
