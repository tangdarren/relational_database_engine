#pragma once
#include "buf.h"
#include "heapfile.h"
#include <optional>
#include <vector>

namespace arc {
struct BTreeBound {
    int32_t key = 0;
    bool inclusive = true;
};

void createBTreeFile(DB& db, BufMgr& buffers, const std::string& name);
void destroyBTreeFile(DB& db, BufMgr& buffers, const std::string& name);

// Disk-backed B+ tree for signed INT keys. Duplicate keys are stored as
// distinct key/RID pairs. Deletion removes one pair and leaves underfull
// nodes in place; see docs/design.md for the supported invariant.
class BTree {
public:
    BTree(DB& db, BufMgr& buffers, const std::string& name);
    void insert(int32_t key, RID rid);
    void remove(int32_t key, RID rid);
    std::vector<RID> lookup(int32_t key) const;
    int rootPage() const;
    int height() const;
    int entryCount() const;
    Datatype keyType() const;
private:
    friend class BTreeScan;
    struct Header {
        int rootPage = -1;
        Datatype keyType = Datatype::INTEGER;
        int height = 1;
        int entryCount = 0;
    };
    Header header() const;
    void setHeader(const Header& header);
    int findLeaf(int32_t key, RID rid) const;
    int leftmostLeaf() const;

    BufMgr& buffers_;
    std::shared_ptr<File> file_;
    int headerPageNo_;
};

class BTreeScan {
public:
    explicit BTreeScan(const BTree& tree);
    void start(std::optional<BTreeBound> lower = std::nullopt,
               std::optional<BTreeBound> upper = std::nullopt);
    bool next(int32_t& key, RID& rid);
    void end();
private:
    const BTree& tree_;
    std::optional<BTreeBound> lower_;
    std::optional<BTreeBound> upper_;
    std::vector<std::pair<int32_t, RID>> entries_;
    size_t index_ = 0;
    int nextPage_ = -1;
    bool active_ = false;
    void readLeaf(int pageNo);
};
}
