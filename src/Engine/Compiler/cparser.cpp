#include "stdafx.h"

#include "cparser.h"
#include "ast/ast_compiler.h"

#include <unordered_map>

#include "compiler.h"
#include "vm.h"

#include "Interpreter/lexer.h"
#include "logger.h"
#include "chunk_serializer.h"
#include "module_cache.h"

namespace pg
{
    void intNumber(CParser& parser, bool)
    {
        int n = 0;

        try
        {
            n = std::stoi(parser.previousToken.text);
        }
        catch (const std::out_of_range&)
        {
            parser.error("Integer literal " + parser.previousToken.text + " is past 32 bits, use toInt on a string");
        }

        parser.writeConstant(n);
    }

    void floatNumber(CParser& parser, bool)
    {
        auto n = std::stod(parser.previousToken.text);
        parser.writeConstant(n);
    }

    void strLiterral(CParser& parser, bool)
    {
        auto str = parser.previousToken.text;
        parser.writeConstant(str);
    }

    void litteral(CParser& parser, bool)
    {
        switch (parser.previousToken.type)
        {
            case TokenType::KEYTRUE:
                parser.writeByte(OpCode::OP_True);
                break;
            case TokenType::KEYFALSE:
                parser.writeByte(OpCode::OP_False);
                break;
            case TokenType::KEYNONE:
                parser.writeByte(OpCode::OP_None);
                break;
            default:
                return; // Unreachable
        }
    }

    void grouping(CParser& parser, bool)
    {
        parser.expression();
        parser.consume("Expect ')' after expression.", TokenType::PCLOSE);
    }

    void anonymousFunction(CParser& parser, bool)
    {
        // Parse an anonymous function expression
        // Syntax: fun(params) { body }
        parser.parseFunction(FunctionType::TYPE_FUNCTION);
    }

    void unary(CParser& parser, bool)
    {
        Token operatorToken = parser.previousToken;

        parser.parsePrecedence(Precedence::UNARY);
        // parser.expression(chunk);

        auto& chunk = Compiler::current->getCurrentChunk();

        // Negate should be applied to the value on top of the stack hence we do it after parsing the expression
        switch (operatorToken.type)
        {
            // We print the line of the token in case of an error (instead of the line of the expression)
            case TokenType::MINUS:
                chunk.addCode(OpCode::OP_Negate, operatorToken.line);
                break;
            case TokenType::NOT:
                chunk.addCode(OpCode::OP_Not, operatorToken.line);
                break;
            default:
                return; // Unreachable
        }
    }

    void binary(CParser& parser, bool)
    {
        Token operatorToken = parser.previousToken;
        Precedence precedence = static_cast<Precedence>(static_cast<int>(parser.getRule(operatorToken.type).precedence) + 1);
        parser.parsePrecedence(precedence);

        switch (operatorToken.type)
        {
            case TokenType::PLUS:
                parser.writeByte(OpCode::OP_Add);
                break;
            case TokenType::MINUS:
                parser.writeByte(OpCode::OP_Subtract);
                break;
            case TokenType::STAR:
                parser.writeByte(OpCode::OP_Multiply);
                break;
            case TokenType::SLASH:
                parser.writeByte(OpCode::OP_Divide);
                break;
            case TokenType::MOD:
                parser.writeByte(OpCode::OP_Modulo);
                break;
            case TokenType::LOGICAND:
                parser.writeByte(OpCode::OP_And);
                break;
            case TokenType::LOGICOR:
                parser.writeByte(OpCode::OP_Or);
                break;
            case TokenType::EQUALEQUAL:
                parser.writeByte(OpCode::OP_Equal);
                break;
            case TokenType::NOTEQUAL:
                parser.writeByte(OpCode::OP_NotEqual);
                break;
            case TokenType::INF:
                parser.writeByte(OpCode::OP_Less);
                break;
            case TokenType::INFEQUAL:
                parser.writeByte(OpCode::OP_LessEqual);
                break;
            case TokenType::SUP:
                parser.writeByte(OpCode::OP_Greater);
                break;
            case TokenType::SUPEQUAL:
                parser.writeByte(OpCode::OP_GreaterEqual);
                break;
            default:
                return; // Unreachable
        }
    }

    void variable(CParser& parser, bool canAssign)
    {
        auto varName = parser.previousToken.text;
        Token varToken = parser.previousToken;
        int arg = Compiler::current->resolveLocal(varToken);

        OpCode setOp, getOp;

        if (arg != -1)
        {
            setOp = OpCode::OP_Set_Local;
            getOp = OpCode::OP_Get_Local;
        }
        else if ((arg = Compiler::current->resolveUpvalue(varToken)) != -1)
        {
            setOp = OpCode::OP_Set_Upvalue;
            getOp = OpCode::OP_Get_Upvalue;
        }
        else
        {
            // Global variable - use constant pool
            if (canAssign and parser.match(TokenType::EQUAL))
            {
                parser.expression();
                parser.writeConstant(varName);
                parser.writeByte(OpCode::OP_Set_Global);
            }
            else if (canAssign and parser.match(TokenType::PLUSEQUAL))
            {
                // var += expr => var = var + expr
                parser.writeConstant(varName);
                parser.writeByte(OpCode::OP_Get_Global);  // Get current value
                parser.expression();                       // Evaluate right side
                parser.writeByte(OpCode::OP_Add);          // Add them
                parser.writeConstant(varName);
                parser.writeByte(OpCode::OP_Set_Global);  // Store result
            }
            else if (canAssign and parser.match(TokenType::MINUSEQUAL))
            {
                // var -= expr => var = var - expr
                parser.writeConstant(varName);
                parser.writeByte(OpCode::OP_Get_Global);  // Get current value
                parser.expression();                       // Evaluate right side
                parser.writeByte(OpCode::OP_Subtract);     // Subtract
                parser.writeConstant(varName);
                parser.writeByte(OpCode::OP_Set_Global);  // Store result
            }
            else if (parser.match(TokenType::INCREMENT))
            {
                // Postfix increment: var++
                parser.writeConstant(varName);
                parser.writeByte(OpCode::OP_Get_Global);
                parser.writeConstant(varName);
                parser.writeByte(OpCode::OP_Post_Incr_Global);
            }
            else if (parser.match(TokenType::DECREMENT))
            {
                // Postfix decrement: var--
                parser.writeConstant(varName);
                parser.writeByte(OpCode::OP_Get_Global);
                parser.writeConstant(varName);
                parser.writeByte(OpCode::OP_Post_Decr_Global);
            }
            else
            {
                parser.writeConstant(varName);
                parser.writeByte(OpCode::OP_Get_Global);
            }

            return;
        }

        // Local variable - use immediate operand
        if (canAssign and parser.match(TokenType::EQUAL))
        {
            parser.expression();
            parser.writeByte(setOp);
            parser.writeByte(static_cast<uint8_t>(arg));
        }
        else if (canAssign and parser.match(TokenType::PLUSEQUAL))
        {
            // var += expr => var = var + expr
            parser.writeByte(getOp);
            parser.writeByte(static_cast<uint8_t>(arg));  // Get current value
            parser.expression();                           // Evaluate right side
            parser.writeByte(OpCode::OP_Add);              // Add them
            parser.writeByte(setOp);
            parser.writeByte(static_cast<uint8_t>(arg));  // Store result
        }
        else if (canAssign and parser.match(TokenType::MINUSEQUAL))
        {
            // var -= expr => var = var - expr
            parser.writeByte(getOp);
            parser.writeByte(static_cast<uint8_t>(arg));  // Get current value
            parser.expression();                           // Evaluate right side
            parser.writeByte(OpCode::OP_Subtract);         // Subtract
            parser.writeByte(setOp);
            parser.writeByte(static_cast<uint8_t>(arg));  // Store result
        }
        else if (parser.match(TokenType::INCREMENT))
        {
            // Postfix increment: var++
            if (getOp == OpCode::OP_Get_Upvalue)
            {
                parser.writeUpvaluePostfix(static_cast<uint8_t>(arg), true);
                return;
            }

            parser.writeByte(getOp);
            parser.writeByte(static_cast<uint8_t>(arg));
            parser.writeConstant(ElementType(arg));
            parser.writeByte(OpCode::OP_Post_Incr_Local);
        }
        else if (parser.match(TokenType::DECREMENT))
        {
            // Postfix decrement: var--
            if (getOp == OpCode::OP_Get_Upvalue)
            {
                parser.writeUpvaluePostfix(static_cast<uint8_t>(arg), false);
                return;
            }

            parser.writeByte(getOp);
            parser.writeByte(static_cast<uint8_t>(arg));
            parser.writeConstant(ElementType(arg));
            parser.writeByte(OpCode::OP_Post_Decr_Local);
        }
        else
        {
            parser.writeByte(getOp);
            parser.writeByte(static_cast<uint8_t>(arg));
        }
    }

