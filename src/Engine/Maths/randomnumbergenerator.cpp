#include "randomnumbergenerator.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <mutex>
#include <random>

#include "../logger.h"

namespace pg
{
    namespace
    {
        static constexpr char const * DOM = "Number Generator";

        // SplitMix64's step and output mix
        constexpr uint64_t golden = 0x9E3779B97F4A7C15ull;

        uint64_t mix(uint64_t z)
        {
            z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
            z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
            return z ^ (z >> 31);
        }

        // One lock for every generator, as before: the shared one may be drawn from by two threads
        std::mutex& syncMutex()
        {
            static std::mutex mutex;
            return mutex;
        }

        // An unsigned int element of a save, or false when it is missing
        bool readUnsigned(const UnserializedObject& object, const std::string& name, unsigned int& value)
        {
            // As defaultDeserialize finds a field: an attribute has no object name, so the name says nothing
            if (not object.find(name))
                return false;

            value = deserialize<unsigned int>(object[name]);
            return true;
        }
    }

    // The state, so a generator read back draws on where this one stopped. Two 32 bit halves: the
    // 64 bit integers of the format differ between desktop and wasm (size_t is 32 bits there)
    template <>
    void serialize(Archive& archive, const RandomNumberGenerator& generator)
    {
        LOG_THIS(DOM);

        archive.startSerialization("Number Generator");

        serialize(archive, "stateHigh", static_cast<unsigned int>(generator.getState() >> 32));
        serialize(archive, "stateLow", static_cast<unsigned int>(generator.getState() & 0xFFFFFFFFu));

        archive.endSerialization();
    }

    template <>
    RandomNumberGenerator deserialize(const UnserializedObject& serializedString)
    {
        LOG_THIS(DOM);

        // Nothing saved: a fresh seed, so two runs draw differently
        RandomNumberGenerator generator;

        if(serializedString.isNull())
        {
            LOG_INFO(DOM, "Random Number Generator is not in the serialized file.");
            return generator;
        }

        unsigned int high = 0;
        unsigned int low = 0;
        unsigned int seed = 0;

        if (readUnsigned(serializedString, "stateHigh", high) and readUnsigned(serializedString, "stateLow", low))
        {
            generator.setState((static_cast<uint64_t>(high) << 32) | low);
        }
        // The format before: a seed alone
        else if (readUnsigned(serializedString, "seed", seed))
        {
            generator.setSeed(seed);
        }
        else
        {
            LOG_ERROR(DOM, "Random Number Generator holds neither a state nor a seed");
        }

        return generator;
    }

    RandomNumberGenerator::RandomNumberGenerator() : RandomNumberGenerator(freshSeed())
    {
    }

    RandomNumberGenerator::RandomNumberGenerator(uint64_t seed) : seed(seed), state(seed)
    {
    }

    RandomNumberGenerator RandomNumberGenerator::fromSave()
    {
        return Serializer::getSerializer()->deserializeObject<RandomNumberGenerator>("Random Number Generator");
    }

    uint64_t RandomNumberGenerator::freshSeed()
    {
        // random_device may throw, or (old MinGW) give the same numbers every run: the clock and a
        // count of the calls are mixed in so two generators still start apart
        static std::atomic<uint64_t> calls{0};

        uint64_t value = 0;

        try
        {
            std::random_device device;
            value = (static_cast<uint64_t>(device()) << 32) ^ static_cast<uint64_t>(device());
        }
        catch (...)
        {
        }

        const auto ticks = static_cast<uint64_t>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
        const auto wall = static_cast<uint64_t>(std::chrono::system_clock::now().time_since_epoch().count());

        value ^= mix(ticks + golden);
        value ^= mix(wall ^ (calls.fetch_add(1) * golden));

        return mix(value);
    }

    uint64_t RandomNumberGenerator::next()
    {
        std::lock_guard<std::mutex> lock(syncMutex());

        state += golden;
        return mix(state);
    }

    double RandomNumberGenerator::nextDouble()
    {
        // The top 53 bits over 2^53: every value a double holds exactly, 1.0 never reached
        return static_cast<double>(next() >> 11) * (1.0 / 9007199254740992.0);
    }

    double RandomNumberGenerator::nextRange(double min, double max)
    {
        const double u = nextDouble();
        const double span = max - min;

        // A span past the largest double (-1e308 to 1e308) is scaled one end at a time
        const double result = std::isfinite(span) ? min + u * span : min + u * max - u * min;

        // Rounding may land on max itself when the span is wide beside min: the double just inside
        // (islessgreater is != without -Wfloat-equal's warning)
        if (not std::islessgreater(result, max) and std::islessgreater(max, min))
            return std::nextafter(max, min);

        return result;
    }

    int64_t RandomNumberGenerator::nextInt(int64_t min, int64_t max)
    {
        // Unsigned arithmetic: the span of [INT64_MIN, INT64_MAX] does not fit an int64_t
        const uint64_t range = static_cast<uint64_t>(max) - static_cast<uint64_t>(min) + 1;

        // Every 64 bit value: all of them fit
        if (range == 0)
            return static_cast<int64_t>(next());

        // 2^64 mod range: the draws below it are those that would make low values likelier, drawn again
        const uint64_t threshold = (0 - range) % range;

        uint64_t value = next();

        while (value < threshold)
            value = next();

        return static_cast<int64_t>(static_cast<uint64_t>(min) + value % range);
    }

    int RandomNumberGenerator::generateNumber()
    {
        return static_cast<int>(next() >> 33);
    }

    void RandomNumberGenerator::setSeed(uint64_t seed)
    {
        std::lock_guard<std::mutex> lock(syncMutex());

        this->seed = seed;
        this->state = seed;
    }
}