#pragma once

#include "Compiler/native_module.h"
#include "Maths/randomnumbergenerator.h"
#include <cmath>
#include <random>

namespace pg
{
    /**
     * Random Number Generation Module
     * Provides random number generation functions for scripts
     */
    class RandomModule : public NativeModule
    {
    public:
        RandomModule()
        {
            // Add random number generation functions
            addNativeFunction("random", nativeRandom, {randomSpec});
            addNativeFunction("randomRange", nativeRandomRange, {randomRangeSpec});
            addNativeFunction("randomInt", nativeRandomInt, {randomIntSpec});
            addNativeFunction("randomSeed", nativeRandomSeed, {randomSeedSpec});
        }

        // What each function takes and gives (native_spec.h): all read or set the generator's state,
        // outside their arguments, so a call is neither dropped nor moved
        static inline const NativeSpec randomSpec{"float", {}, Outside};
        static inline const NativeSpec randomRangeSpec{"float", {Param("int|float").named("min"), Param("int|float").named("max")}, Outside};
        static inline const NativeSpec randomIntSpec{"int", {Param("int|float").named("min"), Param("int|float").named("max")}, Outside};
        static inline const NativeSpec randomSeedSpec{"none", {Param("int|float").named("seed")}, Outside};

    private:
        // A float to an int64_t as a cast would truncate it, kept defined where the cast is not:
        // NaN gives 0, values past the ends give the ends (the same on every platform)
        static int64_t truncatedInt(double value)
        {
            if (std::isnan(value))
                return 0;

            if (value >= 9223372036854775807.0)
                return INT64_MAX;

            if (value <= -9223372036854775808.0)
                return INT64_MIN;

            return static_cast<int64_t>(value);
        }

        // Return a random float from 0.0 (inclusive) to 1.0 (exclusive)
        // See also: randomRange, randomInt, randomSeed
        static Value nativeRandom(VM*, int argCount, Value*)
        {
            if (argCount != 0)
            {
                throw std::runtime_error("random expects no arguments");
            }

            return makeDoubleValue(RandomNumberGenerator::generator()->nextDouble());
        }

        // Return a random float from min (inclusive) to max (exclusive)
        // Errors: an argument is not a number
        // See also: random, randomInt
        static Value nativeRandomRange(VM*, int argCount, Value* args)
        {
            if (argCount != 2)
            {
                throw std::runtime_error("randomRange expects exactly 2 arguments (min, max)");
            }

            double min = 0.0;
            double max = 0.0;

            if (IS_INT(args[0]))
                min = static_cast<double>(AS_INT(args[0]));
            else if (IS_DOUBLE(args[0]))
                min = AS_DOUBLE(args[0]);
            else
                throw std::runtime_error("randomRange expects numbers");

            if (IS_INT(args[1]))
                max = static_cast<double>(AS_INT(args[1]));
            else if (IS_DOUBLE(args[1]))
                max = AS_DOUBLE(args[1]);
            else
                throw std::runtime_error("randomRange expects numbers");

            return makeDoubleValue(RandomNumberGenerator::generator()->nextRange(min, max));
        }

        // Return a random integer from min to max, both inclusive, with every value equally likely
        // (a float argument is truncated toward zero)
        // Errors: an argument is not a number, or min is greater than max
        // See also: randomRange, randomSeed
        static Value nativeRandomInt(VM*, int argCount, Value* args)
        {
            if (argCount != 2)
            {
                throw std::runtime_error("randomInt expects exactly 2 arguments (min, max)");
            }

            int64_t min = 0;
            int64_t max = 0;

            if (IS_INT(args[0]))
                min = AS_INT(args[0]);
            else if (IS_DOUBLE(args[0]))
                min = truncatedInt(AS_DOUBLE(args[0]));
            else
                throw std::runtime_error("randomInt expects numbers");

            if (IS_INT(args[1]))
                max = AS_INT(args[1]);
            else if (IS_DOUBLE(args[1]))
                max = truncatedInt(AS_DOUBLE(args[1]));
            else
                throw std::runtime_error("randomInt expects numbers");

            if (min > max)
            {
                throw std::runtime_error("randomInt: min must be less than or equal to max");
            }

            return makeIntValue(RandomNumberGenerator::generator()->nextInt(min, max));
        }

        // Set the seed, so that the values drawn afterwards are the same for a given seed on every platform
        // (without a seed, a program draws different values on every run; a float seed is truncated toward zero)
        // Errors: the seed is not a number
        // See also: random, randomInt
        static Value nativeRandomSeed(VM*, int argCount, Value* args)
        {
            if (argCount != 1)
            {
                throw std::runtime_error("randomSeed expects exactly 1 argument");
            }

            int64_t seed = 0;

            if (IS_INT(args[0]))
                seed = AS_INT(args[0]);
            else if (IS_DOUBLE(args[0]))
                seed = truncatedInt(AS_DOUBLE(args[0]));
            else
                throw std::runtime_error("randomSeed expects a number");

            RandomNumberGenerator::generator()->setSeed(static_cast<uint64_t>(seed));

            return makeNoneValue();
        }
    };
}
