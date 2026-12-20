"""Split the GLEIF golden copy into fedgraph's two sources (+ the baseline).

Inputs (data/raw/): the Level-1 (lei2) and relationship (rr) golden-copy zips.
Outputs (data/):
  graph/nodes.tsv    one LEI per line; line number = node id (graph source)
  graph/edges.tsv    src_id <TAB> relation <TAB> dst_id (ACTIVE LEI->LEI, deduplicated)
  attrs.duckdb       table entity(lei, name, country, hq_country, city,
                     jurisdiction, category, legal_form, status, reg_status) (SQL source)
  all.duckdb         entity + edge(src, rel, dst) in ONE database: the "move all the
                     data to one engine" baseline, and the correctness oracle
  stats.json         row counts, for the README

The two sources share nothing but the LEI string, like real federated sources.

Usage: python tools/prep_data.py [--raw data/raw] [--out data]
"""

from __future__ import annotations

import argparse
import json
import re
import shutil
import zipfile
from pathlib import Path

import duckdb

LEI_RE = re.compile(r"^[A-Z0-9]{18}[0-9]{2}$")

ENTITY_COLUMNS = {
    "lei": "LEI",
    "name": "Entity.LegalName",
    "country": "Entity.LegalAddress.Country",
    "hq_country": "Entity.HeadquartersAddress.Country",
    "city": "Entity.LegalAddress.City",
    "jurisdiction": "Entity.LegalJurisdiction",
    "category": "Entity.EntityCategory",
    "legal_form": "Entity.LegalForm.EntityLegalFormCode",
    "status": "Entity.EntityStatus",
    "reg_status": "Registration.RegistrationStatus",
}


def latest(raw: Path, prefix: str) -> Path:
    files = sorted(raw.glob(f"{prefix}-*.csv.zip"))
    if not files:
        raise SystemExit(f"no {prefix}-*.csv.zip in {raw}")
    return files[-1]


def extract(zip_path: Path, tmp: Path) -> Path:
    with zipfile.ZipFile(zip_path) as zf:
        names = [n for n in zf.namelist() if n.endswith(".csv")]
        if len(names) != 1:
            raise SystemExit(f"{zip_path}: expected one CSV, found {names}")
        return Path(zf.extract(names[0], tmp))


def build(raw: Path, out: Path) -> dict:
    tmp = out / "tmp"
    tmp.mkdir(parents=True, exist_ok=True)
    (out / "graph").mkdir(parents=True, exist_ok=True)
    for f in ("attrs.duckdb", "all.duckdb"):
        (out / f).unlink(missing_ok=True)
    try:
        lei2_csv = extract(latest(raw, "lei2"), tmp)
        rr_csv = extract(latest(raw, "rr"), tmp)
        con = duckdb.connect(str(out / "all.duckdb"))
        select = ", ".join(f'"{src}" AS {dst}' for dst, src in ENTITY_COLUMNS.items())
        con.execute(f"""
            CREATE TABLE entity AS
            SELECT {select} FROM read_csv('{lei2_csv.as_posix()}', header = true,
                all_varchar = true, parallel = true)
        """)
        con.execute("""
            CREATE TABLE edge AS
            SELECT DISTINCT trim("Relationship.StartNode.NodeID") AS src,
                            trim("Relationship.RelationshipType") AS rel,
                            trim("Relationship.EndNode.NodeID") AS dst
            FROM read_csv(?, header = true, all_varchar = true)
            WHERE "Relationship.RelationshipStatus" = 'ACTIVE'
              AND "Relationship.StartNode.NodeIDType" = 'LEI'
              AND "Relationship.EndNode.NodeIDType" = 'LEI'
              AND regexp_matches(trim("Relationship.StartNode.NodeID"), ?)
              AND regexp_matches(trim("Relationship.EndNode.NodeID"), ?)
              AND trim("Relationship.StartNode.NodeID") <> trim("Relationship.EndNode.NodeID")
        """, [rr_csv.as_posix(), LEI_RE.pattern, LEI_RE.pattern])

        # Graph source files: dense node ids, edges as id triples.
        con.execute("""
            CREATE TEMP TABLE node AS
            SELECT lei, row_number() OVER (ORDER BY lei) - 1 AS id
            FROM (SELECT src AS lei FROM edge UNION SELECT dst FROM edge)
        """)
        nodes_tsv = (out / "graph" / "nodes.tsv").as_posix()
        edges_tsv = (out / "graph" / "edges.tsv").as_posix()
        con.execute(f"COPY (SELECT lei FROM node ORDER BY id) TO '{nodes_tsv}' "
                    "(HEADER false, DELIMITER '\t', QUOTE '')")
        con.execute(f"""
            COPY (SELECT s.id, e.rel, d.id FROM edge e
                  JOIN node s ON s.lei = e.src JOIN node d ON d.lei = e.dst
                  ORDER BY s.id, e.rel, d.id)
            TO '{edges_tsv}' (HEADER false, DELIMITER '\t', QUOTE '')
        """)

        # SQL source: only the entity table, in its own database file.
        con.execute(f"ATTACH '{(out / 'attrs.duckdb').as_posix()}' AS attrs")
        con.execute("CREATE TABLE attrs.entity AS SELECT * FROM entity")
        con.execute("DETACH attrs")

        stats = {
            "entities": con.execute("SELECT count(*) FROM entity").fetchone()[0],
            "graph_nodes": con.execute("SELECT count(*) FROM node").fetchone()[0],
            "edges": con.execute("SELECT count(*) FROM edge").fetchone()[0],
            "edges_by_relation": dict(con.execute(
                "SELECT rel, count(*) FROM edge GROUP BY rel ORDER BY 2 DESC").fetchall()),
            "graph_nodes_missing_from_entity": con.execute(
                "SELECT count(*) FROM node n ANTI JOIN entity e ON e.lei = n.lei").fetchone()[0],
            "source_files": [latest(raw, "lei2").name, latest(raw, "rr").name],
        }
        con.close()
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    (out / "stats.json").write_text(json.dumps(stats, indent=2) + "\n")
    return stats


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--raw", default="data/raw")
    parser.add_argument("--out", default="data")
    args = parser.parse_args()
    print(json.dumps(build(Path(args.raw), Path(args.out)), indent=2))


if __name__ == "__main__":
    main()
