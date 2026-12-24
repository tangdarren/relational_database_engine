#!/bin/sh
set -eu
arc=$1
tmp=$(mktemp -d "${TMPDIR:-/tmp}/arc-cli.XXXXXX")
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cat > "$tmp/input.sql" <<'SQL'
-- Multiple statements and multiline SQL work in redirected input.
CREATE TABLE demo (
  id INT, name CHAR(20), score REAL
);
INSERT INTO demo VALUES (1, 'Ada; Lovelace', 9.5);
INSERT INTO demo (score, id, name) VALUES (8, 2, 'Grace');
SELECT name FROM demo WHERE score >= 9;
DELETE FROM demo WHERE id = 2;
CREATE INDEX demo_id ON demo(id);
SELECT name FROM demo WHERE id = 1;
QUIT;
SQL
"$arc" "$tmp/db" < "$tmp/input.sql" > "$tmp/output"
cat > "$tmp/expected" <<'TEXT'
Table created.
1 row inserted.
1 row inserted.
name
Ada; Lovelace
1 row(s).
1 row(s) deleted.
Index created.
name
Ada; Lovelace
1 row(s).
TEXT
diff -u "$tmp/expected" "$tmp/output"
printf 'SELECT id FROM demo WHERE id = 1;\n' | "$arc" "$tmp/db" > "$tmp/reopened"
printf 'id\n1\n1 row(s).\n' > "$tmp/expected"
diff -u "$tmp/expected" "$tmp/reopened"
# A bad statement reports failure; the next complete statement still runs.
printf 'DELETE FROM demo WHERE missing = 1; SELECT id FROM demo;\n' > "$tmp/bad.sql"
if "$arc" "$tmp/db" < "$tmp/bad.sql" > "$tmp/output" 2> "$tmp/error"; then
    echo 'expected a failing exit code' >&2
    exit 1
fi
diff -u "$tmp/expected" "$tmp/output"
test -s "$tmp/error"
printf 'SELECT * FROM demo' > "$tmp/incomplete.sql"
if "$arc" "$tmp/db" < "$tmp/incomplete.sql" > "$tmp/output" 2> "$tmp/error"; then
    echo 'expected an incomplete statement error' >&2
    exit 1
fi
echo 'CLI tests passed.'
