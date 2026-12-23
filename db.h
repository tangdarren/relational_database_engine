#pragma once
#include "page.h"
#include <filesystem>
#include <map>
#include <memory>
#include <set>

namespace arc {
class DB;
class File {
    friend class DB;
public:
    ~File();
    File(const File&) = delete;
    File& operator=(const File&) = delete;
    int allocatePage();
    void disposePage(int pageNo);
    void readPage(int pageNo, Page& page) const;
    void writePage(int pageNo, const Page& page);
    int getFirstPage() const;
    void sync();
    const std::string& name() const { return name_; }
private:
    explicit File(const std::string& name);
    std::string name_;
    int fd_ = -1;
    int pageCount_ = 0;
    int freeHead_ = -1;
    std::set<int> freePages_;
    void checkPage(int pageNo) const;
    void writeHeader();
};

// Shared handles make repeated opens use the same File and buffer identity.
class DB {
public:
    void createFile(const std::string& name);
    void destroyFile(const std::string& name);
    std::shared_ptr<File> openFile(const std::string& name);
private:
    std::map<std::string, std::weak_ptr<File>> openFiles_;
    static std::string filePath(const std::string& name);
};
}
