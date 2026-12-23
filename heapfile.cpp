#include "heapfile.h"
#include <cmath>
#include <cstring>
#include <limits>

namespace arc {
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559);
float readFloat(const char* p) {
    uint32_t bits = readU32(p);
    float value;
    std::memcpy(&value, &bits, 4);
    return value;
}
void writeFloat(char* p, float value) {
    uint32_t bits;
    std::memcpy(&bits, &value, 4);
    writeU32(p, bits);
}
bool Filter::matches(const Record& record) const {
    require(offset >= 0 && length > 0 && size_t(offset) + size_t(length) <= record.size(),
            "filter is outside record");
    require(value.size() == size_t(length), "invalid filter value length");
    const char* field = record.data() + offset;
    int comparison;
    if (type == Datatype::STRING) comparison = std::memcmp(field, value.data(), length);
    else {
        require(length == 4, "numeric filter length must be four");
        if (type == Datatype::INTEGER) {
            int32_t a = readI32(field), b = readI32(value.data());
            comparison = (a > b) - (a < b);
        } else {
            require(type == Datatype::FLOAT, "invalid filter type");
            float a = readFloat(field), b = readFloat(value.data());
            require(std::isfinite(a) && std::isfinite(b), "non-finite real value");
            comparison = (a > b) - (a < b);
        }
    }
    switch (op) {
        case Operator::EQ: return comparison == 0;
        case Operator::NE: return comparison != 0;
        case Operator::LT: return comparison < 0;
        case Operator::LE: return comparison <= 0;
        case Operator::GT: return comparison > 0;
        case Operator::GE: return comparison >= 0;
    }
    throw std::runtime_error("invalid comparison operator");
}
namespace {
void encodeHeader(Page& page, const FileHdrPage& header) {
    page.data.fill(0);
    std::memcpy(page.data.data(), "ARCHEAP1", 8);
    writeI32(page.data.data() + 8, header.firstPage);
    writeI32(page.data.data() + 12, header.lastPage);
    writeI32(page.data.data() + 16, header.pageCnt);
    writeI32(page.data.data() + 20, header.recCnt);
}
}
void createHeapFile(DB& db, BufMgr& buffers, const std::string& name) {
    db.createFile(name);
    try {
        auto file = db.openFile(name);
        int headerNo, dataNo;
        buffers.allocPage(file, headerNo);
        buffers.unPinPage(file, headerNo, false);
        Page& data = buffers.allocPage(file, dataNo);
        data.init(dataNo);
        buffers.unPinPage(file, dataNo, true);
        PagePin header(buffers, file, headerNo);
        encodeHeader(header.page(), {dataNo, dataNo, 1, 0});
        header.markDirty();
    } catch (...) {
        // Release any cached pages before removing a partially created file.
        auto file = db.openFile(name);
        buffers.flushFile(file);
        file.reset();
        db.destroyFile(name);
        throw;
    }
}
void destroyHeapFile(DB& db, BufMgr& buffers, const std::string& name) {
    auto file = db.openFile(name);
    buffers.flushFile(file);
    file.reset();
    db.destroyFile(name);
}
HeapFile::HeapFile(DB& db, BufMgr& buffers, const std::string& name)
    : buffers_(buffers), file_(db.openFile(name)), headerPageNo_(file_->getFirstPage()) {
    header();
}
FileHdrPage HeapFile::header() const {
    PagePin pin(buffers_, file_, headerPageNo_);
    const char* p = pin.page().data.data();
    require(std::memcmp(p, "ARCHEAP1", 8) == 0, "invalid heap header");
    FileHdrPage h{readI32(p + 8), readI32(p + 12), readI32(p + 16), readI32(p + 20)};
    require(h.firstPage > headerPageNo_ && h.lastPage > headerPageNo_ && h.pageCnt > 0 && h.recCnt >= 0,
            "invalid heap metadata");
    return h;
}
void HeapFile::setHeader(const FileHdrPage& h) {
    PagePin pin(buffers_, file_, headerPageNo_);
    encodeHeader(pin.page(), h);
    pin.markDirty();
}
int HeapFile::getRecCnt() const { return header().recCnt; }
Record HeapFile::getRecord(RID rid) const {
    require(rid.pageNo != headerPageNo_, "record ID points to heap header");
    PagePin pin(buffers_, file_, rid.pageNo);
    return pin.page().getRecord(rid);
}
void HeapFile::deleteRecord(RID rid) {
    auto h = header();
    require(rid.pageNo != headerPageNo_, "record ID points to heap header");
    {
        PagePin pin(buffers_, file_, rid.pageNo);
        pin.page().deleteRecord(rid);
        pin.markDirty();
    }
    --h.recCnt;
    setHeader(h);
}
RID InsertFileScan::insertRecord(const Record& record) {
    require(!record.empty() && record.size() <= Page::maxRecordSize(), "invalid record size");
    auto h = header();
    require(h.recCnt < INT32_MAX, "too many records");
    RID rid;
    int number = h.firstPage;
    for (int visited = 0; number != -1; ++visited) {
        require(visited < h.pageCnt, "cyclic heap page list");
        bool inserted;
        {
            PagePin pin(buffers_, file_, number);
            inserted = pin.page().insertRecord(record, rid);
            if (inserted) pin.markDirty();
            number = pin.page().nextPage();
        }
        if (inserted) {
            ++h.recCnt;
            setHeader(h);
            return rid;
        }
    }
    int newNo;
    Page& page = buffers_.allocPage(file_, newNo);
    page.init(newNo);
    page.insertRecord(record, rid);
    buffers_.unPinPage(file_, newNo, true);
    {
        PagePin tail(buffers_, file_, h.lastPage);
        tail.page().setNextPage(newNo);
        tail.markDirty();
    }
    h.lastPage = newNo;
    ++h.pageCnt;
    ++h.recCnt;
    setHeader(h);
    return rid;
}
void HeapFileScan::startScan(std::optional<Filter> filter) {
    endScan();
    if (filter) {
        require(filter->offset >= 0 && filter->length > 0 &&
                filter->length <= Page::maxRecordSize() &&
                filter->offset <= Page::maxRecordSize() - filter->length &&
                filter->value.size() == size_t(filter->length), "invalid scan filter");
        Record test(size_t(filter->offset) + size_t(filter->length), 0);
        filter->matches(test);
    }
    nextPageNo_ = header().firstPage;
    filter_ = std::move(filter);
    active_ = true;
}
bool HeapFileScan::scanNext(RID& rid) {
    require(active_, "scan has not been started");
    while (currentPage_ || nextPageNo_ != -1) {
        if (!currentPage_) {
            currentPage_ = std::make_unique<PagePin>(buffers_, file_, nextPageNo_);
            current_ = {nextPageNo_, -1};
            nextPageNo_ = currentPage_->page().nextPage();
        }
        RID candidate;
        while (currentPage_->page().nextRecord(current_.slotNo, candidate)) {
            current_ = candidate;
            if (!filter_ || filter_->matches(currentPage_->page().getRecord(candidate))) {
                rid = candidate;
                return true;
            }
        }
        currentPage_.reset();
    }
    current_ = {};
    return false;
}
Record HeapFileScan::getRecord() const {
    require(bool(currentPage_) && current_.slotNo >= 0, "scan has no current record");
    return currentPage_->page().getRecord(current_);
}
void HeapFileScan::deleteRecord() {
    require(bool(currentPage_) && current_.slotNo >= 0, "scan has no current record");
    // Read metadata before mutating the page, so buffer exhaustion is harmless.
    auto h = header();
    currentPage_->page().deleteRecord(current_);
    currentPage_->markDirty();
    --h.recCnt;
    setHeader(h);
}
void HeapFileScan::endScan() {
    currentPage_.reset();
    current_ = {};
    nextPageNo_ = -1;
    active_ = false;
}
}
