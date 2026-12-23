#include "page.h"
#include <cstring>
#include <stdexcept>

namespace arc {
void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error(message);
}
uint32_t readU32(const char* p) {
    uint32_t value = 0;
    for (int i = 0; i < 4; ++i)
        value |= uint32_t(static_cast<unsigned char>(p[i])) << (8 * i);
    return value;
}
void writeU32(char* p, uint32_t value) {
    for (int i = 0; i < 4; ++i) p[i] = static_cast<char>((value >> (8 * i)) & 255);
}
int32_t readI32(const char* p) {
    uint32_t bits = readU32(p);
    int32_t value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}
void writeI32(char* p, int32_t value) { writeU32(p, static_cast<uint32_t>(value)); }

// Header: page number, next page, slot count, end of packed records.
void Page::init(int number) {
    data.fill(0);
    writeI32(data.data(), number);
    setNextPage(INVALID_PAGE);
    writeI32(data.data() + 12, 16);
}
int Page::pageNo() const { return readI32(data.data()); }
int Page::nextPage() const { return readI32(data.data() + 4); }
void Page::setNextPage(int number) { writeI32(data.data() + 4, number); }
static int readShort(const char* p) {
    return static_cast<unsigned char>(p[0]) | (static_cast<unsigned char>(p[1]) << 8);
}
static void writeShort(char* p, int value) {
    p[0] = static_cast<char>(value & 255);
    p[1] = static_cast<char>((value >> 8) & 255);
}
int Page::slotOffset(int slot) const { return readShort(data.data() + PAGESIZE - 4 * (slot + 1)); }
int Page::slotLength(int slot) const { return readShort(data.data() + PAGESIZE - 4 * (slot + 1) + 2); }
void Page::setSlot(int slot, int offset, int length) {
    char* p = data.data() + PAGESIZE - 4 * (slot + 1);
    writeShort(p, offset);
    writeShort(p + 2, length);
}
bool Page::insertRecord(const Record& record, RID& rid) {
    require(!record.empty() && record.size() <= maxRecordSize(), "invalid record size");
    int count = readI32(data.data() + 8);
    int end = readI32(data.data() + 12);
    int slot = 0;
    while (slot < count && slotLength(slot) != 0) ++slot;
    int newCount = count + (slot == count ? 1 : 0);
    if (end + static_cast<int>(record.size()) > PAGESIZE - 4 * newCount) return false;
    std::memcpy(data.data() + end, record.data(), record.size());
    setSlot(slot, end, static_cast<int>(record.size()));
    writeI32(data.data() + 8, newCount);
    writeI32(data.data() + 12, end + static_cast<int>(record.size()));
    rid = {pageNo(), slot};
    return true;
}
void Page::checkRID(RID rid) const {
    require(rid.pageNo == pageNo() && rid.slotNo >= 0 &&
            rid.slotNo < readI32(data.data() + 8), "invalid record ID");
    require(slotLength(rid.slotNo) != 0, "record was deleted");
}
Record Page::getRecord(RID rid) const {
    checkRID(rid);
    int offset = slotOffset(rid.slotNo), length = slotLength(rid.slotNo);
    return Record(data.data() + offset, data.data() + offset + length);
}
void Page::deleteRecord(RID rid) {
    checkRID(rid);
    int offset = slotOffset(rid.slotNo), length = slotLength(rid.slotNo);
    int end = readI32(data.data() + 12), count = readI32(data.data() + 8);
    std::memmove(data.data() + offset, data.data() + offset + length, end - offset - length);
    setSlot(rid.slotNo, 0, 0);
    for (int i = 0; i < count; ++i)
        if (slotLength(i) && slotOffset(i) > offset)
            setSlot(i, slotOffset(i) - length, slotLength(i));
    // Keep slot numbers stable for all surviving records.
    while (count > 0 && slotLength(count - 1) == 0) --count;
    writeI32(data.data() + 8, count);
    writeI32(data.data() + 12, end - length);
}
bool Page::nextRecord(int afterSlot, RID& rid) const {
    for (int slot = afterSlot + 1; slot < readI32(data.data() + 8); ++slot) {
        if (slotLength(slot)) { rid = {pageNo(), slot}; return true; }
    }
    return false;
}
}
