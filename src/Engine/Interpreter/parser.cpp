#include "stdafx.h"

#include "parser.h"

#include "logger.h"
#include "Compiler/script_errors.h"

namespace pg
{
    namespace
    {
        const char * DOM = "Parser";

        /**
         * Build the 'object.fn(args...)' call chain equivalent to a subscript
         * access, used as the desugared form of IndexGet ("at") and IndexSet
         * ("set") for the tree-walking interpreter.
         */
        ExprPtr makeIndexProtocolCall(ExprPtr object, const Token& bracket, const std::string& fnName, std::queue<ExprPtr> args)
        {
            ExprPtr getter = std::make_shared<Get>(object, Token{TokenType::EXPRESSION, fnName, bracket.line, bracket.column});

            return std::make_shared<CallExpression>(getter, bracket, args);
        }
    }

    std::string ParseException::createErrorMessage(const Token& token, const std::string& message) const noexcept
    {
        std::string errStr = "Parser Error: " + message + " at line " + std::to_string(token.line) + ", column " + std::to_string(token.column);

        return errStr;
    }

    std::queue<StatementPtr> Parser::parse()
    {
        LOG_THIS_MEMBER(DOM);

        std::queue<StatementPtr> statements;

        while (not isAtEnd())
        {
            try
            {
                statements.push(declaration());
            }
            catch (const ParseException& e)
            {
                //Synchronize
                synchronize();

                LOG_SCRIPT_ERROR(DOM, e.what());
                errorEncountered = true;
            }
        }

        return statements;
    }

    std::queue<StatementPtr> Parser::block()
    {
        LOG_THIS_MEMBER(DOM);

        std::queue<StatementPtr> statements;

        skipEOL();

        while (not isAtEnd() and not check(TokenType::BCLOSE))
        {
            statements.push(declaration());

            skipEOL();
        }

        consume("Expect a } at the end of a block", TokenType::BCLOSE);

        return statements;
    }

    ExprPtr Parser::finishCall(ExprPtr caller)
    {
        LOG_THIS_MEMBER(DOM);

        std::queue<ExprPtr> arguments;

        if (not check(TokenType::PCLOSE))
        {
            do
            {
                skipEOL();
                arguments.push(expression());
                skipEOL();
            } while (match(TokenType::COMMA));
        }

        skipEOL();
        Token paren = consume("Expect ')' after arguments", TokenType::PCLOSE);

        return std::make_shared<CallExpression>(caller, paren, arguments);
    }

    ExprPtr Parser::finishList(bool braceForm)
    {
        LOG_THIS_MEMBER(DOM);

        const auto closeToken = braceForm ? TokenType::BCLOSE : TokenType::CCLOSE;

        int nbEntries = 0;
        bool hasExplicitKeys = false;
        std::queue<ListElement> entries;

        ExprPtr lExpr;
        ExprPtr rExpr;

        if (not check(closeToken))
        {
            do
            {
                skipEOL();

                // Allow trailing comma before the closing bracket
                if (check(closeToken))
                    break;

                bool explicitKey = false;

                lExpr = expression();
                skipEOL();

                // If a double point is present then the user made a dict entry like so "key: value"
                if (match(TokenType::DPOINT))
                {
                    skipEOL();
                    rExpr = expression();
                    skipEOL();

                    hasExplicitKeys = true;
                    explicitKey = true;
                }
                // Else we set the key of the value as the number of entries in the dict like so "nbEntries: value"
                else
                {
                    rExpr = lExpr;
                    lExpr = std::make_shared<Atom>(nbEntries);
                }

                nbEntries++;

                entries.push(ListElement{lExpr, rExpr, explicitKey});
            } while (match(TokenType::COMMA));
        }

        skipEOL();
        Token squareBracket = braceForm ?
            consume("Expect '}' after table values", TokenType::BCLOSE) :
            consume("Expect ']' after arguments", TokenType::CCLOSE);

        auto self = std::make_shared<This>(Token{TokenType::EXPRESSION, "this", squareBracket.line, squareBracket.column});

        auto list = std::make_shared<List>(self, squareBracket, entries);
        list->braceForm = braceForm;
        list->hasExplicitKeys = hasExplicitKeys;

        return list;
    }

