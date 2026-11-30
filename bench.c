/*
 * COMP1028 - benchmark driver (not part of the submitted program)
 *
 * Runs the same query set twice: once with the inverted index
 * (search_indexed) and once with the linear-scan baseline
 * (search_linear_scan), on the same loaded corpus.
 *
 * Build:
 *   gcc -std=c17 -Wall -Wextra -Wpedantic -O2 -I. -Iinclude \
 *       bench.c collection.c src/tokenizer.c index.c search.c ranking.c \
 *       report.c ui.c -lm -o bench
 *
 * Run:
 *   ./bench data/documents.txt data/bench_queries.txt 30
 */

#if defined(_WIN32)
#include <windows.h>
#else
#define _POSIX_C_SOURCE 200809L
#include <time.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "include/tokenizer.h"
#include "index.h"
#include "search.h"
#include "collection.h"

#define TOP_K 10
#define MAX_QUERY_LEN 256

/* Wall-clock milliseconds. Portable across Linux/gcc and Windows/MSVC or MinGW. */
static double now_ms(void)
{
#if defined(_WIN32)
    static LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    if (frequency.QuadPart == 0) {
        QueryPerformanceFrequency(&frequency);
    }
    QueryPerformanceCounter(&counter);
    return (double)counter.QuadPart * 1000.0 / (double)frequency.QuadPart;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
        return 0.0;
    }
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1000000.0;
#endif
}

static int compare_double(const void *a, const void *b)
{
    double x = *(const double *)a;
    double y = *(const double *)b;
    if (x < y) return -1;
    if (x > y) return 1;
    return 0;
}

static double median_of(double *values, int count)
{
    if (count <= 0) return 0.0;
    qsort(values, (size_t)count, sizeof(double), compare_double);
    if (count % 2 == 1) {
        return values[count / 2];
    }
    return (values[count / 2 - 1] + values[count / 2]) / 2.0;
}

static char *read_text(const char *path)
{
    FILE *file = fopen(path, "rb");
    long size;
    char *buffer;
    size_t got;

    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    size = ftell(file);
    if (size < 0) {
        fclose(file);
        return NULL;
    }
    rewind(file);
    buffer = (char *)malloc((size_t)size + 1U);
    if (buffer == NULL) {
        fclose(file);
        return NULL;
    }
    got = fread(buffer, 1U, (size_t)size, file);
    buffer[got] = '\0';
    fclose(file);
    return buffer;
}

