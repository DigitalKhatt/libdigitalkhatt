"""Test the JSON exporter with a words table and no layout tables."""
import json
from pathlib import Path
import sqlite3
import subprocess
import sys
import tempfile


with tempfile.TemporaryDirectory() as directory:
    tool = Path(sys.argv[1]).resolve()
    db = Path(directory) / "test.sqlite"
    output = db.parent / "quran_corpus.json"
    raw = "۞\u0627\u0654"
    normalized = "۞ \u0627\u034f\u0654\u034f"
    literal = 'a"b\\c\t\U0001ee00\u034f'
    con = sqlite3.connect(db)
    con.execute("CREATE TABLE words(word_number_all INTEGER PRIMARY KEY, dk_v2 TEXT, dk_v1 TEXT)")
    con.executemany("INSERT INTO words VALUES (?,?,?)",
                    [(2, literal, "two"), (1, raw, "ۖۖ"), (3, "end", "three")])
    con.commit()

    def run(*args, success=True):
        result = subprocess.run([tool, "--database", db, *args], cwd=directory,
                                capture_output=True, text=True, encoding="utf-8")
        assert (result.returncode == 0) == success, (args, result.stderr)

    run()
    corpus = json.loads(output.read_text(encoding="utf-8"))
    assert corpus["words"] == [normalized, literal, "end"]
    assert len(corpus["titles"]) == len(corpus["basmalas"]) == 114
    assert corpus["titles"][0].startswith("سُورَةُ ")
    assert corpus["basmalas"][1].startswith("بِسْمِ")
    assert [i for i, text in enumerate(corpus["basmalas"], 1) if text.startswith("بِّ")] == [95, 97]

    run("--column", "dk_v2", "--transform", "-o", "explicit.json")
    assert output.read_bytes() == (db.parent / "explicit.json").read_bytes()
    run("--column", "dk_v1")
    assert json.loads(output.read_text(encoding="utf-8"))["words"] == ["ۖ", "two", "three"]
    run("--no-transform", "--output", "raw.json")
    assert json.loads((db.parent / "raw.json").read_text(encoding="utf-8"))["words"] == [raw, literal, "end"]

    previous = output.read_bytes()
    for args in [("--column", "absent"), ("--column", "word_number_all"), ("--column", "a,b"),
                 ("--database", "missing"), ("--column",), ("--output", db), ("--unknown",)]:
        run(*args, success=False)
    assert not (db.parent / "missing").exists()
    con.execute("DELETE FROM words WHERE word_number_all=2")
    con.commit()
    con.close()
    run(success=False)
    assert output.read_bytes() == previous