    ExprPtr Parser::finishAnonymousFunction()
    {
        LOG_THIS_MEMBER(DOM);

        Token funToken = previousToken;

        skipEOL();
        consume("Expect '(' after 'fun'.", TokenType::PENTER);
        skipEOL();

        std::queue<ExprPtr> parameters;

        if (not check(TokenType::PCLOSE))
        {
            do
            {
                skipEOL();
                parameters.push(expression());
                skipEOL();
            } while (match(TokenType::COMMA));
        }

        skipEOL();
        consume("Expect ')' after parameters", TokenType::PCLOSE);
        skipEOL();
        consume("Expect '{' before an anonymous function body.", TokenType::BENTER);

        StatementPtr body = blockDeclaration();

        return std::make_shared<AnonymousFunction>(funToken, parameters, body);
    }

    ExprPtr Parser::expression()
    {
        return assignment();
    }

    ExprPtr Parser::assignment()
    {
        auto expr = logicOr();

        LOG_THIS_MEMBER(DOM);

        while (match(TokenType::EQUAL, TokenType::PLUSEQUAL, TokenType::MINUSEQUAL, TokenType::STAREQUAL, TokenType::DIVIDEQUAL, TokenType::MODEQUAL))
        {
            Token op = previousToken;

            skipEOL();
            auto rExpr = assignment();

            // Desugaring operator +=, -=, *=, /= and %=
            switch(op.type)
            {
            case TokenType::PLUSEQUAL:
                rExpr = std::make_shared<BinaryExpression>(expr, Token{TokenType::PLUS, "+", op.line, op.column}, rExpr);
                break;

            case TokenType::MINUSEQUAL:
                rExpr = std::make_shared<BinaryExpression>(expr, Token{TokenType::MINUS, "-", op.line, op.column}, rExpr);
                break;

            case TokenType::STAREQUAL:
                rExpr = std::make_shared<BinaryExpression>(expr, Token{TokenType::STAR, "*", op.line, op.column}, rExpr);
                break;

            case TokenType::DIVIDEQUAL:
                rExpr = std::make_shared<BinaryExpression>(expr, Token{TokenType::SLASH, "/", op.line, op.column}, rExpr);
                break;

            case TokenType::MODEQUAL:
                rExpr = std::make_shared<BinaryExpression>(expr, Token{TokenType::MOD, "%", op.line, op.column}, rExpr);
                break;

            default:
                break;
            }

            // Check if the expression is a variable definition
            if (expr->kind() == AstKind::Var)
            {
                auto& token = std::static_pointer_cast<Var>(expr)->name;
                return std::make_shared<Assign>(token, rExpr);
            }
            // Check if the expression is a field from a class
            else if (expr->kind() == AstKind::Get)
            {
                auto getExpr = std::static_pointer_cast<Get>(expr);
                auto setExpr = std::make_shared<Set>(getExpr->object, getExpr->name, rExpr);

                setExpr->compound = op.type != TokenType::EQUAL;

                return setExpr;
            }
            // Check if the expression is an assignment to a subscript: object[index] = value
            else if (expr->kind() == AstKind::IndexGet)
            {
                auto indexExpr = std::static_pointer_cast<IndexGet>(expr);

                auto setExpr = std::make_shared<IndexSet>(indexExpr->object, indexExpr->index, rExpr, indexExpr->bracket);

                setExpr->compound = op.type != TokenType::EQUAL;

                std::queue<ExprPtr> args;
                args.push(indexExpr->index);
                args.push(rExpr);

                setExpr->desugared = makeIndexProtocolCall(indexExpr->object, indexExpr->bracket, "set", args);

                return setExpr;
            }
            // Check if the expression is an assignment to an array
            else if (expr->kind() == AstKind::CallExpression and expr->getName() == "at")
            {
                auto callExpr = std::static_pointer_cast<CallExpression>(expr);

                // Check if it is call to a get function and not a simple function call with a function named "at"
                if (callExpr->caller and callExpr->caller->kind() == AstKind::Get)
                {
                    auto getExpr = std::static_pointer_cast<Get>(callExpr->caller);

                    // Change the function call from "at" to "set"
                    getExpr->name.text = "set";
                    // Push the assign value as the second parameter of the set function call
                    callExpr->args.push(rExpr);
                    return expr;
                }
            }

            LOG_SCRIPT_ERROR(DOM, "Syntax Error: Invalid lvalue for assignment at line " + std::to_string(op.line) + ", column " + std::to_string(op.column));
            errorEncountered = true;
        }

        return expr;
    }

