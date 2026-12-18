#include "stdafx.h"

#include "compiler_debug.h"
#include "vm.h"

#include <iostream>
#include <iomanip>

namespace pg
{
    void printValue(VM* vm, const Value& value)
    {
        // For disassembly (vm == nullptr), just print type info: no index without the pools, and an
        // address would differ from run to run
        if (vm == nullptr)
        {
            if (IS_FUNC(value))
                std::cout << "<func>";
            else if (IS_NAT_FUNC(value))
                std::cout << "<native fn>";
            else if (IS_CLOSURE(value))
                std::cout << "<closure>";
            else if (IS_UPVALUE(value))
                std::cout << "<upvalue>";
            else if (IS_CLASS(value))
                std::cout << "<class>";
            else if (IS_INSTANCE(value))
                std::cout << "<instance>";
            else if (IS_BOUND_METHOD(value))
                std::cout << "<bound method>";
            else if (IS_STRING(value))
                std::cout << "<string>";
            else if (IS_VECTOR(value))
                std::cout << "<vector>";
            else if (IS_INT(value))
                std::cout << AS_INT(value);
            else if (IS_BOOL(value))
                std::cout << (AS_BOOL(value) ? "true" : "false");
            else if (IS_DOUBLE(value))
                std::cout << AS_DOUBLE(value);
            else if (IS_NONE(value))
                std::cout << "none";
            else if (IS_UNDEFINED(value))
                std::cout << "<undefined>";
            else
                std::cout << "<unknown>";
            return;
        }

        // Runtime printing with full VM access
        if (IS_FUNC(value))
        {
            ObjFunction* func = vm->asFunction(value);
            if (func != nullptr)
            {
                std::cout << "<" << func->name << "> #" << vm->pools.indexOf(value);
            }
            else
            {
                std::cout << "<script>";
            }
        }
        else if (IS_NAT_FUNC(value))
        {
            std::cout << "<native fn> #" << AS_NATIVE_INDEX(value);
        }
        else if (IS_CLOSURE(value))
        {
            Closure* closure = vm->asClosure(value);
            if (closure != nullptr && closure->function != nullptr)
            {
                std::cout << "<closure " << closure->function->name << "> #" << vm->pools.indexOf(value);
            }
            else
            {
                std::cout << "<null closure>";
            }
        }
        else if (IS_UPVALUE(value))
        {
            std::cout << "<upvalue> #" << vm->pools.indexOf(value);
        }
        else if (IS_CLASS(value))
        {
            Klass* klass = vm->asClass(value);
            if (klass != nullptr)
            {
                std::cout << "<class " << klass->name << "> #" << vm->pools.indexOf(value);
            }
            else
            {
                std::cout << "<null class>";
            }
        }
        else if (IS_INSTANCE(value))
        {
            ObjInstance* instance = vm->asInstance(value);

            if (instance != nullptr && instance->klass != nullptr)
            {
                std::cout << "<instance of " << instance->klass->name << "> #" << vm->pools.indexOf(value);
            }
            else
            {
                std::cout << "<null instance>";
            }
        }
        else if (IS_BOUND_METHOD(value))
        {
            ObjBoundMethod* bound = vm->asBoundMethod(value);
            std::cout << "<bound method: ";
            if (bound && bound->method && bound->method->function)
            {
                std::cout << "<" << bound->method->function->name << ">";
            }
            std::cout << " > #" << vm->pools.indexOf(value);
        }
        else if (IS_STRING(value))
        {
            std::cout << "<string " << vm->valueToElement(value).toString() << ">";

            // Only a long string has a place in the pool: a small one is inline, an interned one the chunk's
            if (IS_LONG_STRING(value))
                std::cout << " #" << vm->pools.indexOf(value);
        }
        else if (IS_VECTOR(value))
        {
            ObjVector* vec = vm->asVector(value);
            std::cout << "<vector[" << vec->fields.size() << "]> #" << vm->pools.indexOf(value);
        }
        else if (IS_INT(value))
        {
            std::cout << AS_INT(value);
        }
        else if (IS_BOOL(value))
        {
            std::cout << (AS_BOOL(value) ? "true" : "false");
        }
        else if (IS_DOUBLE(value))
        {
            std::cout << AS_DOUBLE(value);
        }
        else if (IS_NONE(value))
        {
            std::cout << "none";
        }
        else if (IS_UNDEFINED(value))
        {
            std::cout << "<undefined>";
        }
        else
        {
            std::cout << "<unknown type>";
        }
    }

