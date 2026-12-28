/* The CSVIT engine: indexes, filters, sorts and exports tables without loading them. Reads through the vault. */
#ifndef CORE_H
#define CORE_H
#include "base.h"
#include "vault.h"

#define BLOCK_ROWS 64                 /* one saved file offset per 64 rows */
#define MAX_COLS   1024               /* columns shown in the grid */
#define MAX_ROW_BYTES (256u << 20)    /* longer "rows" mean a broken quote */
#define MEM_CAP    (2ull << 30)       /* most memory a sort/export may use */

typedef struct {
    File *file; Io *h;                /* a vault file, or an encrypted scratch file for Excel and JSON tables */
    u64 size, bom;
    char delim, eol;
    int quotes, header, ansi, ncols;
    u64 *cp;                          /* cp[k] = file offset of row k*64 */
    u64 cpReserve, cpCommit;
    volatile LONG64 ncp;
    volatile LONG64 nrows;            /* physical rows; valid when indexed */
    volatile LONG indexed;
    int badQuote; u64 badRow;
} Csv;

typedef struct { const char *p; u32 n; int raw; } Field;
typedef struct { char *b; size_t cap; } Buf;
typedef struct { char *buf; u32 n; u32 off[BLOCK_ROWS + 1]; u64 bytes; } Block;

enum { OP_CONTAINS, OP_NOTCONTAINS, OP_EQ, OP_NE, OP_STARTS, OP_GT, OP_GE, OP_LT, OP_LE,
       OP_BLANK, OP_NOTBLANK, OP_COUNT };
typedef struct { int col; int op; char val[1024]; int len; int isnum; double num; } Cond; /* col -1 = any */

typedef struct { u64 rows, blank, numeric; double sum, min, max; } Totals;
typedef struct { int numeric; u64 nonNumeric; u32 compared; /* 0 = complete */ } SortInfo;

Csv *csv_open(File *file, int delim, int quotes, int header, Prog *pr); /* delim 0 = detect, 1 = whole lines */
int  csv_index(Csv *c, Prog *pr);
void csv_close(Csv *c);
/* a table that grows while another reader (Excel, JSON) writes it to scratch; takes over the file */
Csv *csv_begin(File *scratch, int header, Prog *pr);
int  csv_add_block(Csv *c, u64 off);
void csv_finish(Csv *c, u64 size, u64 rows, int ncols);
u64  csv_visible(Csv *c);             /* physical rows readable right now */
Block *block_load(Csv *c, Io *h, u64 k);
void block_free(Block *b);
int  row_of_block(Csv *c, Block *b, u32 i, const char **p, u32 *n);

int  next_field(const Csv *c, const char **pp, const char *end, Field *f);
const char *field_text(const Field *f, Buf *s, u32 *n);
int  parse_num(const char *p, u32 n, double *out);
void cond_set(Cond *k, int col, int op, const char *val, int len);

/* bits: one bit per physical row, or NULL for every data row */
int  csv_filter(Csv *c, const Cond *k, int nk, int any, Prog *pr, u64 **bits, u64 *count);
u32 *csv_order(Csv *c, const u64 *bits, u64 count);
u32 *csv_sort(Csv *c, const u64 *bits, u64 count, int col, int desc, Prog *pr, SortInfo *si);
int  csv_totals(Csv *c, const u64 *bits, int col, Prog *pr, Totals *t);
int  csv_export(Csv *c, const u64 *bits, const u32 *order, u64 n, int sorted, Wr *out, Prog *pr);
Io  *csv_handle(Csv *c);
#endif