    ExprPtr Parser::logicOr()
    {
        auto expr = logicAnd();

        LOG_THIS_MEMBER(DOM);

        while (match(TokenType::LOGICOR))
        {
            Token op = previousToken;

            skipEOL();
            auto rExpr = logicAnd();

            expr = std::make_shared<LogicExpression>(expr, op, rExpr);
        }

        return expr;
    }

    ExprPtr Parser::logicAnd()
    {
        auto expr = equality();

        LOG_THIS_MEMBER(DOM);

        while (match(TokenType::LOGICAND))
        {
            Token op = previousToken;

            skipEOL();
            auto rExpr = equality();

            expr = std::make_shared<LogicExpression>(expr, op, rExpr);
        }

        return expr;
    }

    ExprPtr Parser::equality()
    {
        auto expr = comparison();

        LOG_THIS_MEMBER(DOM);

        while (match(TokenType::NOTEQUAL, TokenType::EQUALEQUAL))
        {
            Token op = previousToken;

            skipEOL();
            auto rExpr = comparison();

            expr = std::make_shared<BinaryExpression>(expr, op, rExpr);
        }

        return expr;
    }

    ExprPtr Parser::comparison()
    {
        auto expr = term();

        LOG_THIS_MEMBER(DOM);

        while (match(TokenType::SUPEQUAL, TokenType::INFEQUAL, TokenType::SUP, TokenType::INF))
        {
            Token op = previousToken;

            skipEOL();
            auto rExpr = term();

            expr = std::make_shared<BinaryExpression>(expr, op, rExpr);
        }

        return expr;
    }

    ExprPtr Parser::term()
    {
        auto expr = factor();

        LOG_THIS_MEMBER(DOM);

        while (match(TokenType::MINUS, TokenType::PLUS))
        {
            Token op = previousToken;

            skipEOL();
            auto rExpr = factor();

            expr = std::make_shared<BinaryExpression>(expr, op, rExpr);
        }

        return expr;
    }

    ExprPtr Parser::factor()
    {
        auto expr = unary();

        LOG_THIS_MEMBER(DOM);

        while (match(TokenType::SLASH, TokenType::STAR, TokenType::MOD))
        {
            Token op = previousToken;

            skipEOL();
            auto rExpr = unary();

            expr = std::make_shared<BinaryExpression>(expr, op, rExpr);
        }

        return expr;
    }

    ExprPtr Parser::unary()
    {
        if (match(TokenType::NOT, TokenType::MINUS))
        {
            LOG_THIS_MEMBER(DOM);

            Token op = previousToken;
            auto expr = unary();

            return std::make_shared<UnaryExpression>(expr, op);
        }
        else if (match(TokenType::INCREMENT, TokenType::DECREMENT))
        {
            LOG_THIS_MEMBER(DOM);

            Token op = previousToken;
            auto expr = unary();

            // Check if the expression is a variable definition
            if (expr->kind() == AstKind::Var)
            {
                auto& token = std::static_pointer_cast<Var>(expr)->name;
                return std::make_shared<PreFixExpression>(expr, op, token);
            }

            if (expr->kind() == AstKind::Get or expr->kind() == AstKind::IndexGet)
                return stepped(expr, op, false);

            throw ParseException(tokenList.front(), "Expected Variable after pre fix operator");
        }

        return call();
    }

