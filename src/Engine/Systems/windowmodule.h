#pragma once

#include <chrono>
#include <stdexcept>

#include "Compiler/native_module.h"
#include "Compiler/vm.h"
#include "Systems/windowrequests.h"

namespace pg
{
    /**
     * Window Module
     * Sets the window's title, size and clear colour, and reads its size, its timings and a clock
     *
     * Each change is a request that the window applies at its next frame, on the main thread, so a hook may
     * make it from any thread. size() returns the size the window last reported, so it returns a new size
     * only after the frame that applies it.
     */
    class WindowModule : public NativeModule
    {
    public:
        WindowModule(WindowRequests* requestsRef)
        {
            WindowRequests* requests = requestsRef;

            /** setTitle(text): sets the window's title
             * Errors: the title is not a string
             */
            addNativeFunction("setTitle", [requests](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 1 or not IS_STRING(args[0]))
                    throw std::runtime_error("setTitle expects 1 argument: the title, a string");

                requests->setTitle(vm->asString(args[0]));

                return makeNoneValue();
            }, {setTitleSpec});

            /** setSize(width, height): resizes the window, in pixels, at its next frame
             * Errors: the width or the height is not a positive int
             * See also: size
             */
            addNativeFunction("setSize", [requests](VM*, int argCount, Value* args) -> Value {
                if (argCount != 2 or not IS_INT(args[0]) or not IS_INT(args[1]) or AS_INT(args[0]) <= 0 or AS_INT(args[1]) <= 0)
                    throw std::runtime_error("setSize expects 2 arguments: a width and a height, positive integers");

                requests->setSize(static_cast<int>(AS_INT(args[0])), static_cast<int>(AS_INT(args[1])));

                return makeNoneValue();
            }, {setSizeSpec});

            /** setClearColor(r, g, b): sets the colour drawn behind everything, with each channel from 0 to 255
             * Errors: r, g or b is not a number
             */
            addNativeFunction("setClearColor", [requests](VM*, int argCount, Value* args) -> Value {
                if (argCount != 3)
                    throw std::runtime_error("setClearColor expects 3 arguments: r, g, b (0..255)");

                float channels[3];

                for (int i = 0; i < 3; ++i)
                {
                    if (IS_INT(args[i]))
                        channels[i] = static_cast<float>(AS_INT(args[i]));
                    else if (IS_DOUBLE(args[i]))
                        channels[i] = static_cast<float>(AS_DOUBLE(args[i]));
                    else
                        throw std::runtime_error("setClearColor: r, g and b must be numbers (0..255)");
                }

                requests->setClearColor(channels[0], channels[1], channels[2]);

                return makeNoneValue();
            }, {setClearColorSpec});

            /** size(): returns the window's size as a table {width, height}
             * See also: setSize
             */
            addNativeFunction("size", [requests](VM* vm, int argCount, Value*) -> Value {
                if (argCount != 0)
                    throw std::runtime_error("size expects no argument");

                const auto [width, height] = requests->currentSize();

                Value table = vm->createTable();
                ObjInstance* instance = vm->asInstance(table);

                instance->setField("width", makeIntValue(width), vm);
                instance->setField("height", makeIntValue(height), vm);

                return table;
            }, {sizeSpec});

            /** timings(): returns the statistics of the last second: the frames the window drew, those that showed a new picture, and the ECS passes
             * See also: clockMs
             */
            addNativeFunction("timings", [requests](VM* vm, int argCount, Value*) -> Value {
                if (argCount != 0)
                    throw std::runtime_error("timings expects no argument");

                const auto timings = requests->timings();

                Value table = vm->createTable();
                ObjInstance* instance = vm->asInstance(table);

                instance->setField("framesPerSecond", makeDoubleValue(timings.framesPerSecond), vm);
                instance->setField("picturesPerSecond", makeDoubleValue(timings.picturesPerSecond), vm);
                instance->setField("drawMs", makeDoubleValue(timings.drawMs), vm);
                instance->setField("passesPerSecond", makeDoubleValue(timings.passesPerSecond), vm);
                instance->setField("passMs", makeDoubleValue(timings.passMs), vm);
                instance->setField("passMaxMs", makeDoubleValue(timings.passMaxMs), vm);

                return table;
            }, {timingsSpec});

            /** clockMs(): returns the time of a steady clock in milliseconds, for timing; only the difference between two readings is meaningful
             * See also: timings
             */
            addNativeFunction("clockMs", [](VM*, int argCount, Value*) -> Value {
                if (argCount != 0)
                    throw std::runtime_error("clockMs expects no argument");

                const auto now = std::chrono::steady_clock::now().time_since_epoch();

                return makeDoubleValue(std::chrono::duration<double, std::milli>(now).count());
            }, {clockMsSpec});
        }

        // What each function takes and gives (native_spec.h). All read or set the window's requests, its
        // timings or the clock, outside their arguments, so a call is neither dropped nor moved
        static inline const NativeSpec setTitleSpec{"none", {Param("string").named("text")}, Outside};
        static inline const NativeSpec setSizeSpec{"none", {Param("int").named("width"), Param("int").named("height")}, Outside};
        static inline const NativeSpec setClearColorSpec{"none", {Param("int|float").named("r"), Param("int|float").named("g"), Param("int|float").named("b")}, Outside};
        // A new table: width and height, both ints
        static inline const NativeSpec sizeSpec{"{int}", {}, Outside};
        // A new table: six fields, all floats
        static inline const NativeSpec timingsSpec{"{float}", {}, Outside};
        static inline const NativeSpec clockMsSpec{"float", {}, Outside};
    };
}
