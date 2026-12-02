#include "szmodule.h"

#include "serialization.h"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <sstream>
#include <stdexcept>

namespace pg
{
    namespace
    {
        // Why a text is not .sz, thrown by the read and turned into none (parse) or a string (check)
        struct NotSz
        {
            std::string why;
        };

        bool isIntType(const std::string& type)
        {
            static const std::set<std::string> ints = {
                "int", "unsigned int", "unsigned", "size_t", "long", "unsigned long", "long long", "unsigned long long",
                "short", "unsigned short", "int8_t", "uint8_t", "int16_t", "uint16_t", "int32_t", "uint32_t", "int64_t", "uint64_t"};

            return ints.count(type) > 0;
        }

        std::string fieldPath(const std::string& path, const std::string& key)
        {
            return path.empty() ? key : path + "." + key;
        }

        std::string itemPath(const std::string& path, size_t index)
        {
            return path + "[" + std::to_string(index) + "]";
        }

        // An attribute's text as the value its type names
        Value attributeValue(VM* vm, const std::string& type, const std::string& text, const std::string& path)
        {
            if (isIntType(type))
            {
                errno = 0;
                char* end = nullptr;
                const long long value = std::strtoll(text.c_str(), &end, 10);

                if (text.empty() or *end != '\0' or errno == ERANGE)
                    throw NotSz{path + ": '" + text + "' is not an int"};

                if (not fitsIntValue(value))
                    throw NotSz{path + ": " + text + " is past the 47 bits of an int"};

                return makeIntValue(value);
            }

            if (type == "float" or type == "double")
            {
                char* end = nullptr;
                const double value = std::strtod(text.c_str(), &end);

                if (text.empty() or *end != '\0')
                    throw NotSz{path + ": '" + text + "' is not a float"};

                return makeDoubleValue(value);
            }

            if (type == "bool")
            {
                if (text == "true" or text == "1")
                    return makeBoolValue(true);

                if (text == "false" or text == "0")
                    return makeBoolValue(false);

                throw NotSz{path + ": '" + text + "' is not a bool"};
            }

            return vm->createString(text);
        }

        // The node's class as written. The reader's getObjectType() runs past it, by as many characters as
        // the line is indented less one (parseString takes substr(pos, endPos - 1), not endPos - pos): " {" and
        // spaces cut here, the engine's reader left as it is
        std::string classNameOf(const UnserializedObject& node)
        {
            std::string type = node.getObjectType();
            type = type.substr(0, type.find(" {"));

            while (not type.empty() and (type.back() == ' ' or type.back() == '\t'))
                type.pop_back();

            return type;
        }

        // A node of the engine's reader as a PgScript value. Each child is made before its parent's
        // object is looked up again: making it may grow the pool the parent lives in
        Value toValue(VM* vm, const UnserializedObject& node, const std::string& path, int depth)
        {
            if (depth > SzModule::MAX_DEPTH)
                throw NotSz{path + ": nested deeper than " + std::to_string(SzModule::MAX_DEPTH)};

            if (not node.isClassObject())
            {
                const auto attribute = node.getAsAttribute();
                return attributeValue(vm, attribute.name, attribute.value, path);
            }

            const std::string type = classNameOf(node);

            if (type == "Vector")
            {
                Value list = vm->createVector();
                size_t index = 0;

                for (const auto& child : node.children)
                {
                    if (child.isNull())
                        continue;

                    Value element = toValue(vm, child, itemPath(path, index++), depth + 1);
                    vm->asVector(list)->fields.push_back(element);
                }

                return list;
            }

            Value table = vm->createTable();
            vm->asInstance(table)->setField("__className", vm->createString(type), vm, true);

            Value items = makeNoneValue();

            for (const auto& child : node.children)
            {
                if (child.isNull())
                    continue;

                const std::string& name = child.getObjectName();

                if (name.empty())
                {
                    if (IS_NONE(items))
                    {
                        items = vm->createVector();
                        vm->asInstance(table)->setField("__items", items, vm, true);
                    }

                    const size_t index = vm->asVector(items)->fields.size();
                    Value element = toValue(vm, child, itemPath(fieldPath(path, "__items"), index), depth + 1);
                    vm->asVector(items)->fields.push_back(element);
                }
                else
                {
                    Value element = toValue(vm, child, fieldPath(path, name), depth + 1);
                    vm->asInstance(table)->setField(name, element, vm, true);
                }
            }

            return table;
        }

        // The names of the file's top-level objects, in the order they stand (readData's map has none)
        std::vector<std::string> topLevelNames(const std::string& body)
        {
            std::vector<std::string> names;
            std::istringstream stream(body);
            std::string line;
            bool inObject = false;

            while (std::getline(stream, line))
            {
                if (inObject)
                {
                    if (line == "}")
                        inObject = false;

                    continue;
                }

                const auto colon = line.find(": ");

                if (line.empty())
                    continue;

                if (colon == std::string::npos)
                    throw NotSz{"a line that starts no object: '" + line + "'"};

                names.push_back(line.substr(0, colon));

                // An attribute stands on its line; an object runs to its "}"
                if (line.find(ATTRIBUTECONST) == std::string::npos)
                    inObject = true;
            }

            if (inObject)
                throw NotSz{"the last object has no closing '}'"};

            return names;
        }