    ExprPtr Parser::call()
    {
        auto expr = primary();

        LOG_THIS_MEMBER(DOM);

        while (match(TokenType::INCREMENT, TokenType::DECREMENT))
        {
            Token op = previousToken;

            // Check if the expression is a variable definition
            if (expr->kind() == AstKind::Var)
            {
                auto& token = std::static_pointer_cast<Var>(expr)->name;
                return std::make_shared<PostFixExpression>(expr, op, token);
            }
            // Todo need to be able to parse: var a = 5, b = 4; var c = a--b -> a - (-b);
            /*
            else
            {
                skipEOL();
                auto rExpr = call();

                Token token, token2;

                switch (op.type)
                {
                case TokenType::INCREMENT:
                    token = Token(TokenType::PLUS, "+", op.line, op.column);
                    return std::make_shared<BinaryExpression>(expr, op, rExpr);
                    break;

                case TokenType::DECREMENT:
                    token = Token(TokenType::MINUS, "-", op.line, op.column);
                    token2 = Token(TokenType::MINUS, "-", op.line + 1, op.column);

                    rExpr = std::make_shared<UnaryExpression>(rExpr, token2);

                    return std::make_shared<BinaryExpression>(expr, op, rExpr);
                    break;

                default:
                    throw ParseException(tokenList.front(), "Unexpected Token in post fix operator");
                    break;
                }

            }
            */

            throw ParseException(tokenList.front(), "Expected Variable before post fix operator");
        }

        while (true)
        {
            if (match(TokenType::PENTER))
            {
                skipEOL();
                expr = finishCall(expr);
            }
            else if (match(TokenType::POINT))
            {
                skipEOL();
                auto token = consume("Expect property name after '.'.", TokenType::EXPRESSION);

                expr = std::make_shared<Get>(expr, token);
            }
            else if (match(TokenType::CENTER))
            {
                auto token = previousToken;

                skipEOL();
                ExprPtr index = expression();
                skipEOL();

                consume("Expect ']' after an Array subscript call.", TokenType::CCLOSE);

                auto indexExpr = std::make_shared<IndexGet>(expr, index, token);

                std::queue<ExprPtr> argument;
                argument.push(index);

                indexExpr->desugared = makeIndexProtocolCall(expr, token, "at", argument);

                expr = indexExpr;
            }
            else
            {
                break;
            }
        }

        // A field or an index stepped after it is read: `t.n++`, `t[k]--`
        if ((expr->kind() == AstKind::Get or expr->kind() == AstKind::IndexGet) and match(TokenType::INCREMENT, TokenType::DECREMENT))
            return stepped(expr, previousToken, true);

        return expr;
    }

    ExprPtr Parser::stepped(const ExprPtr& target, const Token& op, bool postfix)
    {
        const bool up = op.type == TokenType::INCREMENT;

        auto value = std::make_shared<BinaryExpression>(target, Token{up ? TokenType::PLUS : TokenType::MINUS, up ? "+" : "-", op.line, op.column}, std::make_shared<Atom>(1));

        if (target->kind() == AstKind::Get)
        {
            auto getExpr = std::static_pointer_cast<Get>(target);
            auto setExpr = std::make_shared<Set>(getExpr->object, getExpr->name, value);

            setExpr->compound = true;
            setExpr->postfix = postfix;

            return setExpr;
        }

        auto indexExpr = std::static_pointer_cast<IndexGet>(target);
        auto setExpr = std::make_shared<IndexSet>(indexExpr->object, indexExpr->index, value, indexExpr->bracket);

        setExpr->compound = true;
        setExpr->postfix = postfix;

        std::queue<ExprPtr> args;
        args.push(indexExpr->index);
        args.push(value);

        setExpr->desugared = makeIndexProtocolCall(indexExpr->object, indexExpr->bracket, "set", args);

        return setExpr;
    }

    ExprPtr Parser::primary()
    {
        LOG_THIS_MEMBER(DOM);

        if (match(TokenType::KEYTRUE)) return std::make_shared<Atom>(true);
        if (match(TokenType::KEYFALSE)) return std::make_shared<Atom>(false);
        if (match(TokenType::KEYNONE)) return std::make_shared<NoneAtom>();

        if (match(TokenType::NUMBER))
        {
            try
            {
                return std::make_shared<Atom>(std::stoi(previousToken.text));
            }
            catch (const std::out_of_range&)
            {
                throw ParseException(previousToken, "Integer literal " + previousToken.text + " is past 32 bits, use toInt on a string");
            }
        }

        if (match(TokenType::FLOAT)) return std::make_shared<Atom>(std::stod(previousToken.text));
        if (match(TokenType::STRING)) return std::make_shared<Atom>(previousToken.text);

        if (match(TokenType::TOK_THIS)) return std::make_shared<This>(previousToken);

        if (match(TokenType::TOK_FUN)) return finishAnonymousFunction();

        if (match(TokenType::EXPRESSION)) return std::make_shared<Var>(previousToken);

        if (match(TokenType::PENTER))
        {
            skipEOL();
            auto expr = expression();
            skipEOL();

            consume("Expect ')' after expression.", TokenType::PCLOSE);

            return std::make_shared<CompoundAtom>(expr);
        }

        if (match(TokenType::CENTER)) return finishList();

        // Brace table literal: { key: value, ... } (always a table on the VM side)
        if (match(TokenType::BENTER)) return finishList(true);

        throw ParseException(tokenList.front(), "Expected expression");
    }