    void CParser::writeUpvaluePostfix(uint8_t upvalue, bool increment)
    {
        // The old value stays on the stack, under what the upvalue is given. The post-increment ops
        // take a slot of the frame, which an upvalue is not. A subtraction both ways: unlike an
        // addition it stops on what is no number, as they do
        writeByte(OpCode::OP_Get_Upvalue);
        writeByte(upvalue);
        writeByte(OpCode::OP_Get_Upvalue);
        writeByte(upvalue);
        writeConstant(ElementType(increment ? -1 : 1));
        writeByte(OpCode::OP_Subtract);
        writeByte(OpCode::OP_Set_Upvalue);
        writeByte(upvalue);
        writeByte(OpCode::OP_Pop);
    }

    void andOp(CParser& parser, bool)
    {
        // For 'and': if the left operand is false, short-circuit to false
        // If left operand is true, evaluate right operand
        int endJump = parser.emitJump(OpCode::OP_Long_Jump_If_False);

        parser.writeByte(OpCode::OP_Pop);
        parser.parsePrecedence(Precedence::AND);

        parser.patchJump(endJump);
    }

    void orOp(CParser& parser, bool)
    {
        // For 'or': if the left operand is false, jump to evaluate right operand
        // If left operand is true, short-circuit to true
        int elseJump = parser.emitJump(OpCode::OP_Long_Jump_If_False);
        int endJump = parser.emitJump(OpCode::OP_Long_Jump);

        parser.patchJump(elseJump);
        parser.writeByte(OpCode::OP_Pop);

        parser.parsePrecedence(Precedence::OR);
        parser.patchJump(endJump);
    }

    void decrementOp(CParser& parser, bool)
    {
        Token operatorToken = parser.previousToken;

        // Check if next token is a variable (expression/identifier)
        if (parser.check(TokenType::EXPRESSION))
        {
            // Prefix decrement: --var
            parser.advance(); // consume the identifier
            Token varToken = parser.previousToken;
            auto varName = varToken.text;

            OpCode incrOp;
            ElementType identifier;
            int arg = Compiler::current->resolveLocal(varToken);

            if (arg != -1)
            {
                // Local variable
                incrOp = OpCode::OP_Decr_Local;
                identifier = ElementType(arg);
            }
            else
            {
                // Global variable
                incrOp = OpCode::OP_Decr_Global;
                identifier = ElementType(varName);
            }

            // Prefix decrement: --var (modify variable, return new value)
            parser.writeConstant(identifier);
            parser.writeByte(incrOp);
        }
        else
        {
            // Parse the operand at unary precedence (for literals like --5)
            parser.parsePrecedence(Precedence::UNARY);

            auto& chunk = Compiler::current->getCurrentChunk();

            // Treat DECREMENT as double unary minus (--5 becomes -(-5) = 5)
            chunk.addCode(OpCode::OP_Negate, operatorToken.line);
            chunk.addCode(OpCode::OP_Negate, operatorToken.line);
        }
    }

    void incrementOp(CParser& parser, bool)
    {
        Token operatorToken = parser.previousToken;

        // Check if next token is a variable (expression/identifier)
        if (parser.check(TokenType::EXPRESSION))
        {
            // Prefix increment: ++var
            parser.advance(); // consume the identifier
            Token varToken = parser.previousToken;
            auto varName = varToken.text;

            OpCode incrOp;
            ElementType identifier;
            int arg = Compiler::current->resolveLocal(varToken);

            if (arg != -1)
            {
                // Local variable
                incrOp = OpCode::OP_Incr_Local;
                identifier = ElementType(arg);
            }
            else
            {
                // Global variable
                incrOp = OpCode::OP_Incr_Global;
                identifier = ElementType(varName);
            }

            parser.writeConstant(identifier); // Push identifier [id]
            parser.writeByte(incrOp);         // IncrementIt
        }
        else
        {
            // Parse the operand at unary precedence (for literals like ++5)
            parser.parsePrecedence(Precedence::UNARY);

            // For literals, ++5 doesn't make much sense, but we can treat it as +(+5) = 5
            // This is a no-op for numbers
        }
    }

    void postfixIncrementOp(CParser& parser, bool)
    {
        // For postfix increment: var++ (return old value, modify variable)
        // Stack currently has [old_value] from the variable access
        // We need to: return old_value, but also increment the variable

        // Strategy: Examine the last bytecode instruction to determine variable type
        // Local vars: OP_Get_Local <slot_byte>
        // Global vars: OP_Constant <name_idx>, OP_Get_Global

        auto& chunk = Compiler::current->getCurrentChunk();

        if (chunk.code.size() < 2)
        {
            parser.errorAt(parser.previousToken, "No variable found for postfix increment");
            return;
        }

        // Check the last instruction (last byte in the code)
        OpCode lastOp = static_cast<OpCode>(chunk.code.back());

        OpCode incrOp;
        ElementType identifier;

        if (lastOp == OpCode::OP_Get_Local)
        {
            // Local variable - the slot number is the second-to-last byte
            uint8_t slot = chunk.code[chunk.code.size() - 2];
            incrOp = OpCode::OP_Post_Incr_Local;
            identifier = ElementType(static_cast<int>(slot));
        }
        else if (lastOp == OpCode::OP_Get_Global)
        {
            // Global variable - the name is in the last constant
            if (chunk.constants.empty())
            {
                parser.errorAt(parser.previousToken, "No constant found for global variable");
                return;
            }
            ElementType lastConstant = parser.vm->valueToElement(chunk.constants.back());
            incrOp = OpCode::OP_Post_Incr_Global;
            identifier = lastConstant;
        }
        else
        {
            parser.errorAt(parser.previousToken, "Postfix increment must follow a variable access");
            return;
        }

        parser.writeConstant(identifier);      // [old_value, id]
        parser.writeByte(incrOp);
    }

    void postfixDecrementOp(CParser& parser, bool)
    {
        // For postfix decrement: var-- (return old value, modify variable)
        // Stack currently has [old_value] from the variable access
        // We need to: return old_value, but also decrement the variable

        auto& chunk = Compiler::current->getCurrentChunk();

        if (chunk.code.size() < 2)
        {
            parser.errorAt(parser.previousToken, "No variable found for postfix decrement");
            return;
        }

        // Check the last instruction (last byte in the code)
        OpCode lastOp = static_cast<OpCode>(chunk.code.back());

        OpCode decrOp;
        ElementType identifier;

        if (lastOp == OpCode::OP_Get_Local)
        {
            // Local variable - the slot number is the second-to-last byte
            uint8_t slot = chunk.code[chunk.code.size() - 2];
            decrOp = OpCode::OP_Post_Decr_Local;
            identifier = ElementType(static_cast<int>(slot));
        }
        else if (lastOp == OpCode::OP_Get_Global)
        {
            // Global variable - the name is in the last constant
            if (chunk.constants.empty())
            {
                parser.errorAt(parser.previousToken, "No constant found for global variable");
                return;
            }
            ElementType lastConstant = parser.vm->valueToElement(chunk.constants.back());
            decrOp = OpCode::OP_Post_Decr_Global;
            identifier = lastConstant;
        }
        else
        {
            parser.errorAt(parser.previousToken, "Postfix decrement must follow a variable access");
            return;
        }

        parser.writeConstant(identifier);
        parser.writeByte(decrOp);
    }

    uint8_t argumentList(CParser& parser)
    {
        uint8_t argCount = 0;

        if (not parser.check(TokenType::PCLOSE))
        {
            do
            {
                if (argCount == 255)
                {
                    parser.errorAt(parser.previousToken, "Can't have more than 255 arguments.");
                }

                parser.skipEOL();
                parser.expression();
                argCount++;
            } while (parser.match(TokenType::COMMA));
        }

        parser.consume("Expect ')' after arguments.", TokenType::PCLOSE);

        return argCount;
    }

    void call(CParser& parser, bool)
    {
        auto argCount = argumentList(parser);

        parser.emitBytes(OpCode::OP_Call, argCount);
    }

