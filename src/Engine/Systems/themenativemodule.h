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
            // Switches to the theme with the given id and returns whether that id is known
            //
            // An unknown id leaves the current theme unchanged.
            // Errors: the argument is not a string
            // See also: getCurrentTheme, hasTheme, loadTheme
            addNativeFunction("setCurrentTheme", [theme](VM* vm, int argCount, Value* args) -> Value {
                const auto name = getStringArg(vm, "setCurrentTheme", argCount, args);

                const bool known = theme->theme().hasThemeId(name);

                if (known)
                    theme->setTheme(name);

                return makeBoolValue(known);
            }, {setCurrentThemeSpec});

            // Returns the id of the current theme
            // See also: setCurrentTheme
            addNativeFunction("getCurrentTheme", [theme](VM* vm, int argCount, Value*) -> Value {
                if (argCount != 0)
                {
                    throw std::runtime_error("getCurrentTheme expects no argument");
                }

                return vm->createString(theme->currentTheme());
            }, {getCurrentThemeSpec});

            // Returns whether a theme id is known
            // Errors: the argument is not a string
            // See also: setCurrentTheme, loadTheme
            addNativeFunction("hasTheme", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeBoolValue(theme->theme().hasThemeId(getStringArg(vm, "hasTheme", argCount, args)));
            }, {hasThemeSpec});

            // Loads a theme file and returns whether it parsed without errors
            // Errors: the argument is not a string
            // See also: setCurrentTheme, getThemeColor
            addNativeFunction("loadTheme", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeBoolValue(theme->loadTheme(getStringArg(vm, "loadTheme", argCount, args)));
            }, {loadThemeSpec});

            // Returns a color token of the current theme as a "#rrggbbaa" string
            // Errors: the argument is not a string
            // See also: getThemeSpacing, getThemeOpacity, loadTheme
            addNativeFunction("getThemeColor", [theme](VM* vm, int argCount, Value* args) -> Value {
                const auto color = theme->color(getStringArg(vm, "getThemeColor", argCount, args));

                char text[10];
                std::snprintf(text, sizeof(text), "#%02x%02x%02x%02x", static_cast<int>(color.x), static_cast<int>(color.y), static_cast<int>(color.z), static_cast<int>(color.w));

                return vm->createString(std::string(text));
            }, {getThemeColorSpec});

            // Returns a spacing token of the current theme (for example, "space-3" returns 12)
            // Errors: the argument is not a string
            // See also: getThemeBorder, getThemeRadius
            addNativeFunction("getThemeSpacing", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeDoubleValue(theme->spacing(getStringArg(vm, "getThemeSpacing", argCount, args)));
            }, {themeTokenSpec});

            // Returns a border width token of the current theme (for example, "border-rule" returns 2)
            // Errors: the argument is not a string
            // See also: getThemeRadius, getThemeSpacing
            addNativeFunction("getThemeBorder", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeDoubleValue(theme->border(getStringArg(vm, "getThemeBorder", argCount, args)));
            }, {themeTokenSpec});

            // Returns a corner radius token of the current theme (for example, "radius-none" returns 0)
            // Errors: the argument is not a string
            // See also: getThemeBorder, getThemeSpacing
            addNativeFunction("getThemeRadius", [theme](VM* vm, int argCount, Value* args) -> Value {
                return makeDoubleValue(theme->radius(getStringArg(vm, "getThemeRadius", argCount, args)));
            }, {themeTokenSpec});

            // Returns an opacity token of the current theme (for example, "opacity-hatch" returns 0.4)
            // Errors: the argument is not a string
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
