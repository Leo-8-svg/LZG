#include "index.h"
#include "search.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define DEFAULT_DOCS 500
#define WORDS_PER_DOC 200
#define VOCAB_SIZE 1000
#define MAX_QUERIES 100
#define TOP_K 10
#define ROUNDS 3

int next_word(FILE *file, char *word, int size)
{
    int c;
    int n = 0;

    if (file == NULL || word == NULL || size <= 0) {
        return -1;
    }
    c = fgetc(file);
    while (c != EOF && !isalpha((unsigned char)c)) {
        c = fgetc(file);
    }
    if (c == EOF) {
        return ferror(file) ? -1 : 0;
    }
    while (c != EOF && isalpha((unsigned char)c)) {
        if (n < size - 1) {
            word[n++] = (char)tolower((unsigned char)c);
        }
        c = fgetc(file);
    }
    word[n] = '\0';
    return 1;
}

static void make_word(int id, char out[4])
{
    out[0] = (char)('a' + (id / 676) % 26);
    out[1] = (char)('a' + (id / 26) % 26);
    out[2] = (char)('a' + id % 26);
    out[3] = '\0';
}

static int write_corpus(Document *docs, char **texts, int *totals, int count)
{
    int i;
    int j;

    for (i = 0; i < count; i++) {
        char name[64];
        char word[4];
        char *text;
        FILE *file;

        snprintf(name, sizeof(name), "tmp_bench_%04d.txt", i);
        docs[i].id = i;
        strncpy(docs[i].filename, name, sizeof(docs[i].filename) - 1);
        docs[i].filename[sizeof(docs[i].filename) - 1] = '\0';

        text = (char *)malloc((size_t)WORDS_PER_DOC * 5U + 2U);
        if (text == NULL) {
            return -1;
        }
        text[0] = '\0';

        file = fopen(name, "w");
        if (file == NULL) {
            free(text);
            return -1;
        }
        for (j = 0; j < WORDS_PER_DOC; j++) {
            int v = (i * 37 + j * 11 + i * j) % VOCAB_SIZE;

            make_word(v, word);
            fputs(word, file);
            fputc(' ', file);
            strcat(text, word);
            strcat(text, " ");
        }
        fputc('\n', file);
        fclose(file);

        texts[i] = text;
        totals[i] = WORDS_PER_DOC;
    }
    return 0;
}

typedef struct BenchCollection {
    Document *docs;
    int *totals;
} BenchCollection;

static const char *bench_get_filename(const void *collection, int doc_id)
{
    const BenchCollection *c = (const BenchCollection *)collection;

    if (c == NULL || c->docs == NULL || doc_id < 0) {
        return NULL;
    }
    return c->docs[doc_id].filename;
}

static int bench_get_total_terms(const void *collection, int doc_id)
{
    const BenchCollection *c = (const BenchCollection *)collection;

    if (c == NULL || c->totals == NULL || doc_id < 0) {
        return -1;
    }
    return c->totals[doc_id];
}

static void make_queries(char queries[MAX_QUERIES][64], int *count)
{
    int q = 0;
    int i;

    for (i = 0; i < 60; i++) {
        char w[4];

        make_word((i * 17) % VOCAB_SIZE, w);
        snprintf(queries[q++], 64, "%s", w);
    }
    for (i = 0; i < 20; i++) {
        char a[4];
        char b[4];

        make_word((i * 23) % VOCAB_SIZE, a);
        make_word((i * 23 + 37) % VOCAB_SIZE, b);
        snprintf(queries[q++], 64, "%s %s", a, b);
    }
    for (i = 0; i < 10; i++) {
        char a[4];
        char b[4];
        char c[4];

        make_word((i * 29) % VOCAB_SIZE, a);
        make_word((i * 29 + 41) % VOCAB_SIZE, b);
        make_word((i * 29 + 83) % VOCAB_SIZE, c);
        snprintf(queries[q++], 64, "%s %s %s", a, b, c);
    }
    for (i = 0; i < 5; i++) {
        snprintf(queries[q++], 64, "zzz");
    }
    for (i = 0; i < 5; i++) {
        snprintf(queries[q++], 64, "!!!");
    }
    *count = q;
}