    void dot(CParser& parser, bool canAssign)
    {
        parser.consume("Expect property name after '.'.", TokenType::EXPRESSION);

        auto propertyName = parser.previousToken.text;

        // Add to current chunk's constantStrings
        auto& chunk = Compiler::current->getCurrentChunk();
        size_t stringIndex = 0;
        bool found = false;
        for (size_t i = 0; i < chunk.constantStrings.size(); i++)
        {
            if (chunk.constantStrings[i] == propertyName)
            {
                stringIndex = i;
                found = true;
                break;
            }
        }

        if (not found)
        {
            if (chunk.constantStrings.size() > kMaxLongOperand)
            {
                parser.errorAt(parser.previousToken, "Too many constant strings in chunk.");
                return;
            }

            stringIndex = chunk.constantStrings.size();
            chunk.constantStrings.push_back(propertyName);
        }

        if (canAssign and parser.match(TokenType::EQUAL))
        {
            parser.expression();
            parser.writeIndexed(OpCode::OP_Set_Property, OpCode::OP_Long_Set_Property, stringIndex);
        }
        else if (parser.match(TokenType::PENTER))
        {
            // Method call - use interned string index
            auto argCount = argumentList(parser);
            parser.writeIndexed(OpCode::OP_Invoke, OpCode::OP_Long_Invoke, stringIndex);
            parser.writeByte(argCount);
        }
        else
        {
            parser.writeIndexed(OpCode::OP_Get_Property, OpCode::OP_Long_Get_Property, stringIndex);
        }
        // TODO: Add support for obj.prop += expr and obj.prop += expr
        // This requires either a DUP opcode or re-evaluating the left side
    }

    void this_(CParser& parser, bool)
    {
        if (Compiler::current->currentClass == nullptr)
        {
            parser.errorAt(parser.previousToken, "Can't use 'this' outside of a class.");
            return;
        }

        variable(parser, false);
    }

    // An explicit table key: an integer when it is written as one (`{1: x}` is `t[1]`, not
    // `t["1"]`), else its text
    static void writeTableKey(CParser& parser, const Token& key)
    {
        if (key.type == TokenType::NUMBER)
        {
            try
            {
                parser.writeConstant(std::stoi(key.text));
                return;
            }
            catch (const std::exception&)
            {
                parser.error("Integer key " + key.text + " is past 32 bits");
                return;
            }
        }

        parser.writeConstant(key.text);
    }

    void createTable(CParser& parser, bool)
    {
        size_t autoIndex = 0;

        bool buildTable = false;

        // Past 255 entries the literal is built 255 at a time (CParser::writeLiteralBatch)
        size_t count = 0;
        bool built = false;

        if (not parser.check(TokenType::CCLOSE))
        {
            do
            {
                parser.skipEOL();

                if (parser.check(TokenType::CCLOSE)) break; // trailing comma

                Token first = parser.currentToken();
                parser.advance(); // now 'previousToken' == first

                if (parser.match(TokenType::DPOINT))
                {
                    // The literal is read once: its first batch already built as a list cannot become a table
                    if (built and not buildTable)
                    {
                        parser.errorAt(first, "A list cannot become a table here: the keys of a literal of more than 255 entries must start before its 256th entry.");
                        return;
                    }

                    // Parse the value expression normally
                    parser.expression(); // value
                    writeTableKey(parser, first);
                    buildTable = true;
                }
                else
                {
                    parser.parsePrecedenceFromPrev(Precedence::ASSIGNMENT);
                    parser.writeConstant(static_cast<int>(autoIndex)); // Implicit key
                }

                autoIndex++;
                count++;

                if (count == kLiteralBatch)
                {
                    parser.writeLiteralBatch(buildTable, built, count);
                    built = true;
                    count = 0;
                }

                parser.skipEOL();
            } while (parser.match(TokenType::COMMA));
        }

        parser.skipEOL();
        parser.consume("Expect ']' after table values.", TokenType::CCLOSE);

        if (count > 0 or not built)
            parser.writeLiteralBatch(buildTable, built, count);
    }

    void createTableBrace(CParser& parser, bool)
    {
        size_t autoIndex = 0;

        // Past 255 entries the literal is built 255 at a time (CParser::writeLiteralBatch)
        size_t count = 0;
        bool built = false;

        if (not parser.check(TokenType::BCLOSE))
        {
            do
            {
                parser.skipEOL();

                if (parser.check(TokenType::BCLOSE)) break; // trailing comma

                Token first = parser.currentToken();
                parser.advance(); // now 'previousToken' == first

                if (parser.match(TokenType::DPOINT))
                {
                    // Parse the value expression normally
                    parser.expression(); // value
                    writeTableKey(parser, first);
                }
                else
                {
                    parser.parsePrecedenceFromPrev(Precedence::ASSIGNMENT);
                    parser.writeConstant(static_cast<int>(autoIndex)); // Implicit key
                }

                autoIndex++;
                count++;

                if (count == kLiteralBatch)
                {
                    parser.writeLiteralBatch(true, built, count);
                    built = true;
                    count = 0;
                }

                parser.skipEOL();
            } while (parser.match(TokenType::COMMA));
        }

        parser.skipEOL();
        parser.consume("Expect '}' after table values.", TokenType::BCLOSE);

        if (count > 0 or not built)
            parser.writeLiteralBatch(true, built, count);
    }

    void indexTable(CParser& parser, bool canAssign)
    {
        parser.expression(); // Index expression
        parser.consume("Expect ']' after index expression.", TokenType::CCLOSE);

        if (canAssign and parser.match(TokenType::EQUAL))
        {
            parser.expression(); // Value to assign
            parser.writeByte(OpCode::OP_Set_Index);
        }
        else
        {
            parser.writeByte(OpCode::OP_Get_Index);
        }
    }

