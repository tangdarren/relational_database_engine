# Layout

This is an independent implementation based on the official Minirel overview,
[buffer guide](https://pages.cs.wisc.edu/~anhai/courses/564/minirel-project/project-stage3.html),
[I/O guide](https://pages.cs.wisc.edu/~anhai/courses/564/minirel-project/iolayer.htm),
[heap guide](https://pages.cs.wisc.edu/~anhai/courses/564/minirel-project/project-stage4.html),
[page guide](https://pages.cs.wisc.edu/~anhai/courses/564/minirel-project/pageclass.htm),
[catalog guide](https://pages.cs.wisc.edu/~anhai/courses/564/minirel-project/project-stage5.html),
[query guide](https://pages.cs.wisc.edu/~anhai/courses/564/minirel-project/project-stage6.html),
and [Stage 6 notes](https://pages.cs.wisc.edu/~anhai/courses/564/minirel-project/anhai-note-stage6.pdf).
No course starter or solution code is included.

- `db.h/cpp`: DB shares open File handles. Each file has a physical header,
  1,024-byte pages, and a persistent free-page list. Page numbers start at 1.
- `buf.h/cpp`: BufMgr owns frames, BufDesc entries, a page-to-frame hash table,
  and a Clock hand. Reads pin pages, unpin accumulates dirty state, and eviction
  writes dirty pages. Flush rejects pinned pages before changing any frames.
  File handles stay alive while frames refer to them. PagePin releases local
  pins on scope exit. Explicit flush reports I/O errors; shutdown also attempts it.
- `page.h/cpp`: a 16-byte header, packed record bytes, and four-byte slots growing
  backward from the end. Deletion compacts bytes and preserves surviving RIDs.
  Empty slots can be reused. An old RID must not be used after deletion.
- `heapfile.h/cpp`: a heap header tracks first/last pages and page/record counts.
  Data pages form a linked list. HeapFileScan walks slots with an optional typed
  filter; InsertFileScan first checks existing pages for room. Empty data pages
  remain linked so later inserts can reuse them.
- `btree.h/cpp`: a disk-backed B+ tree for signed INT keys. The first page stores
  the root, key type, height, and entry count. Leaves hold sorted key/RID pairs
  and sibling links; internal nodes store composite separators so duplicate keys
  can span pages. Inserts split leaves and internal nodes and grow a new root
  when needed. Lookup and range scans walk to a leaf and follow sibling links.
  Deletion removes one key/RID pair and rewrites that leaf. Underfull nodes stay
  allocated, empty leaves remain on the sibling chain, separators are not
  tightened, and tree height does not shrink. Pages are loaded and stored one at
  a time so a two-frame buffer pool is enough.
- `catalog.h/cpp`: relcat stores relation names and attribute counts; attrcat
  stores relation/attribute names, offsets, types, and lengths; indcat stores
  index name, table, and INT column. These are ordinary heap files and describe
  themselves. SQL can read, but cannot modify, catalogs. Index files live in an
  `indexes/` subdirectory of the database. Older databases without indcat gain
  an empty index catalog on open.
- `parser/`: handwritten tokenizer and parser, with an ordinary Statement struct.
  CREATE INDEX name ON table(column) is accepted for one column.
- `query.h/cpp`: QU_Select projects during a scan; QU_Insert builds a fixed-width
  row in schema order; QU_Delete deletes matching records. CREATE INDEX builds a
  B+ tree from the current heap, then publishes indcat metadata. INSERT adds
  each new key/RID to the table's indexes; DELETE removes the exact old pair
  before a recycled slot can be reused. Equality and range predicates on an
  indexed INT column fetch RIDs from the tree, load heap records, and reapply
  the original filter. `!=`, unindexed columns, and missing indexes use a heap
  scan. Indexed scans may return rows in key/RID order. `main.cpp` reads
  statements from a terminal or redirected input.

## Small departures from the course interfaces

The layers and file names follow Minirel, with `.cpp` extensions. Exceptions
carry errors to the CLI instead of a large Status enum. Standard containers
replace the supplied hash-table code, shared handles replace open reference
counts, and Catalog combines the relation/attribute catalog interfaces. Heap
objects pin pages only while needed rather than keeping headers pinned. SELECT
streams output instead of building a temporary result relation.

The SQL subset uses familiar single-table syntax. Qualified column names and
parenthesized projection lists work; aliases, SELECT INTO, LOAD, DROP INDEX, and
other course utilities are not implemented. Duplicate projection rows are
retained. There is no cost-based optimizer. Types
are signed 32-bit INT, IEEE 32-bit REAL, and zero-padded fixed-width CHAR.
Names are folded to lowercase, limited to 32 ASCII letters/digits/underscores,
and cannot begin with a digit. All persistent numeric fields use little-endian
encoding; in-memory C++ structs are never dumped directly.

## Limits

This is a single-process, single-user engine. A database needs at least two
buffer frames. Mutating SQL validates syntax, schemas, and values before
changing records. Successful commands remain in memory until eviction or flush;
normal CLI exit flushes them. An I/O failure or abrupt process termination can
leave a partial operation or inconsistent catalogs. A normal shutdown flushes
heap files and indexes together. CREATE INDEX does not publish metadata if the
build fails, but there is still no atomic multi-page commit. There are no
concurrent transactions, logging, or crash recovery. There is no atomic commit
or WAL. Do not open the same database in multiple processes.
Use File allocation/disposal directly only when its pages are not buffered;
otherwise use BufMgr, which also invalidates cached pages.
