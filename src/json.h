/* The JSNIT engine: streams one table of any JSON file into an encrypted scratch CSV. */
#ifndef JSON_H
#define JSON_H
#include "core.h"
typedef struct Json Json;
Json *json_open(File *file, const wchar_t *name, Prog *pr);      /* finds the tables in the file */
void json_close(Json *j);
int json_count(const Json *j);                       /* the last one lists every value in the file */
const wchar_t *json_name(const Json *j, int i);
int json_default(const Json *j);
const wchar_t *json_note(const Json *j);             /* what was wrong with the file, or "" */
Csv *json_begin(Json *j, Prog *pr);                  /* empty table; rows appear while json_load runs */
int json_load(Json *j, int table, Csv *c, Prog *pr);
#endif
