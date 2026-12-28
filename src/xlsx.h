/* Reads .xlsx/.xlsm workbooks by streaming one sheet into an encrypted scratch CSV. */
#ifndef XLSX_H
#define XLSX_H
#include "core.h"
typedef struct Xlsx Xlsx;
int xlsx_probe(File *f);                             /* 1 = zip (Excel), 2 = old/encrypted Excel, 0 = other */
Xlsx *xlsx_open(File *file, Prog *pr);
void xlsx_close(Xlsx *x);
int xlsx_count(const Xlsx *x);
const wchar_t *xlsx_name(const Xlsx *x, int i);
int xlsx_hidden(const Xlsx *x, int i);
Csv *xlsx_begin(Xlsx *x, int header, Prog *pr);      /* empty table; rows appear while xlsx_load runs */
int xlsx_load(Xlsx *x, int sheet, Csv *c, Prog *pr);
#endif
