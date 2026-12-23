#include "db.h"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#include <stdexcept>

namespace arc {
namespace {
void ioError(const std::string& operation) {
    throw std::runtime_error(operation + ": " + std::strerror(errno));
}
void transfer(int fd, char* data, size_t size, off_t offset, bool writing) {
    size_t done = 0;
    while (done < size) {
        ssize_t n = writing ? ::pwrite(fd, data + done, size - done, offset + done)
                            : ::pread(fd, data + done, size - done, offset + done);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) ioError(writing ? "write page" : "read page");
        require(n > 0, "truncated database file");
        done += static_cast<size_t>(n);
    }
}
Page fileHeader(int count, int freeHead) {
    Page page;
    std::memcpy(page.data.data(), "ARCFILE1", 8);
    writeI32(page.data.data() + 8, count);
    writeI32(page.data.data() + 12, freeHead);
    return page;
}
}
std::string DB::filePath(const std::string& name) {
    require(!name.empty(), "empty file name");
    return std::filesystem::weakly_canonical(std::filesystem::absolute(name)).string();
}
void DB::createFile(const std::string& name) {
    std::string path = filePath(name);
    int fd = ::open(path.c_str(), O_CREAT | O_EXCL | O_RDWR, 0644);
    if (fd < 0) ioError("create " + path);
    try {
        Page header = fileHeader(0, -1);
        transfer(fd, header.data.data(), PAGESIZE, 0, true);
    } catch (...) { ::close(fd); ::unlink(path.c_str()); throw; }
    if (::close(fd) < 0) ioError("close " + path);
}
void DB::destroyFile(const std::string& name) {
    std::string path = filePath(name);
    auto it = openFiles_.find(path);
    require(it == openFiles_.end() || it->second.expired(), "file is still open");
    if (::unlink(path.c_str()) < 0) ioError("destroy " + path);
    openFiles_.erase(path);
}
std::shared_ptr<File> DB::openFile(const std::string& name) {
    std::string path = filePath(name);
    if (auto file = openFiles_[path].lock()) return file;
    auto file = std::shared_ptr<File>(new File(path));
    openFiles_[path] = file;
    return file;
}
File::File(const std::string& name) : name_(name) {
    fd_ = ::open(name.c_str(), O_RDWR);
    if (fd_ < 0) ioError("open " + name);
    try {
        Page header;
        transfer(fd_, header.data.data(), PAGESIZE, 0, false);
        require(std::memcmp(header.data.data(), "ARCFILE1", 8) == 0, "invalid Arc file header");
        pageCount_ = readI32(header.data.data() + 8);
        freeHead_ = readI32(header.data.data() + 12);
        require(pageCount_ >= 0, "invalid page count");
        require(std::filesystem::file_size(name) == (uint64_t(pageCount_) + 1) * PAGESIZE,
                "invalid Arc file length");
        for (int p = freeHead_; p != -1;) {
            require(p >= 1 && p <= pageCount_ && freePages_.insert(p).second, "invalid free page list");
            Page freePage;
            transfer(fd_, freePage.data.data(), PAGESIZE, off_t(p) * PAGESIZE, false);
            p = readI32(freePage.data.data());
        }
    } catch (...) { ::close(fd_); fd_ = -1; throw; }
}
File::~File() { if (fd_ >= 0) ::close(fd_); }
void File::checkPage(int p) const {
    require(p >= 1 && p <= pageCount_ && !freePages_.count(p), "invalid page number");
}
void File::writeHeader() {
    Page header = fileHeader(pageCount_, freeHead_);
    transfer(fd_, header.data.data(), PAGESIZE, 0, true);
}
int File::allocatePage() {
    int p;
    Page blank;
    if (freeHead_ != -1) {
        p = freeHead_;
        transfer(fd_, blank.data.data(), PAGESIZE, off_t(p) * PAGESIZE, false);
        freeHead_ = readI32(blank.data.data());
        freePages_.erase(p);
        blank.data.fill(0);
    } else {
        require(pageCount_ < INT32_MAX, "file has too many pages");
        p = ++pageCount_;
    }
    transfer(fd_, blank.data.data(), PAGESIZE, off_t(p) * PAGESIZE, true);
    writeHeader();
    return p;
}
void File::disposePage(int p) {
    checkPage(p);
    Page freePage;
    writeI32(freePage.data.data(), freeHead_);
    transfer(fd_, freePage.data.data(), PAGESIZE, off_t(p) * PAGESIZE, true);
    freePages_.insert(p);
    freeHead_ = p;
    writeHeader();
}
void File::readPage(int p, Page& page) const {
    checkPage(p);
    transfer(fd_, page.data.data(), PAGESIZE, off_t(p) * PAGESIZE, false);
}
void File::writePage(int p, const Page& page) {
    checkPage(p);
    // pwrite does not change the source bytes.
    transfer(fd_, const_cast<char*>(page.data.data()), PAGESIZE, off_t(p) * PAGESIZE, true);
}
int File::getFirstPage() const {
    for (int p = 1; p <= pageCount_; ++p) if (!freePages_.count(p)) return p;
    return -1;
}
void File::sync() { if (::fsync(fd_) < 0) ioError("sync " + name_); }
}
