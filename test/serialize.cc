#include "stdafx.h"

#include <filesystem>
#include <iostream>
namespace fs = std::filesystem;

#include "gtest/gtest.h"

#include "serialization.h"

#include "mocklogger.h"
#include "tempfile.h"

namespace pg
{
    struct TestSerializeA
    {
        TestSerializeA(int data) : data(data) {}

        int data = 0;
    };

    template <>
    void serialize(Archive& archive, const TestSerializeA& a)
    {
        archive.startSerialization("Test Serial A");

        serialize(archive, "data", a.data);

        archive.endSerialization();
    }


    namespace test
    {
        // Todo mock serializer or add a serialize to text method !

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(serialize_test, initialization)
        {
            Serializer serialize;

            auto map = serialize.getSerializedMap();

            EXPECT_EQ(map.size(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(serialize_test, serialize_int)
        {
            MockLogger logger;
            TempFile temp("tmpSerializeTest", ".sz");

            Serializer serialize;

            serialize.setFile(temp.path);

            int val = 5;

            serialize.serializeObject("test", val);

            auto map = serialize.getSerializedMap();

            EXPECT_EQ(map.size(), 1);

            auto file = UniversalFileAccessor::openTextFile(temp.path);

            EXPECT_EQ(file.data, serialize.getVersion() + "\ntest: __PGSA int {5}");

            EXPECT_EQ(logger.getNbError(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(serialize_test, deserialize_int)
        {
            MockLogger logger;
            TempFile temp("tmpSerializeTest", ".sz");

            Serializer serialize;

            serialize.setFile(temp.path);

            int val = 5;

            serialize.serializeObject("test", val);

            auto map = serialize.getSerializedMap();

            EXPECT_EQ(map.size(), 1);

            auto file = UniversalFileAccessor::openTextFile(temp.path);

            EXPECT_EQ(file.data, serialize.getVersion() + "\ntest: __PGSA int {5}");

            int ret = serialize.deserializeObject<int>("test");

            EXPECT_EQ(ret, 5);

            EXPECT_EQ(logger.getNbError(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(serialize_test, serialize_deserialize)
        {
            MockLogger logger;
            TempFile temp("tmpSerializeTest", ".sz");

            Serializer serialize;

            serialize.setFile(temp.path);

            int val = 5;

            serialize.serializeObject("test", val);

            auto map = serialize.getSerializedMap();

            EXPECT_EQ(map.size(), 1);

            auto file = UniversalFileAccessor::openTextFile(temp.path);

            EXPECT_EQ(file.data, serialize.getVersion() + "\ntest: __PGSA int {5}");

            int ret = serialize.deserializeObject<int>("test");

            EXPECT_EQ(ret, 5);

            serialize.setFile(temp.path);

            ret = serialize.deserializeObject<int>("test");

            EXPECT_EQ(ret, 5);

            EXPECT_EQ(logger.getNbError(), 0);
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(serialize_test, serialize_multiple_custom)
        {
            MockLogger logger;
            TempFile temp("tmpSerializeTest", ".sz");

            Serializer serialize;

            serialize.setFile(temp.path);

            TestSerializeA val = 5;

            serialize.serializeObject("test 1", val);

            TestSerializeA val2 = 35;

            serialize.serializeObject("test 2", val2);

            auto map = serialize.getSerializedMap();

            EXPECT_EQ(map.size(), 2);

            auto file = UniversalFileAccessor::openTextFile(temp.path);

            EXPECT_EQ(file.data, serialize.getVersion() + "\ntest 2: Test Serial A {\n\tdata: __PGSA int {35}\n}\ntest 1: Test Serial A {\n\tdata: __PGSA int {5}\n}");

            EXPECT_EQ(logger.getNbError(), 0);
        }


        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(serialize_test, an_object_read_from_the_file_is_written_back_once)
        {
            MockLogger logger;
            TempFile temp("tmpSerializeTest", ".sz");

            {
                Serializer first;
                first.setFile(temp.path);
                first.serializeObject("count", 5);
                first.serializeObject("value", ElementType{7});
            }

            // Read from the file, then saved with another object: the objects read are written back as they were
            {
                Serializer second;
                second.setFile(temp.path);
                second.serializeObject("other", 6);
            }

            Serializer third;
            third.setFile(temp.path);

            EXPECT_EQ(third.deserializeObject<int>("count"), 5);
            EXPECT_EQ(third.deserializeObject<int>("other"), 6);
            EXPECT_EQ(third.deserializeObject<ElementType>("value").get<int>(), 7);

            auto file = UniversalFileAccessor::openTextFile(temp.path);
            EXPECT_EQ(file.data.find("count: count:"), std::string::npos);
            EXPECT_EQ(file.data.find("value: value:"), std::string::npos);

            EXPECT_EQ(logger.getNbError(), 0);
        }
    }
}
