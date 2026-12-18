#pragma once

#include "Compiler/native_module.h"
#include <cmath>

namespace pg
{
    /**
     * Example Math Module
     * Provides mathematical constants and functions
     */
    class MathModule : public NativeModule
    {
    public:
        MathModule()
        {
            // Add mathematical constants
            addNativeVariable("PI", 3.14159265358979323846);
            addNativeVariable("E", 2.71828182845904523536);

            // Add mathematical functions
            addNativeFunction("sqrt", nativeSqrt, {floatOfFloat});
            addNativeFunction("abs", nativeAbs, {absInt, absFloat});
            addNativeFunction("pow", nativePow, {powSpec});
            addNativeFunction("floor", nativeFloor, {roundedSpec});
            addNativeFunction("ceil", nativeCeil, {roundedSpec});
            addNativeFunction("log10", nativeLog10, {log10Spec});

            // Add trigonometric functions
            addNativeFunction("sin", nativeSin, {floatOfFloat});
            addNativeFunction("cos", nativeCos, {floatOfFloat});
            addNativeFunction("tan", nativeTan, {floatOfFloat});
            addNativeFunction("atan2", nativeAtan2, {atan2Spec});
            addNativeFunction("asin", nativeAsin, {floatOfFloat});
            addNativeFunction("acos", nativeAcos, {floatOfFloat});
            addNativeFunction("atan", nativeAtan, {floatOfFloat});
        }

        // What each function takes and gives (native_spec.h): all Pure. sqrt and the trigonometric
        // ones take an int too, but are declared on floats, the types the inference pass knew them by
        static inline const NativeSpec floatOfFloat{"float", {Param("float").named("x")}, Pure | NoRaise};
        static inline const NativeSpec absInt{"int", {Param("int").named("x")}, Pure | NoRaise};
        static inline const NativeSpec absFloat{"float", {Param("float").named("x")}, Pure | NoRaise};
        static inline const NativeSpec powSpec{"float", {Param("int|float").named("base"), Param("int|float").named("exponent")}, Pure};
        // floor and ceil
        static inline const NativeSpec roundedSpec{"int", {Param("int|float").named("x")}, Pure};
        static inline const NativeSpec log10Spec{"float", {Param("int|float").named("x")}, Pure};
        static inline const NativeSpec atan2Spec{"float", {Param("float").named("y"), Param("float").named("x")}, Pure | NoRaise};

    private:
        // Base-10 logarithm, returned as a float
        // Errors: the argument is not a number
        // See also: pow, floor
        static Value nativeLog10(VM*, int argCount, Value* args)
        {
            if (argCount != 1 or not (IS_INT(args[0]) or IS_DOUBLE(args[0])))
            {
                throw std::runtime_error("log10 expects exactly 1 number");
            }
            const double x = IS_INT(args[0]) ? static_cast<double>(AS_INT(args[0])) : AS_DOUBLE(args[0]);
            return makeDoubleValue(std::log10(x));
        }

        // Square root
        // Errors: the argument is not a number
        // See also: pow, abs
        static Value nativeSqrt(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("sqrt expects exactly 1 argument");
            }

            if (IS_INT(args[0]))
            {
                return makeDoubleValue(std::sqrt(static_cast<double>(AS_INT(args[0]))));
            }
            else if (IS_DOUBLE(args[0]))
            {
                return makeDoubleValue(std::sqrt(AS_DOUBLE(args[0])));
            }

            throw std::runtime_error("sqrt expects a number");
        }

        // Absolute value
        // Errors: the argument is not a number, or it is the smallest int (-70368744177664), whose negation is outside the int range
        // See also: sqrt
        static Value nativeAbs(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("abs expects exactly 1 argument");
            }

            if (IS_INT(args[0]))
            {
                return makeIntValue(checkedInt(std::abs(AS_INT(args[0]))));
            }
            else if (IS_DOUBLE(args[0]))
            {
                return makeDoubleValue(std::fabs(AS_DOUBLE(args[0])));
            }

