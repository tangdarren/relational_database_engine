#include "query.h"
#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <set>

namespace arc {
namespace {
size_t databaseFrames(size_t frames) {
    require(frames >= 2, "database operations need at least two buffer frames");
    return frames;
}
std::string columnName(const std::string& name, const RelDesc& schema) {
    size_t dot = name.find('.');
    if (dot == std::string::npos) return name;
    require(name.substr(0, dot) == schema.relName, "unknown table qualifier: " + name.substr(0, dot));
    return name.substr(dot + 1);
}
Record encodeValue(const AttrDesc& attr, const Literal& literal) {
    Record result(attr.attrLen, 0);
    if (attr.attrType == Datatype::STRING) {
        require(literal.quoted, "CHAR value must be quoted");
        require(literal.text.size() <= size_t(attr.attrLen), "string is too long for " + attr.attrName);
        std::copy(literal.text.begin(), literal.text.end(), result.begin());
    } else {
        require(!literal.quoted, "numeric value must not be quoted");
        try {
            size_t used = 0;
            if (attr.attrType == Datatype::INTEGER) {
                long long value = std::stoll(literal.text, &used);
                require(used == literal.text.size() && value >= INT32_MIN && value <= INT32_MAX,
                        "invalid INT value: " + literal.text);
                writeI32(result.data(), static_cast<int32_t>(value));
            } else {
                float value = std::stof(literal.text, &used);
                require(used == literal.text.size() && std::isfinite(value), "invalid REAL value: " + literal.text);
                writeFloat(result.data(), value);
            }
        } catch (const std::invalid_argument&) { throw std::runtime_error("invalid numeric value: " + literal.text); }
        catch (const std::out_of_range&) { throw std::runtime_error("numeric value out of range: " + literal.text); }
    }
    return result;
}
void printValue(std::ostream& out, const AttrDesc& attr, const Record& record) {
    const char* p = record.data() + attr.attrOffset;
    if (attr.attrType == Datatype::INTEGER) out << readI32(p);
    else if (attr.attrType == Datatype::FLOAT) out << readFloat(p);
    else {
        int size = 0;
        while (size < attr.attrLen && p[size]) ++size;
        out.write(p, size);
    }
}
}
Database::Database(const std::string& directory, size_t frames)
    : buffers_(databaseFrames(frames)), catalog_(db_, buffers_, directory) {}
void Database::flush() { buffers_.flushAll(); }
bool Database::execute(const std::string& sql, std::ostream& output) {
    Statement statement = parse(sql);
    if (statement.kind == Statement::Kind::QUIT) { flush(); return false; }
    if (statement.kind == Statement::Kind::CREATE) {
        catalog_.createRel({statement.table, statement.attributes});
        output << "Table created.\n";
        return true;
    }
    RelDesc schema = catalog_.getInfo(statement.table);
    switch (statement.kind) {
        case Statement::Kind::SELECT: QU_Select(statement, schema, output); break;
        case Statement::Kind::INSERT:
            require(!systemTable(statement.table), "system catalogs are read-only");
            QU_Insert(statement, schema, output); break;
        case Statement::Kind::DELETE:
            require(!systemTable(statement.table), "system catalogs are read-only");
            QU_Delete(statement, schema, output); break;
        default: throw std::runtime_error("unsupported statement");
    }
    return true;
}
std::optional<Filter> Database::makeFilter(const Statement& statement, const RelDesc& schema) const {
    if (!statement.condition) return std::nullopt;
    const auto& condition = *statement.condition;
    const auto& attr = schema.attribute(columnName(condition.column, schema));
    return Filter{attr.attrOffset, attr.attrLen, attr.attrType, condition.op, encodeValue(attr, condition.value)};
}
void Database::QU_Insert(const Statement& statement, const RelDesc& schema, std::ostream& output) {
    std::vector<std::string> columns = statement.columns;
    if (columns.empty()) for (const auto& attr : schema.attrs) columns.push_back(attr.attrName);
    require(columns.size() == schema.attrs.size() && statement.values.size() == columns.size(),
            "INSERT must supply every column exactly once");
    std::set<std::string> seen;
    Record record(schema.recordLength(), 0);
    for (size_t i = 0; i < columns.size(); ++i) {
        require(seen.insert(columns[i]).second, "duplicate INSERT column: " + columns[i]);
        const auto& attr = schema.attribute(columns[i]);
        Record value = encodeValue(attr, statement.values[i]);
        std::copy(value.begin(), value.end(), record.begin() + attr.attrOffset);
    }
    InsertFileScan insert(db_, buffers_, catalog_.relationPath(schema.relName));
    insert.insertRecord(record);
    output << "1 row inserted.\n";
}
void Database::QU_Select(const Statement& statement, const RelDesc& schema, std::ostream& output) {
    std::vector<AttrDesc> projection;
    if (statement.allColumns) projection = schema.attrs;
    else for (const auto& name : statement.columns) projection.push_back(schema.attribute(columnName(name, schema)));
    auto filter = makeFilter(statement, schema);
    HeapFileScan scan(db_, buffers_, catalog_.relationPath(schema.relName));
    scan.startScan(filter);
    for (size_t i = 0; i < projection.size(); ++i) {
        if (i) output << " | ";
        output << projection[i].attrName;
    }
    output << '\n';
    size_t count = 0;
    RID rid;
    while (scan.scanNext(rid)) {
        Record record = scan.getRecord();
        require(record.size() == size_t(schema.recordLength()), "record length does not match schema");
        for (size_t i = 0; i < projection.size(); ++i) {
            if (i) output << " | ";
            printValue(output, projection[i], record);
        }
        output << '\n';
        ++count;
    }
    output << count << " row(s).\n";
}
void Database::QU_Delete(const Statement& statement, const RelDesc& schema, std::ostream& output) {
    auto filter = makeFilter(statement, schema);
    HeapFileScan scan(db_, buffers_, catalog_.relationPath(schema.relName));
    scan.startScan(filter);
    RID rid;
    size_t count = 0;
    while (scan.scanNext(rid)) { scan.deleteRecord(); ++count; }
    output << count << " row(s) deleted.\n";
}
}
