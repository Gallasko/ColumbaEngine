#include "gtest/gtest.h"

#include "Compiler/vm.h"
#include "ECS/entitysystem.h"
#include "Helpers/szmodule.h"
#include "serialization.h"

#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

namespace pg
{
    namespace test
    {
        // The sz module: the engine's .sz text to PgScript values and back
        class SzModuleTest : public ::testing::Test
        {
        protected:
            std::string output;

            // The script after the imports, run in a VM given only ecs.setupVm
            InterpretResult run(const std::string& body)
            {
                EntitySystem ecs;
                ecs.setVMOptimizationLevel(VmOptimizationLevel::O3);
                ecs.setVMFrontEnd(ScriptFrontEnd::Ast);

                VM vm;
                ecs.setupVm(vm);

                const InterpretResult result = vm.interpretFromText("import \"sz\" as sz\nimport \"file\"\nimport \"algorithm\"\nimport \"string\"\n" + body);
                output = vm.testOutput;
                return result;
            }

            // A table {__className: className} in a bare VM, for calling the natives directly
            static Value object(VM& vm, const std::string& className)
            {
                Value table = vm.createTable();
                vm.asInstance(table)->setField("__className", vm.createString(className), &vm, true);
                return table;
            }

            static void set(VM& vm, Value table, const std::string& key, Value value)
            {
                vm.asInstance(table)->setField(key, value, &vm, true);
            }

            // stringify's error, or "" when it wrote the file
            static std::string stringifyError(VM& vm, Value file, std::string* text = nullptr)
            {
                try
                {
                    Value written = SzModule::nativeStringify(&vm, 1, &file);
                    if (text)
                        *text = vm.asString(written);
                    return "";
                }
                catch (const std::runtime_error& e)
                {
                    return e.what();
                }
            }
        };

        TEST_F(SzModuleTest, ReadsASceneFile)
        {
            ASSERT_EQ(run("var f = sz.parse(readFile(\"" PG_SOURCE_DIR "/examples/Columba/samples/project/scenes/main.sz\"))\n"
                          "__dprint(f.__version)\n"
                          "__dprint(f.scenedata.__className)\n"
                          "__dprint(typeOf(f.scenedata.nbEntities))\n"
                          "__dprint(f.scenedata.nbEntities)\n"
                          "__dprint(f.scenedata.entity0.__className)\n"
                          "__dprint(f.scenedata.entity0.id)\n"
                          "var c = f.scenedata.entity0.__items[0]\n"
                          "__dprint(c.__className)\n"
                          "__dprint(typeOf(c.opacity))\n"
                          "__dprint(toString(c.opacity))\n"
                          "__dprint(c.overlappingColor.__className)\n"), InterpretResult::OK);
            EXPECT_EQ(output, "1.0.0\nSaveData\nint\n5\nEntity\n42\nTexture2DComponent\ndouble\n1.000000\nVector 3D\n");
        }

        // Every kind of value comes back; a float's text is the same after a second trip, so its bits are
        TEST_F(SzModuleTest, RoundTrips)
        {
            ASSERT_EQ(run("var root = {__className: \"Root\", i: 7, x: 0.1, b: true, s: \"hello world\", ints: [1, 2, 3],\n"
                          "    items: [{__className: \"A\", v: 1}, {__className: \"B\", v: 2}],\n"
                          "    nested: {__className: \"N\", deep: {__className: \"D\", z: -3}}}\n"
                          "var file = {__version: \"1.0.0\", root: root}\n"
                          "var text = sz.stringify(file)\n"
                          "var back = sz.parse(text)\n"
                          "var r = back.root\n"
                          "__dprint(back.__version)\n"
                          "__dprint(r.__className)\n"
                          "__dprint(r.i)\n"
                          "__dprint(typeOf(r.x))\n"
                          "__dprint(r.b)\n"
                          "__dprint(r.s)\n"
                          "__dprint(len(r.ints))\n"
                          "__dprint(r.ints[2])\n"
                          "__dprint(r.items[1].__className)\n"
                          "__dprint(r.items[1].v)\n"
                          "__dprint(r.nested.deep.z)\n"
                          "__dprint(sz.stringify(back) == text)\n"), InterpretResult::OK);
            EXPECT_EQ(output, "1.0.0\nRoot\n7\ndouble\ntrue\nhello world\n3\n3\nB\n2\n-3\ntrue\n");
        }

