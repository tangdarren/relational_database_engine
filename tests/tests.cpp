#include "btree.h"
#include "query.h"
#include <algorithm>
#include <cstring>
#include <filesystem>
#include <functional>
#include <iostream>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <tuple>
#include <unistd.h>
#include <climits>

using namespace arc;
namespace {
int checks = 0;
void check(bool condition, const std::string& message) {
    ++checks;
    if (!condition) throw std::runtime_error("test failed: " + message);
}
template<class Function> void rejects(Function action, const std::string& message) {
    bool failed = false;
    try { action(); } catch (const std::exception&) { failed = true; }
    check(failed, message);
}
struct TempDirectory {
    std::string path;
    TempDirectory() {
        std::string pattern = (std::filesystem::temp_directory_path() / "arc-tests-XXXXXX").string();
        std::vector<char> chars(pattern.begin(), pattern.end());
        chars.push_back(0);
        char* result = ::mkdtemp(chars.data());
        require(result, "cannot make test directory");
        path = result;
    }
    ~TempDirectory() { std::filesystem::remove_all(path); }
};
Record bytes(const std::string& value) { return Record(value.begin(), value.end()); }
Record integer(int value, size_t length = 4) {
    Record record(length, 0);
    writeI32(record.data(), value);
    return record;
}
std::string execute(Database& database, const std::string& sql) {
    std::ostringstream output;
    database.execute(sql, output);
    return output.str();
}
void testPages() {
    Page page;
    page.init(7);
    RID a, b, c;
    check(page.insertRecord(bytes("first"), a), "insert first");
    check(page.insertRecord(bytes("second"), b), "insert second");
    check(page.insertRecord(bytes("third"), c), "insert third");
    page.deleteRecord(b);
    check(page.getRecord(a) == bytes("first") && page.getRecord(c) == bytes("third"), "compaction preserves RIDs");
    rejects([&] { page.getRecord(b); }, "deleted RID rejected");
    RID reused;
    page.insertRecord(bytes("replacement"), reused);
    check(reused.slotNo == b.slotNo && page.getRecord(c) == bytes("third"), "reuse empty slot");
    rejects([&] { page.getRecord({8, a.slotNo}); }, "wrong page RID rejected");
    rejects([&] { page.insertRecord({}, reused); }, "empty record rejected");
    rejects([&] { page.insertRecord(Record(PAGESIZE, 'x'), reused); }, "oversize record rejected");
    Page full;
    full.init(1);
    RID max;
    check(full.insertRecord(Record(Page::maxRecordSize(), 'x'), max), "largest possible record");
    check(!full.insertRecord(bytes("x"), reused), "full page refuses record");
    full.deleteRecord(max);
    check(full.insertRecord(Record(Page::maxRecordSize(), 'y'), max), "all space reclaimed");
    page.deleteRecord(a);
    page.deleteRecord(reused);
    page.deleteRecord(c);
    check(page.insertRecord(Record(Page::maxRecordSize(), 'z'), max), "empty trailing slots reclaimed");

    // Compare variable-length inserts/deletes against a simple slot map.
    Page mixed;
    mixed.init(5);
    std::map<int, Record> expected;
    std::mt19937 random(564);
    for (int step = 0; step < 1000; ++step) {
        if (!expected.empty() && random() % 3 == 0) {
            auto it = expected.begin();
            std::advance(it, random() % expected.size());
            mixed.deleteRecord({5, it->first});
            expected.erase(it);
        } else {
            Record record(1 + random() % 80, static_cast<char>(random() % 256));
            RID rid;
            if (mixed.insertRecord(record, rid)) expected[rid.slotNo] = record;
        }
        RID rid;
        int previous = -1;
        size_t count = 0;
        while (mixed.nextRecord(previous, rid)) {
            check(expected.count(rid.slotNo) && expected[rid.slotNo] == mixed.getRecord(rid), "randomized slotted page");
            previous = rid.slotNo;
            ++count;
        }
        check(count == expected.size(), "slot scan count");
    }
}
void testDisk() {
    TempDirectory dir;
    const std::string name = dir.path + "/file";
    int second;
    {
        DB db;
        db.createFile(name);
        rejects([&] { db.createFile(name); }, "exclusive create");
        auto file = db.openFile(name);
        check(file == db.openFile(dir.path + "/./file"), "same open handle");
        check(file->getFirstPage() == -1, "empty file");
        int first = file->allocatePage();
        second = file->allocatePage();
        Page page;
        page.data.fill('z');
        file->writePage(second, page);
        rejects([&] { file->readPage(0, page); }, "physical header is not a data page");
        rejects([&] { file->writePage(900, page); }, "out of range page");
        file->disposePage(first);
        rejects([&] { file->disposePage(first); }, "double dispose");
        rejects([&] { file->readPage(first, page); }, "disposed read");
        rejects([&] { db.destroyFile(name); }, "cannot destroy open file");
        file->sync();
    }
    {
        DB db;
        auto file = db.openFile(name);
        Page page;
        file->readPage(second, page);
        check(std::all_of(page.data.begin(), page.data.end(), [](char c) { return c == 'z'; }), "disk round trip");
        check(file->getFirstPage() == second, "first live page");
        check(file->allocatePage() == 1, "persistent free list reuse");
        file->readPage(1, page);
        check(std::all_of(page.data.begin(), page.data.end(), [](char c) { return c == 0; }), "recycled page zeroed");
        file.reset();
        db.destroyFile(name);
        check(!std::filesystem::exists(name), "file destroyed");
    }
}
void testBuffer() {
    TempDirectory dir;
    DB db;
    db.createFile(dir.path + "/buffer");
    auto file = db.openFile(dir.path + "/buffer");
    BufMgr buffers(2);
    int a, b, c;
    auto& pageA = buffers.allocPage(file, a);
    writeI32(pageA.data.data(), 111);
    auto& pageB = buffers.allocPage(file, b);
    writeI32(pageB.data.data(), 222);
    buffers.readPage(file, b);
    buffers.unPinPage(file, b, false);
    rejects([&] { buffers.allocPage(file, c); }, "all frames pinned");
    rejects([&] { buffers.flushFile(file); }, "flush pinned file rejected");
    rejects([&] { buffers.disposePage(file, a); }, "dispose pinned page rejected");
    Page disk;
    file->readPage(a, disk);
    check(readI32(disk.data.data()) == 0, "dirty changes await unpin/flush");
    buffers.unPinPage(file, a, true);
    // Repeated reads increment pins, and a clean unpin cannot clear dirty state.
    check(&buffers.readPage(file, a) == &pageA, "buffer hit");
    buffers.unPinPage(file, a, false);
    rejects([&] { buffers.unPinPage(file, a, false); }, "double unpin rejected");
    buffers.allocPage(file, c);
    buffers.unPinPage(file, c, false);
    file->readPage(a, disk);
    check(readI32(disk.data.data()) == 111, "Clock skips pinned B and writes dirty A");
    check(readI32(pageB.data.data()) == 222, "pinned frame never replaced");
    buffers.unPinPage(file, b, true);
    check(readI32(buffers.readPage(file, a).data.data()) == 111, "evicted page reload");
    buffers.unPinPage(file, a, false);
    buffers.flushFile(file);
    file->readPage(b, disk);
    check(readI32(disk.data.data()) == 222, "flush writes dirty B");
    buffers.disposePage(file, b);
    rejects([&] { buffers.readPage(file, b); }, "disposed page removed from cache");
    int reused;
    buffers.allocPage(file, reused);
    check(reused == b, "buffer allocation reuses free page");
    buffers.unPinPage(file, reused, false);
    buffers.flushAll();
    {
        PagePin pin(buffers, file, a);
        rejects([&] { buffers.flushAll(); }, "flushAll detects pins");
    }
    buffers.flushAll();

    // After a sweep, a referenced frame gets another chance over an older frame.
    BufMgr clock(3);
    int p[5];
    for (int i = 0; i < 3; ++i) {
        auto& page = clock.allocPage(file, p[i]);
        writeI32(page.data.data(), 10 + i);
        clock.unPinPage(file, p[i], true);
    }
    clock.allocPage(file, p[3]); // sweeps all refbits and evicts p[0]
    clock.unPinPage(file, p[3], false);
    clock.readPage(file, p[1]);
    clock.unPinPage(file, p[1], false);
    clock.allocPage(file, p[4]); // p[1] gets a second chance; p[2] is evicted
    clock.unPinPage(file, p[4], false);
    file->readPage(p[1], disk);
    check(readI32(disk.data.data()) == 0, "Clock keeps referenced page");
    file->readPage(p[2], disk);
    check(readI32(disk.data.data()) == 12, "Clock evicts unreferenced page");
    clock.flushAll();

    db.createFile(dir.path + "/other");
    auto other = db.openFile(dir.path + "/other");
    int otherNo;
    auto& otherPage = buffers.allocPage(other, otherNo);
    check(otherNo == a, "different files share page numbers");
    writeI32(otherPage.data.data(), 999);
    buffers.unPinPage(other, otherNo, true);
    check(readI32(buffers.readPage(file, a).data.data()) == 111, "buffer keys include file identity");
    buffers.unPinPage(file, a, false);
    buffers.flushAll();
}
void testFilters() {
    Record record(12, 0);
    writeI32(record.data() + 1, -2); // Deliberately unaligned fields.
    writeFloat(record.data() + 5, 1.5f);
    record[9] = 'a';
    const std::vector<Operator> ops{Operator::EQ, Operator::NE, Operator::LT, Operator::LE, Operator::GT, Operator::GE};
    for (int i = 0; i < 3; ++i) {
        for (int comparison = -1; comparison <= 1; ++comparison) {
            Record value;
            int offset, length;
            Datatype type;
            if (i == 0) {
                offset = 1; length = 4; type = Datatype::INTEGER;
                value = integer(-2 - comparison);
            } else if (i == 1) {
                offset = 5; length = 4; type = Datatype::FLOAT;
                value.resize(4); writeFloat(value.data(), 1.5f - comparison);
            } else {
                offset = 9; length = 3; type = Datatype::STRING;
                value = {static_cast<char>('a' - comparison), 0, 0};
            }
            const bool expected[]{comparison == 0, comparison != 0, comparison < 0,
                                  comparison <= 0, comparison > 0, comparison >= 0};
            for (size_t j = 0; j < ops.size(); ++j)
                check(Filter{offset, length, type, ops[j], value}.matches(record) == expected[j],
                      "typed comparison operator");
        }
    }
}
void testHeap() {
    TempDirectory dir;
    const std::string path = dir.path + "/heap";
    std::vector<RID> ids;
    uintmax_t fileSize;
    {
        DB db;
        BufMgr buffers(3);
        createHeapFile(db, buffers, path);
        InsertFileScan insert(db, buffers, path);
        for (int i = 0; i < 120; ++i) ids.push_back(insert.insertRecord(integer(i, 80)));
        check(insert.getRecCnt() == 120, "heap count");
        for (int i = 0; i < 120; ++i) check(readI32(insert.getRecord(ids[i]).data()) == i, "heap RID lookup");
        HeapFileScan scan(db, buffers, path);
        scan.startScan(Filter{0, 4, Datatype::INTEGER, Operator::GE, integer(60)});
        RID rid;
        int count = 0;
        while (scan.scanNext(rid)) {
            check(readI32(scan.getRecord().data()) >= 60, "filtered scan");
            scan.deleteRecord();
            ++count;
        }
        check(count == 60 && insert.getRecCnt() == 60, "scan deletion and count");
        check(!scan.scanNext(rid), "EOF is stable");
        scan.endScan();
        rejects([&] { scan.scanNext(rid); }, "ended scan rejected");
        rejects([&] { scan.startScan(Filter{-1, 4, Datatype::INTEGER, Operator::EQ, integer(1)}); }, "bad filter rejected");
        buffers.flushAll();
        fileSize = std::filesystem::file_size(path);
        for (int i = 60; i < 120; ++i) insert.insertRecord(integer(i, 80));
        buffers.flushAll();
        check(std::filesystem::file_size(path) == fileSize, "heap reuses deleted space");
        // Multiple independent scan positions over the same shared file.
        HeapFileScan left(db, buffers, path), right(db, buffers, path);
        left.startScan(); right.startScan();
        RID l, r;
        check(left.scanNext(l) && right.scanNext(r) && l.pageNo == r.pageNo && l.slotNo == r.slotNo,
              "independent scans");
        left.endScan(); right.endScan();
        buffers.flushAll();
    }
    {
        DB db;
        BufMgr buffers(2);
        HeapFileScan scan(db, buffers, path);
        check(scan.getRecCnt() == 120, "persisted heap count");
        scan.startScan();
        RID rid;
        int count = 0;
        while (scan.scanNext(rid)) { scan.deleteRecord(); ++count; }
        check(count == 120 && scan.getRecCnt() == 0, "delete entire multi-page heap");
        scan.startScan();
        check(!scan.scanNext(rid), "scan empty linked pages");
        scan.endScan();
        InsertFileScan insert(db, buffers, path);
        insert.insertRecord(integer(999, 80));
        check(insert.getRecCnt() == 1, "insert after deleting all");
        buffers.flushAll();
    }
    {
        DB db;
        BufMgr buffers(2);
        destroyHeapFile(db, buffers, path);
        check(!std::filesystem::exists(path), "destroy heap");
    }
}
void testSQL() {
    TempDirectory dir;
    const std::string path = dir.path + "/database";
    rejects([&] { Database invalid(path, 1); }, "small database pool rejected before initialization");
    check(!std::filesystem::exists(path), "invalid configuration does not create a database");
    {
        Database db(path, 2);
        execute(db, "CREATE TABLE people (id INT, email CHAR(20), score REAL);");
        execute(db, "INSERT INTO people (score, email, id) VALUES (2.5, 'O''Brien; --', 1);");
        execute(db, "INSERT INTO people VALUES (-2, 'Ada', -1.25e1);");
        execute(db, "INSERT INTO people VALUES (3, 'Ada', 4.5);");
        check(execute(db, "SELECT people.email, id FROM people WHERE people.score >= 0;") ==
              "email | id\nO'Brien; -- | 1\nAda | 3\n2 row(s).\n", "qualified projection and real filter");
        check(execute(db, "SELECT (id) FROM people WHERE email = 'Ada';") ==
              "id\n-2\n3\n2 row(s).\n", "string filter and duplicates");
        check(execute(db, "SELECT id FROM people WHERE id <> 1;") == "id\n-2\n3\n2 row(s).\n", "not equal filter");
        check(execute(db, "SELECT id FROM people WHERE id < -2;") == "id\n0 row(s).\n", "empty result");
        check(execute(db, "SELECT attrcnt FROM relcat WHERE relname = 'people';") ==
              "attrcnt\n3\n1 row(s).\n", "heap-backed relation catalog");
        check(execute(db, "SELECT attrname, attroffset FROM attrcat WHERE relname = 'people';") ==
              "attrname | attroffset\nid | 0\nemail | 4\nscore | 24\n3 row(s).\n", "catalog schema offsets");
        std::vector<std::string> bad = {
            "CREATE TABLE people (x INT);", "CREATE TABLE bad (x INT, x REAL);",
            "CREATE TABLE bad (x CHAR(0));", "CREATE TABLE bad (x CHAR(256));",
            "CREATE TABLE huge (a CHAR(255), b CHAR(255), c CHAR(255), d CHAR(255));",
            "INSERT INTO missing VALUES (1);", "INSERT INTO people VALUES (1, 'x');",
            "INSERT INTO people VALUES (2147483648, 'x', 1);", "INSERT INTO people VALUES (1.5, 'x', 1);",
            "INSERT INTO people VALUES (1, 'x', 1e100);", "INSERT INTO people VALUES ('1', 'x', 1);",
            "INSERT INTO people VALUES (1, 2, 1);", "INSERT INTO people VALUES (1, 'this string is far too long', 1);",
            "INSERT INTO people (id, id, score) VALUES (1, 2, 3);", "SELECT wrong FROM people;",
            "SELECT other.id FROM people;", "DELETE FROM people WHERE id = 'x';",
            "DELETE FROM people WHERE score >= 1 AND id = 1;", "DELETE FROM people rubbish;",
            "SELECT * FROM people; DELETE FROM people;", "SELECT * FROM people",
            "INSERT INTO relcat VALUES ('oops', 1);", "DELETE FROM attrcat;", "CREATE TABLE relcat (x INT);"
        };
        for (const auto& sql : bad) rejects([&] { execute(db, sql); }, sql);
        check(execute(db, "SELECT id FROM people;") == "id\n1\n-2\n3\n3 row(s).\n", "invalid SQL left data intact");
        check(execute(db, "DELETE FROM people WHERE score <= 0;") == "1 row(s) deleted.\n", "filtered delete");
        execute(db, "CREATE TABLE empty_table (x CHAR);");
        execute(db, "CREATE TABLE abcdefghijklmnopqrstuvwxyzabcdef (abcdefghijklmnopqrstuvwxyzabcdef INT);");
        execute(db, "INSERT INTO abcdefghijklmnopqrstuvwxyzabcdef VALUES (-2147483648);");
        db.flush();
    }
    {
        Database db(path, 2);
        check(execute(db, "SELECT id, score FROM people;") == "id | score\n1 | 2.5\n3 | 4.5\n2 row(s).\n", "SQL persistence");
        check(execute(db, "SELECT * FROM empty_table;") == "x\n0 row(s).\n", "empty schema persists");
        execute(db, "DELETE FROM people;");
        check(execute(db, "SELECT * FROM people;") == "id | email | score\n0 row(s).\n", "unfiltered delete");
        execute(db, "INSERT INTO people VALUES (9, 'after restart', 1);");
        db.flush();
    }
}
std::vector<std::string> resultRows(const std::string& output) {
    std::istringstream in(output);
    std::string line;
    std::vector<std::string> rows;
    std::getline(in, line);
    while (std::getline(in, line) && line.find(" row(s).") == std::string::npos) rows.push_back(line);
    std::sort(rows.begin(), rows.end());
    return rows;
}
void testIndexes() {
    TempDirectory dir;
    const std::string path = dir.path + "/indexed";
    {
        Database db(path, 2);
        execute(db, "CREATE TABLE items (id INT, label CHAR(8), score REAL);");
        check(execute(db, "CREATE INDEX items_id ON items(id);") == "Index created.\n", "index empty table");
        execute(db, "INSERT INTO items VALUES (3, 'c', 1.5);");
        execute(db, "INSERT INTO items VALUES (1, 'a', 0.5);");
        execute(db, "INSERT INTO items VALUES (3, 'd', 2.5);");
        execute(db, "INSERT INTO items VALUES (-2, 'b', 3.5);");
        check(resultRows(execute(db, "SELECT label FROM items WHERE id = 3;")) ==
              std::vector<std::string>{"c", "d"}, "duplicate indexed keys");
        check(resultRows(execute(db, "SELECT id FROM items WHERE id >= 1;")) ==
              std::vector<std::string>{"1", "3", "3"}, "indexed inclusive range");
        check(execute(db, "SELECT id FROM items WHERE id < -2;") == "id\n0 row(s).\n", "indexed empty range");
        check(resultRows(execute(db, "SELECT id, label FROM items WHERE id <> 1;")) ==
              std::vector<std::string>{"-2 | b", "3 | c", "3 | d"}, "unindexed not-equal fallback");
        check(resultRows(execute(db, "SELECT id FROM items WHERE score > 1;")) ==
              std::vector<std::string>{"-2", "3", "3"}, "unindexed real predicate fallback");
        execute(db, "CREATE TABLE plain (id INT, label CHAR(8), score REAL);");
        execute(db, "INSERT INTO plain VALUES (3, 'c', 1.5);");
        execute(db, "INSERT INTO plain VALUES (1, 'a', 0.5);");
        execute(db, "INSERT INTO plain VALUES (3, 'd', 2.5);");
        execute(db, "INSERT INTO plain VALUES (-2, 'b', 3.5);");
        std::vector<std::string> queries = {
            "SELECT * FROM items WHERE id = 3;",
            "SELECT label FROM items WHERE id > 0;",
            "SELECT id FROM items WHERE id <= 1;",
            "SELECT id FROM items WHERE id < 3;",
            "SELECT id FROM items WHERE id >= -2;",
            "SELECT * FROM items;"
        };
        for (const auto& sql : queries) {
            std::string indexed = sql;
            std::string unindexed = sql;
            unindexed.replace(unindexed.find("items"), 5, "plain");
            check(resultRows(execute(db, indexed)) == resultRows(execute(db, unindexed)),
                  "indexed and unindexed results match: " + sql);
        }
        check(execute(db, "DELETE FROM items WHERE id = 1;") == "1 row(s) deleted.\n", "indexed delete");
        execute(db, "INSERT INTO items VALUES (9, 'reuse', 4.0);");
        check(execute(db, "SELECT label FROM items WHERE id = 1;") == "label\n0 row(s).\n",
              "deleted key stays gone after slot reuse");
        check(execute(db, "SELECT label FROM items WHERE id = 9;") == "label\nreuse\n1 row(s).\n",
              "reused slot is indexed under the new key");
        execute(db, "CREATE TABLE filled (id INT, name CHAR(4));");
        execute(db, "INSERT INTO filled VALUES (5, 'aa');");
        execute(db, "INSERT INTO filled VALUES (5, 'bb');");
        execute(db, "INSERT INTO filled VALUES (8, 'cc');");
        check(execute(db, "CREATE INDEX filled_id ON filled(id);") == "Index created.\n",
              "index populated table");
        check(resultRows(execute(db, "SELECT name FROM filled WHERE id = 5;")) ==
              std::vector<std::string>{"aa", "bb"}, "index built from existing duplicates");
        std::vector<std::string> bad = {
            "CREATE INDEX items_id ON items(id);",
            "CREATE INDEX other_id ON items(id);",
            "CREATE INDEX bad ON items(label);",
            "CREATE INDEX bad ON items(score);",
            "CREATE INDEX bad ON missing(id);",
            "CREATE INDEX bad ON items(nope);",
            "CREATE INDEX 1bad ON items(id);",
            "CREATE INDEX relcat ON items(id);",
            "CREATE INDEX idx ON relcat(attrcnt);",
            "CREATE INDEX idx ON items;",
            "CREATE INDEX idx ON items(id, label);",
            "CREATE INDEX idx items(id);"
        };
        for (const auto& sql : bad) rejects([&] { execute(db, sql); }, sql);
        check(execute(db, "SELECT idxname, relname, attrname FROM indcat WHERE idxname = 'items_id';") ==
              "idxname | relname | attrname\nitems_id | items | id\n1 row(s).\n", "index catalog row");
        db.flush();
    }
    {
        Database db(path, 2);
        check(resultRows(execute(db, "SELECT label FROM items WHERE id = 3;")) ==
              std::vector<std::string>{"c", "d"}, "indexed lookup persists");
        check(execute(db, "SELECT label FROM items WHERE id = 9;") == "label\nreuse\n1 row(s).\n",
              "index updates persist");
        execute(db, "INSERT INTO items VALUES (4, 'new', 1);");
        check(execute(db, "SELECT label FROM items WHERE id = 4;") == "label\nnew\n1 row(s).\n",
              "insert after reopen updates index");
        check(execute(db, "DELETE FROM filled WHERE id = 5;") == "2 row(s) deleted.\n",
              "delete duplicates through index");
        check(execute(db, "SELECT name FROM filled WHERE id = 5;") == "name\n0 row(s).\n",
              "deleted duplicates removed from index");
        db.flush();
    }
}
void testParserInput() {
    std::istringstream input("-- start\nCREATE TABLE t (x CHAR(30));\n/* ignored ; */ INSERT INTO t VALUES ('it''s; fine'); SELECT * FROM t; -- end");
    std::string sql;
    int count = 0;
    while (readStatement(input, sql)) { parse(sql); ++count; }
    check(count == 3, "statement boundaries and comments");
    std::istringstream incomplete("select * from t");
    rejects([&] { readStatement(incomplete, sql); }, "missing terminator");
    std::istringstream unclosed("select 'hello;");
    rejects([&] { readStatement(unclosed, sql); }, "unclosed quote");
    std::istringstream comment("/* hello");
    rejects([&] { readStatement(comment, sql); }, "unclosed comment");
    check(parse("SELECT t.email FROM t;").columns[0] == "t.email", "qualified column beginning with e");
    Statement index = parse("CREATE INDEX items_id ON items(id);");
    check(index.kind == Statement::Kind::CREATE_INDEX && index.indexName == "items_id" &&
          index.table == "items" && index.columns.size() == 1 && index.columns[0] == "id",
          "create index parse");
}
using IndexEntry = std::tuple<int, int, int>;
IndexEntry entryOf(int key, RID rid) { return {key, rid.pageNo, rid.slotNo}; }
std::vector<IndexEntry> collect(BTree& tree, std::optional<BTreeBound> lower = std::nullopt,
                               std::optional<BTreeBound> upper = std::nullopt) {
    BTreeScan scan(tree);
    scan.start(lower, upper);
    std::vector<IndexEntry> rows;
    int key;
    RID rid;
    int previousKey = INT_MIN;
    RID previousRid{-1, -1};
    bool first = true;
    while (scan.next(key, rid)) {
        if (!first) {
            check(key > previousKey || (key == previousKey &&
                  (rid.pageNo > previousRid.pageNo ||
                   (rid.pageNo == previousRid.pageNo && rid.slotNo > previousRid.slotNo))),
                  "range scan order");
        }
        rows.push_back(entryOf(key, rid));
        previousKey = key;
        previousRid = rid;
        first = false;
    }
    scan.end();
    return rows;
}
std::vector<IndexEntry> expectedRange(const std::set<IndexEntry>& reference,
                                     std::optional<BTreeBound> lower,
                                     std::optional<BTreeBound> upper) {
    std::vector<IndexEntry> rows;
    for (const auto& entry : reference) {
        int key = std::get<0>(entry);
        if (lower && (key < lower->key || (key == lower->key && !lower->inclusive))) continue;
        if (upper && (key > upper->key || (key == upper->key && !upper->inclusive))) break;
        rows.push_back(entry);
    }
    return rows;
}
void testBTree() {
    TempDirectory dir;
    const std::string path = dir.path + "/index";
    {
        DB db;
        BufMgr buffers(2);
        createBTreeFile(db, buffers, path);
        BTree tree(db, buffers, path);
        check(tree.entryCount() == 0 && tree.height() == 1 && tree.keyType() == Datatype::INTEGER,
              "empty tree metadata");
        check(tree.lookup(1).empty() && collect(tree).empty(), "empty lookup and scan");
        tree.insert(0, {1, 0});
        std::vector<RID> single = tree.lookup(0);
        check(single.size() == 1 && single[0].pageNo == 1 && single[0].slotNo == 0, "single key lookup");
        tree.insert(-5, {1, 1});
        tree.insert(9, {1, 2});
        tree.insert(-5, {1, 3});
        check(tree.lookup(-5).size() == 2, "duplicate keys");
        rejects([&] { tree.insert(-5, {1, 3}); }, "duplicate key/RID rejected");
        rejects([&] { tree.insert(1, {0, 0}); }, "invalid RID rejected");
        tree.remove(9, {1, 2});
        rejects([&] { tree.remove(9, {1, 2}); }, "missing delete rejected");
        check(tree.lookup(9).empty() && tree.entryCount() == 3, "delete one pair");
        check(collect(tree, BTreeBound{-5, true}, BTreeBound{0, true}) ==
              std::vector<IndexEntry>{{-5, 1, 1}, {-5, 1, 3}, {0, 1, 0}}, "inclusive range");
        check(collect(tree, BTreeBound{-5, false}, BTreeBound{0, false}) ==
              std::vector<IndexEntry>{}, "exclusive empty range");
        check(collect(tree, BTreeBound{-5, false}, BTreeBound{0, true}) ==
              std::vector<IndexEntry>{{0, 1, 0}}, "exclusive lower inclusive upper");
        buffers.flushAll();
        check(tree.rootPage() > 1, "root is stored after the header");
    }
    {
        DB db;
        BufMgr buffers(2);
        BTree tree(db, buffers, path);
        check(tree.entryCount() == 3 && tree.lookup(-5).size() == 2, "reopened duplicates");
        check(collect(tree) == std::vector<IndexEntry>{{-5, 1, 1}, {-5, 1, 3}, {0, 1, 0}},
              "reopened ordered scan");
        buffers.flushAll();
    }
    {
        DB db;
        BufMgr buffers(2);
        destroyBTreeFile(db, buffers, path);
        check(!std::filesystem::exists(path), "destroy index");
    }

    const std::string grow = dir.path + "/grow";
    {
        DB db;
        BufMgr buffers(3);
        createBTreeFile(db, buffers, grow);
        BTree tree(db, buffers, grow);
        for (int i = 0; i < 200; ++i) tree.insert(7, {2, i});
        check(tree.lookup(7).size() == 200, "duplicates span leaves");
        check(tree.height() >= 2, "duplicate leaf splits grow height");
        for (int i = 199; i >= 0; --i) tree.insert(i - 400, {3, i});
        check(tree.height() >= 2, "descending inserts split");
        tree.insert(INT_MIN, {4, 0});
        tree.insert(INT_MAX, {4, 1});
        check(tree.lookup(INT_MIN).size() == 1 && tree.lookup(INT_MAX).size() == 1, "int extremes");
        std::vector<IndexEntry> all = collect(tree);
        check(all.size() == size_t(tree.entryCount()), "full scan count");
        check(collect(tree, BTreeBound{INT_MIN, true}, BTreeBound{INT_MIN, true}) ==
              std::vector<IndexEntry>{{INT_MIN, 4, 0}}, "inclusive min bound");
        check(collect(tree, BTreeBound{INT_MAX, false}, std::nullopt).empty(), "exclusive max lower");
        for (int i = 0; i < 200; i += 2) tree.remove(7, {2, i});
        check(tree.lookup(7).size() == 100, "delete duplicate subset");
        buffers.flushAll();
    }
    {
        DB db;
        BufMgr buffers(2);
        BTree tree(db, buffers, grow);
        check(tree.lookup(7).size() == 100, "duplicates persist");
        check(tree.lookup(INT_MIN).size() == 1 && tree.height() >= 2, "root persists after reopen");
        buffers.flushAll();
    }

    const std::string tall = dir.path + "/tall";
    {
        DB db;
        BufMgr buffers(2);
        createBTreeFile(db, buffers, tall);
        BTree tree(db, buffers, tall);
        for (int i = 0; i < 6000; ++i) tree.insert(i, {5, i});
        check(tree.height() >= 3, "multi-level splits");
        check(tree.lookup(0).size() == 1 && tree.lookup(5999).size() == 1, "tall tree lookup");
        check(collect(tree, BTreeBound{100, true}, BTreeBound{105, false}).size() == 5,
              "tall exclusive upper");
        buffers.flushAll();
    }
    {
        DB db;
        BufMgr buffers(2);
        BTree tree(db, buffers, tall);
        check(tree.entryCount() == 6000 && tree.height() >= 3, "tall tree persists");
        buffers.flushAll();
    }

    const std::string randomPath = dir.path + "/random";
    DB db;
    BufMgr buffers(2);
    createBTreeFile(db, buffers, randomPath);
    BTree tree(db, buffers, randomPath);
    std::set<IndexEntry> reference;
    std::mt19937 random(564);
    for (int step = 0; step < 4000; ++step) {
        int key = int(random() % 401) - 200;
        RID rid{int(random() % 20) + 1, int(random() % 40)};
        IndexEntry entry = entryOf(key, rid);
        if (!reference.empty() && random() % 3 == 0) {
            if (reference.count(entry)) {
                tree.remove(key, rid);
                reference.erase(entry);
            }
        } else if (!reference.count(entry)) {
            tree.insert(key, rid);
            reference.insert(entry);
        } else {
            rejects([&] { tree.insert(key, rid); }, "random duplicate rejected");
        }
        if (step % 50 == 0) {
            check(tree.entryCount() == int(reference.size()), "random count");
            check(collect(tree) == std::vector<IndexEntry>(reference.begin(), reference.end()),
                  "random full scan");
            std::vector<RID> found = tree.lookup(key);
            std::vector<RID> expected;
            for (const auto& item : reference)
                if (std::get<0>(item) == key) expected.push_back({std::get<1>(item), std::get<2>(item)});
            check(found.size() == expected.size(), "random lookup count");
            for (size_t i = 0; i < found.size(); ++i)
                check(found[i].pageNo == expected[i].pageNo && found[i].slotNo == expected[i].slotNo,
                      "random lookup RID");
            BTreeBound lower{key - 3, random() % 2 == 0};
            BTreeBound upper{key + 3, random() % 2 == 0};
            check(collect(tree, lower, upper) == expectedRange(reference, lower, upper), "random range");
        }
    }
    buffers.flushAll();
    check(collect(tree) == std::vector<IndexEntry>(reference.begin(), reference.end()),
          "random tree before reopen");
}
}
int main() {
    try {
        testPages(); testDisk(); testBuffer(); testFilters(); testHeap(); testBTree(); testSQL();
        testIndexes(); testParserInput();
        std::cout << "Passed " << checks << " checks.\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
