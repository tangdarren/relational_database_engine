#pragma once
#include "db.h"
#include <unordered_map>

namespace arc {
struct BufDesc {
    std::shared_ptr<File> file;
    int pageNo = -1;
    unsigned pinCnt = 0;
    bool dirty = false;
    bool refbit = false;
};
struct BufKey {
    File* file;
    int pageNo;
    bool operator==(const BufKey& other) const { return file == other.file && pageNo == other.pageNo; }
};
struct BufKeyHash {
    size_t operator()(const BufKey& key) const {
        return std::hash<File*>{}(key.file) ^ (std::hash<int>{}(key.pageNo) << 1);
    }
};
using BufHashTbl = std::unordered_map<BufKey, size_t, BufKeyHash>;
class BufMgr {
public:
    explicit BufMgr(size_t frames = 64);
    ~BufMgr();
    BufMgr(const BufMgr&) = delete;
    BufMgr& operator=(const BufMgr&) = delete;
    Page& readPage(const std::shared_ptr<File>& file, int pageNo);
    Page& allocPage(const std::shared_ptr<File>& file, int& pageNo);
    void unPinPage(const std::shared_ptr<File>& file, int pageNo, bool dirty);
    void flushFile(const std::shared_ptr<File>& file);
    void flushAll();
    void disposePage(const std::shared_ptr<File>& file, int pageNo);
private:
    std::vector<Page> bufPool_;
    std::vector<BufDesc> bufTable_;
    BufHashTbl hashTable_;
    size_t clockHand_;
    size_t allocBuf();
};

// A local pin is released even when a higher layer throws an error.
class PagePin {
public:
    PagePin(BufMgr& manager, std::shared_ptr<File> file, int pageNo);
    ~PagePin();
    PagePin(const PagePin&) = delete;
    PagePin& operator=(const PagePin&) = delete;
    Page& page() { return page_; }
    void markDirty() { dirty_ = true; }
private:
    BufMgr& manager_;
    std::shared_ptr<File> file_;
    int pageNo_;
    Page& page_;
    bool dirty_ = false;
};
}
