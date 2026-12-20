# fedgraph

A small **federated graph query engine in C++20**. It answers one graph query over two
different data sources, an in-memory graph store and a DuckDB database, **without
moving the data into one engine first**. It does this by planning which source to ask,
in what order, and how.

It runs on real data: the GLEIF golden copy. Each legal entity in the world that has an
LEI (**3,534,389 entities**) sits in DuckDB with its attributes. The **492,108 active
ownership and fund relationships** between 358,807 of them sit in the graph store. The
two sources share nothing but the LEI string, like real federated systems.

```sparql
# French entities whose ultimate parent is a US entity
SELECT ?a ?b WHERE {
  ?a <IS_ULTIMATELY_CONSOLIDATED_BY> ?b .   # graph store
  ?a <country> "FR" .                       # DuckDB
  ?b <country> "US" .                       # DuckDB
}
```

## Results

The 7 benchmark queries in [`bench/queries`](bench/queries) were run with the naive plan,
the cost-based plan and a single-engine baseline. Times are medians of 5 runs, including
planning. Machine: Intel i7-13620H, 24 GB, Windows 11, GCC 16.2, `-O3`. Raw output:
[`results/bench.json`](results/bench.json).

| query | rows | naive | cost-based | speedup | rows DuckDB → engine (naive → cost) | single engine* |
|---|---|---|---|---|---|---|
| q1 FR subsidiaries of US groups | 313 | 385 ms | 167 ms | 2.3× | 565,946 → 197,798 | 53 ms |
| q2 LU funds, US managers | 501 | 244 ms | 64 ms | 3.8× | 408,084 → 39,901 | 53 ms |
| q3 Siemens, second level | 97 | 2,615 ms | 19 ms | 135× | 3,534,389 → 97 | 33 ms |
| q4 BNP Paribas group, by name | 525 | 2,300 ms | 46 ms | 50× | 3,129,367 → 527 | 80 ms |
| q5 IE, same HQ as parent | 726 | 2,724 ms | 83 ms | 33× | 3,573,503 → 39,992 | 97 ms |
| q6 DE three-level groups | 1,404 | 178 ms | 42 ms | 4.3× | 262,643 → 295 | 121 ms |
| q7 Irish umbrella sub-funds | 9,433 | 5,169 ms | 136 ms | 38× | 3,573,562 → 48,606 | 65 ms |

\* **Single engine** is the same query in SQL over one DuckDB database holding both
tables, with the data already moved there. It is also the correctness oracle. All three
give identical answers on every query.

What the numbers say:
- **Planning is the difference.** The naive plan asks each source for its whole part of
  the query and joins the pieces in the engine, so it pulls up to 3.5M rows out of DuckDB.
  The cost-based plan starts from the most selective part and ships only the keys it
  already has. It is 2.3–135× faster and moves up to 36,000× fewer rows.
- **Federation vs moving the data:** the cost-based plan beats the single engine on
  q3–q6. It loses on q1, q2 and q7, where a large scan is unavoidable and DuckDB's
  vectorized, parallel joins are faster than this engine's single-threaded operators.
  The single engine also doesn't pay for moving and loading the data, which took 37 s here.

## How it works

```
             query (SPARQL subset)
                     │
             ┌───────▼────────┐   units: one per source call
             │    planner     │   estimates from source statistics
             │ naive │ cost   │   greedy join order, SCAN vs BIND per step
             └───────┬────────┘
             ┌───────▼────────┐   operators over TermId columns:
             │    executor    │   scan, hash join, graph bind join,
             └───┬────────┬───┘   SQL bind join (keys → temp table)
                 │        │
   ┌─────────────▼──┐  ┌──▼───────────────────────┐
   │  graph store   │  │  DuckDB (C API)          │
   │  CSR per rel,  │  │  entity: 3.5M rows       │
   │  fwd + reverse │  │  filters/projections are │
   │  492k edges    │  │  pushed down as SQL      │
   └────────────────┘  └──────────────────────────┘
```

- **Decomposition** ([`planner.cpp`](src/planner.cpp)): each relation pattern becomes a
  graph unit. All attribute patterns on the same subject become **one** table unit, a
  single SQL query with the filters pushed down (FedX calls these exclusive groups).
- **Statistics:** the graph store keeps edge counts and distinct subjects and objects per
  relation, plus exact degrees for constant LEIs. DuckDB gives row count, distinct count,
  non-NULL count and exact value frequencies for low-cardinality columns. The stats are
  collected at startup in about 0.5 s.
