#include "stdafx.h"

#include "vm.h"
#include "decoded_chunk.h"
#include "vm_messages.h"
#include "componentproxy.h"
#include "Helpers/algorithmmodule.h"

namespace pg
{
    ObjUpvalue* VM::captureUpvalue(Value* local)
    {
        ObjUpvalue* prevUpvalue = nullptr;
        ObjUpvalue* upvalue = openUpvalues;

        while (upvalue != nullptr and upvalue->location > local)
        {
            prevUpvalue = upvalue;
            upvalue = upvalue->next;
        }

        if (upvalue != nullptr and upvalue->location == local)
        {
            return upvalue; // Existing upvalue found
        }

        auto upValueValue = createUpvalue(local);  // Already tracked in createUpvalue

        ObjUpvalue* newUpvalue = asUpvalue(upValueValue);
        newUpvalue->next = upvalue;

        if (prevUpvalue == nullptr)
        {
            openUpvalues = newUpvalue;
        }
        else
        {
            prevUpvalue->next = newUpvalue;
        }

        return newUpvalue;
    }

    void VM::closeUpvalues(Value* last)
    {
        while (openUpvalues != nullptr and openUpvalues->location >= last)
        {
            ObjUpvalue* upvalue = openUpvalues;
            upvalue->closed = retainValue(*upvalue->location);  // Retain! Upvalue owns it now
            upvalue->location = &upvalue->closed;
            openUpvalues = upvalue->next;
        }
    }

    bool VM::isLenNative(const NativeFn& function)
    {
        using Plain = Value (*)(VM*, int, Value*);
        const Plain* plain = function.target<Plain>();

        return plain != nullptr and *plain == &AlgorithmModule::nativeLen;
    }

    bool VM::isPushNative(const NativeFn& function)
    {
        using Plain = Value (*)(VM*, int, Value*);
        const Plain* plain = function.target<Plain>();

        return plain != nullptr and *plain == &AlgorithmModule::nativePush;
    }

    bool VM::callValue(const Value& callee, int argCount)
    {
        if (IS_CLOSURE(callee))
        {
            return call(asClosure(callee), argCount);
        }
        else if (IS_NAT_FUNC(callee))
        {
            auto* native = asNativeFunc(callee);
            Value result = native->function(this, argCount, stack.data() + stack.size() - argCount);

            // Remove arguments from the stack
            for (int i = 0; i < argCount + 1; i++)
            {
                auto v = pop();
                releaseAndDelete(v);
            }

            push(result);
            return true;
        }
        else if (IS_CLASS(callee))
        {
            Klass* klass = asClass(callee);
            auto instanceValue = createInstance(klass);  // Already tracked in createInstance

            releaseAndDelete(stack[stack.size() - argCount - 1]);
            stack[stack.size() - argCount - 1] = instanceValue;

            // Call initializer if it exists
            // The initializer the class keeps (Klass::setMethod), where it was looked up by name
            if (klass->hasInitializer)
            {
                return callBound(asClosure(klass->initializer), argCount);
            }
            else if (argCount != 0)
            {
                arityError(0, argCount);

                return false;
            }

            return true;
        }
        else if (IS_BOUND_METHOD(callee))
        {
            ObjBoundMethod* boundMethod = asBoundMethod(callee);

            // Save the method closure before we delete the bound method
            Closure* method = boundMethod->method;

            // Retain the receiver since we're about to release the bound method
            Value receiver = retainValue(boundMethod->receiver);

            // Release the bound method since we're replacing it
            releaseAndDelete(stack[stack.size() - argCount - 1]);

            // Replace with the receiver
            stack[stack.size() - argCount - 1] = receiver;

            return callBound(method, argCount);
        }

        runtimeError("Can only call functions and classes");

        return false;
    }

    namespace
    {
        // Where a frame called from a native resumes: the loop running it stops, the result on the stack
        const DecodedInstruction* op_native_call_done(VM* vm, const DecodedInstruction&)
        {
            vm->vm_return(InterpretResult::OK);
            return nullptr;
        }