    StatementPtr Parser::declaration()
    {
        LOG_THIS_MEMBER(DOM);

        const unsigned line = tokenList.front().line;

        try
        {
            StatementPtr declared;

            if (match(TokenType::TOK_VAR))            declared = varDeclaration();
            else if (match(TokenType::TOK_CONST))     declared = varDeclaration(true);
            else if (match(TokenType::TOK_CONSTEXPR)) declared = varDeclaration(true, true);
            else if (match(TokenType::TOK_FUN))       declared = funDeclaration();
            else if (match(TokenType::TOK_NATIVE))
            {
                if (not match(TokenType::TOK_FUN))
                    throw ParseException(tokenList.front(), "Expected fun after native");

                auto fun = makeFun();
                fun->isNative = true;
                declared = fun;
            }
            else if (match(TokenType::TOK_CLASS))     declared = classDeclaration();
            else                                      declared = statement();

            if (declared)
                declared->line = line;

            return declared;
        }
        catch (const std::exception& e)
        {
            synchronize();

            LOG_SCRIPT_ERROR(DOM, e.what());
            errorEncountered = true;

            return nullptr;
        }
    }

    StatementPtr Parser::statement()
    {
        LOG_THIS_MEMBER(DOM);

        if (match(TokenType::TOK_RETURN))    return returnStatement();
        if (match(TokenType::TOK_FOR))       return forStatement();
        if (match(TokenType::TOK_IF))        return ifStatement();
        if (match(TokenType::TOK_WHILE))     return whileStatement();
        if (match(TokenType::TOK_BREAK))     return breakStatement();
        if (match(TokenType::TOK_CONTINUE))  return continueStatement();
        if (match(TokenType::TOK_DPRINT))    return dprintStatement();
        if (match(TokenType::BENTER))    return blockDeclaration();
        if (match(TokenType::TOK_IMPORT))    return importStatement();

        return expressionStatement();
    }

    std::shared_ptr<FunctionStatement> Parser::makeFun(const std::string& kind)
    {
        LOG_THIS_MEMBER(DOM);

        auto name = consume("Expected " + kind + " name", TokenType::EXPRESSION);

        skipEOL();
        consume("Expect '(' after a function declaration.", TokenType::PENTER);
        skipEOL();

        std::queue<ExprPtr> parameters;
        std::vector<TypeSpecPtr> parameterTypes;

        if (not check(TokenType::PCLOSE))
        {
            do
            {
                skipEOL();
                parameters.push(expression());
                parameterTypes.push_back(match(TokenType::DPOINT) ? typeSpec() : nullptr);
                skipEOL();
            } while (match(TokenType::COMMA));
        }

        skipEOL();
        Token paren = consume("Expect ')' after parameters", TokenType::PCLOSE);

        TypeSpecPtr returnType = match(TokenType::DPOINT) ? typeSpec() : nullptr;

        StatementPtr body = nullptr;

        if (match(TokenType::EOL))
        {
            skipEOL();

            LOG_INFO(DOM, "Declaration on the next line");

            body = declaration();

            // if (match(TokenType::BENTER))
            //     body = blockDeclaration();
            // else
            //     return std::make_shared<FunctionStatement>(name, parameters, body);
        }
        else
        {
            LOG_INFO(DOM, "Declaration on the same line");

            body = declaration();
        }

        endStatement("Expected ; or end of line after a variable definition");

        auto fun = std::make_shared<FunctionStatement>(name, parameters, body);
        fun->parameterTypes = std::move(parameterTypes);
        fun->returnType = returnType;

        return fun;
    }

    StatementPtr Parser::varDeclaration(bool isConst, bool isConstexpr)
    {
        LOG_THIS_MEMBER(DOM);

        auto name = consume("Expected variable name", TokenType::EXPRESSION);

        TypeSpecPtr type = match(TokenType::DPOINT) ? typeSpec() : nullptr;

        ExprPtr initializer = nullptr;
        if (match(TokenType::EQUAL))
        {
            skipEOL();
            initializer = expression();
        }
        else if (isConst)
        {
            consume("Expected = and a value after a const name", TokenType::EQUAL);
        }

        endStatement("Expected ; or end of line after a variable definition");

        auto statement = std::make_shared<VariableStatement>(name, initializer);
        statement->isConst = isConst;
        statement->isConstexpr = isConstexpr;
        statement->type = type;

        return statement;
    }

