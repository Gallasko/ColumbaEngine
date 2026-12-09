#include "stdafx.h"

#include "gtest/gtest.h"

#include <filesystem>
#include <fstream>
#include <sstream>

#include "Files/filemanager.h"
#include "Files/filebackend.h"
#include "tempfile.h"
#include "bundlefixture.h"
#include "Compiler/vm.h"

#include "mocklogger.h"

namespace pg
{
    namespace test
    {
        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(universal_file_accessor_test, open_file_in_exe_directory)
        {
            auto file = UniversalFileAccessor::openTextFile("testfile.txt");

            EXPECT_EQ(file.filepath, "testfile.txt");
            EXPECT_EQ(file.data, "This is a test file !");
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(universal_file_accessor_test, file_info_in_exe_directory)
        {
            MockLogger logger;

            auto file = UniversalFileAccessor::openTextFile("testfile.txt");

            EXPECT_EQ(file.filepath, "testfile.txt");
            EXPECT_EQ(file.data, "This is a test file !");

            auto filename = UniversalFileAccessor::getFileName(file);
            auto folderpath = UniversalFileAccessor::getFoldername(file);

            EXPECT_EQ(filename, "testfile.txt");
            EXPECT_EQ(folderpath, "");
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(universal_file_accessor_test, open_file_in_exe_sub_directory)
        {
            auto file = UniversalFileAccessor::openTextFile("testtextfolder/file1.txt");

            EXPECT_EQ(file.filepath, "testtextfolder/file1.txt");
            EXPECT_EQ(file.data, "This is the first file !");
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(universal_file_accessor_test, file_info_in_exe_sub_directory)
        {
            MockLogger logger;

            auto file = UniversalFileAccessor::openTextFile("testtextfolder/file1.txt");

            EXPECT_EQ(file.filepath, "testtextfolder/file1.txt");
            EXPECT_EQ(file.data, "This is the first file !");

            auto filename = UniversalFileAccessor::getFileName(file);
            auto folderpath = UniversalFileAccessor::getFoldername(file);

            EXPECT_EQ(filename, "file1.txt");
            EXPECT_EQ(folderpath, "testtextfolder/");
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------        Test separator        -------------------------------
        // ----------------------------------------------------------------------------------------
        TEST(universal_file_accessor_test, all_files_in_exe_sub_directory)
        {
            MockLogger logger;

            auto folder = UniversalFileAccessor::openTextFolder("testtextfolder/");

            EXPECT_EQ(folder.size(), 3);

            for(const auto& file : folder)
            {
                if(file.filepath == "testtextfolder/file1.txt")
                {
                    EXPECT_EQ(file.filepath, "testtextfolder/file1.txt");
                    EXPECT_EQ(file.data, "This is the first file !");

                    auto filename = UniversalFileAccessor::getFileName(file);
                    auto folderpath = UniversalFileAccessor::getFoldername(file);

                    EXPECT_EQ(filename, "file1.txt");
                    EXPECT_EQ(folderpath, "testtextfolder/");
                }
                else if(file.filepath == "testtextfolder/file2.txt")
                {
                    EXPECT_EQ(file.filepath, "testtextfolder/file2.txt");
                    EXPECT_EQ(file.data, "This is the second file ?");

                    auto filename = UniversalFileAccessor::getFileName(file);
                    auto folderpath = UniversalFileAccessor::getFoldername(file);

                    EXPECT_EQ(filename, "file2.txt");
                    EXPECT_EQ(folderpath, "testtextfolder/");
                }
                else if(file.filepath == "testtextfolder/file3.txt")
                {
                    EXPECT_EQ(file.filepath, "testtextfolder/file3.txt");
                    EXPECT_EQ(file.data, "Good job !");

                    auto filename = UniversalFileAccessor::getFileName(file);
                    auto folderpath = UniversalFileAccessor::getFoldername(file);

                    EXPECT_EQ(filename, "file3.txt");
                    EXPECT_EQ(folderpath, "testtextfolder/");
                }
                else if (file.filepath != "testtextfolder/." and file.filepath != "testtextfolder/..")
                {
                    EXPECT_TRUE(false);
                }
            }


        }

        namespace
        {
            struct FakeBackend : DesktopFileBackend
            {
                std::optional<std::string> read(const std::string&) override { return std::string("fake"); }
            };

            struct TempFolder
            {
                TempFolder()
                {
                    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
                    path = (std::filesystem::temp_directory_path() / (std::string("pgfolder_") + info->test_suite_name() + "_" + info->name())).string();
                    std::filesystem::remove_all(path);
                    std::filesystem::create_directories(path);
                }

                ~TempFolder() { std::error_code ec; std::filesystem::remove_all(path, ec); }

                std::string path;
            };
        }

        TEST(FileBackend, TheDesktopBackendIsTheDefault)
        {
            setFileBackend(nullptr);
            EXPECT_NE(dynamic_cast<DesktopFileBackend*>(&fileBackend()), nullptr);
        }

        TEST(FileBackend, ReadsBinaryUnchanged)
        {
            TempFile file("pgbytes", ".bin");
            const std::string bytes("a\0b\r\nc", 7);

            {
                std::ofstream out(file.path, std::ios::binary);
                out.write(bytes.data(), bytes.size());
            }

            auto read = UniversalFileAccessor::readBytes(file.path);

            ASSERT_TRUE(read.has_value());
            EXPECT_EQ(read->size(), 7u);
            EXPECT_EQ(*read, bytes);
        }

        TEST(FileBackend, AMissingFileReadsAsBefore)
        {
            auto file = UniversalFileAccessor::openTextFile("no/such.txt");

            EXPECT_EQ(file.filepath, "no/such.txt");
            EXPECT_EQ(file.data, "");
            EXPECT_EQ(UniversalFileAccessor::readBytes("no/such.txt"), std::nullopt);
            EXPECT_FALSE(UniversalFileAccessor::exists("no/such.txt"));
        }

        TEST(FileBackend, ListsAFolder)
        {
            TempFolder dir;

            std::filesystem::create_directories(dir.path + "/sub");
            std::ofstream(dir.path + "/a.txt") << "a";
            std::ofstream(dir.path + "/sub/b.txt") << "b";

            EXPECT_EQ(UniversalFileAccessor::listFolder(dir.path), (std::vector<std::string>{dir.path + "/a.txt", dir.path + "/sub"}));
            EXPECT_EQ(UniversalFileAccessor::listFolder(dir.path, true), (std::vector<std::string>{dir.path + "/a.txt", dir.path + "/sub/b.txt"}));
            EXPECT_TRUE(UniversalFileAccessor::listFolder(dir.path + "/missing").empty());
            EXPECT_TRUE(UniversalFileAccessor::isFolder(dir.path + "/sub"));
            EXPECT_FALSE(UniversalFileAccessor::isFolder(dir.path + "/a.txt"));
        }

        TEST(FileBackend, MakesCopiesAndRemoves)
        {
            TempFolder dir;

            EXPECT_TRUE(UniversalFileAccessor::makeFolder(dir.path + "/x/y"));
            EXPECT_TRUE(UniversalFileAccessor::writeToFile(TextFile{dir.path + "/x/y/f.txt", ""}, "hello"));
            EXPECT_TRUE(UniversalFileAccessor::copy(dir.path + "/x/y/f.txt", dir.path + "/g.txt"));
            EXPECT_EQ(UniversalFileAccessor::openTextFile(dir.path + "/g.txt").data, "hello");
            EXPECT_TRUE(UniversalFileAccessor::remove(dir.path + "/x"));
            EXPECT_FALSE(UniversalFileAccessor::exists(dir.path + "/x"));
        }

        TEST(FileBackend, TextKeepsACarriageReturnOffWindows)
        {
            TempFile file("pgcrlf", ".txt");

            {
                std::ofstream out(file.path, std::ios::binary);
                out << "a\r\nb";
            }

#ifdef _WIN32
            EXPECT_EQ(UniversalFileAccessor::openTextFile(file.path).data, "a\nb");
#else
            EXPECT_EQ(UniversalFileAccessor::openTextFile(file.path).data, "a\r\nb");
#endif
            EXPECT_EQ(*UniversalFileAccessor::readBytes(file.path), "a\r\nb");
        }

        namespace
        {
            // The text a file gave before the file layer: read line by line, the lines joined with "\n"
            std::string linesJoined(const std::string& bytes)
            {
                std::istringstream stream(bytes);

                std::string text;
                std::string line;
                bool first = true;

                while (std::getline(stream, line))
                {
                    if (not first)
                        text += "\n";

                    first = false;
                    text += line;
                }

                return text;
            }

            void writeBinary(const std::string& path, const std::string& bytes)
            {
                std::ofstream out(path, std::ios::binary | std::ios::trunc);
                out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            }
        }

        TEST(FileBackend, TextIsWhatTheLinesJoinedGave)
        {
            TempFile file("pgtext", ".txt");

            const std::vector<std::string> contents = {
                "", "\n", "\n\n", "a", "a\n", "a\n\n", "a\nb", "a\nb\n", "\na", "\n\na\n", "  x \n\ty\n\n\nz",
                std::string("a\0b\n", 4), std::string("\0", 1),
#ifndef _WIN32
                "a\r\n", "a\r", "\r\n\r\n",
#endif
            };

            for (const auto& content : contents)
            {
                writeBinary(file.path, content);

                EXPECT_EQ(UniversalFileAccessor::openTextFile(file.path).data, linesJoined(content)) << "content of " << content.size() << " bytes";
            }
        }

        TEST(FileBackend, ReadsALargeFile)
        {
            TempFile file("pglarge", ".txt");

            // A few MB of lines, with every byte value among them
            std::string bytes;

            for (int i = 0; bytes.size() < (3u << 20); ++i)
            {
                bytes += "line " + std::to_string(i) + " of a large file\n";

                if (i % 1000 == 0)
                    for (int c = 0; c < 256; ++c)
                        bytes += static_cast<char>(c);
            }

            bytes += "\n";

            writeBinary(file.path, bytes);

            auto read = UniversalFileAccessor::readBytes(file.path);

            ASSERT_TRUE(read.has_value());
            EXPECT_EQ(read->size(), bytes.size());
            EXPECT_TRUE(*read == bytes);

#ifndef _WIN32
            const auto text = UniversalFileAccessor::openTextFile(file.path).data;

            EXPECT_EQ(text.size(), bytes.size() - 1);
            EXPECT_TRUE(text == linesJoined(bytes));
#endif
        }

        TEST(FileBackend, AnInstalledBackendIsUsed)
        {
            setFileBackend(std::make_unique<FakeBackend>());
            EXPECT_EQ(UniversalFileAccessor::openTextFile("x").data, "fake");

            setFileBackend(nullptr);
            EXPECT_NE(dynamic_cast<DesktopFileBackend*>(&fileBackend()), nullptr);
            EXPECT_EQ(UniversalFileAccessor::openTextFile("no/such.txt").data, "");
        }

        TEST(FileBackend, AbsolutePaths)
        {
            EXPECT_TRUE(isAbsolutePath("/a"));
            EXPECT_TRUE(isAbsolutePath("C:/a"));
            EXPECT_TRUE(isAbsolutePath("C:\\a"));
            EXPECT_TRUE(isAbsolutePath("\\\\server\\x"));
            EXPECT_FALSE(isAbsolutePath("a"));
            EXPECT_FALSE(isAbsolutePath("./a"));
            EXPECT_FALSE(isAbsolutePath(""));
        }

        // ----------------------------------------------------------------------------------------
        // ---------------------------     The overlay backend      -------------------------------
        // ----------------------------------------------------------------------------------------
        namespace
        {
            void removeFromCwd(const std::string& path)
            {
                std::error_code ec;
                std::filesystem::remove_all(path, ec);
            }
        }

        TEST(Overlay, ReadsABundledFile)
        {
            BundleOnly b({{"bundle_x/res/a.txt", "A"}});

            EXPECT_EQ(UniversalFileAccessor::readBytes("bundle_x/res/a.txt"), std::optional<std::string>("A"));
            EXPECT_TRUE(UniversalFileAccessor::exists("bundle_x/res/a.txt"));
            EXPECT_FALSE(std::filesystem::exists("bundle_x/res/a.txt"));
        }

        TEST(Overlay, AWrittenFileShadowsTheBundledOne)
        {
            BundleOnly b({{"bundle_y/save/s.sz", "shipped"}});

            EXPECT_TRUE(UniversalFileAccessor::writeToFile(TextFile{"bundle_y/save/s.sz", ""}, "mine", true));
            EXPECT_EQ(UniversalFileAccessor::readBytes("bundle_y/save/s.sz"), std::optional<std::string>("mine"));

            removeFromCwd("bundle_y");
            EXPECT_EQ(UniversalFileAccessor::readBytes("bundle_y/save/s.sz"), std::optional<std::string>("shipped"));
        }

        TEST(Overlay, WritesNeverReachTheBundle)
        {
            BundleOnly b({{"bundle_w/save/s.sz", "shipped"}});

            EXPECT_TRUE(UniversalFileAccessor::writeToFile(TextFile{"bundle_w/save/s.sz", ""}, "mine", true));

            std::ifstream in(b.folder + "/bundle_w/save/s.sz", std::ios::binary);
            std::string content((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            EXPECT_EQ(content, "shipped");

            removeFromCwd("bundle_w");
        }

        TEST(Overlay, PathsAreNormalizedBeforeTheIndex)
        {
            BundleOnly b({{"bundle_z/res/x.png", "png"}});

            EXPECT_TRUE(UniversalFileAccessor::exists("./bundle_z/res/x.png"));
            EXPECT_TRUE(UniversalFileAccessor::exists("bundle_z//res/x.png"));
            EXPECT_TRUE(UniversalFileAccessor::exists("bundle_z/res/sub/../x.png"));
            EXPECT_TRUE(UniversalFileAccessor::exists("bundle_z\\res\\x.png"));
            EXPECT_FALSE(UniversalFileAccessor::exists("bundle_z/res/y.png"));

            EXPECT_EQ(normalizeRelativePath("./a//b/../c\\d"), "a/c/d");
            EXPECT_EQ(normalizeRelativePath("/abs/../x"), "/abs/../x");
        }

        TEST(Overlay, ListsTheUnionOfBoth)
        {
            BundleOnly b({{"bundle_l/f/a.txt", "a"}, {"bundle_l/f/sub/b.txt", "b"}});

            ASSERT_TRUE(UniversalFileAccessor::makeFolder("bundle_l/f"));
            ASSERT_TRUE(UniversalFileAccessor::writeToFile(TextFile{"bundle_l/f/c.txt", ""}, "c", true));

            EXPECT_EQ(UniversalFileAccessor::listFolder("bundle_l/f"),
                      (std::vector<std::string>{"bundle_l/f/a.txt", "bundle_l/f/c.txt", "bundle_l/f/sub"}));
            EXPECT_EQ(UniversalFileAccessor::listFolder("bundle_l/f", true),
                      (std::vector<std::string>{"bundle_l/f/a.txt", "bundle_l/f/c.txt", "bundle_l/f/sub/b.txt"}));
            EXPECT_TRUE(UniversalFileAccessor::isFolder("bundle_l/f/sub"));
            EXPECT_FALSE(UniversalFileAccessor::isFolder("bundle_l/f/a.txt"));

            removeFromCwd("bundle_l");
        }

        TEST(Overlay, AnAbsolutePathGoesToTheOS)
        {
            BundleOnly b({{"bundle_a/x.txt", "x"}});
            TempFile file("pgoverlay", ".txt");

            {
                std::ofstream out(file.path, std::ios::binary);
                out << "os";
            }

            EXPECT_EQ(UniversalFileAccessor::readBytes(file.path), std::optional<std::string>("os"));
        }

        TEST(Overlay, CopyAndRemoveTouchTheCurrentDirectoryOnly)
        {
            BundleOnly b({{"bundle_c/a.txt", "a"}});

            EXPECT_TRUE(UniversalFileAccessor::copy("bundle_c/a.txt", "bundle_c/deep/copy.txt"));
            EXPECT_TRUE(std::filesystem::exists("bundle_c/deep/copy.txt"));
            EXPECT_TRUE(UniversalFileAccessor::remove("bundle_c"));
            EXPECT_FALSE(std::filesystem::exists("bundle_c"));
            EXPECT_TRUE(UniversalFileAccessor::exists("bundle_c/a.txt"));
        }

        TEST(Overlay, ACompilerImportFromTheBundle)
        {
            MockLogger logger;

            BundleOnly b({{"bundle_m/lib.pg", "fun two() { return 2 }\n"},
                          {"bundle_m/main.pg", "import \"lib\"\nprint(two())\n"}});

            std::vector<long long> printed;
            auto vm = std::make_unique<VM>();
            vm->defineGlobal("print", vm->createNativeFunction([&printed](VM*, int argCount, Value* args) -> Value {
                if (argCount == 1 and IS_INT(args[0]))
                    printed.push_back(AS_INT(args[0]));
                return makeNoneValue();
            }));

            EXPECT_EQ(vm->interpretFromFile("bundle_m/main.pg"), InterpretResult::OK);
            EXPECT_EQ(printed, (std::vector<long long>{2}));
        }

        TEST(BundledReads, APrecompiledModuleFromTheBundle)
        {
            MockLogger logger;

            namespace fs = std::filesystem;

            // lib.pg compiled on disk, only its .pgc then goes to the bundle
            const fs::path work = fs::temp_directory_path() / "pg_bundledreads_lib";
            fs::remove_all(work);
            fs::create_directories(work);
            std::ofstream(work / "lib.pg") << "fun two() { return 2 }\n";

            {
                auto compiler = std::make_unique<VM>();
                ASSERT_EQ(compiler->interpretFromFile((work / "lib.pg").string(), true, (work / "lib.pgc").string()), InterpretResult::OK);
            }

            std::ifstream in(work / "lib.pgc", std::ios::binary);
            ASSERT_TRUE(in);
            const std::string pgc((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
            ASSERT_FALSE(pgc.empty());
            in.close();   // Windows removes no open file
            fs::remove_all(work);

            BundleOnly b({{"bundle_p/lib.pgc", pgc},
                          {"bundle_p/main.pg", "import \"lib\"\nprint(two())\n"}});

            std::vector<long long> printed;
            auto vm = std::make_unique<VM>();
            vm->defineGlobal("print", vm->createNativeFunction([&printed](VM*, int argCount, Value* args) -> Value {
                if (argCount == 1 and IS_INT(args[0]))
                    printed.push_back(AS_INT(args[0]));
                return makeNoneValue();
            }));

            EXPECT_EQ(vm->interpretFromFile("bundle_p/main.pg"), InterpretResult::OK);
            EXPECT_EQ(printed, (std::vector<long long>{2}));

            std::error_code ec;
            fs::remove_all("bundle_p", ec);
        }
    } // namespace test

} // namespace pg
