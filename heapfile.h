#pragma once
#include "buf.h"
#include <optional>

namespace arc {
enum class Datatype { INTEGER = 0, FLOAT = 1, STRING = 2 };
enum class Operator { EQ, NE, LT, LE, GT, GE };
struct Filter {
    int offset;
    int length;
    Datatype type;
    Operator op;
    Record value;
    bool matches(const Record& record) const;
};
float readFloat(const char* p);
void writeFloat(char* p, float value);

struct FileHdrPage {
    int firstPage = -1;
    int lastPage = -1;
    int pageCnt = 0;
    int recCnt = 0;
};
void createHeapFile(DB& db, BufMgr& buffers, const std::string& name);
void destroyHeapFile(DB& db, BufMgr& buffers, const std::string& name);

class HeapFile {
public:
    HeapFile(DB& db, BufMgr& buffers, const std::string& name);
    virtual ~HeapFile() = default;
    int getRecCnt() const;
    Record getRecord(RID rid) const;
    void deleteRecord(RID rid);
protected:
    BufMgr& buffers_;
    std::shared_ptr<File> file_;
    int headerPageNo_;
    FileHdrPage header() const;
    void setHeader(const FileHdrPage& header);
};
class InsertFileScan : public HeapFile {
public:
    using HeapFile::HeapFile;
    RID insertRecord(const Record& record);
};
class HeapFileScan : public HeapFile {
public:
    using HeapFile::HeapFile;
    void startScan(std::optional<Filter> filter = std::nullopt);
    bool scanNext(RID& rid);
    Record getRecord() const;
    void deleteRecord();
    void endScan();
private:
    std::optional<Filter> filter_;
    std::unique_ptr<PagePin> currentPage_;
    RID current_;
    int nextPageNo_ = -1;
    bool active_ = false;
};
}