    TypeSpecPtr Parser::typeSpec()
    {
        LOG_THIS_MEMBER(DOM);

        const Token start = tokenList.front();

        // The type's tokens joined: the opening brackets, the name, then the closing brackets and `?`s
        std::string text;
        int open = 0;

        while (true)
        {
            if (match(TokenType::CENTER))      text += '[';
            else if (match(TokenType::BENTER)) text += '{';
            else break;

            ++open;
        }

        if (check(TokenType::EXPRESSION))
            text += advance().text;

        while (true)
        {
            if (match(TokenType::QMARK))
                text += '?';
            else if (open > 0 and match(TokenType::CCLOSE))
            {
                text += ']';
                --open;
            }
            else if (open > 0 and match(TokenType::BCLOSE))
            {
                text += '}';
                --open;
            }
            else
                break;
        }

        std::string error;
        TypeSpecPtr type = parseTypeText(text, &error);

        if (not type)
            throw ParseException(start, error);

        return type;
    }

    StatementPtr Parser::funDeclaration(const std::string& kind)
    {
        return makeFun(kind);
    }

    StatementPtr Parser::classDeclaration()
    {
        LOG_THIS_MEMBER(DOM);

        auto name = consume("Expected class name", TokenType::EXPRESSION);

        std::queue<std::shared_ptr<FunctionStatement>> body;

        if (match(TokenType::EOL))
        {
            skipEOL();

            if (not check(TokenType::BENTER))
                return std::make_shared<ClassStatement>(name, body);
        }

        consume("Expect '{' before class body", TokenType::BENTER);
        skipEOL();

        while (not isAtEnd() and not check(TokenType::BCLOSE))
        {
            body.push(makeFun("method"));
            skipEOL();
        }

        consume("Expect '}' after class body", TokenType::BCLOSE);

        return std::make_shared<ClassStatement>(name, body);
    }