    namespace
    {
        int simpleInstruction(const std::string& name, int offset)
        {
            std::cout << name << std::endl;
            return offset + 1;
        }

        int constantInstruction(VM *vm, const std::string& name, const Chunk& chunk, int offset)
        {
            uint8_t cIndex = chunk.code[offset + 1];

            std::cout << std::left << std::setw(16) << name << " " << static_cast<int>(cIndex) << " '";

            if (cIndex >= chunk.constants.size())
            {
                std::cout << "<invalid constant index>";
            }
            else
            {
                const Value& constant = chunk.constants[cIndex];
                printValue(vm, constant);
            }

            std::cout << "'" << std::endl;

            return offset + 2;
        }

        int longConstantInstruction(const std::string& name, const Chunk& chunk, int offset)
        {
            uint32_t cIndex = (static_cast<uint32_t>(chunk.code[offset + 1]) << 16) |
                              (static_cast<uint32_t>(chunk.code[offset + 2]) << 8) |
                              (static_cast<uint32_t>(chunk.code[offset + 3]));

            std::cout << std::left << std::setw(16) << name << " " << cIndex << " '";

            if (cIndex >= chunk.constants.size())
            {
                std::cout << "<invalid constant index>";
            }
            else
            {
                const Value& constant = chunk.constants[cIndex];
                printValue(nullptr, constant);
            }

            std::cout << "'" << std::endl;

            return offset + 4;
        }

        // An instruction whose operand is a 3-byte constant index, high byte first (OP_Long_Class, OP_Long_Method)
        int longIndexInstruction(VM *vm, const std::string& name, const Chunk& chunk, int offset)
        {
            const uint32_t cIndex = (static_cast<uint32_t>(chunk.code[offset + 1]) << 16) |
                                    (static_cast<uint32_t>(chunk.code[offset + 2]) << 8) |
                                    (static_cast<uint32_t>(chunk.code[offset + 3]));

            std::cout << std::left << std::setw(16) << name << " " << cIndex << " '";

            if (cIndex >= chunk.constants.size())
                std::cout << "<invalid constant index>";
            else
                printValue(vm, chunk.constants[cIndex]);

            std::cout << "'" << std::endl;

            return offset + 4;
        }

        int byteInstruction(const std::string& name, const Chunk& chunk, int offset)
        {
            uint8_t value = chunk.code[offset + 1];

            std::cout << std::left << std::setw(16) << name << " '" << static_cast<int>(value) << "'" << std::endl;

            return offset + 2;
        }

        int twoBytesInstruction(const std::string& name, const Chunk& chunk, int offset)
        {
            uint8_t byte1 = chunk.code[offset + 1];
            uint8_t byte2 = chunk.code[offset + 2];

            std::cout << std::left << std::setw(16) << name << " '" << static_cast<int>(byte1) << "' '" << static_cast<int>(byte2) << "'" << std::endl;

            return offset + 3;
        }

        // A property or method name: an index into the chunk's constantStrings, not its constants
        void printName(const Chunk& chunk, size_t index)
        {
            if (index >= chunk.constantStrings.size())
                std::cout << "<invalid name index>";
            else
                std::cout << chunk.constantStrings[index];
        }

        int nameInstruction(const std::string& name, const Chunk& chunk, int offset)
        {
            uint8_t index = chunk.code[offset + 1];

            std::cout << std::left << std::setw(16) << name << " " << static_cast<int>(index) << " '";
            printName(chunk, index);
            std::cout << "'" << std::endl;

            return offset + 2;
        }

        int invokeInstruction(const std::string& name, const Chunk& chunk, int offset)
        {
            uint8_t index = chunk.code[offset + 1];
            uint8_t argCount = chunk.code[offset + 2];

            std::cout << std::left << std::setw(16) << name << " (" << static_cast<int>(argCount) << " args) "
                      << static_cast<int>(index) << " '";
            printName(chunk, index);
            std::cout << "'" << std::endl;

            return offset + 3;
        }

        // Three operand bytes at `at`, high first: the index of a long form
        size_t longIndexAt(const Chunk& chunk, int at)
        {
            return (static_cast<size_t>(chunk.code[at]) << 16) | (static_cast<size_t>(chunk.code[at + 1]) << 8) | chunk.code[at + 2];
        }