            throw std::runtime_error("abs expects a number");
        }

        // Power
        // Errors: an argument is not a number
        // See also: sqrt, log10
        static Value nativePow(VM*, int argCount, Value* args)
        {
            if (argCount != 2)
            {
                throw std::runtime_error("pow expects exactly 2 arguments");
            }

            double base = 0.0;
            double exponent = 0.0;

            if (IS_INT(args[0]))
                base = static_cast<double>(AS_INT(args[0]));
            else if (IS_DOUBLE(args[0]))
                base = AS_DOUBLE(args[0]);
            else
                throw std::runtime_error("pow expects numbers");

            if (IS_INT(args[1]))
                exponent = static_cast<double>(AS_INT(args[1]));
            else if (IS_DOUBLE(args[1]))
                exponent = AS_DOUBLE(args[1]);
            else
                throw std::runtime_error("pow expects numbers");

            return makeDoubleValue(std::pow(base, exponent));
        }

        // Floor
        // Errors: the argument is not a number, or it is a float outside the int range
        // See also: ceil, toInt
        static Value nativeFloor(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("floor expects exactly 1 argument");
            }

            if (IS_INT(args[0]))
            {
                return args[0]; // Already an integer
            }
            else if (IS_DOUBLE(args[0]))
            {
                const double whole = std::floor(AS_DOUBLE(args[0]));

                if (not doubleFitsInt(whole))
                    throw std::runtime_error("floor: the float is past the int range");

                return makeIntValue(static_cast<int64_t>(whole));
            }

            throw std::runtime_error("floor expects a number");
        }

        // Ceiling
        // Errors: the argument is not a number, or it is a float outside the int range
        // See also: floor, toInt
        static Value nativeCeil(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("ceil expects exactly 1 argument");
            }

            if (IS_INT(args[0]))
            {
                return args[0]; // Already an integer
            }
            else if (IS_DOUBLE(args[0]))
            {
                const double whole = std::ceil(AS_DOUBLE(args[0]));

                if (not doubleFitsInt(whole))
                    throw std::runtime_error("ceil: the float is past the int range");

                return makeIntValue(static_cast<int64_t>(whole));
            }

            throw std::runtime_error("ceil expects a number");
        }

        // Sine (radians)
        // Errors: the argument is not a number
        // See also: cos, asin
        static Value nativeSin(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("sin expects exactly 1 argument");
            }

            if (IS_INT(args[0]))
            {
                return makeDoubleValue(std::sin(static_cast<double>(AS_INT(args[0]))));
            }
            else if (IS_DOUBLE(args[0]))
            {
                return makeDoubleValue(std::sin(AS_DOUBLE(args[0])));
            }

            throw std::runtime_error("sin expects a number");
        }

        // Cosine (radians)
        // Errors: the argument is not a number
        // See also: sin, acos
        static Value nativeCos(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("cos expects exactly 1 argument");
            }

            if (IS_INT(args[0]))
            {
                return makeDoubleValue(std::cos(static_cast<double>(AS_INT(args[0]))));
            }
            else if (IS_DOUBLE(args[0]))
            {
                return makeDoubleValue(std::cos(AS_DOUBLE(args[0])));
            }

            throw std::runtime_error("cos expects a number");
        }

        // Tangent (radians)
        // Errors: the argument is not a number
        // See also: atan, atan2
        static Value nativeTan(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("tan expects exactly 1 argument");
            }

            if (IS_INT(args[0]))
            {
                return makeDoubleValue(std::tan(static_cast<double>(AS_INT(args[0]))));
            }
            else if (IS_DOUBLE(args[0]))
            {
                return makeDoubleValue(std::tan(AS_DOUBLE(args[0])));
            }

            throw std::runtime_error("tan expects a number");
        }

        // Arc tangent 2 (returns angle in radians from x,y coordinates)
        // Errors: an argument is not a number
        // See also: atan
        static Value nativeAtan2(VM*, int argCount, Value* args)
        {
            if (argCount != 2)
            {
                throw std::runtime_error("atan2 expects exactly 2 arguments (y, x)");
            }

            double y = 0.0;
            double x = 0.0;

            if (IS_INT(args[0]))
                y = static_cast<double>(AS_INT(args[0]));
            else if (IS_DOUBLE(args[0]))
                y = AS_DOUBLE(args[0]);
            else
                throw std::runtime_error("atan2 expects numbers");

            if (IS_INT(args[1]))
                x = static_cast<double>(AS_INT(args[1]));
            else if (IS_DOUBLE(args[1]))
                x = AS_DOUBLE(args[1]);
            else
                throw std::runtime_error("atan2 expects numbers");

            return makeDoubleValue(std::atan2(y, x));
        }

        // Arc sine (radians)
        // Errors: the argument is not a number
        // See also: sin, acos
        static Value nativeAsin(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("asin expects exactly 1 argument");
            }

            if (IS_INT(args[0]))
            {
                return makeDoubleValue(std::asin(static_cast<double>(AS_INT(args[0]))));
            }
            else if (IS_DOUBLE(args[0]))
            {
                return makeDoubleValue(std::asin(AS_DOUBLE(args[0])));
            }

            throw std::runtime_error("asin expects a number");
        }

        // Arc cosine (radians)
        // Errors: the argument is not a number
        // See also: cos, asin
        static Value nativeAcos(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("acos expects exactly 1 argument");
            }

            if (IS_INT(args[0]))
            {
                return makeDoubleValue(std::acos(static_cast<double>(AS_INT(args[0]))));
            }
            else if (IS_DOUBLE(args[0]))
            {
                return makeDoubleValue(std::acos(AS_DOUBLE(args[0])));
            }

            throw std::runtime_error("acos expects a number");
        }

        // Arc tangent (radians)
        // Errors: the argument is not a number
        // See also: atan2, tan
        static Value nativeAtan(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("atan expects exactly 1 argument");
            }

            if (IS_INT(args[0]))
            {
                return makeDoubleValue(std::atan(static_cast<double>(AS_INT(args[0]))));
            }
            else if (IS_DOUBLE(args[0]))
            {
                return makeDoubleValue(std::atan(AS_DOUBLE(args[0])));
            }

            throw std::runtime_error("atan expects a number");
        }
    };
}