#include "buf.h"
#include <iostream>

namespace arc {
BufMgr::BufMgr(size_t frames) : bufPool_(frames), bufTable_(frames), clockHand_(frames - 1) {
    require(frames > 0, "buffer pool must have at least one frame");
}
BufMgr::~BufMgr() {
    try { flushAll(); }
    catch (const std::exception& e) { std::cerr << "buffer shutdown: " << e.what() << '\n'; }
}
size_t BufMgr::allocBuf() {
    // Two revolutions allow every unpinned frame a second chance.
    for (size_t visited = 0; visited < 2 * bufTable_.size(); ++visited) {
        clockHand_ = (clockHand_ + 1) % bufTable_.size();
        auto& desc = bufTable_[clockHand_];
        if (desc.pinCnt) continue;
        if (desc.refbit) { desc.refbit = false; continue; }
        if (desc.file) {
            if (desc.dirty) desc.file->writePage(desc.pageNo, bufPool_[clockHand_]);
            hashTable_.erase({desc.file.get(), desc.pageNo});
        }
        desc = {};
        return clockHand_;
    }
    throw std::runtime_error("buffer pool exhausted: all pages are pinned");
}
Page& BufMgr::readPage(const std::shared_ptr<File>& file, int pageNo) {
    require(bool(file), "null file handle");
    auto it = hashTable_.find({file.get(), pageNo});
    if (it != hashTable_.end()) {
        auto& desc = bufTable_[it->second];
        ++desc.pinCnt;
        desc.refbit = true;
        return bufPool_[it->second];
    }
    size_t frame = allocBuf();
    file->readPage(pageNo, bufPool_[frame]);
    hashTable_.emplace(BufKey{file.get(), pageNo}, frame);
    bufTable_[frame] = {file, pageNo, 1, false, true};
    return bufPool_[frame];
}
Page& BufMgr::allocPage(const std::shared_ptr<File>& file, int& pageNo) {
    require(bool(file), "null file handle");
    size_t frame = allocBuf();
    int number = file->allocatePage();
    bufPool_[frame] = {};
    hashTable_.emplace(BufKey{file.get(), number}, frame);
    bufTable_[frame] = {file, number, 1, false, true};
    pageNo = number;
    return bufPool_[frame];
}
void BufMgr::unPinPage(const std::shared_ptr<File>& file, int pageNo, bool dirty) {
    auto it = hashTable_.find({file.get(), pageNo});
    require(it != hashTable_.end(), "page is not buffered");
    auto& desc = bufTable_[it->second];
    require(desc.pinCnt > 0, "page is not pinned");
    --desc.pinCnt;
    desc.dirty = desc.dirty || dirty;
}
void BufMgr::flushFile(const std::shared_ptr<File>& file) {
    require(bool(file), "null file handle");
    for (const auto& desc : bufTable_)
        require(desc.file != file || !desc.pinCnt, "cannot flush a pinned page");
    for (size_t i = 0; i < bufTable_.size(); ++i) {
        auto& desc = bufTable_[i];
        if (desc.file != file) continue;
        if (desc.dirty) file->writePage(desc.pageNo, bufPool_[i]);
        hashTable_.erase({file.get(), desc.pageNo});
        desc = {};
    }
    file->sync();
}
void BufMgr::flushAll() {
    for (const auto& desc : bufTable_) require(!desc.pinCnt, "cannot flush a pinned page");
    std::set<std::shared_ptr<File>> files;
    for (const auto& desc : bufTable_) if (desc.file) files.insert(desc.file);
    for (const auto& file : files) flushFile(file);
}
void BufMgr::disposePage(const std::shared_ptr<File>& file, int pageNo) {
    require(bool(file), "null file handle");
    auto it = hashTable_.find({file.get(), pageNo});
    if (it != hashTable_.end()) {
        require(!bufTable_[it->second].pinCnt, "cannot dispose a pinned page");
        file->disposePage(pageNo);
        bufTable_[it->second] = {};
        hashTable_.erase(it);
    } else file->disposePage(pageNo);
}
PagePin::PagePin(BufMgr& manager, std::shared_ptr<File> file, int pageNo)
    : manager_(manager), file_(std::move(file)), pageNo_(pageNo), page_(manager_.readPage(file_, pageNo_)) {}
PagePin::~PagePin() { manager_.unPinPage(file_, pageNo_, dirty_); }
}
