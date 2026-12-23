#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace arc {
constexpr int PAGESIZE = 1024;
constexpr int INVALID_PAGE = -1;
struct RID {
    int pageNo = -1;
    int slotNo = -1;
};
using Record = std::vector<char>;

// Only these bytes are written to disk; integers use little-endian encoding.
class Page {
public:
    std::array<char, PAGESIZE> data{};
    void init(int pageNo);
    int pageNo() const;
    int nextPage() const;
    void setNextPage(int pageNo);
    bool insertRecord(const Record& record, RID& rid);
    Record getRecord(RID rid) const;
    void deleteRecord(RID rid);
    bool nextRecord(int afterSlot, RID& rid) const;
    static constexpr int maxRecordSize() { return PAGESIZE - 20; }
private:
    int slotOffset(int slot) const;
    int slotLength(int slot) const;
    void setSlot(int slot, int offset, int length);
    void checkRID(RID rid) const;
};
static_assert(sizeof(Page) == PAGESIZE);

uint32_t readU32(const char* p);
void writeU32(char* p, uint32_t value);
int32_t readI32(const char* p);
void writeI32(char* p, int32_t value);
void require(bool condition, const std::string& message);
}
