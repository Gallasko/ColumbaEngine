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
     * A change is a request the window applies at its next frame, on the main thread: a hook may ask from
     * any thread. size() is what the window last told, so it reads the new size once the frame applied it.
     */
    class WindowModule : public NativeModule
    {
    public:
        WindowModule(WindowRequests* requestsRef)
        {
            WindowRequests* requests = requestsRef;

            /** setTitle(text): sets the window's title
             * Errors: a title that is not a string
             */
            addNativeFunction("setTitle", [requests](VM* vm, int argCount, Value* args) -> Value {
                if (argCount != 1 or not IS_STRING(args[0]))
                    throw std::runtime_error("setTitle expects 1 argument: the title, a string");

                requests->setTitle(vm->asString(args[0]));

                return makeNoneValue();
            }, {setTitleSpec});

            /** setSize(width, height): resizes the window, in pixels, at its next frame
             * Errors: a width or a height that is not a positive int
             * See also: size
             */
            addNativeFunction("setSize", [requests](VM*, int argCount, Value* args) -> Value {
                if (argCount != 2 or not IS_INT(args[0]) or not IS_INT(args[1]) or AS_INT(args[0]) <= 0 or AS_INT(args[1]) <= 0)
                    throw std::runtime_error("setSize expects 2 arguments: a width and a height, positive integers");

                requests->setSize(static_cast<int>(AS_INT(args[0])), static_cast<int>(AS_INT(args[1])));

                return makeNoneValue();
            }, {setSizeSpec});

            /** setClearColor(r, g, b): the colour behind everything drawn, each channel 0..255
             * Errors: an r, g or b that is not a number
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

            /** size() gives {width, height}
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

            /** timings() gives how the last second went: the window's frames, the new pictures, the ECS passes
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

            /** clockMs() gives a steady clock in milliseconds, for timing: only the difference of two reads means something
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
