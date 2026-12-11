# LZG — Document Search and Information Retrieval System (C)

COMP1028 Programming and Algorithms group coursework.

A document retrieval system implemented in standard C17: document loading,
tokenization, inverted index, TF and TF-IDF scoring, ranked search, index
persistence, statistics and report export. No external search engine or
embedding library is used.

## Build

Requirements: a C17 compiler (gcc on MSYS2 UCRT64 / MinGW, or Linux gcc/clang).

With make:

    make

Without make:

    gcc -std=c17 -Wall -Wextra -Wpedantic -O2 -I. -Iinclude \
        main.c collection.c src/tokenizer.c index.c search.c \
        ranking.c report.c ui.c -lm -o search.exe

## Run

    ./search.exe

Menu:

1. Load Documents
2. Build Index
3. Search
4. Show Statistics
5. Save Report
6. Save Index
7. Load Index
0. Exit

## Data

- `data/documents.txt` — list of loaded documents (BBC Sport, 737 documents)
- `data/bbc/` — corpus text files
- `data/bench_queries.txt` — queries used by `bench.c`

## Test and benchmark harnesses (not part of the final binary)

- `test_index.c`, `test_search.c` — standalone unit tests
- `bench.c` — compares indexed search against linear scan; links the real
  modules (`collection.c`, `src/tokenizer.c`, `index.c`, `search.c`,
  `ranking.c`)
- `benchmark.c` — standalone synthetic-corpus benchmark; it provides its own
  tokenizer and must not be linked together with `src/tokenizer.c`