- **Cost-based planning:** the planner starts from the smallest unit, then keeps adding the
  connected unit with the smallest estimated join result. For each step it costs two
  methods and keeps the cheaper:
  - **SCAN + hash join:** evaluate the unit on its own at its source, then join in the engine.
  - **BIND:**
    - Into the graph: an index nested-loop join over CSR adjacency, which also closes cycles
      with a binary search.
    - Into DuckDB: the distinct keys are appended to a temp table and joined inside DuckDB,
      so only matching rows come back.
- **Execution** ([`executor.cpp`](src/executor.cpp)): materialized, column-major bindings of
  32-bit term IDs, with a global dictionary. The hash join builds on the smaller side, using
  chained buckets and packed 64-bit keys. It counts what crosses each source boundary:
  rows from SQL, keys to SQL, adjacency entries read.
- `--explain` prints the plan with estimated vs actual rows and the **q-error** of each step.

## Correctness

The oracle is the same query translated to SQL over one DuckDB database holding both
tables ([`oracle.cpp`](src/oracle.cpp)). There are 42 GoogleTest cases:
- 14 hand-written federated queries are compared with the oracle under **both** planners.
  They cover cycles, constants, unknown LEIs, an entity missing from the table, joins on
  attribute values, cross products and quoting.
- **400 random queries**, seeded, are checked against the oracle under both planners.
- Unit tests cover the parser, the graph store, the SQL source, the planner and the hash join.

To check that the tests can fail, two deliberate bugs were introduced: skipping the third
join column in the hash join, and skipping the check when a bind join closes a cycle.
Both were caught.

## Known weakness: cardinality estimation

The cost-based planner picks good plans here, but its estimates are often far off. These
are q-errors from `results/bench.json`, max(estimated/actual, actual/estimated) per step:

| query | worst step | q-error | why |
|---|---|---|---|
| q1 | `?b {country="US"}` after the graph scan | 429 | **containment**: the join formula assumes the graph's 134k subjects are drawn from the table's 3.5M LEIs like any other key, so a "FR" filter keeps 5.6% of them; it keeps 8% in reality |
| q2 | `{country="LU", category="FUND"}` | 7.4 | **independence**: Luxembourg and FUND are strongly correlated |
| q4 | BNP's subsidiaries | 151 | the average degree is used for an entity whose degree is known only at run time |
| q6 | cycle-closing edge | 7,588 | dividing by the distinct counts of **both** shared variables assumes they are independent; in a corporate tree they are not |

These are textbook failure modes of the independence and containment assumptions. The
first is next on the list: when a graph variable joins the entity table on its LEI,
estimate with the fraction of graph entities that pass the filter, measured on the graph's
own nodes, instead of the table-wide fraction.

## Build and run

Requirements: CMake ≥ 3.24, a C++20 compiler (tested with GCC 16.2 / MinGW-w64 on Windows,
and GCC 13 on Ubuntu 24.04 in CI). DuckDB 2.0.1 and GoogleTest are fetched by CMake,
pinned by SHA-256.

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build

# data: download the two GLEIF golden-copy CSV zips (lei2 + rr) into data/raw, then
python -m venv .venv && .venv/bin/pip install duckdb==1.5.6
.venv/bin/python tools/prep_data.py          # ~40 s; writes data/graph, data/attrs.duckdb, data/all.duckdb

./build/fedgraph --data data --explain --check -f bench/queries/q4_bnp_group_by_name.rq
./build/fedgraph --data data --bench bench/queries --reps 5 --json results/bench.json
```

The golden-copy download URLs come from GLEIF's API:
`https://goldencopy.gleif.org/api/v2/golden-copies/publishes/latest` (`lei2` and `rr`, CSV).

## Scope and limits

- The query language is a subset of SPARQL basic graph patterns: no FILTER, OPTIONAL,
  UNION or aggregates, and only equality constraints.
- Execution is single-threaded and operator-at-a-time over materialized results. There is
  no pipelining and no spilling to disk.
- Both sources run in one process. "Federation" here means two engines with separate data
  and access paths, not separate machines, so network cost is not modelled. The data that
  crosses each boundary is measured, though.
- The join order is greedy, not exhaustive dynamic programming.

## Data and license

The data is from the GLEIF golden copy (Level 1 and relationship records, published 2026-12-20),
used under GLEIF's [CC0 licence](https://www.gleif.org/en/meta/lei-data-terms-of-use).
The code is MIT-licensed (see [LICENSE](LICENSE)).