    std::unordered_map<TokenType, ParseRule> rules = {
        {TokenType::EQUAL,        {NULL,        NULL,       Precedence::NONE}},
        {TokenType::PLUS,         {NULL,        binary,     Precedence::TERM}},
        {TokenType::MINUS,        {unary,       binary,     Precedence::TERM}},
        {TokenType::STAR,         {NULL,        binary,     Precedence::FACTOR}},
        {TokenType::SLASH,        {NULL,        binary,     Precedence::FACTOR}},
        {TokenType::MOD,          {NULL,        binary,     Precedence::FACTOR}},
        {TokenType::POW,          {NULL,        NULL,       Precedence::NONE}},
        {TokenType::PENTER,       {grouping,    call,       Precedence::CALL}},
        {TokenType::PCLOSE,       {NULL,        NULL,       Precedence::NONE}},
        {TokenType::BENTER,       {createTableBrace, NULL,  Precedence::NONE}},
        {TokenType::BCLOSE,       {NULL,        NULL,       Precedence::NONE}},
        {TokenType::CENTER,       {createTable, indexTable, Precedence::CALL}},
        {TokenType::CCLOSE,       {NULL,        NULL,       Precedence::NONE}},
        {TokenType::SUP,          {NULL,        binary,     Precedence::COMPARISON}},
        {TokenType::INF,          {NULL,        binary,     Precedence::COMPARISON}},
        {TokenType::NOT,          {unary,       NULL,       Precedence::NONE}},
        {TokenType::QMARK,        {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TILDE,        {NULL,        NULL,       Precedence::NONE}},
        {TokenType::AMPER,        {NULL,        NULL,       Precedence::NONE}},
        {TokenType::COMMA,        {NULL,        NULL,       Precedence::NONE}},
        {TokenType::POINT,        {NULL,        dot,        Precedence::CALL}},
        {TokenType::SMARK,        {NULL,        NULL,       Precedence::NONE}},
        {TokenType::DMARK,        {NULL,        NULL,       Precedence::NONE}},
        {TokenType::BSLASH,       {NULL,        NULL,       Precedence::NONE}},
        {TokenType::SSLASH,       {NULL,        NULL,       Precedence::NONE}},
        {TokenType::HTAG,         {NULL,        NULL,       Precedence::NONE}},
        {TokenType::DPOINT,       {NULL,        NULL,       Precedence::NONE}},
        {TokenType::END,          {NULL,        NULL,       Precedence::NONE}},
        {TokenType::EOL,          {NULL,        NULL,       Precedence::NONE}},
        {TokenType::PLUSEQUAL,    {NULL,        NULL,       Precedence::NONE}},
        {TokenType::MINUSEQUAL,   {NULL,        NULL,       Precedence::NONE}},
        {TokenType::STAREQUAL,    {NULL,        NULL,       Precedence::NONE}},
        {TokenType::DIVIDEQUAL,   {NULL,        NULL,       Precedence::NONE}},
        {TokenType::MODEQUAL,     {NULL,        NULL,       Precedence::NONE}},
        {TokenType::SUPEQUAL,     {NULL,        binary,     Precedence::COMPARISON}},
        {TokenType::INFEQUAL,     {NULL,        binary,     Precedence::COMPARISON}},
        {TokenType::INCREMENT,    {incrementOp, NULL,       Precedence::NONE}},
        {TokenType::DECREMENT,    {decrementOp, NULL,       Precedence::NONE}},
        {TokenType::LOGICAND,     {NULL,        andOp,      Precedence::AND}},
        {TokenType::LOGICOR,      {NULL,        orOp,       Precedence::OR}},
        {TokenType::SHIFTLEFT,    {NULL,        NULL,       Precedence::NONE}},
        {TokenType::SHIFTRIGHT,   {NULL,        NULL,       Precedence::NONE}},
        {TokenType::EQUALEQUAL,   {NULL,        binary,     Precedence::EQUALITY}},
        {TokenType::NOTEQUAL,     {NULL,        binary,     Precedence::EQUALITY}},
        {TokenType::ARROW,        {NULL,        NULL,       Precedence::NONE}},
        {TokenType::SCOPE,        {NULL,        NULL,       Precedence::NONE}},
        {TokenType::ENDOFFILE,    {NULL,        NULL,       Precedence::NONE}},
        {TokenType::EXPRESSION,   {variable,    NULL,       Precedence::NONE}},
        {TokenType::STRING,       {strLiterral, NULL,       Precedence::NONE}},
        {TokenType::NUMBER,       {intNumber,   NULL,       Precedence::NONE}},
        {TokenType::FLOAT,        {floatNumber, NULL,       Precedence::NONE}},
        {TokenType::KEYTRUE,      {litteral,    NULL,       Precedence::NONE}},
        {TokenType::KEYFALSE,     {litteral,    NULL,       Precedence::NONE}},
        {TokenType::KEYNONE,      {litteral,    NULL,       Precedence::NONE}},
        {TokenType::NOOP,         {NULL,        NULL,       Precedence::NONE}},
        {TokenType::INVALID,      {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_CONST,    {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_CONSTEXPR, {NULL,       NULL,       Precedence::NONE}},
        {TokenType::TOK_INCLUDE,  {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_IF,       {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_ELSE,     {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_VAR,      {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_WHILE,    {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_FUN,      {anonymousFunction, NULL,       Precedence::NONE}},
        {TokenType::TOK_RETURN,   {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_CLASS,    {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_THIS,     {this_,       NULL,       Precedence::NONE}},
        {TokenType::TOK_FOR,      {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_IMPORT,   {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_FROM,     {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_AS,       {NULL,        NULL,       Precedence::NONE}},
        {TokenType::TOK_ERROR,    {NULL,        NULL,       Precedence::NONE}},
    };

    CParser::~CParser()
    {
        // A function another compiled function makes is held by that one's constant (deleteValue): the
        // compile's reference to it becomes the constant's, and one is taken for each further constant
        // naming it. The others (the script, a function no compiled one names) are let go now: one a
        // closure still holds (a global names it) outlives the script, the functions it makes with it
        std::unordered_map<Value, int> named;

        for (auto func : allocatedFunction)
            for (const Value& constant : vm->asFunction(func)->chunk.constants)
                if (IS_FUNC(constant))
                    ++named[constant];

        for (auto func : allocatedFunction)
        {
            const auto it = named.find(func);

            if (it == named.end())
            {
                if (vm->pools.releaseConstant(func))
                    vm->deleteValue(func);
            }
            else
            {
                for (int i = 1; i < it->second; ++i)
                    vm->pools.retainConstant(func);
            }
        }
    }

    void CParser::parsePrecedenceFromPrev(const Precedence& precedence)
    {
        ParseFn prefixRule = getRule(previousToken.type).prefix;

        if (prefixRule == NULL)
        {
            errorAt(previousToken, "Expect expression.");
            return;
        }

        bool canAssign = precedence <= Precedence::ASSIGNMENT;

        prefixRule(*this, canAssign);

        while (precedence <= getRule(currentToken().type).precedence)
        {
            advance();
            ParseFn infixRule = getRule(previousToken.type).infix;
            infixRule(*this, canAssign);
        }

        if (canAssign and match(TokenType::EQUAL))
        {
            errorAt(previousToken, "Invalid assignment target.");
        }
    }

    void CParser::parsePrecedence(const Precedence& precedence)
    {
        advance();

        parsePrecedenceFromPrev(precedence);
    }

    void CParser::declaration()
    {
        if (match(TokenType::TOK_VAR))
        {
            varDeclaration();
        }
        else if (match(TokenType::TOK_CONST))
        {
            constDeclaration();
        }
        else if (match(TokenType::TOK_CONSTEXPR))
        {
            errorAt(previousToken, "constexpr is proved on the AST: this front-end cannot compile it");
        }
        else if (match(TokenType::TOK_FUN))
        {
            funDeclaration();
        }
        else if (match(TokenType::TOK_CLASS))
        {
            classDeclaration();
        }
        else
        {
            statement();
        }

        skipEOL();

        if (panicMode)
            synchronize();
    }

    void CParser::varDeclaration()
    {
        consume("Expect variable name.", TokenType::EXPRESSION);

        Token varName = previousToken;

        if (Compiler::current->scopeDepth > 0)
        {
            declareVariable(varName);
        }

        if (match(TokenType::EQUAL))
        {
            expression();
        }
        else
        {
            writeConstant(ElementType()); // Default initialize to 0
        }

        consumeEnd("Expect end of variable declaration.");

        if (Compiler::current->scopeDepth > 0)
        {
            Compiler::current->markInitialized();
            return;
        }

        writeConstant(varName.text);  // Push variable name onto stack
        writeByte(OpCode::OP_Define_Global);
    }

    // `const name = value`: in a scope, a `var`. At the top of a script, the value is made on the
    // script's first run on this VM, over whatever stood in the global (a native, the host's);
    // later runs keep it (see VariableStatement::isConst)
    void CParser::constDeclaration()
    {
        if (Compiler::current->scopeDepth > 0)
        {
            varDeclaration();
            return;
        }

        consume("Expect constant name.", TokenType::EXPRESSION);

        Token varName = previousToken;

        writeConstant(varName.text);
        writeByte(OpCode::OP_Global_Missing);

        int keptJump = emitJump(OpCode::OP_Long_Jump_If_False);
        writeByte(OpCode::OP_Pop); // Pop the condition

        consume("Expect = and a value after a const name.", TokenType::EQUAL);
        expression();
        consumeEnd("Expect end of constant declaration.");

        writeConstant(varName.text);
        writeByte(OpCode::OP_Define_Global);

        int endJump = emitJump(OpCode::OP_Long_Jump);

        patchJump(keptJump);
        writeByte(OpCode::OP_Pop); // Pop the condition

        patchJump(endJump);
    }

    void CParser::funDeclaration()
    {
        consume("Expect variable name.", TokenType::EXPRESSION);

        Token varName = previousToken;

        if (Compiler::current->scopeDepth > 0)
        {
            declareVariable(varName);
        }

        Compiler::current->markInitialized();

        parseFunction(FunctionType::TYPE_FUNCTION);

        if (Compiler::current->scopeDepth == 0)
        {
            writeConstant(varName.text);  // Push variable name onto stack
            writeByte(OpCode::OP_Define_Global);
        }
    }

    void CParser::classDeclaration()
    {
        consume("Expect class name.", TokenType::EXPRESSION);
        Token className = previousToken;

        // Emit OP_Class with constant index as operand (not OP_Constant before it)
        auto value = vm->createString(className.text); // Ensure string is created in VM
        const size_t nameConstant = Compiler::current->getCurrentChunk().addConstantIndex(value);
        writeIndexed(OpCode::OP_Class, OpCode::OP_Long_Class, nameConstant);

        // Compiler::current->beginScope();

        if (Compiler::current->scopeDepth > 0)
        {
            declareVariable(className);
            Compiler::current->markInitialized();
        }
        else
        {
            // Define the class as a global variable
            writeConstant(className.text);  // Push variable name onto stack
            writeByte(OpCode::OP_Define_Global);
        }

        Compiler::ClassCompiler classCompiler;
        classCompiler.enclosing = Compiler::current->currentClass;

        Compiler::current->currentClass = &classCompiler;

        pushVariableInStack(className.text);

        skipEOL();
        consume("Expect '{' before class body.", TokenType::BENTER);
        skipEOL();

        while (not check(TokenType::BCLOSE) and not isAtEnd())
        {
            methodStatement();
            skipEOL();
        }

        skipEOL();
        consume("Expect '}' after class body.", TokenType::BCLOSE);

        writeByte(OpCode::OP_Pop);

        Compiler::current->currentClass = classCompiler.enclosing;
    }

    void CParser::statement()
    {
        if (match(TokenType::BENTER))
        {
            Compiler::current->beginScope();
            blockStatement();
            Compiler::current->endScope();
        }
        else if (match(TokenType::TOK_IF))
        {
            ifStatement();
        }
        else if (match(TokenType::TOK_WHILE))
        {
            whileStatement();
        }
        else if (match(TokenType::TOK_FOR))
        {
            forStatement();
        }
        else if (match(TokenType::TOK_DPRINT))
        {
            dprintStatement();
        }
        else if (match(TokenType::TOK_RETURN))
        {
            returnStatement();
        }
        else if (match(TokenType::TOK_BREAK))
        {
            breakStatement();
        }
        else if (match(TokenType::TOK_CONTINUE))
        {
            continueStatement();
        }
        else if (match(TokenType::TOK_IMPORT))
        {
            importStatement();
        }
        else
        {
            expressionStatement();
        }
    }

    void CParser::expressionStatement()
    {
        expression();
        consumeEnd("Expect end of expression.");
        writeByte(OpCode::OP_Pop);
    }

    void CParser::blockStatement()
    {
        while (not check(TokenType::BCLOSE) and not isAtEnd())
        {
            skipEOL();
            declaration();
        }

        consume("Expect '}' after block.", TokenType::BCLOSE);
    }

    void CParser::ifStatement()
    {
        skipEOL();
        consume("Expect '(' after 'if'.", TokenType::PENTER);
        skipEOL();

        expression();

        consume("Expect ')' after condition.", TokenType::PCLOSE);
        skipEOL();

        int thenJump = emitJump(OpCode::OP_Long_Jump_If_False);
        writeByte(OpCode::OP_Pop); // Pop the condition

        statement();

        int elseJump = emitJump(OpCode::OP_Long_Jump);

        patchJump(thenJump);
        writeByte(OpCode::OP_Pop); // Pop the condition

        skipEOL();
        if (match(TokenType::TOK_ELSE))
        {
            skipEOL();
            statement();
        }

        patchJump(elseJump);
    }

    void CParser::dprintStatement()
    {
        skipEOL();
        consume("Expect '(' after '__dprint'.", TokenType::PENTER);
        skipEOL();

        expression();

        consume("Expect ')' after expression.", TokenType::PCLOSE);
        consumeEnd("Expect ';' or newline after '__dprint' statement.");

        writeByte(OpCode::OP_Debug_Print);
    }

    void CParser::whileStatement()
    {
        int loopStart = static_cast<int>(Compiler::current->getCurrentChunk().code.size());

        // Push loop context for break/continue support
        Compiler::current->loopContexts.push_back({
            loopStart,
            std::vector<int>(),
            Compiler::current->scopeDepth
        });

        skipEOL();
        consume("Expect '(' after 'while'.", TokenType::PENTER);
        skipEOL();

        expression();

        consume("Expect ')' after condition.", TokenType::PCLOSE);
        skipEOL();

        int exitJump = emitJump(OpCode::OP_Long_Jump_If_False);
        writeByte(OpCode::OP_Pop); // Pop the condition

        statement();
        emitLoop(loopStart);

        patchJump(exitJump);
        writeByte(OpCode::OP_Pop); // Pop the condition

        // Patch all break jumps to exit the loop
        for (int offset : Compiler::current->loopContexts.back().breakJumps) {
            patchJump(offset);
        }

        // Pop loop context
        Compiler::current->loopContexts.pop_back();
    }

    void CParser::forStatement()
    {
        Compiler::current->beginScope();

        skipEOL();
        consume("Expect '(' after 'for'.", TokenType::PENTER);
        skipEOL();

        // Check for for-in loop: for (var key : table)
        if (match(TokenType::TOK_VAR))
        {
            // Get the variable name
            consume("Expect variable name after 'var'.", TokenType::EXPRESSION);
            Token varToken = previousToken;

            skipEOL();

            // Check if this is a for-in loop
            if (match(TokenType::DPOINT)) // : token
            {
                // This is a for-in loop: for (var key : table)
                skipEOL();

                // Parse the table expression
                expression();

                consume("Expect ')' after for-in expression.", TokenType::PCLOSE);
                skipEOL();

                // Stack: [table]
                emitForIn(varToken, [this]() { statement(); });

                // Pops __i, __size, __iter, __table
                Compiler::current->endScope();
                return;
            }
            else
            {
                // Regular for loop with initializer
                // var was already consumed, continue with variable declaration
                Compiler::current->addLocal(varToken);

                if (match(TokenType::EQUAL))
                {
                    expression();
                }
                else
                {
                    writeByte(OpCode::OP_False); // Default initialize to false
                }

                Compiler::current->markInitialized();
                consume("Expect ';' after variable declaration.", TokenType::END);
            }
        }
        else if (match(TokenType::END))
        {
            // No initializer
        }
        else
        {
            expressionStatement();
        }

        skipEOL();

        int loopStart = static_cast<int>(Compiler::current->getCurrentChunk().code.size());

        // Push loop context for break/continue support
        Compiler::current->loopContexts.push_back({
            loopStart,
            std::vector<int>(),
            Compiler::current->scopeDepth
        });

        // Condition
        int exitJump = -1;
        if (not match(TokenType::END))
        {
            expression();
            consume("Expect ';' after condition.", TokenType::END);

            exitJump = emitJump(OpCode::OP_Long_Jump_If_False);
            writeByte(OpCode::OP_Pop); // Pop the condition
        }

        skipEOL();

        // Increment
        if (not match(TokenType::PCLOSE))
        {
            int bodyJump = emitJump(OpCode::OP_Long_Jump);
            int incrementStart = static_cast<int>(Compiler::current->getCurrentChunk().code.size());

            expression();
            writeByte(OpCode::OP_Pop); // Pop the increment expression result

            consume("Expect ')' after for clauses.", TokenType::PCLOSE);

            emitLoop(loopStart);
            loopStart = incrementStart;

            // Update the loop context so continue jumps to the increment, not the condition
            Compiler::current->loopContexts.back().loopStart = incrementStart;

            patchJump(bodyJump);
        }

        skipEOL();

        // Body
        statement();
        emitLoop(loopStart);

        if (exitJump != -1)
        {
            patchJump(exitJump);
            writeByte(OpCode::OP_Pop); // Pop the condition
        }

        // Patch all break jumps to exit the loop
        for (int offset : Compiler::current->loopContexts.back().breakJumps) {
            patchJump(offset);
        }

        // Pop loop context
        Compiler::current->loopContexts.pop_back();

        Compiler::current->endScope();
    }

    void CParser::breakStatement()
    {
        consumeEnd("Expect end of line after 'break'.");

        // Validate we're inside a loop
        if (Compiler::current->loopContexts.empty())
        {
            errorAt(previousToken, "Cannot use 'break' outside of a loop.");
            return;
        }

        // Get the current loop context
        LoopContext& loop = Compiler::current->loopContexts.back();

        // Pop all locals that are deeper than the loop's scope
        // This ensures proper cleanup when breaking out of the loop
        for (int i = Compiler::current->localCount - 1;
             i >= 0 && Compiler::current->locals[i].depth > loop.scopeDepth;
             i--)
        {
            if (Compiler::current->locals[i].isCaptured)
            {
                writeByte(OpCode::OP_Close_Upvalue);
            }
            else
            {
                writeByte(OpCode::OP_Pop);
            }
        }

        // Emit jump with placeholder offset, record for later patching
        int jumpOffset = emitJump(OpCode::OP_Long_Jump);
        loop.breakJumps.push_back(jumpOffset);
    }

    void CParser::continueStatement()
    {
        consumeEnd("Expect end of line after 'continue'.");

        // Validate we're inside a loop
        if (Compiler::current->loopContexts.empty())
        {
            errorAt(previousToken, "Cannot use 'continue' outside of a loop.");
            return;
        }

        // Get the current loop context
        LoopContext& loop = Compiler::current->loopContexts.back();

        // Pop all locals that are deeper than the loop's scope
        // This ensures proper cleanup when continuing to the next iteration
        for (int i = Compiler::current->localCount - 1;
             i >= 0 && Compiler::current->locals[i].depth > loop.scopeDepth;
             i--)
        {
            if (Compiler::current->locals[i].isCaptured)
            {
                writeByte(OpCode::OP_Close_Upvalue);
            }
            else
            {
                writeByte(OpCode::OP_Pop);
            }
        }

        // Emit loop back to the start of the loop (where the condition is checked)
        emitLoop(loop.loopStart);
    }

    void CParser::returnStatement()
    {
        // Allow return from top-level scripts to exit early
        // This is useful for early-exit patterns in event handlers

        if (match(TokenType::EOL, TokenType::END) or check(TokenType::BCLOSE))
        {
            emitReturn();
        }
        else
        {
            if (Compiler::current->currentType == FunctionType::TYPE_INITIALIZER)
            {
                errorAt(previousToken, "Can't return a value from an initializer.");
                // emitReturn();
                // return;
            }

            // For top-level scripts, discard the return value and just exit
            if (Compiler::current->currentType == FunctionType::TYPE_SCRIPT)
            {
                expression();
                consumeEnd("Expect ';' or end of line after return value.");
                writeByte(OpCode::OP_Pop);  // Discard the return value
                emitReturn();
            }
            else
            {
                expression();
                consumeEnd("Expect ';' or end of line after return value.");
                writeByte(OpCode::OP_Return);
            }
        }
    }

    void CParser::importStatement()
    {
        // Get the module name

        auto moduleName = getModuleName();

        if (check(TokenType::TOK_AS))
        {
            error("`import ... as` needs the AST front-end");
            return;
        }

        if (not parseImportFile(moduleName))
        {
            // Try to import a native module if file import failed
            if (not vm->loadNativeModule(moduleName))
            {
                error("Failed to import module '" + moduleName + "': not found as file or native module");
            }
            else
            {
                // Track that this native module was imported (for bytecode caching)
                Compiler::current->getCurrentChunk().importedModules.push_back(moduleName);
            }
        }

        // Check for multiple imports: import "mod1", "mod2", "mod3"
        while (match(TokenType::COMMA))
        {
            skipEOL();

            moduleName = getModuleName();

            if (not parseImportFile(moduleName))
            {
                // Try to import a native module if file import failed
                if (not vm->loadNativeModule(moduleName))
                {
                    error("Failed to import module '" + moduleName + "': not found as file or native module");
                }
                else
                {
                    // Track that this native module was imported (for bytecode caching)
                    Compiler::current->getCurrentChunk().importedModules.push_back(moduleName);
                }
            }
        }

        consumeEnd("Expect ';' or end of line after import statement.");
    }

    void CParser::methodStatement()
    {
        consume("Expect method name.", TokenType::EXPRESSION);
        Token methodName = previousToken;

        FunctionType type = FunctionType::TYPE_METHOD;
        if (methodName.text == "init")
        {
            type = FunctionType::TYPE_INITIALIZER;
        }

        parseFunction(type);

        auto value = vm->createString(methodName.text); // Ensure string is created in VM
        const size_t constantIndex = Compiler::current->getCurrentChunk().addConstantIndex(value);
        writeIndexed(OpCode::OP_Method, OpCode::OP_Long_Method, constantIndex);
    }

    ParseRule& CParser::getRule(const TokenType& type) const
    {
        return rules[type];
    }

    // The native modules a module compiled from source imports, kept by its importer too: a .pgc
    // keeps the list of its top chunk only, and loading one replays that list before it runs
    static void keepNativeImports(const Chunk& module)
    {
        auto& imported = Compiler::current->getCurrentChunk().importedModules;

        for (const auto& native : module.importedModules)
        {
            if (std::find(imported.begin(), imported.end(), native) == imported.end())
                imported.push_back(native);
        }
    }

    bool CParser::parseImportFile(const std::string& moduleName)
    {
        // Extract the directory path from the current file being parsed
        std::string baseDir = "";
        if (not vm->currentFileName.empty())
        {
            size_t lastSlash = vm->currentFileName.find_last_of("/\\");
            if (lastSlash != std::string::npos)
            {
                baseDir = vm->currentFileName.substr(0, lastSlash + 1);
            }
        }

        // Add .pg extension if not present
        std::string fileName = moduleName;
        if (fileName.find(".pg") == std::string::npos)
        {
            fileName += ".pg";
        }

        // Prepend base directory to make path relative to current script file
        std::string fullPath = baseDir + fileName;

        // Determine the compiled file name based on what exists
        std::string compiledFileName;
        if (fullPath.find(".pgc") != std::string::npos)
        {
            compiledFileName = fullPath;
        }
        else if (UniversalFileAccessor::exists(fullPath + "c"))
        {
            compiledFileName = fullPath + "c";
        }
        else if (UniversalFileAccessor::exists(fullPath + ".pgc"))
        {
            compiledFileName = fullPath + ".pgc";
        }
        else
        {
            compiledFileName = fullPath.substr(0, fullPath.find_last_of(".")) + ".pgc";
        }

        if (fullPath.find(".pgc") != std::string::npos or UniversalFileAccessor::exists(fullPath + "c") or UniversalFileAccessor::exists(fullPath + ".pgc"))
        {
            // .pgc file exists - load from serialized bytecode
            try
            {
                // The modules compiled around it read bytecode: they are kept by no cache
                modulecache::readBytecode();

                std::cout << "Trying a compiled source" << std::endl;

                // Load the chunk from the .pgc file
                Chunk chunk;
                ChunkSerializer serializer;
                if (not serializer.deserializeFromFile(chunk, compiledFileName, vm))
                {
                    error("Failed to load compiled module '" + moduleName + "' from " + compiledFileName);
                    return true; // File exists but failed to deserialize - don't fallback to native module
                }

                std::cout << "Loaded compiled module '" + moduleName + "' from " << compiledFileName << std::endl;

                vm->modulesFromBytecode.emplace_back(moduleName, compiledFileName);

                // Wrap the deserialized chunk in a script function
                Value funcValue = vm->createFunction();
                ObjFunction* funcObj = vm->asFunction(funcValue);
                funcObj->chunk = chunk;
                funcObj->name = moduleName;
                funcObj->arity = 0;
                funcObj->upvalueCount = 0;
                funcObj->precompiled = true;

                allocatedFunction.push_back(funcValue);

                // The native modules the module was compiled against, for it and for whoever loads our bytecode
                for (const auto& nativeModule : chunk.importedModules)
                {
                    if (not vm->replayImport(nativeModule))
                    {
                        LOG_ERROR("CParser", "Compiled module '" << moduleName << "' needs the native module '" << nativeModule << "', which is not available");
                        continue;
                    }

                    auto& imported = Compiler::current->getCurrentChunk().importedModules;

                    if (std::find(imported.begin(), imported.end(), nativeModule) == imported.end())
                        imported.push_back(nativeModule);
                }

                // Emit bytecode to call the imported script immediately
                // This will execute it in the same VM and populate globals
                const size_t constant = Compiler::current->getCurrentChunk().addConstantIndex(funcValue);
                writeIndexed(OpCode::OP_Closure, OpCode::OP_Long_Closure, constant);

                // No upvalues for scripts - upvalue count is 0

                // Call the imported script with 0 arguments
                writeByte(OpCode::OP_Call);
                writeByte(0);  // 0 arguments

                // Pop the return value
                writeByte(OpCode::OP_Pop);
            }
            catch (const std::exception& e)
            {
                error("Failed to import compiled module '" + moduleName + "': " + std::string(e.what()));
                return true; // File exists but error during processing - don't fallback to native module
            }

            return true; // Successfully loaded .pgc file
        }

        // Check if .pg file exists
        if (not UniversalFileAccessor::exists(fullPath))
        {
            // No file: a native module, as long as no file of that name comes (modulecache)
            modulecache::foundNoFile(fullPath);

            // File doesn't exist - return false to allow fallback to native module
            return false;
        }

        // The functions compiled from here on are written in the module (ObjFunction::sourceFile)
        struct CompilingModule
        {
            VM* vm;
            std::string outer;
            CompilingModule(VM* vm, const std::string& path) : vm(vm), outer(vm->compilingModule) { vm->compilingModule = path; }
            ~CompilingModule() { vm->compilingModule = outer; }
        } compilingModule(vm, fullPath);

        // .pg file exists - load and compile the imported file during parsing
        try
        {
            // Read once: for the lexer, and to know the module again
            const std::string source = UniversalFileAccessor::openTextFile(fullPath).data;

            // With the AST front-end (the default), the module is compiled as a script is: to its
            // AST, through the AST passes, then emitted. An earlier script may have compiled it to
            // what this one would: it is then made from that (modulecache)
            if (vm->frontEnd == ScriptFrontEnd::Ast)
            {
                // A module the host transforms is made for it alone: not taken from the cache, nor kept in it
                Value importedFunction = vm->astModuleTransform ? 0x0 : modulecache::find(vm, fullPath, moduleName, source);

                if (importedFunction != 0x0)
                    allocatedFunction.push_back(importedFunction);
                else
                {
                    Lexer lexer;

                    if (not source.empty())
                        lexer.readFromText(source);

                    auto importTokens = lexer.getTokens();

                    AstCompiler importer(vm);
                    modulecache::Compiled module;

                    modulecache::begin(fullPath, source, importTokens);

                    if (vm->astModuleTransform)
                        modulecache::readBytecode();

                    try
                    {
                        Value compiled = importer.compile(importTokens);

                        if (importer.hasError())
                            compiled = 0x0;

                        module = modulecache::end(vm, compiled, importer.allocatedFunctions(), moduleName);
                    }
                    catch (...)
                    {
                        modulecache::end(vm, 0x0, {}, moduleName);
                        throw;
                    }

                    if (module.function == 0x0)
                    {
                        error("Error compiling imported module '" + moduleName + "'.");
                        return true; // File exists but compilation error - don't fallback to native module
                    }

                    if (module.remade)
                    {
                        // Made again from its bytecode: the importer frees what it compiled
                        allocatedFunction.push_back(module.function);
                    }
                    else
                    {
                        // The compiled functions are the module: ours to keep, as the Pratt path below hands over its own
                        for (auto func : importer.allocatedFunctions())
                        {
                            allocatedFunction.push_back(func);
                        }

                        importer.allocatedFunctions().clear();
                    }

                    importedFunction = module.function;
                }

                keepNativeImports(vm->asFunction(importedFunction)->chunk);

                // Emit bytecode to call the imported script immediately (as below)
                const size_t constant = Compiler::current->getCurrentChunk().addConstantIndex(importedFunction);
                writeIndexed(OpCode::OP_Closure, OpCode::OP_Long_Closure, constant);
                writeByte(OpCode::OP_Call);
                writeByte(0);
                writeByte(OpCode::OP_Pop);

                return true;
            }

            Lexer lexer;

            if (not source.empty())
                lexer.readFromText(source);

            auto importTokens = lexer.getTokens();

            // Create a nested compiler for the imported module
            Compiler importCompiler(vm);
            importCompiler.initCompiler(FunctionType::TYPE_SCRIPT);
            importCompiler.parser.parse(importTokens);
            importCompiler.parser.setCompiler(&importCompiler);

            // Parse all declarations in the imported file
            while (not importCompiler.parser.isAtEnd() and not importCompiler.parser.hasError())
            {
                importCompiler.parser.skipEOL();
                importCompiler.parser.declaration();
            }

            if (importCompiler.parser.hasError())
            {
                error("Error compiling imported module '" + moduleName + "'.");
                return true; // File exists but compilation error - don't fallback to native module
            }

            auto importedFunction = importCompiler.endCompiler();
            allocatedFunction.push_back(importedFunction);

            // Transfer ownership of all functions from imported parser to prevent premature release
            for (auto func : importCompiler.parser.allocatedFunction)
            {
                allocatedFunction.push_back(func);
            }

            importCompiler.parser.allocatedFunction.clear();

            keepNativeImports(vm->asFunction(importedFunction)->chunk);

            // Emit bytecode to call the imported script immediately
            // This will execute it in the same VM and populate globals
            const size_t constant = Compiler::current->getCurrentChunk().addConstantIndex(importedFunction);
            writeIndexed(OpCode::OP_Closure, OpCode::OP_Long_Closure, constant);

            // No upvalues for scripts - upvalue count is 0

            // Call the imported script with 0 arguments
            writeByte(OpCode::OP_Call);
            writeByte(0);  // 0 arguments

            // Pop the return value
            writeByte(OpCode::OP_Pop);

            return true; // Successfully compiled and loaded .pg file
        }
        catch (const std::exception& e)
        {
            // File exists but couldn't be read/processed
            error("Failed to import '" + moduleName + "': " + std::string(e.what()));
            return true; // File exists but error during processing - don't fallback to native module
        }
    }

    void CParser::parseFunction(const FunctionType& type)
    {
        Compiler compiler(vm);

        compiler.initCompiler(type, previousToken.text);
        compiler.beginScope();

        skipEOL();
        consume("Expect '(' after function name.", TokenType::PENTER);
        skipEOL();

        if (not check(TokenType::PCLOSE))
        {
            do
            {
                vm->asFunction(Compiler::current->currentFunction)->arity++;
                if (vm->asFunction(Compiler::current->currentFunction)->arity > 255)
                {
                    errorAt(previousToken, "Can't have more than 255 parameters.");
                }

                consume("Expect variable name.", TokenType::EXPRESSION);

                Token varName = previousToken;

                declareVariable(varName);

                Compiler::current->markInitialized();

            } while (match(TokenType::COMMA));
        }

        skipEOL();
        consume("Expect ')' after parameters.", TokenType::PCLOSE);
        skipEOL();
        consume("Expect '{' before function body.", TokenType::BENTER);
        skipEOL();

        blockStatement();

        auto function = compiler.endCompiler();

        allocatedFunction.push_back(function);

        const size_t constantIndex = Compiler::current->getCurrentChunk().addConstantIndex(function);
        writeIndexed(OpCode::OP_Closure, OpCode::OP_Long_Closure, constantIndex);

        for (int i = 0; i < vm->asFunction(function)->upvalueCount; i++)
        {
            writeByte(compiler.upvalues[i].isLocal ? 1 : 0);
            writeByte(compiler.upvalues[i].index);
        }
    }

    void CParser::declareVariable(const Token& name)
    {
        Compiler::current->addLocal(name);
    }

    void CParser::pushVariableInStack(const std::string& varName)
    {
        int arg = Compiler::current->findLocal(varName);

        OpCode getOp;

        if (arg != -1)
        {
            getOp = OpCode::OP_Get_Local;
        }
        else if ((arg = Compiler::current->findUpvalue(varName)) != -1)
        {
            getOp = OpCode::OP_Get_Upvalue;
        }
        else
        {
            // Global variable - use constant pool
            writeConstant(varName);
            writeByte(OpCode::OP_Get_Global);

            return;
        }

        writeByte(getOp);
        writeByte(static_cast<uint8_t>(arg));
    }

    int CParser::emitJump(const OpCode& instruction)
    {
        writeByte(instruction);
        writeByte(0xff);
        writeByte(0xff);
        writeByte(0xff);
        writeByte(0xff);

        return static_cast<int>(Compiler::current->getCurrentChunk().code.size() - 4);
    }

    void CParser::patchJump(int offset)
    {
        // -1 to adjust for the bytecode for the jump offset itself
        size_t jump = Compiler::current->getCurrentChunk().code.size() - offset - 4;

        if (jump > 0xFFFFFFFF)
        {
            errorAt(previousToken, "Too much code to jump over.");
        }

        Compiler::current->getCurrentChunk().code[offset]     = (jump >> 24) & 0xFF;
        Compiler::current->getCurrentChunk().code[offset + 1] = (jump >> 16) & 0xFF;
        Compiler::current->getCurrentChunk().code[offset + 2] = (jump >> 8) & 0xFF;
        Compiler::current->getCurrentChunk().code[offset + 3] = jump & 0xFF;
    }

    void CParser::emitLoop(int offset)
    {
        writeByte(OpCode::OP_Long_Loop);

        size_t jump = Compiler::current->getCurrentChunk().code.size() - offset + 4;

        if (jump > 0xFFFFFFFF)
        {
            errorAt(previousToken, "Loop body too large.");
        }

        writeByte((jump >> 24) & 0xFF);
        writeByte((jump >> 16) & 0xFF);
        writeByte((jump >> 8) & 0xFF);
        writeByte(jump & 0xFF);
    }

    // for (var key : iterable) body, the iterable on the stack:
    // {
    //     var __table = iterable;
    //     if (__table has a __iter method) __table = __table.__iter();
    //     var __iter = __table has a __next method;
    //     var __size = __iter ? 0 : __table.size();
    //     var __i = 0;
    //     loop:  (continue comes back here)
    //         if (__iter) { __i = __table.__next(); if (__i == none) break; key = __i; }
    //         else        { if (__i >= __size) break; key = __table.at(__i); __i++; }
    //         body;
    // }
    // A jump if false leaves its test on the stack: each place it lands pops it first
    void CParser::emitForIn(const Token& varName, const std::function<void()>& compileBody)
    {
        auto& compiler = *Compiler::current;
        const int line = varName.line;

        auto addHiddenLocal = [&](const char* name) {
            compiler.addLocal(Token(TokenType::EXPRESSION, name, line, 0));
            compiler.markInitialized();
            return static_cast<uint8_t>(compiler.localCount - 1);
        };

        auto internName = [&](const std::string& name) -> size_t {
            auto& strings = compiler.getCurrentChunk().constantStrings;

            for (size_t i = 0; i < strings.size(); i++)
                if (strings[i] == name)
                    return i;

            if (strings.size() > kMaxLongOperand)
            {
                errorAt(varName, "Too many constant strings in chunk.");
                return 0;
            }

            strings.push_back(name);
            return strings.size() - 1;
        };

        auto getLocal = [&](uint8_t slot) {
            writeByte(OpCode::OP_Get_Local);
            writeByte(slot);
        };

        auto pushInt = [&](int64_t value) {
            compiler.getCurrentChunk().addConstant(makeIntValue(value), previousToken.line);
        };

        // Stack: [iterable]
        const uint8_t tableSlot = addHiddenLocal("__table");

        // An iterable is replaced by what its __iter() returns, once
        getLocal(tableSlot);
        writeByte(OpCode::OP_Has_Iter);
        int notIterable = emitJump(OpCode::OP_Long_Jump_If_False);
        writeByte(OpCode::OP_Pop);
        getLocal(tableSlot);
        writeIndexed(OpCode::OP_Invoke, OpCode::OP_Long_Invoke, internName("__iter"));
        writeByte(static_cast<uint8_t>(0));
        writeByte(OpCode::OP_Set_Local);
        writeByte(tableSlot);
        writeByte(OpCode::OP_Pop);
        int iterResolved = emitJump(OpCode::OP_Long_Jump);
        patchJump(notIterable);
        writeByte(OpCode::OP_Pop);
        patchJump(iterResolved);

        // Stack: [__table]
        getLocal(tableSlot);
        writeByte(OpCode::OP_Has_Next);
        const uint8_t iterSlot = addHiddenLocal("__iter");

        // Stack: [__table, __iter]
        getLocal(iterSlot);
        int sizeOfTable = emitJump(OpCode::OP_Long_Jump_If_False);
        writeByte(OpCode::OP_Pop);
        pushInt(0);
        int sizeKnown = emitJump(OpCode::OP_Long_Jump);
        patchJump(sizeOfTable);
        writeByte(OpCode::OP_Pop);
        getLocal(tableSlot);
        writeByte(OpCode::OP_Table_Size);
        patchJump(sizeKnown);
        const uint8_t sizeSlot = addHiddenLocal("__size");

        pushInt(0);
        const uint8_t counterSlot = addHiddenLocal("__i");

        // Stack: [__table, __iter, __size, __i]
        int loopStart = static_cast<int>(compiler.getCurrentChunk().code.size());

        compiler.loopContexts.push_back({
            loopStart,
            std::vector<int>(),
            compiler.scopeDepth
        });

        getLocal(iterSlot);
        int counterStep = emitJump(OpCode::OP_Long_Jump_If_False);
        writeByte(OpCode::OP_Pop);

        // An iterator: __i = __table.__next(), none ends the loop
        getLocal(tableSlot);
        writeIndexed(OpCode::OP_Invoke, OpCode::OP_Long_Invoke, internName("__next"));
        writeByte(static_cast<uint8_t>(0));
        writeByte(OpCode::OP_Set_Local);
        writeByte(counterSlot);
        writeByte(OpCode::OP_Pop);
        getLocal(counterSlot);
        writeByte(OpCode::OP_None);
        writeByte(OpCode::OP_Equal);
        int gotValue = emitJump(OpCode::OP_Long_Jump_If_False);
        writeByte(OpCode::OP_Pop);
        int iteratorDone = emitJump(OpCode::OP_Long_Jump);
        patchJump(gotValue);
        writeByte(OpCode::OP_Pop);
        getLocal(counterSlot);
        int iteratorBody = emitJump(OpCode::OP_Long_Jump);

        // A list or a table: key = __table.at(__i), then __i++
        patchJump(counterStep);
        writeByte(OpCode::OP_Pop);
        getLocal(counterSlot);
        getLocal(sizeSlot);
        writeByte(OpCode::OP_Less);
        int counterDone = emitJump(OpCode::OP_Long_Jump_If_False);
        writeByte(OpCode::OP_Pop);
        getLocal(tableSlot);
        getLocal(counterSlot);
        writeByte(OpCode::OP_Table_At);
        getLocal(counterSlot);
        pushInt(1);
        writeByte(OpCode::OP_Add);
        writeByte(OpCode::OP_Set_Local);
        writeByte(counterSlot);
        writeByte(OpCode::OP_Pop);

        // Stack: [__table, __iter, __size, __i, key]
        patchJump(iteratorBody);
        compiler.beginScope();
        compiler.addLocal(varName);
        compiler.markInitialized();

        compileBody();

        compiler.endScope();
        emitLoop(loopStart);

        patchJump(counterDone);
        writeByte(OpCode::OP_Pop);
        patchJump(iteratorDone);

        for (int offset : compiler.loopContexts.back().breakJumps)
            patchJump(offset);

        compiler.loopContexts.pop_back();
    }

    void CParser::emitReturn()
    {
        if (Compiler::current->currentType == FunctionType::TYPE_INITIALIZER)
        {
            // Load "this" for initializer return
            writeByte(OpCode::OP_Get_Local);
            writeByte(0);
        }
        else
        {
            // A function that returns nothing returns none
            writeByte(OpCode::OP_None);
        }

        writeByte(OpCode::OP_Return);
    }

    void CParser::writeConstant(const ElementType& constant)
    {
        // String literals are added as heap strings (not interned strings)
        // Only property names/method names should be interned, not regular string constants
        // This allows string values to be freely passed between chunks (upvalues, function args, etc.)
        Compiler::current->getCurrentChunk().addConstant(vm->elementToValue(constant), previousToken.line);
    }

    void CParser::writeByte(const OpCode& byte)
    {
        Compiler::current->getCurrentChunk().addCode(byte, previousToken.line);
    }

    void CParser::writeByte(uint8_t byte)
    {
        Compiler::current->getCurrentChunk().addCode(byte, previousToken.line);
    }

    void CParser::writeLiteralBatch(bool table, bool built, size_t count)
    {
        if (table)
            writeByte(built ? OpCode::OP_Extend_Table : OpCode::OP_Build_Table);
        else
            writeByte(built ? OpCode::OP_Extend_Vector : OpCode::OP_Build_Vector);

        writeByte(static_cast<uint8_t>(count));
    }

    void CParser::writeIndexed(OpCode shortOp, OpCode longOp, size_t index)
    {
        if (index <= 255)
        {
            writeByte(shortOp);
            writeByte(static_cast<uint8_t>(index));
            return;
        }

        writeByte(longOp);
        writeByte(static_cast<uint8_t>((index >> 16) & 0xFF));
        writeByte(static_cast<uint8_t>((index >> 8) & 0xFF));
        writeByte(static_cast<uint8_t>(index & 0xFF));
    }

    void CParser::synchronize()
    {
        panicMode = false;

        while (not isAtEnd())
        {
            if (previousToken.type == TokenType::END or previousToken.type == TokenType::EOL)
                return;

            switch (currentToken().type)
            {
                case TokenType::TOK_CLASS:
                case TokenType::TOK_FUN:
                case TokenType::TOK_VAR:
                case TokenType::TOK_CONST:
                case TokenType::TOK_CONSTEXPR:
                case TokenType::TOK_FOR:
                case TokenType::TOK_IF:
                case TokenType::TOK_WHILE:
                case TokenType::TOK_RETURN:
                    return;
                    break;

                default:
                    break;
            }

            advance();
        }
    }

    void CParser::errorAt(const Token& token, const std::string& message)
    {
        if (panicMode)
            return;

        panicMode = true;

        LOG_SCRIPT_ERROR("CParser", "Syntax Error: " << message << " at line " << token.line << ", column " << token.column << ", in file: " << vm->currentFileName << ".");

        hadError = true;
    }
}