        const DecodedInstruction nativeCallDone = [] { DecodedInstruction instr{}; instr.decodedHandler = op_native_call_done; return instr; }();
    }

    Value VM::callFromNative(const Value& callee, int argCount, const Value* args)
    {
        const size_t base = stack.size();
        const int framesBefore = frameCount;
        const DecodedInstruction* const resumeBefore = pendingCallResume;

        push(retainValue(callee));

        for (int i = 0; i < argCount; ++i)
            push(retainValue(args[i]));

        pendingCallResume = &nativeCallDone;
        const bool called = callValue(callee, argCount);
        pendingCallResume = resumeBefore;

        if (not called)
        {
            while (stack.size() > base)
                releaseAndDelete(pop());

            throw std::runtime_error("the function given cannot be called with " + std::to_string(argCount) + " arguments");
        }

        // A native or a class without init gave its result at once
        if (frameCount != framesBefore and run() != InterpretResult::OK)
            throw ScriptError("the function given stopped on an error");

        return pop();
    }

    const DecodedInstruction* VM::completeDecodedFrameSwitch(int frameCountBefore, const DecodedInstruction* fallThrough)
    {
        // Native calls (and class constructors with no init) push no frame —
        // execution continues at the caller-supplied fall-through.
        if (frameCount == frameCountBefore)
            return fallThrough;

        // A new frame was pushed. Hand the dispatch loop the callee's first
        // decoded instruction. Every reachable function has a pre-decoded
        // chunk (interpret() and executeChunk() both pre-decode the whole
        // function tree).
        currentFrame = &frames[frameCount - 1];
        return currentFrame->closure->function->decodedChunk->instructions.data();
    }

    bool VM::callMethod(Klass* receiver, const std::string& methodName, int argCount)
    {
        auto it = receiver->methods.find(methodName);

        if (it == receiver->methods.end())
        {
            runtimeError((Strfy() << "Undefined method '" << methodName << "'." ).getData());

            return false;
        }

        Value methodValue = it->second;

        // Handle closures (script-defined methods)
        if (IS_CLOSURE(methodValue))
        {
            Closure* method = asClosure(methodValue);
            return callBound(method, argCount);
        }

        // Handle native functions (C++-defined methods)
        if (IS_NAT_FUNC(methodValue))
        {
            auto* native = asNativeFunc(methodValue);

            // For native methods, pass receiver as args[0], method arguments as args[1], args[2], etc.
            // Receiver is at stack[size - argCount - 1]
            // Increment argCount to include the receiver
            Value result = native->function(this, argCount + 1, stack.data() + stack.size() - argCount - 1);

            // Remove arguments and receiver from the stack
            for (int i = 0; i < argCount + 1; i++)
            {
                auto v = pop();
                releaseAndDelete(v);
            }

            push(result);
            return true;
        }

        runtimeError((Strfy() << "Method '" << methodName << "' is not a closure or native function." ).getData());
        return false;
    }

    void VM::arityError(int arity, int argCount)
    {
        runtimeError(arityMessage(arity, argCount));
    }

    bool VM::call(Closure* closure, int argCount)
    {
        if (argCount != closure->function->arity)
        {
            arityError(closure->function->arity, argCount);

            return false;
        }

        if (frameCount == FRAMES_MAX or stack.size() + FRAME_ROOM > IndexableStack::capacity)
        {
            runtimeError("Stack overflow");

            return false;
        }

        CallFrame *frame = &frames[frameCount++];

        frame->closure = closure;
        frame->ip = closure->function->chunk.code.data();
        frame->slots = stack.data() + stack.size() - argCount;

        // For regular function calls, the stack layout is:
        // [...caller...] [function] [arg1] [arg2] ...
        // slots points to arg1, and the function is at slots-1
        // When returning, we want to truncate to the function's position (remove function + args + locals)
        frame->stackBase = frame->slots - 1;

        // The frame-pushing decoded handler stored its call-site resume
        // pointer in pendingCallResume. Capture it for op_return_decoded.
        frame->callerResume = pendingCallResume;

        return true;
    }

