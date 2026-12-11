#pragma once

#include <cstdint>
#include <memory>

#include "../serialization.h"

namespace pg
{
    /// Lightweight seedable xorshift32 RNG for local, deterministic/reproducible
    /// use (e.g. procedural generation), as opposed to the global RandomNumberGenerator singleton.
    struct LocalRng
    {
        uint32_t state;

        explicit LocalRng(uint32_t seed) : state(seed ? seed : 0x1u) {}

        uint32_t next()
        {
            uint32_t x = state;
            x ^= x << 13;
            x ^= x >> 17;
            x ^= x << 5;
            state = x;
            return x;
        }

        // Inclusive range.
        int rangeInt(int lo, int hi)
        {
            if (hi <= lo)
                return lo;
            return lo + static_cast<int>(next() % static_cast<uint32_t>(hi - lo + 1));
        }

        // [0, 1)
        float unitFloat()
        {
            return (next() & 0xFFFFFFu) / static_cast<float>(0x1000000);
        }
    };

    /// The engine's shared generator, behind the script "random" module.
    ///
    /// SplitMix64 (Steele, Lea and Flood, 2014): a 64 bit state moved by integer arithmetic alone, so
    /// a seed gives the same draws on every platform (desktop, wasm, Android), which C rand() did not
    /// promise. A generator made without a seed takes one from std::random_device and the clock, so
    /// two runs draw differently; setSeed makes the draws that follow depend on the seed alone.
    class RandomNumberGenerator
    {
    public:
        /// The shared generator: the state saved as "Random Number Generator" in global.sz when there
        /// is one, else a fresh seed. No engine code saves it: C++ code that wants the sequence to go on
        /// across runs saves *generator() itself (Serializer::serializeObject).
        static std::unique_ptr<RandomNumberGenerator>& generator() { static auto generator = std::make_unique<RandomNumberGenerator>(fromSave()); return generator; }

        /// Seeded from freshSeed(): two generators made apart draw apart
        RandomNumberGenerator();

        /// Seeded with seed: the same seed gives the same draws on every platform
        explicit RandomNumberGenerator(uint64_t seed);

        /// The next 64 random bits
        uint64_t next();

        /// In [0, 1): 53 random bits, never 1.0
        double nextDouble();

        /// In [min, max): never max (min when min == max; the same holds with min above max)
        double nextRange(double min, double max);

        /// In [min, max], both included, each value as likely (rejection sampling, no modulo bias).
        /// The caller checks min <= max.
        int64_t nextInt(int64_t min, int64_t max);

        /// In [0, 2^31 - 1]
        int generateNumber();

        /// The draws that follow depend on seed alone
        void setSeed(uint64_t seed);
        inline uint64_t getSeed() const { return seed; }

        /// Where the sequence is: a generator given this state draws what this one draws next
        inline uint64_t getState() const { return state; }
        inline void setState(uint64_t value) { state = value; }

        /// A seed from std::random_device mixed with the clock and a call count
        static uint64_t freshSeed();

    private:
        static RandomNumberGenerator fromSave();

        uint64_t seed = 0;
        uint64_t state = 0;
    };

    template <>
    void serialize(Archive& archive, const RandomNumberGenerator& generator);

    template <>
    RandomNumberGenerator deserialize(const UnserializedObject& serializedString);

}