#pragma once
#include "catalog.h"
#include <istream>

namespace arc {
struct Literal {
    std::string text;
    bool quoted = false;
};
struct Condition {
    std::string column;
    Operator op;
    Literal value;
};
struct Statement {
    enum class Kind { CREATE, CREATE_INDEX, SELECT, INSERT, DELETE, QUIT };
    Kind kind;
    std::string table;
    std::string indexName;
    std::vector<AttrDesc> attributes;
    std::vector<std::string> columns;
    std::vector<Literal> values;
    std::optional<Condition> condition;
    bool allColumns = false;
};
Statement parse(const std::string& sql);
// Reads one semicolon-terminated statement, respecting strings and comments.
bool readStatement(std::istream& input, std::string& sql);
}