static int responses_equal(const SearchResponse *a, const SearchResponse *b)
{
    int i;

    if (a == NULL || b == NULL) {
        return 0;
    }
    if (a->total_matches != b->total_matches ||
        a->returned_count != b->returned_count) {
        return 0;
    }
    for (i = 0; i < a->returned_count; i++) {
        if (a->results[i].doc_id != b->results[i].doc_id) {
            return 0;
        }
        if (fabs(a->results[i].score - b->results[i].score) > 1e-9) {
            return 0;
        }
    }
    return 1;
}

static double run_round(const InvertedIndex *index,
                        const void *doc_collection,
                        const LinearScanDocument *linear,
                        int doc_count,
                        char queries[MAX_QUERIES][64],
                        int query_count,
                        int indexed,
                        ScoringMethod method)
{
    clock_t start = clock();
    int q;

    for (q = 0; q < query_count; q++) {
        SearchResponse *response = indexed
            ? search_indexed(index, doc_collection, doc_count, queries[q], TOP_K, method)
            : search_linear_scan(linear, doc_count, queries[q], TOP_K, method);

        if (response != NULL) {
            free_search_response(response);
        }
    }
    return ((double)(clock() - start) * 1000.0) / (double)CLOCKS_PER_SEC;
}

static double median3(double a, double b, double c)
{
    if (a > b) {
        double t = a;
        a = b;
        b = t;
    }
    if (b > c) {
        double t = b;
        b = c;
        c = t;
    }
    if (a > b) {
        double t = a;
        a = b;
        b = t;
    }
    return b;
}

static const char *method_name(ScoringMethod method)
{
    return method == SCORE_TF_IDF ? "TF-IDF" : "TF";
}