        // OP_Long_Get_Property, OP_Long_Set_Property, OP_Long_Convert: a 3-byte name index
        int longNameInstruction(const std::string& name, const Chunk& chunk, int offset)
        {
            const size_t index = longIndexAt(chunk, offset + 1);

            std::cout << std::left << std::setw(16) << name << " " << index << " '";
            printName(chunk, index);
            std::cout << "'" << std::endl;

            return offset + 4;
        }

        int longInvokeInstruction(const std::string& name, const Chunk& chunk, int offset)
        {
            const size_t index = longIndexAt(chunk, offset + 1);
            const uint8_t argCount = chunk.code[offset + 4];

            std::cout << std::left << std::setw(16) << name << " (" << static_cast<int>(argCount) << " args) " << index << " '";
            printName(chunk, index);
            std::cout << "'" << std::endl;

            return offset + 5;
        }

        // OP_Long_Build_Vector, OP_Long_Build_Table: a 3-byte count
        int longCountInstruction(const std::string& name, const Chunk& chunk, int offset)
        {
            std::cout << std::left << std::setw(16) << name << " '" << longIndexAt(chunk, offset + 1) << "'" << std::endl;

            return offset + 4;
        }

        // OP_Long_Check_Distinct: a slot, then a 3-byte message index
        int longCheckDistinctInstruction(const std::string& name, const Chunk& chunk, int offset)
        {
            const uint8_t slot = chunk.code[offset + 1];
            const size_t index = longIndexAt(chunk, offset + 2);

            std::cout << std::left << std::setw(16) << name << " '" << static_cast<int>(slot) << "' '" << index << "'" << std::endl;

            return offset + 5;
        }

        int jumpInstruction(const std::string& name, const Chunk& chunk, int offset, int sign = 1)
        {
            uint16_t jump = (static_cast<uint16_t>(chunk.code[offset + 1]) << 8) |
                            (static_cast<uint16_t>(chunk.code[offset + 2]));

            std::cout << std::left << std::setw(16) << name << " " << offset << " -> " << (offset + 3 + sign * jump) << " (dist: " << jump << ")" << std::endl;

            return offset + 3;
        }

        int longJumpInstruction(const std::string& name, const Chunk& chunk, int offset, int sign = 1)
        {
            uint32_t jump = (static_cast<uint32_t>(chunk.code[offset + 1]) << 24) |
                            (static_cast<uint32_t>(chunk.code[offset + 2]) << 16) |
                            (static_cast<uint32_t>(chunk.code[offset + 3]) << 8) |
                            (static_cast<uint32_t>(chunk.code[offset + 4]));

            std::cout << std::left << std::setw(16) << name << " " << offset << " -> " << (offset + 5 + sign * jump) << " (dist: " << jump << ")" << std::endl;

            return offset + 5;
        }
    }

    void disassembleChunk(VM* vm, const Chunk& chunk, const std::string& name)
    {
        std::cout << "== " << name << " ==" << std::endl;

        for (size_t offset = 0; offset < chunk.code.size();)
        {
            offset = disassembleInstruction(vm, chunk, offset);
        }
    }

