#include "btree.h"
#include <climits>
#include <cstring>

namespace arc {
namespace {
constexpr int LEAF_TYPE = 1;
constexpr int INTERNAL_TYPE = 2;
constexpr int NODE_HEADER = 20;
constexpr int LEAF_ENTRY = 12;
constexpr int INTERNAL_ENTRY = 16;
constexpr int MAX_LEAF = (PAGESIZE - NODE_HEADER) / LEAF_ENTRY;
constexpr int MAX_INTERNAL = (PAGESIZE - NODE_HEADER - 4) / INTERNAL_ENTRY;

struct Entry {
    int32_t key = 0;
    RID rid;
};

struct LeafNode {
    int pageNo = -1;
    int parent = -1;
    int next = -1;
    std::vector<Entry> entries;
};

struct InternalNode {
    int pageNo = -1;
    int parent = -1;
    std::vector<Entry> keys;
    std::vector<int> children;
};

int compare(int32_t leftKey, RID leftRid, int32_t rightKey, RID rightRid) {
    if (leftKey != rightKey) return leftKey < rightKey ? -1 : 1;
    if (leftRid.pageNo != rightRid.pageNo) return leftRid.pageNo < rightRid.pageNo ? -1 : 1;
    if (leftRid.slotNo != rightRid.slotNo) return leftRid.slotNo < rightRid.slotNo ? -1 : 1;
    return 0;
}
int compare(const Entry& left, const Entry& right) {
    return compare(left.key, left.rid, right.key, right.rid);
}
RID minRid() { return {INT_MIN, INT_MIN}; }

void checkRid(RID rid) {
    require(rid.pageNo >= 1 && rid.slotNo >= 0, "invalid index RID");
}

void encodeHeader(Page& page, int root, Datatype type, int height, int entries) {
    page.data.fill(0);
    std::memcpy(page.data.data(), "ARCBIDX1", 8);
    writeI32(page.data.data() + 8, root);
    writeI32(page.data.data() + 12, static_cast<int>(type));
    writeI32(page.data.data() + 16, height);
    writeI32(page.data.data() + 20, entries);
}

void writeNodeHeader(Page& page, int type, int parent, int count, int next) {
    page.data.fill(0);
    writeI32(page.data.data(), type);
    writeI32(page.data.data() + 4, parent);
    writeI32(page.data.data() + 8, count);
    writeI32(page.data.data() + 12, next);
}

void encodeLeaf(Page& page, const LeafNode& node) {
    require(node.entries.size() <= size_t(MAX_LEAF), "leaf overflow");
    writeNodeHeader(page, LEAF_TYPE, node.parent, static_cast<int>(node.entries.size()), node.next);
    for (size_t i = 0; i < node.entries.size(); ++i) {
        char* p = page.data.data() + NODE_HEADER + int(i) * LEAF_ENTRY;
        writeI32(p, node.entries[i].key);
        writeI32(p + 4, node.entries[i].rid.pageNo);
        writeI32(p + 8, node.entries[i].rid.slotNo);
    }
}

void encodeInternal(Page& page, const InternalNode& node) {
    require(!node.children.empty() && node.children.size() == node.keys.size() + 1,
            "invalid internal node");
    require(node.keys.size() <= size_t(MAX_INTERNAL), "internal overflow");
    writeNodeHeader(page, INTERNAL_TYPE, node.parent, static_cast<int>(node.keys.size()), INVALID_PAGE);
    writeI32(page.data.data() + NODE_HEADER, node.children[0]);
    for (size_t i = 0; i < node.keys.size(); ++i) {
        char* p = page.data.data() + NODE_HEADER + 4 + int(i) * INTERNAL_ENTRY;
        writeI32(p, node.keys[i].key);
        writeI32(p + 4, node.keys[i].rid.pageNo);
        writeI32(p + 8, node.keys[i].rid.slotNo);
        writeI32(p + 12, node.children[i + 1]);
    }
}

int nodeType(const Page& page) { return readI32(page.data.data()); }

LeafNode decodeLeaf(const Page& page, int pageNo) {
    require(nodeType(page) == LEAF_TYPE, "expected B+ tree leaf");
    LeafNode node;
    node.pageNo = pageNo;
    node.parent = readI32(page.data.data() + 4);
    int count = readI32(page.data.data() + 8);
    node.next = readI32(page.data.data() + 12);
    require(count >= 0 && count <= MAX_LEAF, "invalid leaf entry count");
    require(node.next == INVALID_PAGE || node.next >= 1, "invalid leaf sibling");
    node.entries.resize(size_t(count));
    for (int i = 0; i < count; ++i) {
        const char* p = page.data.data() + NODE_HEADER + i * LEAF_ENTRY;
        node.entries[size_t(i)] = {readI32(p), {readI32(p + 4), readI32(p + 8)}};
        checkRid(node.entries[size_t(i)].rid);
        if (i) require(compare(node.entries[size_t(i - 1)], node.entries[size_t(i)]) < 0,
                       "leaf entries are not strictly ordered");
    }
    return node;
}

InternalNode decodeInternal(const Page& page, int pageNo) {
    require(nodeType(page) == INTERNAL_TYPE, "expected B+ tree internal node");
    InternalNode node;
    node.pageNo = pageNo;
    node.parent = readI32(page.data.data() + 4);
    int count = readI32(page.data.data() + 8);
    require(count >= 0 && count <= MAX_INTERNAL, "invalid internal key count");
    node.keys.resize(size_t(count));
    node.children.resize(size_t(count) + 1);
    node.children[0] = readI32(page.data.data() + NODE_HEADER);
    require(node.children[0] >= 1, "invalid internal child");
    for (int i = 0; i < count; ++i) {
        const char* p = page.data.data() + NODE_HEADER + 4 + i * INTERNAL_ENTRY;
        node.keys[size_t(i)] = {readI32(p), {readI32(p + 4), readI32(p + 8)}};
        checkRid(node.keys[size_t(i)].rid);
        node.children[size_t(i) + 1] = readI32(p + 12);
        require(node.children[size_t(i) + 1] >= 1, "invalid internal child");
        if (i) require(compare(node.keys[size_t(i - 1)], node.keys[size_t(i)]) < 0,
                       "internal keys are not strictly ordered");
    }
    return node;
}

LeafNode loadLeaf(BufMgr& buffers, const std::shared_ptr<File>& file, int pageNo) {
    PagePin pin(buffers, file, pageNo);
    return decodeLeaf(pin.page(), pageNo);
}
InternalNode loadInternal(BufMgr& buffers, const std::shared_ptr<File>& file, int pageNo) {
    PagePin pin(buffers, file, pageNo);
    return decodeInternal(pin.page(), pageNo);
}
int loadType(BufMgr& buffers, const std::shared_ptr<File>& file, int pageNo) {
    PagePin pin(buffers, file, pageNo);
    int type = nodeType(pin.page());
    require(type == LEAF_TYPE || type == INTERNAL_TYPE, "invalid B+ tree node type");
    return type;
}
void storeLeaf(BufMgr& buffers, const std::shared_ptr<File>& file, const LeafNode& node) {
    PagePin pin(buffers, file, node.pageNo);
    encodeLeaf(pin.page(), node);
    pin.markDirty();
}
void storeInternal(BufMgr& buffers, const std::shared_ptr<File>& file, const InternalNode& node) {
    PagePin pin(buffers, file, node.pageNo);
    encodeInternal(pin.page(), node);
    pin.markDirty();
}
int allocLeaf(BufMgr& buffers, const std::shared_ptr<File>& file, LeafNode node) {
    int pageNo;
    Page& page = buffers.allocPage(file, pageNo);
    try {
        node.pageNo = pageNo;
        encodeLeaf(page, node);
    } catch (...) {
        buffers.unPinPage(file, pageNo, false);
        throw;
    }
    buffers.unPinPage(file, pageNo, true);
    return pageNo;
}
int allocInternal(BufMgr& buffers, const std::shared_ptr<File>& file, InternalNode node) {
    int pageNo;
    Page& page = buffers.allocPage(file, pageNo);
    try {
        node.pageNo = pageNo;
        encodeInternal(page, node);
    } catch (...) {
        buffers.unPinPage(file, pageNo, false);
        throw;
    }
    buffers.unPinPage(file, pageNo, true);
    return pageNo;
}
void setParent(BufMgr& buffers, const std::shared_ptr<File>& file, int pageNo, int parent) {
    int type = loadType(buffers, file, pageNo);
    if (type == LEAF_TYPE) {
        LeafNode node = loadLeaf(buffers, file, pageNo);
        node.parent = parent;
        storeLeaf(buffers, file, node);
    } else {
        InternalNode node = loadInternal(buffers, file, pageNo);
        node.parent = parent;
        storeInternal(buffers, file, node);
    }
}

int childIndex(const InternalNode& node, int32_t key, RID rid) {
    int index = 0;
    while (index < int(node.keys.size()) && compare(key, rid, node.keys[size_t(index)].key,
                                                    node.keys[size_t(index)].rid) >= 0)
        ++index;
    return index;
}

bool belowLower(const Entry& entry, const std::optional<BTreeBound>& lower) {
    if (!lower) return false;
    if (entry.key != lower->key) return entry.key < lower->key;
    return !lower->inclusive;
}
bool aboveUpper(const Entry& entry, const std::optional<BTreeBound>& upper) {
    if (!upper) return false;
    if (entry.key != upper->key) return entry.key > upper->key;
    return !upper->inclusive;
}
}

void createBTreeFile(DB& db, BufMgr& buffers, const std::string& name) {
    db.createFile(name);
    try {
        auto file = db.openFile(name);
        int headerNo, rootNo;
        buffers.allocPage(file, headerNo);
        buffers.unPinPage(file, headerNo, false);
        LeafNode root;
        root.parent = INVALID_PAGE;
        root.next = INVALID_PAGE;
        rootNo = allocLeaf(buffers, file, root);
        PagePin header(buffers, file, headerNo);
        encodeHeader(header.page(), rootNo, Datatype::INTEGER, 1, 0);
        header.markDirty();
    } catch (...) {
        auto file = db.openFile(name);
        buffers.flushFile(file);
        file.reset();
        db.destroyFile(name);
        throw;
    }
}

void destroyBTreeFile(DB& db, BufMgr& buffers, const std::string& name) {
    auto file = db.openFile(name);
    buffers.flushFile(file);
    file.reset();
    db.destroyFile(name);
}

BTree::BTree(DB& db, BufMgr& buffers, const std::string& name)
    : buffers_(buffers), file_(db.openFile(name)), headerPageNo_(file_->getFirstPage()) {
    header();
}

BTree::Header BTree::header() const {
    PagePin pin(buffers_, file_, headerPageNo_);
    const char* p = pin.page().data.data();
    require(std::memcmp(p, "ARCBIDX1", 8) == 0, "invalid B+ tree header");
    Header h;
    h.rootPage = readI32(p + 8);
    h.keyType = static_cast<Datatype>(readI32(p + 12));
    h.height = readI32(p + 16);
    h.entryCount = readI32(p + 20);
    require(h.rootPage > headerPageNo_ && h.keyType == Datatype::INTEGER && h.height >= 1 &&
            h.entryCount >= 0, "invalid B+ tree metadata");
    return h;
}

void BTree::setHeader(const Header& h) {
    PagePin pin(buffers_, file_, headerPageNo_);
    encodeHeader(pin.page(), h.rootPage, h.keyType, h.height, h.entryCount);
    pin.markDirty();
}

int BTree::rootPage() const { return header().rootPage; }
int BTree::height() const { return header().height; }
int BTree::entryCount() const { return header().entryCount; }
Datatype BTree::keyType() const { return header().keyType; }

int BTree::findLeaf(int32_t key, RID rid) const {
    Header h = header();
    int pageNo = h.rootPage;
    for (int level = 1; level < h.height; ++level) {
        InternalNode node = loadInternal(buffers_, file_, pageNo);
        pageNo = node.children[size_t(childIndex(node, key, rid))];
    }
    require(loadType(buffers_, file_, pageNo) == LEAF_TYPE, "B+ tree leaf level is corrupt");
    return pageNo;
}

int BTree::leftmostLeaf() const {
    Header h = header();
    int pageNo = h.rootPage;
    for (int level = 1; level < h.height; ++level) {
        InternalNode node = loadInternal(buffers_, file_, pageNo);
        pageNo = node.children[0];
    }
    return pageNo;
}

void BTree::insert(int32_t key, RID rid) {
    checkRid(rid);
    Header h = header();
    require(h.entryCount < INT32_MAX, "too many index entries");
    int leafNo = findLeaf(key, rid);
    LeafNode leaf = loadLeaf(buffers_, file_, leafNo);
    Entry entry{key, rid};
    auto pos = leaf.entries.begin();
    while (pos != leaf.entries.end() && compare(*pos, entry) < 0) ++pos;
    require(pos == leaf.entries.end() || compare(*pos, entry) != 0, "duplicate index entry");
    leaf.entries.insert(pos, entry);

    int splitPage = INVALID_PAGE;
    Entry separator{};
    if (int(leaf.entries.size()) <= MAX_LEAF) {
        storeLeaf(buffers_, file_, leaf);
    } else {
        size_t mid = leaf.entries.size() / 2;
        LeafNode right;
        right.parent = leaf.parent;
        right.next = leaf.next;
        right.entries.assign(leaf.entries.begin() + int(mid), leaf.entries.end());
        leaf.entries.resize(mid);
        int rightNo = allocLeaf(buffers_, file_, right);
        leaf.next = rightNo;
        storeLeaf(buffers_, file_, leaf);
        separator = right.entries.front();
        splitPage = rightNo;
    }

    int current = leafNo;
    int parent = leaf.parent;
    while (splitPage != INVALID_PAGE) {
        if (parent == INVALID_PAGE) {
            InternalNode root;
            root.parent = INVALID_PAGE;
            root.keys = {separator};
            root.children = {current, splitPage};
            int rootNo = allocInternal(buffers_, file_, root);
            setParent(buffers_, file_, current, rootNo);
            setParent(buffers_, file_, splitPage, rootNo);
            h.rootPage = rootNo;
            ++h.height;
            break;
        }
        InternalNode node = loadInternal(buffers_, file_, parent);
        int index = childIndex(node, separator.key, separator.rid);
        node.keys.insert(node.keys.begin() + index, separator);
        node.children.insert(node.children.begin() + index + 1, splitPage);
        setParent(buffers_, file_, splitPage, parent);
        if (int(node.keys.size()) <= MAX_INTERNAL) {
            storeInternal(buffers_, file_, node);
            splitPage = INVALID_PAGE;
            break;
        }
        size_t mid = node.keys.size() / 2;
        separator = node.keys[mid];
        InternalNode right;
        right.parent = node.parent;
        right.keys.assign(node.keys.begin() + int(mid) + 1, node.keys.end());
        right.children.assign(node.children.begin() + int(mid) + 1, node.children.end());
        node.keys.resize(mid);
        node.children.resize(mid + 1);
        int rightNo = allocInternal(buffers_, file_, right);
        storeInternal(buffers_, file_, node);
        for (int child : right.children) setParent(buffers_, file_, child, rightNo);
        current = parent;
        parent = node.parent;
        splitPage = rightNo;
    }

    ++h.entryCount;
    setHeader(h);
}

void BTree::remove(int32_t key, RID rid) {
    checkRid(rid);
    Header h = header();
    int leafNo = findLeaf(key, rid);
    LeafNode leaf = loadLeaf(buffers_, file_, leafNo);
    Entry target{key, rid};
    auto pos = leaf.entries.begin();
    while (pos != leaf.entries.end() && compare(*pos, target) < 0) ++pos;
    require(pos != leaf.entries.end() && compare(*pos, target) == 0, "index entry not found");
    leaf.entries.erase(pos);
    storeLeaf(buffers_, file_, leaf);
    --h.entryCount;
    setHeader(h);
}

std::vector<RID> BTree::lookup(int32_t key) const {
    std::vector<RID> result;
    BTreeScan scan(*this);
    scan.start(BTreeBound{key, true}, BTreeBound{key, true});
    int32_t found;
    RID rid;
    while (scan.next(found, rid)) result.push_back(rid);
    scan.end();
    return result;
}

BTreeScan::BTreeScan(const BTree& tree) : tree_(tree) {}

void BTreeScan::readLeaf(int pageNo) {
    LeafNode leaf = loadLeaf(tree_.buffers_, tree_.file_, pageNo);
    entries_.clear();
    for (const auto& entry : leaf.entries) entries_.push_back({entry.key, entry.rid});
    index_ = 0;
    nextPage_ = leaf.next;
}

void BTreeScan::start(std::optional<BTreeBound> lower, std::optional<BTreeBound> upper) {
    end();
    if (lower && upper) require(lower->key <= upper->key, "invalid B+ tree range");
    lower_ = lower;
    upper_ = upper;
    int pageNo;
    if (!lower) pageNo = tree_.leftmostLeaf();
    else if (lower->inclusive) pageNo = tree_.findLeaf(lower->key, minRid());
    else if (lower->key == INT_MAX) pageNo = INVALID_PAGE;
    else pageNo = tree_.findLeaf(lower->key + 1, minRid());
    if (pageNo == INVALID_PAGE) {
        active_ = true;
        nextPage_ = INVALID_PAGE;
        return;
    }
    readLeaf(pageNo);
    active_ = true;
}

bool BTreeScan::next(int32_t& key, RID& rid) {
    require(active_, "B+ tree scan has not been started");
    while (true) {
        while (index_ < entries_.size()) {
            Entry entry{entries_[index_].first, entries_[index_].second};
            ++index_;
            if (belowLower(entry, lower_)) continue;
            if (aboveUpper(entry, upper_)) return false;
            key = entry.key;
            rid = entry.rid;
            return true;
        }
        if (nextPage_ == INVALID_PAGE) return false;
        readLeaf(nextPage_);
    }
}

void BTreeScan::end() {
    entries_.clear();
    index_ = 0;
    nextPage_ = INVALID_PAGE;
    active_ = false;
}
}
