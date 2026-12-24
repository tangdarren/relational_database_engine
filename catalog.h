#pragma once
#include "heapfile.h"
#include <optional>

namespace arc {
constexpr int MAXNAME = 32;
constexpr int MAXSTRINGLEN = 255;
struct AttrDesc {
    std::string attrName;
    Datatype attrType;
    int attrLen;
    int attrOffset = 0;
};
struct RelDesc {
    std::string relName;
    std::vector<AttrDesc> attrs;
    int recordLength() const;
    const AttrDesc& attribute(const std::string& name) const;
};
bool validName(const std::string& name);
bool systemTable(const std::string& name);

struct IndexDesc {
    std::string indexName;
    std::string relName;
    std::string attrName;
};

// The catalogs are ordinary heap files, including descriptions of themselves.
class Catalog {
public:
    Catalog(DB& db, BufMgr& buffers, const std::string& directory);
    RelDesc getInfo(const std::string& name) const;
    void createRel(RelDesc schema);
    std::string relationPath(const std::string& name) const;
    std::string indexPath(const std::string& name) const;
    bool indexExists(const std::string& name) const;
    std::optional<IndexDesc> indexFor(const std::string& relName, const std::string& attrName) const;
    std::vector<IndexDesc> indexesOn(const std::string& relName) const;
    void addIndex(const IndexDesc& index);
    void validateNewIndex(const IndexDesc& index) const;
private:
    DB& db_;
    BufMgr& buffers_;
    std::filesystem::path directory_;
    void addInfo(const RelDesc& schema);
    bool exists(const std::string& name) const;
    void ensureIndexCatalog();
};
}
