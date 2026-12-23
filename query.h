#pragma once
#include "parser/parser.h"
#include <ostream>

namespace arc {
class Database {
public:
    explicit Database(const std::string& directory, size_t frames = 64);
    // Returns false for QUIT. The output stream receives rows as they are scanned.
    bool execute(const std::string& sql, std::ostream& output);
    void flush();
private:
    DB db_;
    BufMgr buffers_;
    Catalog catalog_;
    void QU_Insert(const Statement& statement, const RelDesc& schema, std::ostream& output);
    void QU_Select(const Statement& statement, const RelDesc& schema, std::ostream& output);
    void QU_Delete(const Statement& statement, const RelDesc& schema, std::ostream& output);
    std::optional<Filter> makeFilter(const Statement& statement, const RelDesc& schema) const;
};
}
