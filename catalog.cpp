#include "catalog.h"
#include <algorithm>
#include <cctype>
#include <set>

namespace arc {
namespace {
std::string readName(const char* p) {
    int length = 0;
    while (length < MAXNAME && p[length]) ++length;
    return std::string(p, p + length);
}
void writeName(char* p, const std::string& name) {
    std::fill(p, p + MAXNAME, 0);
    std::copy(name.begin(), name.end(), p);
}
RelDesc relcatSchema() {
    return {"relcat", {{"relname", Datatype::STRING, 32, 0},
                       {"attrcnt", Datatype::INTEGER, 4, 32}}};
}
RelDesc attrcatSchema() {
    return {"attrcat", {{"relname", Datatype::STRING, 32, 0},
                        {"attrname", Datatype::STRING, 32, 32},
                        {"attroffset", Datatype::INTEGER, 4, 64},
                        {"attrtype", Datatype::INTEGER, 4, 68},
                        {"attrlen", Datatype::INTEGER, 4, 72}}};
}
}
bool validName(const std::string& name) {
    if (name.empty() || name.size() > MAXNAME) return false;
    auto letter = [](char c) { return (c >= 'a' && c <= 'z') || c == '_'; };
    if (!letter(name[0])) return false;
    for (char c : name) if (!letter(c) && !(c >= '0' && c <= '9')) return false;
    return true;
}
bool systemTable(const std::string& name) { return name == "relcat" || name == "attrcat"; }
int RelDesc::recordLength() const {
    int result = 0;
    for (const auto& attr : attrs) result += attr.attrLen;
    return result;
}
const AttrDesc& RelDesc::attribute(const std::string& name) const {
    for (const auto& attr : attrs) if (attr.attrName == name) return attr;
    throw std::runtime_error("unknown column: " + name);
}
std::string Catalog::relationPath(const std::string& name) const {
    require(validName(name), "invalid table name: " + name);
    return (directory_ / name).string();
}
Catalog::Catalog(DB& db, BufMgr& buffers, const std::string& directory)
    : db_(db), buffers_(buffers), directory_(directory) {
    require(!directory.empty(), "empty database directory");
    bool newDatabase = !std::filesystem::exists(directory_);
    if (!newDatabase) {
        require(std::filesystem::is_directory(directory_), "database path is not a directory");
        // An empty directory may be used for a new database, but a partial one is an error.
        newDatabase = std::filesystem::is_empty(directory_);
    } else std::filesystem::create_directories(directory_);
    if (newDatabase) {
        createHeapFile(db_, buffers_, relationPath("relcat"));
        createHeapFile(db_, buffers_, relationPath("attrcat"));
        addInfo(relcatSchema());
        addInfo(attrcatSchema());
        buffers_.flushAll();
    }
    require(std::filesystem::exists(relationPath("relcat")) &&
            std::filesystem::exists(relationPath("attrcat")), "database catalogs are missing");
    getInfo("relcat");
    getInfo("attrcat");
}
bool Catalog::exists(const std::string& name) const {
    HeapFileScan scan(db_, buffers_, relationPath("relcat"));
    scan.startScan();
    RID rid;
    while (scan.scanNext(rid)) {
        Record record = scan.getRecord();
        require(record.size() == 36, "invalid relation catalog record");
        if (readName(record.data()) == name) return true;
    }
    return false;
}
RelDesc Catalog::getInfo(const std::string& name) const {
    require(validName(name), "invalid table name: " + name);
    int attrCount = -1;
    {
        HeapFileScan scan(db_, buffers_, relationPath("relcat"));
        scan.startScan();
        RID rid;
        while (scan.scanNext(rid)) {
            Record record = scan.getRecord();
            require(record.size() == 36, "invalid relation catalog record");
            if (readName(record.data()) == name) attrCount = readI32(record.data() + 32);
        }
    }
    require(attrCount >= 0, "unknown table: " + name);
    RelDesc schema{name, {}};
    HeapFileScan scan(db_, buffers_, relationPath("attrcat"));
    scan.startScan();
    RID rid;
    while (scan.scanNext(rid)) {
        Record record = scan.getRecord();
        require(record.size() == 76, "invalid attribute catalog record");
        const char* p = record.data();
        if (readName(p) == name) {
            schema.attrs.push_back({readName(p + 32), static_cast<Datatype>(readI32(p + 68)),
                                    readI32(p + 72), readI32(p + 64)});
        }
    }
    require(schema.attrs.size() == size_t(attrCount) && attrCount > 0, "incomplete table schema");
    std::sort(schema.attrs.begin(), schema.attrs.end(), [](const AttrDesc& a, const AttrDesc& b) {
        return a.attrOffset < b.attrOffset;
    });
    int offset = 0;
    std::set<std::string> names;
    for (const auto& attr : schema.attrs) {
        require(validName(attr.attrName) && names.insert(attr.attrName).second &&
                attr.attrOffset == offset, "invalid attribute catalog metadata");
        require((attr.attrType == Datatype::STRING && attr.attrLen >= 1 && attr.attrLen <= MAXSTRINGLEN) ||
                ((attr.attrType == Datatype::INTEGER || attr.attrType == Datatype::FLOAT) && attr.attrLen == 4),
                "invalid catalog attribute type");
        offset += attr.attrLen;
    }
    require(offset <= Page::maxRecordSize(), "schema is too large");
    return schema;
}
void Catalog::addInfo(const RelDesc& schema) {
    InsertFileScan attrs(db_, buffers_, relationPath("attrcat"));
    for (const auto& attr : schema.attrs) {
        Record record(76, 0);
        writeName(record.data(), schema.relName);
        writeName(record.data() + 32, attr.attrName);
        writeI32(record.data() + 64, attr.attrOffset);
        writeI32(record.data() + 68, static_cast<int>(attr.attrType));
        writeI32(record.data() + 72, attr.attrLen);
        attrs.insertRecord(record);
    }
    InsertFileScan relations(db_, buffers_, relationPath("relcat"));
    Record record(36, 0);
    writeName(record.data(), schema.relName);
    writeI32(record.data() + 32, static_cast<int>(schema.attrs.size()));
    relations.insertRecord(record);
}
void Catalog::createRel(RelDesc schema) {
    require(validName(schema.relName) && !systemTable(schema.relName), "invalid or reserved table name");
    require(!exists(schema.relName), "table already exists: " + schema.relName);
    require(!schema.attrs.empty(), "table needs at least one column");
    std::set<std::string> names;
    int offset = 0;
    for (auto& attr : schema.attrs) {
        require(validName(attr.attrName) && names.insert(attr.attrName).second, "invalid or duplicate column name");
        require((attr.attrType == Datatype::STRING && attr.attrLen >= 1 && attr.attrLen <= MAXSTRINGLEN) ||
                ((attr.attrType == Datatype::INTEGER || attr.attrType == Datatype::FLOAT) && attr.attrLen == 4),
                "invalid column type or length");
        attr.attrOffset = offset;
        offset += attr.attrLen;
        require(offset <= Page::maxRecordSize(), "row is too large for a page");
    }
    createHeapFile(db_, buffers_, relationPath(schema.relName));
    addInfo(schema);
}
}
