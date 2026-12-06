#pragma once

/**
 * @file cxx_literal.h
 * @brief Text pasted between the quotes of a C++ string literal, for what writes C++: the typed AST's
 * strings (typed_sz.cpp) and an export's payload (examples/PgCompiler/export.cpp).
 */

#include <cstdio>
#include <string>

namespace pg
{
    namespace aot
    {
        // A string as the body of a C++ string literal: a backslash and a quote escaped, a newline, a tab and
        // a carriage return as \n, \t, \r, any other byte outside printable ASCII as three octal digits (a
        // digit after it cannot extend it)
        inline std::string cxxLiteralBody(const std::string& text)
        {
            std::string out;

            for (unsigned char ch : text)
            {
                switch (ch)
                {
                    case '\\': out += "\\\\"; break;
                    case '"':  out += "\\\""; break;
                    case '\n': out += "\\n"; break;
                    case '\t': out += "\\t"; break;
                    case '\r': out += "\\r"; break;

                    default:
                        if (ch < 0x20 or ch >= 0x7f)
                        {
                            char octal[5];
                            std::snprintf(octal, sizeof(octal), "\\%03o", ch);
                            out += octal;
                        }
                        else
                            out += static_cast<char>(ch);
                }
            }

            return out;
        }
    }
}