    bool VM::callBound(Closure* closure, int argCount)
    {
        if (argCount != closure->function->arity)
        {
            arityError(closure->function->arity, argCount);

            return false;
        }

        if (frameCount == FRAMES_MAX or stack.size() + FRAME_ROOM > IndexableStack::capacity)
        {
            runtimeError("Stack overflow");

            return false;
        }

        CallFrame *frame = &frames[frameCount++];

        frame->closure = closure;
        frame->ip = closure->function->chunk.code.data();
        frame->slots = stack.data() + stack.size() - argCount - 1;

        // For bound method calls, the stack layout is:
        // [...caller...] [receiver] ...
        // slots points to receiver
        // When returning, we want to truncate to the receiver's position (remove receiver + args + locals)
        frame->stackBase = frame->slots;

        // The frame-pushing decoded handler stored its call-site resume
        // pointer in pendingCallResume. Capture it for op_return_decoded.
        frame->callerResume = pendingCallResume;

        return true;
    }

    void VM::deleteValue(Value value)
    {
        // Perform type-specific deletion
        if (IS_LONG_STRING(value))
        {
            // Out of the intern map when it is the string interned there: only the constants are
            // (createString), so a string made while running passes by without a look
            std::string* str = asStringPtr(value);

            if (CountedPool<std::string>::headerOf(str).interned)
            {
                auto it = pools.internedStrings.find(*str);

                if (it != pools.internedStrings.end() and it->second == str)
                    pools.internedStrings.erase(it);
            }

            pools.stringPool.release(str);
        }
        else if (IS_SMALL_STRING(value))
        {
            // Small strings are inline - no deletion needed
            return;
        }
        else if (IS_FUNC(value))
        {
            // The functions it makes, one reference a constant naming them (~CParser, the bytecode
            // reader): they go with it, unless a closure still holds one
            std::vector<Value> made;

            for (const Value& constant : asFunction(value)->chunk.constants)
                if (IS_FUNC(constant))
                    made.push_back(constant);

            forgetKeptConsts(asFunction(value));
            pools.functionPool.release(asFunction(value));

            for (const Value& function : made)
                if (pools.releaseConstant(function))
                    deleteValue(function);
        }
        else if (IS_CLOSURE(value))
        {
            // The reference to its function it took when it was made (createClosure)
            const Value function = makeFunctionValue(asClosure(value)->function);

            pools.closurePool.release(asClosure(value));

            if (pools.releaseConstant(function))
                deleteValue(function);
        }
        else if (IS_UPVALUE(value))
        {
            pools.upvaluePool.release(asUpvalue(value));
        }
        else if (IS_NAT_FUNC(value))
        {
            pools.nativeFuncPool.release(asNativeFunc(value));
        }
        else if (IS_CLASS(value))
        {
            auto *klass = asClass(value);

            for (auto& pair : klass->methods)
            {
                releaseAndDelete(pair.second);
            }

            pools.classPool.release(asClass(value));
        }
        else if (IS_INSTANCE(value))
        {
            for (auto& field : asInstance(value)->allFieldValues())
            {
                releaseAndDelete(field);
            }

            asInstance(value)->forEachIntValue([this](Value& v) { releaseAndDelete(v); });

            pools.instancePool.release(asInstance(value));
        }
        else if (IS_BOUND_METHOD(value))
        {
            auto *boundMethod = asBoundMethod(value);

            // The reference to its receiver it took when it was made (bindMethod)
            const Value receiver = boundMethod->receiver;

            pools.boundMethodPool.release(boundMethod);

            releaseAndDelete(receiver);
        }
        else if (IS_VECTOR(value))
        {
            auto *vector = asVector(value);

            // Release all elements in the vector
            for (auto& element : vector->fields)
            {
                releaseAndDelete(element);
            }

            pools.vectorPool.release(vector);
        }
    }

    // Requests dispatch-loop exit: records the result. The calling handler
    // must `return nullptr` so the `while (instr)` loop terminates and
    // runDecoded returns exit_result. No longjmp — nested runDecoded calls
    // (natives re-entering the VM) each exit their own loop cleanly.
    void VM::vm_return(InterpretResult result)
    {
        exit_result = result;
    }