    int disassembleInstruction(VM* vm, const Chunk& chunk, int offset)
    {
        std::cout << std::setw(4) << offset << " ";

        if (offset > 0 and chunk.lines[offset] == chunk.lines[offset - 1])
            std::cout << "   | ";
        else
            std::cout << std::setw(4) << chunk.lines[offset] << " ";

        OpCode instruction = static_cast<OpCode>(chunk.code[offset]);

        switch (instruction)
        {
            case OpCode::OP_Return:
                return simpleInstruction("OP_Return", offset);

            case OpCode::OP_Constant:
                return constantInstruction(vm, "OP_Constant", chunk, offset);

            case OpCode::OP_LongConstant:
                return longConstantInstruction("OP_LongConstant", chunk, offset);

            case OpCode::OP_Negate:
                return simpleInstruction("OP_Negate", offset);

            case OpCode::OP_Add:
                return simpleInstruction("OP_Add", offset);

            case OpCode::OP_Subtract:
                return simpleInstruction("OP_Subtract", offset);

            case OpCode::OP_Multiply:
                return simpleInstruction("OP_Multiply", offset);

            case OpCode::OP_Divide:
                return simpleInstruction("OP_Divide", offset);

            case OpCode::OP_Modulo:
                return simpleInstruction("OP_Modulo", offset);

            case OpCode::OP_True:
                return simpleInstruction("OP_True", offset);

            case OpCode::OP_False:
                return simpleInstruction("OP_False", offset);

            case OpCode::OP_None:
                return simpleInstruction("OP_None", offset);

            case OpCode::OP_Not:
                return simpleInstruction("OP_Not", offset);

            case OpCode::OP_And:
                return simpleInstruction("OP_And", offset);

            case OpCode::OP_Or:
                return simpleInstruction("OP_Or", offset);

            case OpCode::OP_Equal:
                return simpleInstruction("OP_Equal", offset);

            case OpCode::OP_NotEqual:
                return simpleInstruction("OP_NotEqual", offset);

            case OpCode::OP_Greater:
                return simpleInstruction("OP_Greater", offset);

            case OpCode::OP_GreaterEqual:
                return simpleInstruction("OP_GreaterEqual", offset);

            case OpCode::OP_Less:
                return simpleInstruction("OP_Less", offset);

            case OpCode::OP_LessEqual:
                return simpleInstruction("OP_LessEqual", offset);

            case OpCode::OP_Pop:
                return simpleInstruction("OP_Pop", offset);

            case OpCode::OP_Define_Global:
                return simpleInstruction("OP_Define_Global", offset);

            case OpCode::OP_Get_Global:
                return simpleInstruction("OP_Get_Global", offset);

            case OpCode::OP_Set_Global:
                return simpleInstruction("OP_Set_Global", offset);

            case OpCode::OP_Get_Local:
                return byteInstruction("OP_Get_Local", chunk, offset);

            case OpCode::OP_Set_Local:
                return byteInstruction("OP_Set_Local", chunk, offset);

            case OpCode::OP_Jump_If_False:
                return jumpInstruction("OP_Jump_If_False", chunk, offset);

            case OpCode::OP_Long_Jump_If_False:
                return longJumpInstruction("OP_Long_Jump_If_False", chunk, offset);

            case OpCode::OP_Jump:
                return jumpInstruction("OP_Jump", chunk, offset);

            case OpCode::OP_Long_Jump:
                return longJumpInstruction("OP_Long_Jump", chunk, offset);

            case OpCode::OP_Loop:
                return jumpInstruction("OP_Loop", chunk, offset, -1);

            case OpCode::OP_Long_Loop:
                return longJumpInstruction("OP_Long_Loop", chunk, offset, -1);

            case OpCode::OP_Debug_Print:
                return simpleInstruction("OP_Debug_Print", offset);

            case OpCode::OP_Post_Incr_Global:
                return simpleInstruction("OP_Post_Incr_Global", offset);

            case OpCode::OP_Incr_Global:
                return simpleInstruction("OP_Incr_Global", offset);

            case OpCode::OP_Post_Incr_Local:
                return simpleInstruction("OP_Post_Incr_Local", offset);

            case OpCode::OP_Incr_Local:
                return simpleInstruction("OP_Incr_Local", offset);

            case OpCode::OP_Post_Decr_Global:
                return simpleInstruction("OP_Post_Decr_Global", offset);

            case OpCode::OP_Decr_Global:
                return simpleInstruction("OP_Decr_Global", offset);

            case OpCode::OP_Post_Decr_Local:
                return simpleInstruction("OP_Post_Decr_Local", offset);

            case OpCode::OP_Decr_Local:
                return simpleInstruction("OP_Decr_Local", offset);

            case OpCode::OP_Call:
                return byteInstruction("OP_Call", chunk, offset);

            case OpCode::OP_Invoke:
                return invokeInstruction("OP_Invoke", chunk, offset);

            case OpCode::OP_Closure:
            case OpCode::OP_Long_Closure:
            {
                const bool longForm = instruction == OpCode::OP_Long_Closure;
                offset++;
                size_t cIndex = chunk.code[offset++];

                if (longForm)
                {
                    cIndex = (cIndex << 16) | (static_cast<size_t>(chunk.code[offset]) << 8) | chunk.code[offset + 1];
                    offset += 2;
                }

                std::cout << std::left << std::setw(16) << (longForm ? "OP_Long_Closure" : "OP_Closure") << " " << cIndex << " '";
                if (cIndex >= chunk.constants.size())
                {
                    std::cout << "<invalid constant index>";
                }
                else
                {
                    const Value& constant = chunk.constants[cIndex];
                    printValue(vm, constant);
                }

                std::cout << "'" << std::endl;

                if (not IS_FUNC(chunk.constants[cIndex]))
                {
                    std::cout << "Error: OP_Closure constant is not a function." << std::endl;
                    return offset;
                }

                ObjFunction* function = vm->asFunction(chunk.constants[cIndex]);

                for (int i = 0; i < function->upvalueCount; i++)
                {
                    uint8_t isLocal = chunk.code[offset++];
                    uint8_t index = chunk.code[offset++];
                    std::cout << std::left << std::setw(16) << "    |-- upvalue" << " " << static_cast<int>(i) << " isLocal=" << static_cast<int>(isLocal) << " index=" << static_cast<int>(index) << std::endl;
                }

                return offset;
            }

            case OpCode::OP_Get_Upvalue:
                return byteInstruction("OP_Get_Upvalue", chunk, offset);

            case OpCode::OP_Peek:
                return byteInstruction("OP_Peek", chunk, offset);
            case OpCode::OP_Drop_Under:
                return byteInstruction("OP_Drop_Under", chunk, offset);
            case OpCode::OP_Convert:
                return nameInstruction("OP_Convert", chunk, offset);
            case OpCode::OP_Check_Distinct:
                return twoBytesInstruction("OP_Check_Distinct", chunk, offset);
            case OpCode::OP_Native_Or_Closure:
                return simpleInstruction("OP_Native_Or_Closure", offset);
            case OpCode::OP_List_Push:
                return byteInstruction("OP_List_Push", chunk, offset);

            case OpCode::OP_Set_Upvalue:
                return byteInstruction("OP_Set_Upvalue", chunk, offset);

            case OpCode::OP_Close_Upvalue:
                return simpleInstruction("OP_Close_Upvalue", offset);

            case OpCode::OP_Class:
                return constantInstruction(vm, "OP_Class", chunk, offset);

            case OpCode::OP_Set_Property:
                return nameInstruction("OP_Set_Property", chunk, offset);

            case OpCode::OP_Get_Property:
                return nameInstruction("OP_Get_Property", chunk, offset);

            case OpCode::OP_Method:
                return constantInstruction(vm, "OP_Method", chunk, offset);

            case OpCode::OP_Long_Class:
                return longIndexInstruction(vm, "OP_Long_Class", chunk, offset);

            case OpCode::OP_Long_Method:
                return longIndexInstruction(vm, "OP_Long_Method", chunk, offset);

            case OpCode::OP_Long_Get_Property:
                return longNameInstruction("OP_Long_Get_Property", chunk, offset);

            case OpCode::OP_Long_Set_Property:
                return longNameInstruction("OP_Long_Set_Property", chunk, offset);

            case OpCode::OP_Long_Invoke:
                return longInvokeInstruction("OP_Long_Invoke", chunk, offset);

            case OpCode::OP_Long_Convert:
                return longNameInstruction("OP_Long_Convert", chunk, offset);

            case OpCode::OP_Long_Check_Distinct:
                return longCheckDistinctInstruction("OP_Long_Check_Distinct", chunk, offset);

            case OpCode::OP_Long_Build_Vector:
                return longCountInstruction("OP_Long_Build_Vector", chunk, offset);

            case OpCode::OP_Long_Build_Table:
                return longCountInstruction("OP_Long_Build_Table", chunk, offset);

            case OpCode::OP_Short_Int:
                return byteInstruction("OP_Short_Int", chunk, offset);

            case OpCode::OP_PopN:
                return byteInstruction("OP_PopN", chunk, offset);

            case OpCode::OP_AddLL:
                return twoBytesInstruction("OP_AddLL", chunk, offset);

            case OpCode::OP_SubtractLL:
                return twoBytesInstruction("OP_SubtractLL", chunk, offset);

            case OpCode::OP_SubtractLC:
                return twoBytesInstruction("OP_SubtractLC", chunk, offset);

            case OpCode::OP_SubtractCL:
                return twoBytesInstruction("OP_SubtractCL", chunk, offset);

            case OpCode::OP_LessEqualLL:
                return twoBytesInstruction("OP_LessEqualLL", chunk, offset);

            case OpCode::OP_LessLL:
                return twoBytesInstruction("OP_LessLL", chunk, offset);

            case OpCode::OP_Set_Local_Pop:
                return byteInstruction("OP_Set_Local_Pop", chunk, offset);

            case OpCode::OP_Jump_If_False_Popping:
                return jumpInstruction("OP_Jump_If_False_Popping", chunk, offset);

            case OpCode::OP_Long_Jump_If_False_Popping:
                return longJumpInstruction("OP_Long_Jump_If_False_Popping", chunk, offset);

            case OpCode::OP_Jump_If_True_Popping:
                return jumpInstruction("OP_Jump_If_True_Popping", chunk, offset, -1);

            case OpCode::OP_Long_Jump_If_True_Popping:
                return longJumpInstruction("OP_Long_Jump_If_True_Popping", chunk, offset, -1);

            case OpCode::OP_Define_Constant_Global:
                return twoBytesInstruction("OP_Define_Constant_Global", chunk, offset);

            case OpCode::OP_Set_Constant_Global:
                return twoBytesInstruction("OP_Set_Constant_Global", chunk, offset);

            case OpCode::OP_Get_Constant_Global:
                return constantInstruction(vm, "OP_Get_Constant_Global", chunk, offset);
            case OpCode::OP_Get_Long_Constant_Global:
                return longConstantInstruction("OP_Get_Long_Constant_Global", chunk, offset);
            case OpCode::OP_Global_Missing:
                return simpleInstruction("OP_Global_Missing", offset);
            case OpCode::OP_Has_Iter:
                return simpleInstruction("OP_Has_Iter", offset);
            case OpCode::OP_Has_Next:
                return simpleInstruction("OP_Has_Next", offset);

            case OpCode::OP_Build_Vector:
                return byteInstruction("OP_Build_Vector", chunk, offset);

            case OpCode::OP_Build_Table:
                return byteInstruction("OP_Build_Table", chunk, offset);

            case OpCode::OP_Get_Index:
                return simpleInstruction("OP_Get_Index", offset);

            case OpCode::OP_Set_Index:
                return simpleInstruction("OP_Set_Index", offset);

            case OpCode::OP_Get_Iterator:
                return simpleInstruction("OP_Get_Iterator", offset);

            case OpCode::OP_Iterator_Next:
                return simpleInstruction("OP_Iterator_Next", offset);

            case OpCode::OP_Table_Size:
                return simpleInstruction("OP_Table_Size", offset);

            case OpCode::OP_Table_At:
                return simpleInstruction("OP_Table_At", offset);

            case OpCode::OP_Import:
                return simpleInstruction("OP_Import", offset);

            case OpCode::OP_Define_Global_Non_Popping:
                return simpleInstruction("OP_Define_Global_Non_Popping", offset);

            // Register-based opcodes
            case OpCode::OP_Load_Constant_R:
            {
                uint8_t destSlot = chunk.code[offset + 1];
                uint8_t constIndex = chunk.code[offset + 2];
                std::cout << "OP_Load_Constant_R slot[" << (int)destSlot << "] <- const[" << (int)constIndex << "]";
                return offset + 3;
            }

            case OpCode::OP_Move_R:
            {
                uint8_t destSlot = chunk.code[offset + 1];
                uint8_t srcSlot = chunk.code[offset + 2];
                std::cout << "OP_Move_R slot[" << (int)destSlot << "] <- slot[" << (int)srcSlot << "]";
                return offset + 3;
            }

            case OpCode::OP_Add_RRR:
            {
                uint8_t destSlot = chunk.code[offset + 1];
                uint8_t src1Slot = chunk.code[offset + 2];
                uint8_t src2Slot = chunk.code[offset + 3];
                std::cout << "OP_Add_RRR slot[" << (int)destSlot << "] <- slot[" << (int)src1Slot << "] + slot[" << (int)src2Slot << "]";
                return offset + 4;
            }

            case OpCode::OP_Less_RR:
            {
                uint8_t src1Slot = chunk.code[offset + 1];
                uint8_t src2Slot = chunk.code[offset + 2];
                std::cout << "OP_Less_RR slot[" << (int)src1Slot << "] < slot[" << (int)src2Slot << "] (push result)";
                return offset + 3;
            }

            case OpCode::OP_Incr_R:
            {
                uint8_t slot = chunk.code[offset + 1];
                std::cout << "OP_Incr_R slot[" << (int)slot << "]++";
                return offset + 2;
            }

            case OpCode::OP_Less_RRR:
            {
                uint8_t destSlot = chunk.code[offset + 1];
                uint8_t src1Slot = chunk.code[offset + 2];
                uint8_t src2Slot = chunk.code[offset + 3];
                std::cout << "OP_Less_RRR slot[" << (int)destSlot << "] <- slot[" << (int)src1Slot << "] < slot[" << (int)src2Slot << "]";
                return offset + 4;
            }

            case OpCode::OP_Jump_If_False_R:
            {
                uint8_t slot = chunk.code[offset + 1];
                uint16_t jump = (chunk.code[offset + 2] << 8) | chunk.code[offset + 3];
                std::cout << "OP_Jump_If_False_R slot[" << (int)slot << "] -> " << offset + 4 + jump;
                return offset + 4;
            }

            default:
                std::cout << "Unknown opcode " << static_cast<uint8_t>(instruction) << std::endl;
                return offset + 1;
        }
    }

