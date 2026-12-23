# Arc Relational Database Engine

I built this project based on the UW-Madison CS 564 Minirel database project:

https://pages.cs.wisc.edu/~anhai/courses/564/minirel-project/

Build with `make`, run with `./arc mydb`, and test with `make test`.
The database directory is created on first use. You need a C++17 compiler and a Unix-like system.

```sql
CREATE TABLE students (id INT, name CHAR(32), grade REAL);
INSERT INTO students VALUES (1, 'Ada', 95.5);
SELECT name, grade FROM students WHERE grade >= 90;
DELETE FROM students WHERE id = 1;
QUIT;
```

SQL is case-insensitive except for strings. End each command with `;`.
Supports INT, REAL, CHAR(1–255), SELECT *, projection, and one optional WHERE
comparison (=, !=, <>, <, <=, >, >=). INSERT can include a reordered column list
but must supply every column. There are no NULLs, joins, indexes, transactions,
or crash recovery yet. Exit normally to flush changes.

See [docs/design.md](docs/design.md) for the layout and implementation notes.