    void VM::register_operation(uint8_t opcode, OpDecodedHandler decodedHandler, uint8_t flags)
    {
        operations[opcode] = OpCodeInfo(decodedHandler, flags);
    }

    void VM::register_builtin_operations()
    {
        // Control flow (default flags: 0 - no batching, has control flow)
        register_operation(static_cast<uint8_t>(OpCode::OP_Return), op_return_decoded, 0);
        // Pure & batchable: Constants
        register_operation(static_cast<uint8_t>(OpCode::OP_Constant), op_constant_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_LongConstant), op_long_constant_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_Short_Int), op_short_int_decoded, OpCodeInfo::PURE_BATCH);

        // Pure & batchable: Arithmetic
        register_operation(static_cast<uint8_t>(OpCode::OP_Add), op_add_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_Subtract), op_subtract_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_Multiply), op_multiply_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_Divide), op_divide_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_Modulo), op_modulo_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_Negate), op_negate_decoded, OpCodeInfo::PURE_BATCH);

        // Pure & batchable: Optimized arithmetic
        register_operation(static_cast<uint8_t>(OpCode::OP_AddLL), op_add_ll_decoded, OpCodeInfo::PURE_BATCH | OpCodeInfo::LOCAL_ONLY);
        register_operation(static_cast<uint8_t>(OpCode::OP_SubtractLL), op_subtract_ll_decoded, OpCodeInfo::PURE_BATCH | OpCodeInfo::LOCAL_ONLY);
        register_operation(static_cast<uint8_t>(OpCode::OP_SubtractLC), op_subtract_lc_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_SubtractCL), op_subtract_cl_decoded, OpCodeInfo::PURE_BATCH);
        // Peephole fusions emitted by ComparisonLocalIndexingPass / SetLocalPopFusionPass
        register_operation(static_cast<uint8_t>(OpCode::OP_LessEqualLL), op_less_equal_ll_decoded, OpCodeInfo::PURE_BATCH | OpCodeInfo::LOCAL_ONLY);
        register_operation(static_cast<uint8_t>(OpCode::OP_LessLL), op_less_ll_decoded, OpCodeInfo::PURE_BATCH | OpCodeInfo::LOCAL_ONLY);
        register_operation(static_cast<uint8_t>(OpCode::OP_Set_Local_Pop), op_set_local_pop_decoded, OpCodeInfo::PURE_BATCH | OpCodeInfo::LOCAL_ONLY);

        // Pure & batchable: Comparisons
        register_operation(static_cast<uint8_t>(OpCode::OP_Equal), op_equal_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_NotEqual), op_not_equal_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_Greater), op_greater_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_GreaterEqual), op_greater_equal_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_Less), op_less_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_LessEqual), op_less_equal_decoded, OpCodeInfo::PURE_BATCH);

        // Pure & batchable: Boolean ops
        register_operation(static_cast<uint8_t>(OpCode::OP_True), op_true_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_False), op_false_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_None), op_none_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_Not), op_not_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_And), op_and_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_Or), op_or_decoded, OpCodeInfo::PURE_BATCH);

        // Pure & batchable: Stack ops
        register_operation(static_cast<uint8_t>(OpCode::OP_Pop), op_pop_decoded, OpCodeInfo::PURE_BATCH);
        register_operation(static_cast<uint8_t>(OpCode::OP_PopN), op_pop_n_decoded, OpCodeInfo::PURE_BATCH);

        // Pure & batchable: Locals
        register_operation(static_cast<uint8_t>(OpCode::OP_Get_Local), op_get_local_decoded, OpCodeInfo::PURE_BATCH | OpCodeInfo::LOCAL_ONLY);
        register_operation(static_cast<uint8_t>(OpCode::OP_Set_Local), op_set_local_decoded, OpCodeInfo::BATCHABLE | OpCodeInfo::LOCAL_ONLY);

        // Global variables (default: no flags)
        register_operation(static_cast<uint8_t>(OpCode::OP_Get_Global), op_get_global_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Define_Global), op_define_global_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Global_Missing), op_global_missing_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Set_Global), op_set_global_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Define_Global_Non_Popping), op_define_global_non_popping_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Define_Constant_Global), op_define_constant_global_decoded);
        register_operation(static_cast<uint8_t>(OpCode::OP_Get_Constant_Global), op_get_constant_global_decoded, 0);
        // (the slot is resolved at decode for both: the same handler)
        register_operation(static_cast<uint8_t>(OpCode::OP_Get_Long_Constant_Global), op_get_constant_global_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Set_Constant_Global), op_set_constant_global_decoded, 0);

        // Control flow (default: no flags)
        register_operation(static_cast<uint8_t>(OpCode::OP_Jump), op_jump_decoded);
        register_operation(static_cast<uint8_t>(OpCode::OP_Long_Jump), op_jump_decoded);
        register_operation(static_cast<uint8_t>(OpCode::OP_Loop), op_loop_decoded);
        register_operation(static_cast<uint8_t>(OpCode::OP_Long_Loop), op_loop_decoded);
        register_operation(static_cast<uint8_t>(OpCode::OP_Jump_If_False), op_jump_if_false_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Jump_If_False_Popping), op_jump_if_false_popping_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Long_Jump_If_False), op_long_jump_if_false_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Long_Jump_If_False_Popping), op_long_jump_if_false_popping_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Jump_If_True_Popping), op_jump_if_true_popping_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Long_Jump_If_True_Popping), op_long_jump_if_true_popping_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Call), op_call_decoded, 0);

        // Function operations (default: no flags)
        register_operation(static_cast<uint8_t>(OpCode::OP_Invoke), op_invoke_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Closure), op_closure_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Get_Upvalue), op_get_upvalue_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Set_Upvalue), op_set_upvalue_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Close_Upvalue), op_close_upvalue_decoded, 0);

        // Class operations (default: no flags)
        register_operation(static_cast<uint8_t>(OpCode::OP_Class), op_class_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Get_Property), op_get_property_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Set_Property), op_set_property_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Method), op_method_decoded, 0);

        // Increment/decrement operations (default: no flags)
        register_operation(static_cast<uint8_t>(OpCode::OP_Post_Incr_Global), op_post_incr_global_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Incr_Global), op_incr_global_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Post_Decr_Global), op_post_decr_global_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Decr_Global), op_decr_global_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Post_Incr_Local), op_post_incr_local_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Incr_Local), op_incr_local_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Post_Decr_Local), op_post_decr_local_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Decr_Local), op_decr_local_decoded, 0);

        // Debug operations (default: no flags)
        register_operation(static_cast<uint8_t>(OpCode::OP_Debug_Print), op_debug_print_decoded, 0);

        // Table and vector operations
        register_operation(static_cast<uint8_t>(OpCode::OP_Build_Table), op_build_table_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Build_Vector), op_build_vector_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Extend_Vector), op_extend_vector_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Extend_Table), op_extend_table_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Get_Index), op_get_index_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Peek), op_peek_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Drop_Under), op_drop_under_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_List_Push), op_list_push_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Convert), op_convert_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Check_Distinct), op_check_distinct_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Native_Or_Closure), op_native_or_closure_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Set_Index), op_set_index_decoded, 0);

        // Iterator operations
        register_operation(static_cast<uint8_t>(OpCode::OP_Get_Iterator), op_get_iterator_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Iterator_Next), op_iterator_next_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Table_Size), op_table_size_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Table_At), op_table_at_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Has_Iter), op_has_iter_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Has_Next), op_has_next_decoded, 0);

        // Module operations
        register_operation(static_cast<uint8_t>(OpCode::OP_Import), op_import_decoded, 0);


        // Register-based operations
        register_operation(static_cast<uint8_t>(OpCode::OP_Load_Constant_R), op_load_constant_r_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Move_R), op_move_r_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Add_RRR), op_add_rrr_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Less_RR), op_less_rr_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Incr_R), op_incr_r_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Less_RRR), op_less_rrr_decoded, 0);
        register_operation(static_cast<uint8_t>(OpCode::OP_Jump_If_False_R), op_jump_if_false_r_decoded, 0);
    }

    void VM::initialize_builtin_classes()
    {
        // Create the built-in Table class
        Value tableClass = createClass("__Table");
        defineGlobal("__Table", retainValue(tableClass));

        // Class of the proxies that give scripts direct access to the C++ components
        ComponentProxy::registerWithVM(this);

        // A list's methods under names of their own, which no import is needed for and no script
        // defines: ListMethodsPass turns `v.push(x)` into `__push(v, x)` when nothing else can be called
        for (const auto& builtin : AlgorithmModule::listMethodBuiltins())
            defineNative(builtin.name, builtin.function, builtin.specs);

        // Where OP_List_Push finds what a `v.push(x)` statement calls
        listPushSlot = globalSlot("__push");
    }

    Value VM::createString(const ElementType& element)
    {
        // Convert ElementType to string for lookup (assuming ElementType has toString() or similar)
        std::string stringContent = element.toString();

        return createString(stringContent);
    }

    Value VM::createString(const std::string& stringContent)
    {
        // Small string optimization: inline strings with 5 or fewer characters
        if (stringContent.length() <= 5)
        {
            return makeSmallStringValue(stringContent.data(), static_cast<uint8_t>(stringContent.length()));
        }

        // Once the VM runs (its constants frozen), a string is made as it is: interning it hashed its
        // text twice, made and freed, for every concatenation. Equal texts still compare equal
        // (sameLongString), and a table keys by text
        if (pools.frozen)
        {
            std::string* ptr = pools.stringPool.allocate(stringContent);

            return trackNewValue(makeStringValue(ptr));
        }

        // A constant: one of each text (the table literal cache knows a key by its value)
        auto it = pools.internedStrings.find(stringContent);
        if (it != pools.internedStrings.end())
        {
            // String already exists, reuse it
            return retainValue(makeStringValue(it->second));
        }

        // String doesn't exist, create new one
        std::string* ptr = pools.stringPool.allocate(stringContent);
        Value val = makeStringValue(ptr);

        // Add to intern map for future reuse
        pools.internedStrings[stringContent] = ptr;
        CountedPool<std::string>::headerOf(ptr).interned = 1;

        return trackNewValue(val);
    }

    // A string made while running takes the text's buffer as it is (a concatenation's result, made
    // once): the others are made as from a copy
    Value VM::createString(std::string&& stringContent)
    {
        if (stringContent.length() <= 5 or not pools.frozen)
            return createString(static_cast<const std::string&>(stringContent));

        std::string* ptr = pools.stringPool.allocate(std::move(stringContent));

        return trackNewValue(makeStringValue(ptr));
    }

    Value VM::createClosure(ObjFunction* function)
    {
        // A closure holds its function: a global may name it after the script that compiled it ended
        // (~CParser) or was cleaned up (cleanupFunction)
        pools.retainConstant(makeFunctionValue(function));

        auto* ptr = pools.closurePool.allocate(function);
        Value val = makeClosureValue(ptr);
        return trackNewValue(val);
    }

    Value VM::createFunction()
    {
        auto* ptr = pools.functionPool.allocate();
        Value val = makeFunctionValue(ptr);
        return trackNewValue(val);
    }

    Value VM::createUpvalue(Value* slot)
    {
        auto* ptr = pools.upvaluePool.allocate(slot);
        Value val = makeUpvalueValue(ptr);
        return trackNewValue(val);
    }

    Value VM::createClass(const std::string& name)
    {
        auto* ptr = pools.classPool.allocate(name);
        Value val = makeClassValue(ptr);
        return trackNewValue(val);
    }

    Value VM::createInstance(Klass* klass)
    {
        ObjInstance* ptr = pools.instancePool.allocate(klass);
        ptr->useShapes(&shapeTree);

        // Room for as many fields as its class's instances have reached (no more than 64, a big
        // table does not make every table big), or 8 while none has a field yet
        constexpr uint32_t firstReserve = 8;
        constexpr uint32_t maxReserve = 64;
        ptr->reserveFields(klass->fieldsReached == 0 ? firstReserve : std::min(klass->fieldsReached, maxReserve));
        Value val = makeInstanceValue(ptr);
        return trackNewValue(val);
    }

    Value VM::createBoundMethod(const Value& receiver, Closure* method)
    {
        auto* ptr = pools.boundMethodPool.allocate(receiver, method);
        Value val = makeBoundMethodValue(ptr);
        return trackNewValue(val);
    }

    Value VM::createVector()
    {
        auto* ptr = pools.vectorPool.allocate();
        Value val = makeVectorValue(ptr);
        return trackNewValue(val);
    }

    Value VM::createTable()
    {
        const Value tableClassVal = tableClassValue();
        Klass* tableClass = IS_CLASS(tableClassVal) ? asClass(tableClassVal) : nullptr;

        if (tableClass == nullptr)
            throw std::runtime_error("Table class not found in VM globals");

        return createInstance(tableClass);
    }

    Value VM::elementToValue(const ElementType& element)
    {
        if (element.isBool())
            return makeBoolValue(element.get<bool>());
        else if (element.type == UnionType::INT)
        {
            int intVal = element.get<int>();
            return makeIntValue(static_cast<int64_t>(intVal));
        }
        else if (element.type == UnionType::FLOAT)
        {
            float floatVal = element.get<float>();
            return makeDoubleValue(static_cast<double>(floatVal));
        }
        else if (element.type == UnionType::DOUBLE)
        {
            double doubleVal = element.get<double>();
            return makeDoubleValue(doubleVal);
        }
        else
        {
            // Strings and complex types go to string pool
            return createString(element);
        }
    }

    ElementType VM::valueToElement(const Value& value)
    {
        if (IS_BOOL(value))
            return ElementType(AS_BOOL(value));
        else if (IS_INT(value))
            return ElementType(static_cast<int>(AS_INT(value)));
        else if (IS_DOUBLE(value))
            return ElementType(AS_DOUBLE(value));
        else if (IS_SMALL_STRING(value))
            return ElementType(AS_SMALL_STRING(value));
        else if (IS_INTERNED_STRING(value))
        {
            // Materialize interned string from current chunk's constantStrings
            if (!currentFrame || !currentFrame->closure || !currentFrame->closure->function)
            {
                throw std::runtime_error("Cannot convert interned string to ElementType: no active execution frame");
            }
            uint32_t index = AS_INTERNED_STRING_INDEX(value);
            const auto& constantStrings = currentFrame->closure->function->chunk.constantStrings;
            if (index >= constantStrings.size())
            {
                throw std::runtime_error("Interned string index " + std::to_string(index) +
                                       " out of bounds (size: " + std::to_string(constantStrings.size()) + ")");
            }
            return ElementType(constantStrings[index]);
        }
        else if (IS_LONG_STRING(value))
            return *asStringPtr(value);
        else if (IS_NONE(value))
            throw std::runtime_error("Cannot convert a none value to ElementType");
        else
            throw std::runtime_error("Cannot convert Value to ElementType - unsupported type");
    }

    Value VM::copyValue(const Value& value)
    {
        // Primitives and doubles can be copied directly (no heap allocation)
        if (IS_INT(value) || IS_BOOL(value) || IS_DOUBLE(value))
            return value;

        // For heap objects with reference counting, just retain and return
        // (we use reference counting, not deep copying)
        if (requiresRefCount(value))
        {
            return retainValue(value);
        }

        return value;
    }

    int VM::getValueAsInt(const Value& value)
    {
        if (IS_INT(value))
            return static_cast<int>(AS_INT(value));
        else if (IS_DOUBLE(value))
            return static_cast<int>(AS_DOUBLE(value));
        else if (IS_BOOL(value))
            return AS_BOOL(value) ? 1 : 0;

        throw std::runtime_error("Value is not an integer");
    }

}