int main(int argc, char **argv)
{
    int doc_count = (argc > 1) ? atoi(argv[1]) : DEFAULT_DOCS;
    Document *docs;
    char **texts;
    int *totals;
    LinearScanDocument *linear;
    InvertedIndex index;
    SearchAdapterHooks hooks;
    BenchCollection collection;
    char queries[MAX_QUERIES][64];
    int query_count;
    FILE *csv;
    int i;
    int q;
    int method_i;
    clock_t build_start;
    double build_ms;

    if (doc_count < 1 || doc_count > 5000) {
        fprintf(stderr, "usage: %s [docs 1..5000]\n", argv[0]);
        return 1;
    }

    docs = (Document *)calloc((size_t)doc_count, sizeof(*docs));
    texts = (char **)calloc((size_t)doc_count, sizeof(*texts));
    totals = (int *)calloc((size_t)doc_count, sizeof(*totals));
    linear = (LinearScanDocument *)calloc((size_t)doc_count, sizeof(*linear));
    if (docs == NULL || texts == NULL || totals == NULL || linear == NULL) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }

    if (write_corpus(docs, texts, totals, doc_count) != 0) {
        fprintf(stderr, "could not create corpus files\n");
        return 1;
    }
    for (i = 0; i < doc_count; i++) {
        linear[i].doc_id = i;
        linear[i].filename = docs[i].filename;
        linear[i].text = texts[i];
        linear[i].total_terms = totals[i];
    }

    memset(&index, 0, sizeof(index));
    build_start = clock();
    if (index_build_from_documents(&index, docs, doc_count) != 0) {
        fprintf(stderr, "index build failed\n");
        return 1;
    }
    build_ms = ((double)(clock() - build_start) * 1000.0) /
               (double)CLOCKS_PER_SEC;

    collection.docs = docs;
    collection.totals = totals;

    hooks.tokenize_query = NULL;
    hooks.lookup_term = NULL;
    hooks.get_doc_filename = bench_get_filename;
    hooks.get_doc_total_terms = bench_get_total_terms;
    search_set_adapter_hooks(&hooks);

    make_queries(queries, &query_count);

    /* Warm-up: make sure pages/caches and allocator paths are exercised. */
    for (q = 0; q < 10 && q < query_count; q++) {
        SearchResponse *r;

        r = search_indexed(&index, &collection, doc_count, queries[q], TOP_K,
                           SCORE_TERM_FREQUENCY);
        free_search_response(r);
        r = search_linear_scan(linear, doc_count, queries[q], TOP_K,
                               SCORE_TERM_FREQUENCY);
        free_search_response(r);
    }

    printf("COMP1028 Counting/Search benchmark\n");
    printf("docs=%d words/doc=%d tokens=%d vocab=%d top_k=%d queries=%d\n",
           doc_count, WORDS_PER_DOC, doc_count * WORDS_PER_DOC,
           VOCAB_SIZE, TOP_K, query_count);
    printf("index terms=%d postings=%d build=%.3f ms\n",
           index.unique_term_count, index_posting_count(&index), build_ms);

    csv = fopen("benchmark_queries.csv", "w");
    if (csv != NULL) {
        fprintf(csv,
                "q,query,indexed_ms,linear_ms,indexed_matches,linear_matches,match\n");
    }

    for (method_i = 0; method_i < 2; method_i++) {
        ScoringMethod method = (method_i == 0)
            ? SCORE_TERM_FREQUENCY : SCORE_TF_IDF;
        double idx_rounds[ROUNDS];
        double lin_rounds[ROUNDS];
        int matched = 0;
        int r;

        for (r = 0; r < ROUNDS; r++) {
            idx_rounds[r] = run_round(&index, &collection, linear, doc_count,
                                      queries, query_count, 1, method);
            lin_rounds[r] = run_round(&index, &collection, linear, doc_count,
                                      queries, query_count, 0, method);
        }

        for (q = 0; q < query_count; q++) {
            SearchResponse *a;
            SearchResponse *b;
            clock_t t0;
            clock_t t1;
            double ims;
            double lms;
            int ok;

            t0 = clock();
            a = search_indexed(&index, &collection, doc_count, queries[q],
                               TOP_K, method);
            t1 = clock();
            ims = ((double)(t1 - t0) * 1000.0) / (double)CLOCKS_PER_SEC;

            t0 = clock();
            b = search_linear_scan(linear, doc_count, queries[q],
                                   TOP_K, method);
            t1 = clock();
            lms = ((double)(t1 - t0) * 1000.0) / (double)CLOCKS_PER_SEC;

            ok = responses_equal(a, b);
            if (ok) {
                matched++;
            }
            if (csv != NULL) {
                fprintf(csv, "%d,\"%s\",%.6f,%.6f,%d,%d,%d\n",
                        q + 1, queries[q], ims, lms,
                        a != NULL ? a->total_matches : -1,
                        b != NULL ? b->total_matches : -1,
                        ok);
            }
            free_search_response(a);
            free_search_response(b);
        }

        {
            double idx_med = median3(idx_rounds[0], idx_rounds[1],
                                     idx_rounds[2]);
            double lin_med = median3(lin_rounds[0], lin_rounds[1],
                                     lin_rounds[2]);
            double speedup = (idx_med > 0.0) ? (lin_med / idx_med) : 0.0;

            printf("%-5s indexed=%8.3f ms  linear=%8.3f ms  speedup=%6.2fx  match=%d/%d\n",
                   method_name(method), idx_med, lin_med, speedup,
                   matched, query_count);
        }
    }

    if (csv != NULL) {
        fclose(csv);
    }

    search_clear_adapter_hooks();
    index_free(&index);
    for (i = 0; i < doc_count; i++) {
        remove(docs[i].filename);
        free(texts[i]);
    }
    free(docs);
    free(texts);
    free(totals);
    free(linear);

    printf("Wrote benchmark_queries.csv\n");
    return 0;
}