        // The whole text read, or NotSz
        Value readFile(VM* vm, const std::string& text)
        {
            if (text.empty())
                throw NotSz{"the text is empty"};

            const auto newline = text.find('\n');
            std::string version = text.substr(0, newline);

            if (not version.empty() and version.back() == '\r')
                version.pop_back();

            if (version != ARCHIVEVERSION)
                throw NotSz{"the first line is not the version " + std::string(ARCHIVEVERSION)};

            const std::string body = newline == std::string::npos ? std::string() : text.substr(newline + 1);
            const std::vector<std::string> names = topLevelNames(body);
            auto objects = Serializer::readData(version, body);

            Value file = vm->createTable();
            vm->asInstance(file)->setField("__version", vm->createString(version), vm, true);

            for (const std::string& name : names)
            {
                const auto it = objects.find(name);

                if (it == objects.end())
                    throw NotSz{name + ": the engine's reader could not read it"};

                UnserializedObject node(it->second, name);

                if (node.isNull())
                    throw NotSz{name + ": the engine's reader could not read it"};

                Value value = toValue(vm, node, name, 1);
                vm->asInstance(file)->setField(name, value, vm, true);
            }

            return file;
        }

        [[noreturn]] void refuse(const std::string& path, const std::string& what)
        {
            throw std::runtime_error("sz.stringify: " + path + ": " + what);
        }

        // A name the reader splits on cannot be written: it would read back as another name
        void checkName(const std::string& name, const std::string& path, const char* what)
        {
            if (name.empty() or name.find_first_of(":{}\n\r\t,") != std::string::npos or name.front() == ' ' or name.back() == ' '
                or name.find(ATTRIBUTECONST) != std::string::npos)
                refuse(path, std::string(what) + " '" + name + "' has a character the format splits on");
        }

        bool isTable(VM* vm, Value value)
        {
            return IS_INSTANCE(value) and vm->asInstance(value)->klass == vm->asClass(vm->tableClassValue());
        }

        void writeValue(VM* vm, Archive& archive, Value value, const std::string& path, int depth);

        void writeObject(VM* vm, Archive& archive, Value value, const std::string& path, int depth)
        {
            ObjInstance* table = vm->asInstance(value);

            if (table->intCount() > 0)
                refuse(path, "a key that is not a string cannot be written");

            const Value className = table->getField("__className");

            if (not IS_STRING(className))
                refuse(path, "a table without __className cannot be written as an object");

            const std::string type = vm->asString(className);
            checkName(type, path, "the class");

            archive.startSerialization(type);

            for (size_t slot = 0; slot < table->fieldCount(); ++slot)
            {
                const Value field = table->fieldValue(slot);
                const std::string& name = table->fieldName(slot);

                if (IS_UNDEFINED(field) or name == "__className" or table->findField(name) != slot)
                    continue;

                if (name == "__items")
                {
                    if (not IS_VECTOR(field))
                        refuse(fieldPath(path, name), "__items is a list of the unnamed objects");

                    const auto& items = vm->asVector(field)->fields;

                    for (size_t index = 0; index < items.size(); ++index)
                        writeValue(vm, archive, items[index], itemPath(fieldPath(path, name), index), depth + 1);

                    continue;
                }

                checkName(name, fieldPath(path, name), "the key");
                archive.setValueName(name);
                writeValue(vm, archive, field, fieldPath(path, name), depth + 1);
            }

            archive.endSerialization();
        }

        void writeValue(VM* vm, Archive& archive, Value value, const std::string& path, int depth)
        {
            if (depth > SzModule::MAX_DEPTH)
                refuse(path, "nested deeper than " + std::to_string(SzModule::MAX_DEPTH));

            if (IS_NONE(value))
                refuse(path, "none cannot be written");

            if (IS_BOOL(value))
                return archive.setAttribute(AS_BOOL(value) ? "true" : "false", "bool");

            if (IS_INT(value))
                return archive.setAttribute(std::to_string(AS_INT(value)), "int");

            if (IS_DOUBLE(value))
            {
                const double number = AS_DOUBLE(value);

                if (not std::isfinite(number))
                    refuse(path, "a float that is not finite cannot be written");

                // Enough digits to read the same double back, std::to_string stops at 6 decimals
                char buffer[32];
                std::snprintf(buffer, sizeof(buffer), "%.17g", number);
                return archive.setAttribute(buffer, "double");
            }

            if (IS_STRING(value))
                return archive.setAttribute(vm->asString(value), "string");

            if (IS_VECTOR(value))
            {
                archive.startSerialization("Vector");

                const auto& elements = vm->asVector(value)->fields;

                for (size_t index = 0; index < elements.size(); ++index)
                    writeValue(vm, archive, elements[index], itemPath(path, index), depth + 1);

                archive.endSerialization();
                return;
            }

            if (isTable(vm, value))
                return writeObject(vm, archive, value, path, depth);

            refuse(path, "only bools, ints, floats, strings, lists and tables with __className can be written (a function or a class cannot)");
        }