    std::string opcodeToString(OpCode opcode)
    {
        switch (opcode)
        {
            case OpCode::OP_Return: return "OP_Return";
            case OpCode::OP_Constant: return "OP_Constant";
            case OpCode::OP_LongConstant: return "OP_LongConstant";
            case OpCode::OP_Negate: return "OP_Negate";
            case OpCode::OP_Add: return "OP_Add";
            case OpCode::OP_Subtract: return "OP_Subtract";
            case OpCode::OP_Multiply: return "OP_Multiply";
            case OpCode::OP_Divide: return "OP_Divide";
            case OpCode::OP_Modulo: return "OP_Modulo";
            case OpCode::OP_True: return "OP_True";
            case OpCode::OP_False: return "OP_False";
            case OpCode::OP_None: return "OP_None";
            case OpCode::OP_Not: return "OP_Not";
            case OpCode::OP_And: return "OP_And";
            case OpCode::OP_Or: return "OP_Or";
            case OpCode::OP_Equal: return "OP_Equal";
            case OpCode::OP_NotEqual: return "OP_NotEqual";
            case OpCode::OP_Greater: return "OP_Greater";
            case OpCode::OP_GreaterEqual: return "OP_GreaterEqual";
            case OpCode::OP_Less: return "OP_Less";
            case OpCode::OP_LessEqual: return "OP_LessEqual";
            case OpCode::OP_Pop: return "OP_Pop";
            case OpCode::OP_Define_Global: return "OP_Define_Global";
            case OpCode::OP_Get_Global: return "OP_Get_Global";
            case OpCode::OP_Set_Global: return "OP_Set_Global";
            case OpCode::OP_Get_Local: return "OP_Get_Local";
            case OpCode::OP_Set_Local: return "OP_Set_Local";
            case OpCode::OP_Jump_If_False: return "OP_Jump_If_False";
            case OpCode::OP_Long_Jump_If_False: return "OP_Long_Jump_If_False";
            case OpCode::OP_Jump: return "OP_Jump";
            case OpCode::OP_Long_Jump: return "OP_Long_Jump";
            case OpCode::OP_Loop: return "OP_Loop";
            case OpCode::OP_Long_Loop: return "OP_Long_Loop";
            case OpCode::OP_Debug_Print: return "OP_Debug_Print";
            case OpCode::OP_Post_Incr_Global: return "OP_Post_Incr_Global";
            case OpCode::OP_Incr_Global: return "OP_Incr_Global";
            case OpCode::OP_Post_Incr_Local: return "OP_Post_Incr_Local";
            case OpCode::OP_Incr_Local: return "OP_Incr_Local";
            case OpCode::OP_Post_Decr_Global: return "OP_Post_Decr_Global";
            case OpCode::OP_Decr_Global: return "OP_Decr_Global";
            case OpCode::OP_Post_Decr_Local: return "OP_Post_Decr_Local";
            case OpCode::OP_Decr_Local: return "OP_Decr_Local";
            case OpCode::OP_Call: return "OP_Call";
            case OpCode::OP_Invoke: return "OP_Invoke";
            case OpCode::OP_Closure: return "OP_Closure";
            case OpCode::OP_Get_Upvalue: return "OP_Get_Upvalue";
            case OpCode::OP_Peek: return "OP_Peek";
            case OpCode::OP_Drop_Under: return "OP_Drop_Under";
            case OpCode::OP_Convert: return "OP_Convert";
            case OpCode::OP_Check_Distinct: return "OP_Check_Distinct";
            case OpCode::OP_Native_Or_Closure: return "OP_Native_Or_Closure";
            case OpCode::OP_List_Push: return "OP_List_Push";
            case OpCode::OP_Long_Closure: return "OP_Long_Closure";
            case OpCode::OP_Long_Class: return "OP_Long_Class";
            case OpCode::OP_Long_Method: return "OP_Long_Method";
            case OpCode::OP_Long_Get_Property: return "OP_Long_Get_Property";
            case OpCode::OP_Long_Set_Property: return "OP_Long_Set_Property";
            case OpCode::OP_Long_Invoke: return "OP_Long_Invoke";
            case OpCode::OP_Long_Convert: return "OP_Long_Convert";
            case OpCode::OP_Long_Check_Distinct: return "OP_Long_Check_Distinct";
            case OpCode::OP_Long_Build_Vector: return "OP_Long_Build_Vector";
            case OpCode::OP_Long_Build_Table: return "OP_Long_Build_Table";
            case OpCode::OP_Set_Upvalue: return "OP_Set_Upvalue";
            case OpCode::OP_Close_Upvalue: return "OP_Close_Upvalue";
            case OpCode::OP_Class: return "OP_Class";
            case OpCode::OP_Set_Property: return "OP_Set_Property";
            case OpCode::OP_Get_Property: return "OP_Get_Property";
            case OpCode::OP_Method: return "OP_Method";
            case OpCode::OP_Short_Int: return "OP_Short_Int";
            case OpCode::OP_PopN: return "OP_PopN";
            case OpCode::OP_Define_Constant_Global: return "OP_Define_Constant_Global";
            case OpCode::OP_Get_Constant_Global: return "OP_Get_Constant_Global";
            case OpCode::OP_Get_Long_Constant_Global: return "OP_Get_Long_Constant_Global";
            case OpCode::OP_Global_Missing: return "OP_Global_Missing";
            case OpCode::OP_Has_Iter: return "OP_Has_Iter";
            case OpCode::OP_Has_Next: return "OP_Has_Next";
            case OpCode::OP_Set_Constant_Global: return "OP_Set_Constant_Global";
            case OpCode::OP_Define_Global_Non_Popping: return "OP_Define_Global_Non_Popping";
            case OpCode::OP_AddLL: return "OP_AddLL";
            case OpCode::OP_SubtractLL: return "OP_SubtractLL";
            case OpCode::OP_SubtractLC: return "OP_SubtractLC";
            case OpCode::OP_SubtractCL: return "OP_SubtractCL";
            case OpCode::OP_LessEqualLL: return "OP_LessEqualLL";
            case OpCode::OP_LessLL: return "OP_LessLL";
            case OpCode::OP_Set_Local_Pop: return "OP_Set_Local_Pop";
            case OpCode::OP_Jump_If_False_Popping: return "OP_Jump_If_False_Popping";
            case OpCode::OP_Long_Jump_If_False_Popping: return "OP_Long_Jump_If_False_Popping";
            case OpCode::OP_Jump_If_True_Popping: return "OP_Jump_If_True_Popping";
            case OpCode::OP_Long_Jump_If_True_Popping: return "OP_Long_Jump_If_True_Popping";
            case OpCode::OP_Build_Vector: return "OP_Build_Vector";
            case OpCode::OP_Build_Table: return "OP_Build_Table";
            case OpCode::OP_Get_Index: return "OP_Get_Index";
            case OpCode::OP_Set_Index: return "OP_Set_Index";
            case OpCode::OP_Get_Iterator: return "OP_Get_Iterator";
            case OpCode::OP_Iterator_Next: return "OP_Iterator_Next";
            case OpCode::OP_Table_Size: return "OP_Table_Size";
            case OpCode::OP_Table_At: return "OP_Table_At";
            case OpCode::OP_Import: return "OP_Import";
            case OpCode::OP_Load_Constant_R: return "OP_Load_Constant_R";
            case OpCode::OP_Move_R: return "OP_Move_R";
            case OpCode::OP_Add_RRR: return "OP_Add_RRR";
            case OpCode::OP_Less_RR: return "OP_Less_RR";
            case OpCode::OP_Incr_R: return "OP_Incr_R";
            case OpCode::OP_Less_RRR: return "OP_Less_RRR";
            case OpCode::OP_Jump_If_False_R: return "OP_Jump_If_False_R";
            default: return "OP_Unknown_" + std::to_string(static_cast<uint8_t>(opcode));
        }
    }
}