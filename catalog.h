#pragma once
#include "heapfile.h"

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

// The two catalogs are ordinary heap files, including descriptions of themselves.
class Catalog {
public:
    Catalog(DB& db, BufMgr& buffers, const std::string& directory);
    RelDesc getInfo(const std::string& name) const;
    void createRel(RelDesc schema);
    std::string relationPath(const std::string& name) const;
private:
    DB& db_;
    BufMgr& buffers_;
    std::filesystem::path directory_;
    void addInfo(const RelDesc& schema);
    bool exists(const std::string& name) const;
};
}
