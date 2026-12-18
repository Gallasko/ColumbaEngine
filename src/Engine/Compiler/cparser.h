#pragma once

#include "Interpreter/token.h"

#include <queue>
#include <functional>

#include "object.h"

#include "chunk.h"

namespace pg
{
    struct Compiler;

    enum class Precedence : uint8_t
    {
        NONE = 0,
        ASSIGNMENT = 1,  // =
        OR = 2,          // or
        AND = 3,         // and
        EQUALITY = 4,    // == !=
        COMPARISON = 5,  // < > <= >=
        TERM = 6,        // + -
        FACTOR = 7,      // * /
        UNARY = 8,       // ! -
        POSTFIX = 9,     // ++ --
        CALL = 10,       // . ()
        PRIMARY = 11
    };

    typedef void (*ParseFn)(struct CParser&, bool);

    struct ParseRule
    {
        ParseFn prefix;
        ParseFn infix;
        Precedence precedence;
    };

    struct VM;

    struct CParser
    {
        VM *vm;

        CParser(VM *vm) : vm(vm) {}
        ~CParser();

        void parse(std::queue<Token> tokenList) { tokens = tokenList; }

        void parsePrecedenceFromPrev(const Precedence& precedence);
        void parsePrecedence(const Precedence& precedence);

        void advance()
        {
            previousToken = currentToken();

            if (tokens.empty())
                return;

            tokens.pop();
        }

        inline const TokenType& peek() const
        {
            if (tokens.empty())
            {
                static const TokenType eofType = TokenType::ENDOFFILE;
                return eofType;
            }
            return tokens.front().type;
        }

        inline bool isAtEnd() const { return tokens.empty() || peek() == TokenType::ENDOFFILE; }

        inline bool checkType(const TokenType& token) const
        {
            if (isAtEnd()) return false;

            return peek() == token;
        }

        constexpr bool check() const { return false; }

        bool check(const TokenType& token) const { return checkType(token); }

        template <class... TT>
        bool check(const TokenType& token, const TT&... tokens)
        {
            if (checkType(token))
                return true;

            return check(tokens...);
        }

        template <class... TT>
        bool match(const TT&... tokens)
        {
            if (check(tokens...))
            {
                advance();
                return true;
            }

            return false;
        }

        void skipEOL()
        {
            while (match(TokenType::EOL));
        }

        Token currentToken() const
        {
            if (tokens.empty())
                return Token(TokenType::TOK_ERROR, "", 0, 0);

            return tokens.front();
        }

        template <class... TT>
        void consume(const std::string& sErrMsg, const TT&... tokens)
        {
            if (check(tokens...))
            {
                advance();
                return;
            }

            errorAt(currentToken(), sErrMsg);
        }

        // A statement ends with ; or an end of line, or at the } closing its block (left for the block to take)
        void consumeEnd(const std::string& sErrMsg)
        {
            if (check(TokenType::BCLOSE))
                return;

            consume(sErrMsg, TokenType::END, TokenType::EOL);
        }

        void expression()
        {
            parsePrecedence(Precedence::ASSIGNMENT);
        }

        void declaration();
        void varDeclaration();
        void constDeclaration();
        void funDeclaration();
        void classDeclaration();

        void statement();
        void expressionStatement();
        void blockStatement();
        void ifStatement();
        void whileStatement();
        void forStatement();
        void dprintStatement();
        void returnStatement();
        void breakStatement();
        void continueStatement();
        void importStatement();
        void methodStatement();

        ParseRule& getRule(const TokenType& type) const;

        bool parseImportFile(const std::string& moduleName);
        void parseFunction(const FunctionType& type);
        void declareVariable(const Token& name);
        void pushVariableInStack(const std::string& varName);

        int emitJump(const OpCode& instruction);
        void patchJump(int offset);

        void emitLoop(int loopStart);
        void emitReturn();

        // The loop of a for-in, the iterable on the stack and the loop's scope begun; both front-ends
        // emit it. compileBody compiles the body, varName already declared and holding the value
        void emitForIn(const Token& varName, const std::function<void()>& compileBody);

        template <typename T, typename T2>
        void emitBytes(T byte1, T2 byte2)
        {
            writeByte(byte1);
            writeByte(byte2);
        }

        void writeConstant(const ElementType& constant);

        /** Emit `upvalue++` or `upvalue--`, the old value left on the stack */
        void writeUpvaluePostfix(uint8_t upvalue, bool increment);

        void writeByte(const OpCode& byte);
        void writeByte(uint8_t byte);

        // Writes `shortOp` and the index in one byte when it is 255 or less, else `longOp` and the index in three
        // bytes, high byte first. Operands that follow (an upvalue payload, an argument count) are written by the caller
        void writeIndexed(OpCode shortOp, OpCode longOp, size_t index);

        // Builds a literal's first `count` pairs (OP_Build_Table or OP_Build_Vector), or adds them to the literal
        // already `built` below them (OP_Extend_Table or OP_Extend_Vector). `count` is at most kLiteralBatch
        void writeLiteralBatch(bool table, bool built, size_t count);

        // Error handling
        void synchronize();

        bool hasError() const { return hadError; }

        void errorAt(const Token& token, const std::string& message);

        void error(const std::string& message) { errorAt(previousToken, message); }

        void reset()
        {
            hadError = false;
            panicMode = false;
            tokens = std::queue<Token>();
            previousToken = Token(TokenType::TOK_ERROR, "", 0, 0);
        }

        void setCompiler(Compiler* compiler) { this->compiler = compiler; }

        std::string getModuleName()
        {
            if (not check(TokenType::STRING))
            {
                error("Expect string literal after 'import'.");
                return "";
            }

            advance();
            Token moduleNameToken = previousToken;
            std::string moduleName = moduleNameToken.text;

            // Remove quotes from the module name
            if (moduleName.size() >= 2 && moduleName.front() == '"' && moduleName.back() == '"')
            {
                moduleName = moduleName.substr(1, moduleName.size() - 2);
            }

            return moduleName;
        }

        // Members
        std::vector<Value> allocatedFunction; // To keep track of allocated functions for cleanup

        Compiler* compiler = nullptr;

        bool hadError = false;
        bool panicMode = false;

        std::queue<Token> tokens;

        Token previousToken = Token(TokenType::TOK_ERROR, "", 0, 0);
    };
}