        // The first path where `read` is not `written`, "" when it is the same throughout
        std::string firstDifference(VM* vm, Value written, Value read, const std::string& path)
        {
            if (IS_DOUBLE(written) or IS_DOUBLE(read))
            {
                if (not IS_DOUBLE(written) or not IS_DOUBLE(read))
                    return path;

                const double a = AS_DOUBLE(written);
                const double b = AS_DOUBLE(read);
                return std::memcmp(&a, &b, sizeof(double)) == 0 ? "" : path;
            }

            if (IS_STRING(written) or IS_STRING(read))
                return IS_STRING(written) and IS_STRING(read) and vm->asString(written) == vm->asString(read) ? "" : path;

            if (IS_VECTOR(written) or IS_VECTOR(read))
            {
                if (not IS_VECTOR(written) or not IS_VECTOR(read))
                    return path;

                const auto& a = vm->asVector(written)->fields;
                const auto& b = vm->asVector(read)->fields;

                if (a.size() != b.size())
                    return path;

                for (size_t index = 0; index < a.size(); ++index)
                {
                    const std::string at = firstDifference(vm, a[index], b[index], itemPath(path, index));

                    if (not at.empty())
                        return at;
                }

                return "";
            }

            if (IS_INSTANCE(written) or IS_INSTANCE(read))
            {
                if (not IS_INSTANCE(written) or not IS_INSTANCE(read))
                    return path;

                ObjInstance* a = vm->asInstance(written);
                ObjInstance* b = vm->asInstance(read);
                size_t fields = 0;

                for (size_t slot = 0; slot < a->fieldCount(); ++slot)
                {
                    const std::string& name = a->fieldName(slot);

                    if (IS_UNDEFINED(a->fieldValue(slot)) or a->findField(name) != slot or (path.empty() and name == "__version"))
                        continue;

                    ++fields;

                    const std::string at = firstDifference(vm, a->fieldValue(slot), b->getField(name), fieldPath(path, name));

                    if (not at.empty())
                        return at;
                }

                size_t readFields = 0;

                for (size_t slot = 0; slot < b->fieldCount(); ++slot)
                {
                    const std::string& name = b->fieldName(slot);

                    if (not IS_UNDEFINED(b->fieldValue(slot)) and b->findField(name) == slot and not (path.empty() and name == "__version"))
                        ++readFields;
                }

                return fields == readFields ? "" : path;
            }

            return written == read ? "" : path;
        }
    }

    Value SzModule::nativeParse(VM* vm, int argCount, Value* args)
    {
        if (argCount != 1 or not IS_STRING(args[0]))
            throw std::runtime_error("sz.parse expects one string");

        try
        {
            return readFile(vm, vm->asString(args[0]));
        }
        catch (const NotSz&)
        {
            return makeNoneValue();
        }
    }

    Value SzModule::nativeCheck(VM* vm, int argCount, Value* args)
    {
        if (argCount != 1 or not IS_STRING(args[0]))
            throw std::runtime_error("sz.check expects one string");

        try
        {
            Value file = readFile(vm, vm->asString(args[0]));
            vm->releaseAndDelete(file);
            return makeNoneValue();
        }
        catch (const NotSz& e)
        {
            return vm->createString(e.why);
        }
    }

    Value SzModule::nativeStringify(VM* vm, int argCount, Value* args)
    {
        if (argCount != 1 or not isTable(vm, args[0]))
            throw std::runtime_error("sz.stringify expects one table: __version, then each top-level object by its name");

        ObjInstance* file = vm->asInstance(args[0]);

        if (file->intCount() > 0)
            refuse("", "a key that is not a string cannot be written");

        const Value version = file->getField("__version");

        if (not IS_UNDEFINED(version) and not IS_NONE(version) and (not IS_STRING(version) or vm->asString(version) != ARCHIVEVERSION))
            refuse("__version", "this engine writes the version " + std::string(ARCHIVEVERSION));

        std::string text = std::string(ARCHIVEVERSION) + "\n";

        for (size_t slot = 0; slot < file->fieldCount(); ++slot)
        {
            const Value field = file->fieldValue(slot);
            const std::string& name = file->fieldName(slot);

            if (IS_UNDEFINED(field) or name == "__version" or file->findField(name) != slot)
                continue;

            checkName(name, name, "the key");

            Archive archive;
            writeValue(vm, archive, field, name, 1);

            text += name + ": " + archive.container.str() + "\n";
        }

        // What it wrote is read back: a value the format does not give back as it was is refused here
        Value read = makeNoneValue();
        std::string why;

        try
        {
            read = readFile(vm, text);
        }
        catch (const NotSz& e)
        {
            why = e.why;
        }

        if (not why.empty())
            throw std::runtime_error("sz.stringify: the text written does not read back: " + why);

        const std::string at = firstDifference(vm, args[0], read, "");
        vm->releaseAndDelete(read);

        if (not at.empty())
            refuse(at, "would read back different (a newline, a leading tab or space, or a brace the format splits on)");

        return vm->createString(text);
    }
}
