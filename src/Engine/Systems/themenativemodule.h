#pragma once

#include <cstdio>
#include <string>

#include "Compiler/vm.h"
#include "Compiler/native_module.h"

#include "UI/themesystem.h"

namespace pg
{
    /**
     * Theme Module
     * Lets a script load a theme file, switch the current theme and read its tokens
     */
    class ThemeNativeModule : public NativeModule
    {
    public:
        ThemeNativeModule(ThemeSystem* theme)
        {
            // Switches the current theme, returns whether the theme id is known
            // Errors: an argument that is not a string
            // See also: getCurrentTheme, hasTheme, loadTheme
            addNativeFunction("setCurrentTheme", [theme](VM* vm, int argCount, Value* args) -> Value {
                const auto name = getStringArg(vm, "setCurrentTheme", argCount, args);

                const bool known = theme->theme().hasThemeId(name);

                if (known)
                    theme->setTheme(name);

                return makeBoolValue(known);
            }, {setCurrentThemeSpec});

            // The id of the current theme
            // See also: setCurrentTheme
            addNativeFunction("getCurrentTheme", [theme](VM* vm, int argCount, Value*) -> Value {
                if (argCount != 0)
                {
                    throw std::runtime_error("getCurrentTheme expects no argument");
                }

                return vm->createString(theme->currentTheme());
            }, {getCurrentThemeSpec});

            // Whether a theme id is known
            // Errors: an argument that is not a string
            // See also: setCurrentTheme, loadTheme
            addNativeFunction("hasTheme", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeBoolValue(theme->theme().hasThemeId(getStringArg(vm, "hasTheme", argCount, args)));
            }, {hasThemeSpec});

            // Loads a theme file, returns whether it parsed without errors
            // Errors: an argument that is not a string
            // See also: setCurrentTheme, getThemeColor
            addNativeFunction("loadTheme", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeBoolValue(theme->loadTheme(getStringArg(vm, "loadTheme", argCount, args)));
            }, {loadThemeSpec});

            // A color token of the current theme as "#rrggbbaa"
            // Errors: an argument that is not a string
            // See also: getThemeSpacing, getThemeOpacity, loadTheme
            addNativeFunction("getThemeColor", [theme](VM* vm, int argCount, Value* args) -> Value {
                const auto color = theme->color(getStringArg(vm, "getThemeColor", argCount, args));

                char text[10];
                std::snprintf(text, sizeof(text), "#%02x%02x%02x%02x", static_cast<int>(color.x), static_cast<int>(color.y), static_cast<int>(color.z), static_cast<int>(color.w));

                return vm->createString(std::string(text));
            }, {getThemeColorSpec});

            // A spacing token of the current theme ("space-3" gives 12)
            // Errors: an argument that is not a string
            // See also: getThemeBorder, getThemeRadius
            addNativeFunction("getThemeSpacing", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeDoubleValue(theme->spacing(getStringArg(vm, "getThemeSpacing", argCount, args)));
            }, {themeTokenSpec});

            // A border width token of the current theme ("border-rule" gives 2)
            // Errors: an argument that is not a string
            // See also: getThemeRadius, getThemeSpacing
            addNativeFunction("getThemeBorder", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeDoubleValue(theme->border(getStringArg(vm, "getThemeBorder", argCount, args)));
            }, {themeTokenSpec});

            // A corner radius token of the current theme ("radius-none" gives 0)
            // Errors: an argument that is not a string
            // See also: getThemeBorder, getThemeSpacing
            addNativeFunction("getThemeRadius", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeDoubleValue(theme->radius(getStringArg(vm, "getThemeRadius", argCount, args)));
            }, {themeTokenSpec});

            // An opacity token of the current theme ("opacity-hatch" gives 0.4)
            // Errors: an argument that is not a string
            // See also: getThemeColor
            addNativeFunction("getThemeOpacity", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeDoubleValue(theme->opacity(getStringArg(vm, "getThemeOpacity", argCount, args)));
            }, {themeTokenSpec});
        }

        // What each function takes and gives (native_spec.h). All read or set the theme system's state,
        // outside their arguments, so a call is neither dropped nor moved. setCurrentTheme sends
        // ThemeChangedEvent when the theme changes, and a listener of it may run anything
        static inline const NativeSpec setCurrentThemeSpec{"bool", {Param("string").named("id")}, RunsScripts};
        static inline const NativeSpec getCurrentThemeSpec{"string", {}, Outside};
        static inline const NativeSpec hasThemeSpec{"bool", {Param("string").named("id")}, Outside};
        // Reads the file, replaces the theme data and may move the current theme to the file's first
        static inline const NativeSpec loadThemeSpec{"bool", {Param("string").named("path")}, Outside};
        static inline const NativeSpec getThemeColorSpec{"string", {Param("string").named("token")}, Outside};
        // getThemeSpacing, getThemeBorder, getThemeRadius and getThemeOpacity: always a float (makeDoubleValue)
        static inline const NativeSpec themeTokenSpec{"float", {Param("string").named("token")}, Outside};

    private:
        static std::string getStringArg(VM* vm, const std::string& function, int argCount, Value* args)
        {
            if (argCount != 1 or not IS_STRING(args[0]))
            {
                throw std::runtime_error(function + " expects exactly 1 string argument");
            }

            return vm->asString(args[0]);
        }
    };
}
