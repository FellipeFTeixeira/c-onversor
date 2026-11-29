#ifndef CV_DATA_INTERNAL_H
#define CV_DATA_INTERNAL_H
#include "engine.h"

/* Simple bump arena used for table cells. */
typedef struct arena_chunk { struct arena_chunk *next; size_t used, cap; } arena_chunk;
typedef struct { arena_chunk *head; } cv_arena;
void *cv_arena_alloc(cv_arena *a, size_t n);
char *cv_arena_strndup(cv_arena *a, const char *s, size_t n);
void cv_arena_free(cv_arena *a);

enum { CELL_NULL = 0, CELL_STR = 1, CELL_NUM = 2, CELL_BOOL = 3, CELL_RAW = 4 /* string that may be inferred */ };
typedef struct { const char *s; unsigned char type; } cv_cell;
typedef struct { cv_cell *cells; size_t n; } cv_row;
typedef struct {
    cv_row *rows; size_t nrows, caprows;
    cv_arena arena;
    char **header; size_t nheader;  /* JSON object sources: column keys (arena) */
    int has_header;
} cv_table;
void cv_table_free(cv_table *t);

/* JSON text helpers shared by data_convert.c and yaml_json.c */
cv_code cv_json_depth_check(const char *s, size_t n, cv_error *err);
cv_code cv_json_write_file(yyjson_mut_doc *doc, int indent, const wchar_t *tmp_w, cv_error *err);
int cv_infer_number(const char *s, double *d, int64_t *i, int *is_int);

cv_code cv_yaml_to_json_file(const char *utf8, size_t n, const cv_options *o, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err);
cv_code cv_json_to_yaml_file(yyjson_val *root, const wchar_t *tmp_w, cv_error *err);
#endif