    StatementPtr Parser::forStatement()
    {
        LOG_THIS_MEMBER(DOM);

        skipEOL();
        const auto& token = consume("Expect '(' after 'for'.", TokenType::PENTER);
        skipEOL();

        StatementPtr initializer;

        bool rangeBased = false;
        Token name;

        if (match(TokenType::END))
            initializer = nullptr;
        else if (match(TokenType::TOK_VAR))
        {
            name = consume("Expected variable name", TokenType::EXPRESSION);

            ExprPtr init = nullptr;
            if (match(TokenType::EQUAL))
            {
                skipEOL();
                init = expression();
            }

            initializer = std::make_shared<VariableStatement>(name, init);

            if (check(TokenType::DPOINT))
            {
                advance();

                rangeBased = true;
            }
            else
                endStatement("Expected ; or end of line after a variable definition");
        }
        else
            initializer = expressionStatement();

        if (rangeBased)
        {
            skipEOL();

            ExprPtr range = expression();

            skipEOL();

            consume("Expect ')' after 'for'.", TokenType::PCLOSE);
            skipEOL();

            // Parse the loop body once; the same statement pointer is shared
            // between the structured ForInStatement and its desugared form.
            StatementPtr parsedBody = statement();

            std::queue<ExprPtr> emptyQueue;

            // Create a token for the iterator
            auto it = Token{TokenType::EXPRESSION, "__it", token.line, token.column};

            // Get the iterator from the rhs of the : of the for statement
            ExprPtr itExpr = std::make_shared<Get>(range, Token{TokenType::EXPRESSION, "it", token.line, token.column});
            itExpr = std::make_shared<CallExpression>(itExpr, it, emptyQueue);

            // Store the it in a variable named "__it"
            auto itStmt = std::make_shared<VariableStatement>(it, itExpr);

            // Create a var to get all the other function
            auto itVar = std::make_shared<Var>(it);

            // Grab the function "begin" in the iterator and store it in a var name "__begin"
            auto begin = Token{TokenType::EXPRESSION, "__begin", token.line, token.column};
            ExprPtr beginExpr = std::make_shared<Get>(itVar, Token{TokenType::EXPRESSION, "begin", token.line, token.column});
            beginExpr = std::make_shared<CallExpression>(beginExpr, it, emptyQueue);

            auto beginStmt = std::make_shared<VariableStatement>(begin, beginExpr);

            auto beginVar = std::make_shared<Var>(begin);

            // Grab the function "current" to get the current value of the iterator
            ExprPtr currentExpr = std::make_shared<Get>(itVar, Token{TokenType::EXPRESSION, "current", token.line, token.column});
            currentExpr = std::make_shared<CallExpression>(currentExpr, it, emptyQueue);

            // Grab the function "next" to advance the iterator
            ExprPtr nextExpr = std::make_shared<Get>(itVar, Token{TokenType::EXPRESSION, "next", token.line, token.column});
            nextExpr = std::make_shared<CallExpression>(nextExpr, it, emptyQueue);

            // Grab the function "end" in the iterator and store it in a var name "__end"
            auto end = Token{TokenType::EXPRESSION, "__end", token.line, token.column};

            ExprPtr endExpr = std::make_shared<Get>(itVar, Token{TokenType::EXPRESSION, "end", token.line, token.column});
            endExpr = std::make_shared<CallExpression>(endExpr, it, emptyQueue);

            auto endStmt = std::make_shared<VariableStatement>(end, endExpr);

            auto endVar = std::make_shared<Var>(end);

            // And create an expression that assign the value of the iterator (current) to this variable
            auto& varToken = std::static_pointer_cast<VariableStatement>(initializer)->name;
            auto varExpr = std::make_shared<Assign>(varToken, currentExpr);

            // Grab the name of the variable use in the lhs of the : of the for statement
            auto var = std::make_shared<Var>(varToken);

            // Create the condition expression for the while loop (current != end)
            auto conditionToken = Token{TokenType::NOTEQUAL, "!=", token.line, token.column + 5};
            auto condition = std::make_shared<BinaryExpression>(var, conditionToken, endVar);

            // Desugaring of 'range based for' into a basic while loop

            StatementPtr body = parsedBody;

            // Body of the while loop
            {
                std::queue<StatementPtr> q;
                // Execute body
                q.push(body);
                // Advance the iterator
                q.push(std::make_shared<ExpressionStatement>(nextExpr));
                // Set the named var to the current value of the iterator
                q.push(std::make_shared<ExpressionStatement>(varExpr));

                body = std::make_shared<BlockStatement>(q);
            }

            // While loop
            body = std::make_shared<WhileStatement>(condition, body);

            // Init state of the while loop
            {
                std::queue<StatementPtr> q;
                // Init the it, begin and end variable (__it, __begin, __end)
                q.push(itStmt);
                q.push(beginStmt);
                q.push(endStmt);

                // Init the named variable
                q.push(initializer);
                q.push(std::make_shared<ExpressionStatement>(varExpr));

                q.push(body);

                body = std::make_shared<BlockStatement>(q);
            }

            auto forInNode = std::make_shared<ForInStatement>(varToken, initializer, range, parsedBody);
            forInNode->desugared = body;

            return forInNode;
        }
        else
        {
            skipEOL();
            ExprPtr condition = nullptr;
            skipEOL();

            if (not check(TokenType::END))
            {
                condition = expression();
                skipEOL();
            }

            consume("Expect ';' after loop condition.", TokenType::END);
            skipEOL();

            ExprPtr increment = nullptr;
            skipEOL();

            if (not check(TokenType::PCLOSE))
            {
                increment = expression();
                skipEOL();
            }

            consume("Expect ')' after 'for'.", TokenType::PCLOSE);
            skipEOL();

            // Parse the loop body once; the same statement pointer is shared
            // between the structured ForStatement and its desugared form.
            StatementPtr parsedBody = statement();

            // Desugaring of 'for' into a basic while loop (tree-walking path)

            StatementPtr body = parsedBody;

            // The structured node keeps the raw condition (null means 'no
            // condition' and lets the bytecode emitter skip the test entirely,
            // matching the Pratt front-end); only the desugared while loop
            // needs an explicit 'true'.
            ExprPtr rawCondition = condition;

            if (increment)
            {
                std::queue<StatementPtr> q;
                q.push(body);
                q.push(std::make_shared<ExpressionStatement>(increment));

                body = std::make_shared<BlockStatement>(q);
            }

            if (condition == nullptr)
                condition = std::make_shared<Atom>(true);

            body = std::make_shared<WhileStatement>(condition, body);

            if (initializer)
            {
                std::queue<StatementPtr> q;
                q.push(initializer);
                q.push(body);

                body = std::make_shared<BlockStatement>(q);
            }

            auto forNode = std::make_shared<ForStatement>(initializer, rawCondition, increment, parsedBody);
            forNode->desugared = body;

            return forNode;
        }

        LOG_ERROR(DOM, "Should never reach here");
        return nullptr;
    }

