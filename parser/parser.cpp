#include "parser.h"
#include <cctype>
#include <climits>

namespace arc {
namespace {
struct Token {
    enum Kind { WORD, NUMBER, STRING, SYMBOL, END } kind;
    std::string text;
};
std::vector<Token> tokenize(const std::string& text) {
    std::vector<Token> tokens;
    size_t i = 0;
    while (i < text.size()) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        if (std::isspace(c)) { ++i; continue; }
        if (text.compare(i, 2, "--") == 0) {
            while (i < text.size() && text[i] != '\n') ++i;
            continue;
        }
        if (text.compare(i, 2, "/*") == 0) {
            size_t end = text.find("*/", i + 2);
            require(end != std::string::npos, "unterminated comment");
            i = end + 2;
            continue;
        }
        if (std::isalpha(c) || c == '_') {
            size_t start = i++;
            while (i < text.size() && (std::isalnum(static_cast<unsigned char>(text[i])) || text[i] == '_')) ++i;
            std::string word = text.substr(start, i - start);
            for (char& ch : word) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            tokens.push_back({Token::WORD, word});
        } else if (c == '\'' || c == '"') {
            char quote = text[i++];
            std::string value;
            bool closed = false;
            while (i < text.size()) {
                char ch = text[i++];
                if (ch == quote) {
                    if (i < text.size() && text[i] == quote) { value += quote; ++i; }
                    else { closed = true; break; }
                } else value += ch;
            }
            require(closed, "unterminated string");
            require(value.find('\0') == std::string::npos, "string contains a zero byte");
            tokens.push_back({Token::STRING, value});
        } else if (std::isdigit(c) || (c == '.' && i + 1 < text.size() &&
                   std::isdigit(static_cast<unsigned char>(text[i + 1]))) || c == '+' || c == '-') {
            size_t start = i++;
            while (i < text.size()) {
                char ch = text[i];
                if (std::isdigit(static_cast<unsigned char>(ch)) || ch == '.' || ch == 'e' || ch == 'E' ||
                    ((ch == '+' || ch == '-') && (text[i - 1] == 'e' || text[i - 1] == 'E'))) ++i;
                else break;
            }
            tokens.push_back({Token::NUMBER, text.substr(start, i - start)});
        } else {
            std::string symbol(1, text[i++]);
            if (i < text.size() && ((symbol == "<" && (text[i] == '=' || text[i] == '>')) ||
                ((symbol == ">" || symbol == "!") && text[i] == '='))) symbol += text[i++];
            require(symbol == "." || symbol == "(" || symbol == ")" || symbol == "," || symbol == ";" || symbol == "*" ||
                    symbol == "=" || symbol == "<" || symbol == ">" || symbol == "<=" || symbol == ">=" ||
                    symbol == "<>" || symbol == "!=", "unexpected character: " + symbol);
            tokens.push_back({Token::SYMBOL, symbol});
        }
    }
    tokens.push_back({Token::END, "end of statement"});
    return tokens;
}
class Parser {
public:
    explicit Parser(const std::string& sql) : tokens_(tokenize(sql)) {}
    Statement run() {
        Statement statement{};
        if (accept("create")) {
            if (accept("index")) {
                statement.kind = Statement::Kind::CREATE_INDEX;
                statement.indexName = identifier();
                expect("on");
                statement.table = identifier();
                expect("(");
                statement.columns.push_back(identifier());
                expect(")");
            } else {
                statement.kind = Statement::Kind::CREATE;
                expect("table");
                statement.table = identifier();
                expect("(");
                do {
                    AttrDesc attr;
                    attr.attrName = identifier();
                    if (accept("int") || accept("integer")) { attr.attrType = Datatype::INTEGER; attr.attrLen = 4; }
                    else if (accept("real") || accept("float")) { attr.attrType = Datatype::FLOAT; attr.attrLen = 4; }
                    else {
                        expect("char");
                        attr.attrType = Datatype::STRING;
                        attr.attrLen = 1;
                        if (accept("(")) {
                            require(peek().kind == Token::NUMBER, "expected character length");
                            const std::string length = take().text;
                            require(!length.empty() && length.size() <= 3, "invalid character length");
                            for (char c : length) require(c >= '0' && c <= '9', "invalid character length");
                            attr.attrLen = std::stoi(length);
                            expect(")");
                        }
                    }
                    statement.attributes.push_back(attr);
                } while (accept(","));
                expect(")");
            }
        } else if (accept("insert")) {
            statement.kind = Statement::Kind::INSERT;
            expect("into");
            statement.table = identifier();
            if (accept("(")) {
                do { statement.columns.push_back(identifier()); } while (accept(","));
                expect(")");
            }
            expect("values");
            expect("(");
            do { statement.values.push_back(literal()); } while (accept(","));
            expect(")");
        } else if (accept("select")) {
            statement.kind = Statement::Kind::SELECT;
            bool parentheses = accept("(");
            statement.allColumns = accept("*");
            if (!statement.allColumns) {
                do { statement.columns.push_back(column()); } while (accept(","));
            }
            if (parentheses) expect(")");
            expect("from");
            statement.table = identifier();
            where(statement);
        } else if (accept("delete")) {
            statement.kind = Statement::Kind::DELETE;
            expect("from");
            statement.table = identifier();
            where(statement);
        } else if (accept("quit") || accept("exit")) {
            statement.kind = Statement::Kind::QUIT;
        } else throw std::runtime_error("expected CREATE, SELECT, INSERT, DELETE, or QUIT");
        expect(";");
        require(peek().kind == Token::END, "unexpected text after statement");
        return statement;
    }
private:
    std::vector<Token> tokens_;
    size_t pos_ = 0;
    const Token& peek() const { return tokens_[pos_]; }
    Token take() { return tokens_[pos_++]; }
    bool accept(const std::string& value) {
        if (peek().kind != Token::END && peek().kind != Token::STRING && peek().text == value) {
            ++pos_; return true;
        }
        return false;
    }
    void expect(const std::string& value) {
        require(accept(value), "expected '" + value + "', got '" + peek().text + "'");
    }
    std::string identifier() {
        require(peek().kind == Token::WORD && validName(peek().text), "expected identifier (up to 32 characters)");
        return take().text;
    }
    std::string column() {
        std::string name = identifier();
        if (accept(".")) name += "." + identifier();
        return name;
    }
    Literal literal() {
        require(peek().kind == Token::NUMBER || peek().kind == Token::STRING, "expected number or quoted string");
        Token token = take();
        return {token.text, token.kind == Token::STRING};
    }
    void where(Statement& statement) {
        if (!accept("where")) return;
        Condition condition;
        condition.column = column();
        if (accept("=")) condition.op = Operator::EQ;
        else if (accept("!=") || accept("<>")) condition.op = Operator::NE;
        else if (accept("<=")) condition.op = Operator::LE;
        else if (accept(">=")) condition.op = Operator::GE;
        else if (accept("<")) condition.op = Operator::LT;
        else { expect(">"); condition.op = Operator::GT; }
        condition.value = literal();
        statement.condition = condition;
    }
};
}
Statement parse(const std::string& sql) { return Parser(sql).run(); }

bool readStatement(std::istream& input, std::string& sql) {
    sql.clear();
    char quote = 0;
    bool lineComment = false, blockComment = false, content = false;
    char ch;
    while (input.get(ch)) {
        sql += ch;
        if (lineComment) { if (ch == '\n') lineComment = false; continue; }
        if (blockComment) {
            if (ch == '*' && input.peek() == '/') { input.get(ch); sql += ch; blockComment = false; }
            continue;
        }
        if (quote) {
            if (ch == quote) {
                if (input.peek() == quote) { input.get(ch); sql += ch; }
                else quote = 0;
            }
            continue;
        }
        if (ch == '-' && input.peek() == '-') { input.get(ch); sql += ch; lineComment = true; continue; }
        if (ch == '/' && input.peek() == '*') { input.get(ch); sql += ch; blockComment = true; continue; }
        if (ch == '\'' || ch == '"') quote = ch;
        if (ch == ';') { if (content) return true; sql.clear(); continue; }
        if (!std::isspace(static_cast<unsigned char>(ch))) content = true;
    }
    require(!quote, "unterminated string");
    require(!blockComment, "unterminated comment");
    require(!content, "statement must end with ';'");
    return false;
}
}
