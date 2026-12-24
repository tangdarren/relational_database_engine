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
void printRow(std::ostream& output, const std::vector<AttrDesc>& projection, const Record& record) {
    for (size_t i = 0; i < projection.size(); ++i) {
        if (i) output << " | ";
        printValue(output, projection[i], record);
    }
    output << '\n';
}
int32_t intKey(const Record& record, const AttrDesc& attr) {
    require(attr.attrType == Datatype::INTEGER && size_t(attr.attrOffset + 4) <= record.size(),
            "index key is not an INT field");
    return readI32(record.data() + attr.attrOffset);
}
bool indexable(Operator op) {
    return op == Operator::EQ || op == Operator::LT || op == Operator::LE ||
           op == Operator::GT || op == Operator::GE;
}
void indexBounds(Operator op, int32_t key, std::optional<BTreeBound>& lower, std::optional<BTreeBound>& upper) {
    if (op == Operator::EQ) { lower = BTreeBound{key, true}; upper = BTreeBound{key, true}; }
    else if (op == Operator::GE) lower = BTreeBound{key, true};
    else if (op == Operator::GT) lower = BTreeBound{key, false};
    else if (op == Operator::LE) upper = BTreeBound{key, true};
    else if (op == Operator::LT) upper = BTreeBound{key, false};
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
    if (statement.kind == Statement::Kind::CREATE_INDEX) {
        QU_CreateIndex(statement, output);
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
std::optional<IndexDesc> Database::usableIndex(const Statement& statement, const RelDesc& schema) const {
    if (!statement.condition || !indexable(statement.condition->op)) return std::nullopt;
    const auto& attr = schema.attribute(columnName(statement.condition->column, schema));
    if (attr.attrType != Datatype::INTEGER) return std::nullopt;
    return catalog_.indexFor(schema.relName, attr.attrName);
}
void Database::insertIndexEntries(const RelDesc& schema, const Record& record, RID rid) {
    for (const auto& index : catalog_.indexesOn(schema.relName)) {
        BTree tree(db_, buffers_, catalog_.indexPath(index.indexName));
        tree.insert(intKey(record, schema.attribute(index.attrName)), rid);
    }
}
void Database::deleteIndexEntries(const RelDesc& schema, const Record& record, RID rid) {
    for (const auto& index : catalog_.indexesOn(schema.relName)) {
        BTree tree(db_, buffers_, catalog_.indexPath(index.indexName));
        tree.remove(intKey(record, schema.attribute(index.attrName)), rid);
    }
}
void Database::QU_CreateIndex(const Statement& statement, std::ostream& output) {
    require(statement.columns.size() == 1, "CREATE INDEX needs exactly one column");
    IndexDesc index{statement.indexName, statement.table, statement.columns[0]};
    catalog_.validateNewIndex(index);
    RelDesc schema = catalog_.getInfo(index.relName);
    const AttrDesc& attr = schema.attribute(index.attrName);
    const std::string path = catalog_.indexPath(index.indexName);
    if (std::filesystem::exists(path)) destroyBTreeFile(db_, buffers_, path);
    createBTreeFile(db_, buffers_, path);
    try {
        {
            BTree tree(db_, buffers_, path);
            HeapFileScan scan(db_, buffers_, catalog_.relationPath(schema.relName));
            scan.startScan();
            RID rid;
            while (scan.scanNext(rid)) tree.insert(intKey(scan.getRecord(), attr), rid);
        }
        catalog_.addIndex(index);
    } catch (...) {
        try { destroyBTreeFile(db_, buffers_, path); } catch (...) {}
        throw;
    }
    output << "Index created.\n";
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
    RID rid = insert.insertRecord(record);
    insertIndexEntries(schema, record, rid);
    output << "1 row inserted.\n";
}
void Database::QU_Select(const Statement& statement, const RelDesc& schema, std::ostream& output) {
    std::vector<AttrDesc> projection;
    if (statement.allColumns) projection = schema.attrs;
    else for (const auto& name : statement.columns) projection.push_back(schema.attribute(columnName(name, schema)));
    auto filter = makeFilter(statement, schema);
    for (size_t i = 0; i < projection.size(); ++i) {
        if (i) output << " | ";
        output << projection[i].attrName;
    }
    output << '\n';
    size_t count = 0;
    if (auto index = usableIndex(statement, schema)) {
        HeapFile heap(db_, buffers_, catalog_.relationPath(schema.relName));
        BTree tree(db_, buffers_, catalog_.indexPath(index->indexName));
        std::optional<BTreeBound> lower, upper;
        indexBounds(statement.condition->op, readI32(filter->value.data()), lower, upper);
        BTreeScan scan(tree);
        scan.start(lower, upper);
        int32_t key;
        RID rid;
        while (scan.next(key, rid)) {
            Record record = heap.getRecord(rid);
            require(record.size() == size_t(schema.recordLength()), "record length does not match schema");
            if (filter && !filter->matches(record)) continue;
            printRow(output, projection, record);
            ++count;
        }
        scan.end();
    } else {
        HeapFileScan scan(db_, buffers_, catalog_.relationPath(schema.relName));
        scan.startScan(filter);
        RID rid;
        while (scan.scanNext(rid)) {
            Record record = scan.getRecord();
            require(record.size() == size_t(schema.recordLength()), "record length does not match schema");
            printRow(output, projection, record);
            ++count;
        }
    }
    output << count << " row(s).\n";
}
void Database::QU_Delete(const Statement& statement, const RelDesc& schema, std::ostream& output) {
    auto filter = makeFilter(statement, schema);
    size_t count = 0;
    if (auto index = usableIndex(statement, schema)) {
        HeapFile heap(db_, buffers_, catalog_.relationPath(schema.relName));
        BTree tree(db_, buffers_, catalog_.indexPath(index->indexName));
        std::optional<BTreeBound> lower, upper;
        indexBounds(statement.condition->op, readI32(filter->value.data()), lower, upper);
        std::vector<RID> matches;
        BTreeScan scan(tree);
        scan.start(lower, upper);
        int32_t key;
        RID rid;
        while (scan.next(key, rid)) matches.push_back(rid);
        scan.end();
        for (RID match : matches) {
            Record record = heap.getRecord(match);
            if (filter && !filter->matches(record)) continue;
            heap.deleteRecord(match);
            deleteIndexEntries(schema, record, match);
            ++count;
        }
    } else {
        HeapFileScan scan(db_, buffers_, catalog_.relationPath(schema.relName));
        scan.startScan(filter);
        RID rid;
        while (scan.scanNext(rid)) {
            Record record = scan.getRecord();
            scan.deleteRecord();
            deleteIndexEntries(schema, record, rid);
            ++count;
        }
    }
    output << count << " row(s) deleted.\n";
}
}