    StatementPtr Parser::ifStatement()
    {
        LOG_THIS_MEMBER(DOM);

        skipEOL();
        consume("Expect '(' after 'if'.", TokenType::PENTER);
        skipEOL();

        ExprPtr condition = expression();

        skipEOL();
        consume("Expect ')' after 'if'.", TokenType::PCLOSE);
        skipEOL();

        StatementPtr thenBranch = statement();
        StatementPtr elseBranch = nullptr;

        skipEOL();

        if (match(TokenType::TOK_ELSE))
        {
            skipEOL();
            elseBranch = statement();
        }

        return std::make_shared<IfStatement>(condition, thenBranch, elseBranch);
    }

    StatementPtr Parser::whileStatement()
    {
        LOG_THIS_MEMBER(DOM);

        skipEOL();
        consume("Expect '(' after 'if'.", TokenType::PENTER);
        skipEOL();

        ExprPtr condition = expression();

        skipEOL();
        consume("Expect ')' after 'if'.", TokenType::PCLOSE);
        skipEOL();

        StatementPtr body = statement();

        return std::make_shared<WhileStatement>(condition, body);
    }

    StatementPtr Parser::returnStatement()
    {
        LOG_THIS_MEMBER(DOM);

        auto token = previousToken;

        ExprPtr returnValue = nullptr;

        // 'return' with no value: return; (or at the } of its block)
        if (not check(TokenType::END, TokenType::EOL, TokenType::BCLOSE))
            returnValue = expression();

        endStatement("Expected ; or end of line after a return statement.");
        return std::make_shared<ReturnStatement>(token, returnValue);
    }

    StatementPtr Parser::breakStatement()
    {
        LOG_THIS_MEMBER(DOM);

        auto token = previousToken;

        endStatement("Expected ; or end of line after 'break'.");
        return std::make_shared<BreakStatement>(token);
    }

    StatementPtr Parser::continueStatement()
    {
        LOG_THIS_MEMBER(DOM);

        auto token = previousToken;

        endStatement("Expected ; or end of line after 'continue'.");
        return std::make_shared<ContinueStatement>(token);
    }

    StatementPtr Parser::dprintStatement()
    {
        LOG_THIS_MEMBER(DOM);

        auto token = previousToken;

        skipEOL();
        consume("Expect '(' after '__dprint'.", TokenType::PENTER);
        skipEOL();

        ExprPtr expr = expression();

        skipEOL();
        consume("Expect ')' after expression.", TokenType::PCLOSE);

        endStatement("Expected ; or end of line after a '__dprint' statement.");
        return std::make_shared<DPrintStatement>(token, expr);
    }

    StatementPtr Parser::blockDeclaration()
    {
        return std::make_shared<BlockStatement>(block());
    }

    StatementPtr Parser::importStatement()
    {
        LOG_THIS_MEMBER(DOM);

        auto token = previousToken;

        ExprPtr importName = nullptr;

        std::queue<ExprPtr> imports;

        imports.push(expression());

        if (not check(TokenType::END, TokenType::EOL))
        {
            bool multipleImport = false;

            while (match(TokenType::COMMA))
            {
                multipleImport = true;

                skipEOL();
                imports.push(expression());
            }

            if (not multipleImport and match(TokenType::TOK_AS))
            {
                importName = expression();
            }
        }

        endStatement("Expected ; or end of line after an import statement.");
        return std::make_shared<ImportStatement>(token, imports, importName);
    }

    StatementPtr Parser::expressionStatement()
    {
        LOG_THIS_MEMBER(DOM);

        if (isAtEnd())
            return nullptr;

        if (match(TokenType::END, TokenType::EOL))
            return declaration();

        ExprPtr expr = expression();

        endStatement("Expect a ; or an end of line at the end of an expression");
        return std::make_shared<ExpressionStatement>(expr);
    }

}