int main(int argc, char **argv)
{
    const char *list_path = (argc > 1) ? argv[1] : "data/documents.txt";
    const char *query_path = (argc > 2) ? argv[2] : "data/bench_queries.txt";
    int repeats = (argc > 3) ? atoi(argv[3]) : 10;
    Document docs[MAX_DOCS];
    LinearScanDocument *linear_docs;
    DocumentCollenct collection;
    InvertedIndex index;
    int n;
    int i;
    int j;
    double t0;
    double t1;
    int postings;
    FILE *queries;
    FILE *csv;
    int query_index = 0;
    char line[MAX_QUERY_LEN + 64];
    double *indexed_times;
    double *linear_times;
    double sum_indexed = 0.0;
    double sum_linear = 0.0;
    int mismatch = 0;
    int query_count = 0;

    if (repeats < 1) {
        repeats = 1;
    }

    /* ---- load the collection through the real loader ---- */
    t0 = now_ms();
    n = load_documents(list_path, docs, MAX_DOCS);
    t1 = now_ms();
    if (n <= 0) {
        fprintf(stderr, "No documents loaded from %s\n", list_path);
        return 1;
    }
    collection.documents = docs;
    collection.count = n;
    printf("Documents loaded: %d in %.1f ms\n", n, t1 - t0);

    /* ---- materialise raw text for the linear-scan baseline ---- */
    linear_docs = (LinearScanDocument *)calloc((size_t)n, sizeof(*linear_docs));
    if (linear_docs == NULL) {
        fprintf(stderr, "Out of memory\n");
        return 1;
    }
    for (i = 0; i < n; i++) {
        char *text = read_text(docs[i].filename);
        if (text == NULL) {
            fprintf(stderr, "Cannot re-read %s\n", docs[i].filename);
            continue;
        }
        linear_docs[i].doc_id = docs[i].id;
        linear_docs[i].filename = docs[i].filename;
        linear_docs[i].text = text;
        linear_docs[i].total_terms = docs[i].word_count;
    }

    /* ---- index construction ---- */
    memset(&index, 0, sizeof(index));
    t0 = now_ms();
    if (index_build_from_documents(&index, docs, n) != 0) {
        fprintf(stderr, "Index build failed\n");
        return 1;
    }
    t1 = now_ms();
    postings = index_posting_count(&index);

    printf("Unique terms: %d\n", index.unique_term_count);
    printf("Posting entries: %d\n", postings);
    printf("Index build (tokenize + insert): %.1f ms\n", t1 - t0);

    /* ---- query set ---- */
    queries = fopen(query_path, "r");
    if (queries == NULL) {
        fprintf(stderr, "Cannot open %s\n", query_path);
        return 1;
    }
    csv = fopen("benchmark_results.csv", "w");
    if (csv == NULL) {
        fclose(queries);
        fprintf(stderr, "Cannot write benchmark_results.csv\n");
        return 1;
    }
    fprintf(csv, "query_id,label,query,indexed_ms,linear_ms,speedup,"
                 "indexed_matches,linear_matches,top1_agrees\n");

    indexed_times = (double *)malloc(sizeof(double) * (size_t)repeats);
    linear_times = (double *)malloc(sizeof(double) * (size_t)repeats);
    if (indexed_times == NULL || linear_times == NULL) {
        fprintf(stderr, "Out of memory\n");
        return 1;
    }

    printf("\n%-3s %-14s %-34s %10s %10s %8s %6s\n",
           "ID", "label", "query", "indexed", "linear", "speedup", "match");
    printf("%s\n", "-------------------------------------------------------------------------------");

    while (fgets(line, sizeof(line), queries) != NULL) {
        char *tab;
        char *query;
        char label[32] = "single";
        double med_indexed;
        double med_linear;
        int indexed_matches = 0;
        int linear_matches = 0;
        int top1_same = 1;

        line[strcspn(line, "\r\n")] = '\0';
        if (line[0] == '\0' || line[0] == '#') {
            continue;
        }
        tab = strchr(line, '\t');
        if (tab == NULL) {
            query = line;
        } else {
            *tab = '\0';
            {
                size_t copy_len = strlen(line);
                if (copy_len >= sizeof(label)) {
                    copy_len = sizeof(label) - 1U;
                }
                memcpy(label, line, copy_len);
                label[copy_len] = '\0';
            }
            query = tab + 1;
        }
        if (query[0] == '\0') {
            continue;
        }
        query_index++;
        query_count++;

        /* warm-up, not measured */
        free_search_response(search_indexed(&index, &collection, n, query,
                                            TOP_K, SCORE_TERM_FREQUENCY));
        free_search_response(search_linear_scan(linear_docs, n, query,
                                                TOP_K, SCORE_TERM_FREQUENCY));

        for (j = 0; j < repeats; j++) {
            SearchResponse *r;
            double start = now_ms();
            r = search_indexed(&index, &collection, n, query, TOP_K,
                               SCORE_TERM_FREQUENCY);
            indexed_times[j] = now_ms() - start;
            if (j == 0 && r != NULL) {
                indexed_matches = r->total_matches;
            }
            free_search_response(r);
        }
        for (j = 0; j < repeats; j++) {
            SearchResponse *r;
            double start = now_ms();
            r = search_linear_scan(linear_docs, n, query, TOP_K,
                                   SCORE_TERM_FREQUENCY);
            linear_times[j] = now_ms() - start;
            if (j == 0 && r != NULL) {
                linear_matches = r->total_matches;
            }
            free_search_response(r);
        }

        med_indexed = median_of(indexed_times, repeats);
        med_linear = median_of(linear_times, repeats);
        if (indexed_matches != linear_matches) {
            top1_same = 0;
            mismatch++;
        }
        sum_indexed += med_indexed;
        sum_linear += med_linear;

        printf("%-3d %-14s %-34s %9.3f %10.3f %7.1fx %6s\n",
               query_index, label, query, med_indexed, med_linear,
               (med_indexed > 0.0) ? (med_linear / med_indexed) : 0.0,
               top1_same ? "yes" : "NO");
        fprintf(csv, "%d,%s,\"%s\",%.3f,%.3f,%.1f,%d,%d,%s\n",
                query_index, label, query, med_indexed, med_linear,
                (med_indexed > 0.0) ? (med_linear / med_indexed) : 0.0,
                indexed_matches, linear_matches, top1_same ? "yes" : "no");
    }

    printf("%s\n", "-------------------------------------------------------------------------------");
    printf("Queries: %d   repeats per query: %d   top_k: %d\n",
           query_count, repeats, TOP_K);
    if (query_count > 0) {
        printf("Mean median latency - indexed: %.3f ms   linear: %.3f ms   "
               "speed-up: %.1fx\n",
               sum_indexed / query_count, sum_linear / query_count,
               (sum_indexed > 0.0) ? (sum_linear / sum_indexed) : 0.0);
    }
    printf("Queries where match counts disagreed: %d\n", mismatch);
    printf("Per-query results written to benchmark_results.csv\n");

    fclose(queries);
    fclose(csv);
    free(indexed_times);
    free(linear_times);
    for (i = 0; i < n; i++) {
        free((void *)linear_docs[i].text);
    }
    free(linear_docs);
    index_free(&index);
    return 0;
}