        // The engine's own reader gives the double stringify wrote, bit for bit
        TEST_F(SzModuleTest, TheEngineReadsWhatItWrites)
        {
            VM vm;
            Value file = vm.createTable();
            set(vm, file, "__version", vm.createString("1.0.0"));
            Value o = object(vm, "O");
            set(vm, o, "x", makeDoubleValue(0.1));
            set(vm, file, "o", o);

            std::string text;
            ASSERT_EQ(stringifyError(vm, file, &text), "");

            const auto newline = text.find('\n');
            ASSERT_NE(newline, std::string::npos);
            ASSERT_EQ(text.substr(0, newline), "1.0.0");

            auto objects = Serializer::readData("1.0.0", text.substr(newline + 1));
            ASSERT_EQ(objects.count("o"), 1u) << text;

            UnserializedObject read(objects["o"], "o");
            ASSERT_FALSE(read.isNull()) << text;

            const double x = deserialize<double>(read["x"]);
            EXPECT_EQ(std::memcmp(&x, "\x9a\x99\x99\x99\x99\x99\xb9\x3f", 8), 0) << text;
        }

        // Review Focus 5: each string comes back exactly, or stringify refuses it naming the key
        TEST_F(SzModuleTest, AwkwardStrings)
        {
            const std::vector<std::string> strings = {"a\nb", "\tlead", "end}", "{", "a, b", "", "plain"};

            for (const std::string& s : strings)
            {
                VM vm;
                Value file = vm.createTable();
                set(vm, file, "__version", vm.createString("1.0.0"));
                Value o = object(vm, "O");
                set(vm, o, "s", vm.createString(s));
                set(vm, file, "o", o);

                std::string text;
                const std::string error = stringifyError(vm, file, &text);

                if (not error.empty())
                {
                    EXPECT_NE(error.find("o.s"), std::string::npos) << "[" << s << "] " << error;
                    continue;
                }

                Value textValue = vm.createString(text);
                Value back = SzModule::nativeParse(&vm, 1, &textValue);
                ASSERT_TRUE(IS_INSTANCE(back)) << "[" << s << "] " << text;

                Value readO = vm.asInstance(back)->getField("o");
                ASSERT_TRUE(IS_INSTANCE(readO)) << "[" << s << "] " << text;

                Value readS = vm.asInstance(readO)->getField("s");
                ASSERT_TRUE(IS_STRING(readS)) << "[" << s << "] " << text;
                EXPECT_EQ(vm.asString(readS), s) << text;
            }

            // A plain string is never refused
            VM vm;
            Value file = vm.createTable();
            set(vm, file, "__version", vm.createString("1.0.0"));
            Value o = object(vm, "O");
            set(vm, o, "s", vm.createString("plain words"));
            set(vm, file, "o", o);
            EXPECT_EQ(stringifyError(vm, file), "");
        }

        TEST_F(SzModuleTest, RefusesWhatItCannotWrite)
        {
            ASSERT_EQ(run("fun f()\n{\n    return 1\n}\nsz.stringify({__version: \"1.0.0\", o: {__className: \"O\", f: f}})\n"), InterpretResult::RUNTIME_ERROR);

            {
                VM vm;
                Value file = vm.createTable();
                set(vm, file, "__version", vm.createString("1.0.0"));
                Value o = object(vm, "O");
                set(vm, o, "missing", makeNoneValue());
                set(vm, file, "o", o);

                const std::string error = stringifyError(vm, file);
                EXPECT_NE(error.find("sz.stringify: o.missing"), std::string::npos) << error;
            }

            {
                VM vm;
                Value file = vm.createTable();
                set(vm, file, "__version", vm.createString("1.0.0"));
                Value o = object(vm, "O");
                set(vm, o, "plain", vm.createTable());   // no __className
                set(vm, file, "o", o);

                const std::string error = stringifyError(vm, file);
                EXPECT_NE(error.find("sz.stringify: o.plain"), std::string::npos) << error;
            }

            {
                VM vm;
                Value file = vm.createTable();
                set(vm, file, "__version", vm.createString("1.0.0"));
                Value top = object(vm, "Deep");
                set(vm, file, "o", top);

                Value at = top;
                for (int i = 0; i < 600; ++i)
                {
                    Value next = object(vm, "Deep");
                    set(vm, at, "d", next);
                    at = next;
                }

                const std::string error = stringifyError(vm, file);
                EXPECT_NE(error.find("sz.stringify: o.d.d"), std::string::npos) << error.substr(0, 200);
                EXPECT_NE(error.find("deeper than 512"), std::string::npos) << error.substr(0, 200);
            }
        }

        TEST_F(SzModuleTest, CheckSaysWhy)
        {
            ASSERT_EQ(run("__dprint(typeOf(sz.check(\"not sz at all\")))\n"
                          "__dprint(typeOf(sz.check(readFile(\"" PG_SOURCE_DIR "/examples/Columba/samples/project/scenes/main.sz\"))))\n"
                          "__dprint(typeOf(sz.parse(\"not sz at all\")))\n"), InterpretResult::OK);
            EXPECT_EQ(output, "string\nnone\nnone\n");
        }
    }
}
