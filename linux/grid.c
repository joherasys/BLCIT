/* Tables: draws only the rows on screen, so the number of rows does not matter. The CSVIT engine (core.c) does the reading. */
#include "app.h"
#include "../src/json.h"
#include <math.h>

static GtkWidget *area, *hbar, *vbar, *find_, *cols, *ops, *value, *status; static GtkAdjustment *ha, *va;
static Csv *c; static u64 *bits, count; static u32 *order; static int sortCol = -1, desc; static int width[MAX_COLS], ncol; static char *head[MAX_COLS];
static u64 selRow, anchor; static int selCol = -1, dragCol = -1, filling; static double dragX; static int dragW;      /* the rows from anchor to selRow are selected */
static GArray *extra;                                                      /* more selected rows, from Ctrl+click */
enum { CONDS = 4 }; static Cond conds[CONDS]; static int nk, any_;         /* the filter that is on */
static struct { u64 *bits, count; char val[1024]; int len, col; } F;       /* what was searched for */
static File *src; static char *fname; static void *book; static int kind, sheet, optDelim, optQuotes = 1, optHeader = 1; static GtkWidget *sheets, *pop, *mHead, *mQuote, *mDelim[5], *mSepar, *pItem[9];
enum { RH = 24, NUM = 76, CACHE = 64 }; static struct { u64 k; Block *b; } cache[CACHE];

static void cache_drop(void) { for (int i = 0; i < CACHE; i++) { block_free(cache[i].b); cache[i].b = NULL; } }
static u64 rows(void) { return bits ? count : c && c->nrows > (u64)c->header ? c->nrows - (u64)c->header : 0; }
static u64 real(u64 i) { return order ? order[i] : i + (u64)c->header; }
static int in_range(u64 i) { return selCol >= 0 && i >= MIN(selRow, anchor) && i <= MAX(selRow, anchor); }
static int extra_at(u64 i) { for (guint k = 0; extra && k < extra->len; k++) if (g_array_index(extra, u64, k) == i) return (int)k; return -1; }
static char *show_text(const char *s, u32 n) {                             /* readable UTF-8 on one line */
    char *o = c->ansi ? g_convert(s, n, "UTF-8", "WINDOWS-1252", NULL, NULL, NULL) : NULL; if (!o) o = g_utf8_make_valid(s, n); return o;
}
static char *cell(u64 row, int col) {
    u64 k = row / BLOCK_ROWS; int i = (int)(k % CACHE); const char *p; u32 n, m; Field f; Buf s = {0}; char *o = NULL;
    if (!cache[i].b || cache[i].k != k) { block_free(cache[i].b); cache[i].b = block_load(c, c->h, k); cache[i].k = k; }
    if (!cache[i].b || !row_of_block(c, cache[i].b, (u32)(row % BLOCK_ROWS), &p, &n)) return g_strdup("");
    const char *e = p + n; for (int q = 0; next_field(c, &p, e, &f); q++) if (q == col) { const char *t = field_text(&f, &s, &m); o = show_text(t, m); break; }
    free(s.b); return o ? o : g_strdup("");
}
static void say_rows(void) {
    u64 all = c->nrows > (u64)c->header ? c->nrows - (u64)c->header : 0; char *t = bits ? g_strdup_printf("%'llu of %'llu rows", (unsigned long long)count, (unsigned long long)all) : g_strdup_printf("%'llu rows, %d columns", (unsigned long long)all, c->ncols); gtk_label_set_text(GTK_LABEL(status), t); g_free(t);
}
static double wide(void) { double w = NUM; for (int i = 0; i < ncol; i++) w += width[i]; return w; }
static void limits(void) {
    int w = gtk_widget_get_allocated_width(area), h = gtk_widget_get_allocated_height(area) - RH; if (!c) return; if (h < RH) h = RH;
    double tall = (double)rows() * RH, x = gtk_adjustment_get_value(ha), y = gtk_adjustment_get_value(va), all = wide();
    gtk_adjustment_configure(va, MIN(y, MAX(0, tall - h)), 0, MAX(tall, h), RH * 3, h, h); gtk_adjustment_configure(ha, MIN(x, MAX(0, all - w)), 0, MAX(all, w), 40, w, w); gtk_widget_queue_draw(area);
}
static gboolean resized(gpointer d) { (void)d; limits(); return G_SOURCE_REMOVE; }
static void on_size(void) { limits(); g_idle_add(resized, NULL); }                                          /* again afterwards: scrollbars ignore changes made while the window is being laid out */
static void text_at(cairo_t *cr, PangoLayout *l, const char *s, double x, double y, double w) {
    char t[400]; g_utf8_strncpy(t, s, MIN(g_utf8_strlen(s, 2000), 90)); for (char *p = t; *p; p++) if (*p == '\n' || *p == '\r' || *p == '\t') *p = ' ';
    pango_layout_set_text(l, t, -1); pango_layout_set_width(l, (int)((w - 12) * PANGO_SCALE)); int lh; pango_layout_get_pixel_size(l, NULL, &lh); cairo_move_to(cr, x + 6, y + (RH - lh) / 2.0); pango_cairo_show_layout(cr, l);
}
static gboolean draw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)d; int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w); GtkStyleContext *s = gtk_widget_get_style_context(w); GdkRGBA fg; if (!gtk_style_context_lookup_color(s, "theme_fg_color", &fg)) gtk_style_context_get_color(s, gtk_style_context_get_state(s), &fg);      /* the greyer colour of a window in the background would look like a dark theme */
    int dark = fg.red + fg.green + fg.blue > 1.5; double bg = dark ? 0.13 : 1, hd = dark ? 0.2 : 0.94; cairo_set_source_rgb(cr, bg, bg, bg); cairo_paint(cr); if (!c) return TRUE;
    double ox = gtk_adjustment_get_value(ha), oy = gtk_adjustment_get_value(va); u64 n = rows(), first = (u64)(oy / RH); PangoLayout *l = gtk_widget_create_pango_layout(w, NULL); pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END); pango_layout_set_single_paragraph_mode(l, TRUE);
    for (u64 i = first; i < n; i++) {
        double y = RH + (double)i * RH - oy, x = NUM - ox; if (y > H) break; u64 r = real(i); char t[30];
        for (int k = 0; k < ncol && x < W; x += width[k++]) {
            if (x + width[k] < NUM) continue;
            int many = selRow != anchor || (extra && extra->len), on = many && (extra_at(i) >= 0 || in_range(i)), me = i == selRow && k == selCol; if (me || on) { cairo_set_source_rgba(cr, 0.2, 0.5, 0.9, me ? 0.4 : 0.2); cairo_rectangle(cr, x, y, width[k], RH); cairo_fill(cr); }
            char *v = cell(r, k); gdk_cairo_set_source_rgba(cr, &fg); text_at(cr, l, v, x, y, width[k]); g_free(v);
            cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.13); cairo_rectangle(cr, x + width[k] - 1, y, 1, RH); cairo_rectangle(cr, x, y + RH - 1, width[k], 1); cairo_fill(cr);
        }
        cairo_set_source_rgb(cr, hd, hd, hd); cairo_rectangle(cr, 0, y, NUM, RH); cairo_fill(cr); sprintf(t, "%llu", (unsigned long long)(r + !c->header)); cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.6); text_at(cr, l, t, 0, y, NUM);
    }
    cairo_set_source_rgb(cr, hd, hd, hd); cairo_rectangle(cr, 0, 0, W, RH); cairo_fill(cr); double x = NUM - ox; cairo_save(cr); cairo_rectangle(cr, NUM, 0, W, RH); cairo_clip(cr);
    for (int k = 0; k < ncol && x < W; x += width[k++]) { if (x + width[k] < NUM) continue; char *t = g_strdup_printf("%s%s", k == sortCol ? desc ? "\342\226\274 " : "\342\226\262 " : "", head[k]); gdk_cairo_set_source_rgba(cr, &fg); text_at(cr, l, t, x, 0, width[k]); g_free(t); cairo_set_source_rgba(cr, fg.red, fg.green, fg.blue, 0.25); cairo_rectangle(cr, x + width[k] - 1, 0, 1, RH); cairo_fill(cr); }
    cairo_restore(cr); g_object_unref(l); return TRUE;
}
static int col_at(double x, double *left) { double a = NUM - gtk_adjustment_get_value(ha); if (x < NUM) return -1; for (int k = 0; k < ncol; a += width[k++]) if (x < a + width[k]) { if (left) *left = a; return k; } return -1; }
static int edge_at(double x) { double a = NUM - gtk_adjustment_get_value(ha); for (int k = 0; k < ncol; k++) { a += width[k]; if (fabs(x - a) < 5 && a > NUM) return k; } return -1; }
static void select_to(u64 r, int k, int more) {
    u64 n = rows(); if (!c || !n || k < 0) return; if (r >= n) r = n - 1; if (k >= ncol) k = ncol - 1; selRow = r; selCol = k; if (!more) anchor = r; char *t = cell(real(r), k); gtk_entry_set_text(GTK_ENTRY(value), t); g_free(t);
    double y = (double)r * RH, oy = gtk_adjustment_get_value(va), h = gtk_adjustment_get_page_size(va), x = 0; for (int i = 0; i < k; i++) x += width[i]; if (y < oy) gtk_adjustment_set_value(va, y); else if (y + RH > oy + h) gtk_adjustment_set_value(va, y + RH - h);
    double ox = gtk_adjustment_get_value(ha), w = gtk_adjustment_get_page_size(ha) - NUM; if (x < ox) gtk_adjustment_set_value(ha, x); else if (x + width[k] > ox + w) gtk_adjustment_set_value(ha, MIN(x, x + width[k] - w)); gtk_widget_queue_draw(area);
}

static void extra_drop(void) { if (extra) g_array_set_size(extra, 0); }
static void select_(u64 r, int k) { extra_drop(); select_to(r, k, 0); }
static void select_more(u64 r, int k) {                                   /* Ctrl+click adds a row, or takes it out again */
    if (selCol < 0) { select_(r, k); return; } u64 a = MIN(anchor, selRow), b = MAX(anchor, selRow); int at = extra_at(r); if (at >= 0) { g_array_remove_index_fast(extra, (guint)at); gtk_widget_queue_draw(area); return; } if (b - a < 1000 && extra->len < 1000) for (u64 i = a; i <= b; i++) if (extra_at(i) < 0) g_array_append_val(extra, i); select_to(r, k, 0);
}
static int cmp_row(const void *a, const void *b) { u64 x = *(const u64 *)a, y = *(const u64 *)b; return x < y ? -1 : x > y; }

/* ---------- filter, sort, find, totals ---------- */
static const char *const op[] = { "contains", "does not contain", "is", "is not", "starts with", "more than", "at least", "less than", "at most", "is blank", "is not blank" }; G_STATIC_ASSERT(G_N_ELEMENTS(op) == OP_COUNT);
typedef struct { const Cond *k; int nk, any, again, sort, desc; u64 *bits, n; u32 *order; SortInfo si; Totals t; Wr *w; } Work;
static int work_run(void *x, Prog *p) {
    Work *w = x; if (w->again) { if (w->nk && !csv_filter(c, w->k, w->nk, w->any, p, &w->bits, &w->n)) return 0; if (!w->nk) w->n = c->nrows > (u64)c->header ? c->nrows - (u64)c->header : 0; }
    if (w->sort >= 0 && w->n) { if (!(w->order = csv_sort(c, w->bits, w->n, w->sort, w->desc, p, &w->si))) return 0; } else if (w->bits && !(w->order = csv_order(c, w->bits, w->n))) { p->failed = 1; lstrcpyW(p->err, L"Out of memory."); return 0; }
    return 1;
}
static void bar_show(void) {                                               /* the bar shows the filter when it is a simple one */
    filling = 1; Cond *k = &conds[0]; char v[1025]; memcpy(v, k->val, (size_t)k->len); v[k->len] = 0; gtk_entry_set_text(GTK_ENTRY(find_), nk == 1 ? v : ""); gtk_entry_set_placeholder_text(GTK_ENTRY(find_), nk > 1 ? "Several conditions are on" : "Filter, then press Enter"); gtk_combo_box_set_active(GTK_COMBO_BOX(cols), nk == 1 ? k->col + 1 : 0); gtk_combo_box_set_active(GTK_COMBO_BOX(ops), nk == 1 ? k->op : 0); filling = 0;
}
/* k: the conditions, all of them or any of them. again 0: only the order changes */
static int view(const Cond *k, int n, int any, int again, int sort, int down) {
    if (!c || !c->indexed) return 0; if (again && !n && sort < 0 && !bits && !order) return 1; Work w = { .k = k, .nk = n, .any = any, .again = again, .sort = sort, .desc = down }; Prog p = {0}; if (!again) { w.bits = bits; w.n = rows(); }
    if (!run_job(sort >= 0 ? "Sorting..." : "Filtering...", work_run, &w, &p) || !c) { if (again) free(w.bits); free(w.order); job_result(&p); return 0; }
    if (again) { free(bits); nk = n; any_ = any; memmove(conds, k, (size_t)n * sizeof *k); } free(order); bits = w.bits; order = w.order; count = w.n; sortCol = sort; desc = down; selCol = -1; selRow = anchor = 0; extra_drop(); gtk_entry_set_text(GTK_ENTRY(value), ""); gtk_adjustment_set_value(va, 0); limits(); say_rows();
    if (sort >= 0 && w.si.compared) say("Sorted by the first %u bytes only, to stay within free memory", w.si.compared); else if (sort >= 0 && w.si.nonNumeric) say("Sorted as numbers. %'llu cells are not numbers and are at the end", (unsigned long long)w.si.nonNumeric); else say(sort >= 0 ? w.si.numeric ? "Sorted as numbers" : "Sorted as text" : n ? "Filter applied" : "Ready");
    return 1;
}
static void sort_by(int col, int down) { if (c && (col >= 0 || sortCol >= 0)) view(conds, nk, any_, 0, col, down); }
static void on_filter(void) {
    if (filling || !c) return; Cond k; const char *t = gtk_entry_get_text(GTK_ENTRY(find_)); int o = gtk_combo_box_get_active(GTK_COMBO_BOX(ops)), on = *t || o == OP_BLANK || o == OP_NOTBLANK; if (!on && nk > 1) return; cond_set(&k, gtk_combo_box_get_active(GTK_COMBO_BOX(cols)) - 1, o, t, (int)strlen(t)); view(&k, on, 0, 1, sortCol, desc); bar_show();
}
static void on_unfilter(void) { if (c && view(conds, 0, 0, 1, sortCol, desc)) bar_show(); }
static void on_clear(void) { if (c && view(conds, 0, 0, 1, -1, 0)) bar_show(); }
static void on_unsort(void) { sort_by(-1, 0); }
void grid_filter(void) {
    if (!c) return; GtkWidget *b, *d = dialog_new("Filter rows", "Filter", &b), *g = gtk_grid_new(), *a[CONDS], *o[CONDS], *v[CONDS], *all = gtk_radio_button_new_with_label(NULL, "Show rows where all of these are true"), *some = gtk_radio_button_new_with_label_from_widget(GTK_RADIO_BUTTON(all), "Show rows where any of these is true"); gtk_grid_set_row_spacing(GTK_GRID(g), 6); gtk_grid_set_column_spacing(GTK_GRID(g), 6);
    for (int i = 0; i < CONDS; i++) {
        a[i] = gtk_combo_box_text_new(); o[i] = gtk_combo_box_text_new(); v[i] = gtk_entry_new(); gtk_entry_set_max_length(GTK_ENTRY(v[i]), 250); gtk_entry_set_activates_default(GTK_ENTRY(v[i]), TRUE); gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(a[i]), i ? "(not used)" : "(choose a column)"); gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(a[i]), "Any column"); for (int k = 0; k < ncol; k++) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(a[i]), head[k]); for (int k = 0; k < OP_COUNT; k++) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(o[i]), op[k]);
        GList *l = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(a[i])); g_object_set(l->data, "ellipsize", PANGO_ELLIPSIZE_END, "width-chars", 18, NULL); g_list_free(l); gtk_combo_box_set_active(GTK_COMBO_BOX(a[i]), i < nk ? conds[i].col + 2 : 0); gtk_combo_box_set_active(GTK_COMBO_BOX(o[i]), i < nk ? conds[i].op : 0); if (i < nk) { char *t = g_strndup(conds[i].val, (gsize)conds[i].len); gtk_entry_set_text(GTK_ENTRY(v[i]), t); g_free(t); }
        gtk_grid_attach(GTK_GRID(g), a[i], 0, i, 1, 1); gtk_grid_attach(GTK_GRID(g), o[i], 1, i, 1, 1); gtk_grid_attach(GTK_GRID(g), v[i], 2, i, 1, 1);
    }
    gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(nk && any_ ? some : all), TRUE); gtk_box_pack_start(GTK_BOX(b), g, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(b), all, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(b), some, FALSE, FALSE, 0); gtk_widget_show_all(d); Cond k[CONDS]; int n = 0, ok = 0, any = 0;
    while (!ok && run_dialog(d) == GTK_RESPONSE_OK) {
        ok = 1; n = 0; any = gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(some)); for (int i = 0; ok && i < CONDS; i++) { int col = gtk_combo_box_get_active(GTK_COMBO_BOX(a[i])), q = gtk_combo_box_get_active(GTK_COMBO_BOX(o[i])); const char *t = gtk_entry_get_text(GTK_ENTRY(v[i])); if (col <= 0) { if (*t) { warn("Choose a column for each value you typed."); ok = 0; } continue; } if (!*t && q != OP_BLANK && q != OP_NOTBLANK) { warn("Type a value, or choose \"is blank\"."); gtk_widget_grab_focus(v[i]); ok = 0; continue; } cond_set(&k[n++], col - 2, q, t, (int)strlen(t)); }
    }
    gtk_widget_destroy(d); if (ok && c && (n || nk) && view(k, n, any, 1, sortCol, desc)) bar_show();
}
static int search_run(void *x, Prog *p) { Work *w = x; return csv_filter(c, w->k, 1, 0, p, &w->bits, &w->n); }
static void found_drop(void) { free(F.bits); explicit_bzero(&F, sizeof F); }
void grid_next(int dir) {                                                  /* the next row with the text in the box, without hiding the others */
    const char *t = gtk_entry_get_text(GTK_ENTRY(find_)); if (!c) return; if (!*t) { gtk_widget_grab_focus(find_); return; } Cond k; cond_set(&k, gtk_combo_box_get_active(GTK_COMBO_BOX(cols)) - 1, OP_CONTAINS, t, (int)strlen(t));
    if (!F.bits || F.col != k.col || F.len != k.len || memcmp(F.val, k.val, (size_t)k.len)) { Work w = { .k = &k }; Prog p = {0}; if (!run_job("Searching...", search_run, &w, &p) || !c) { free(w.bits); job_result(&p); return; } found_drop(); F.bits = w.bits; F.count = w.n; F.col = k.col; F.len = k.len; memcpy(F.val, k.val, (size_t)k.len); }
    u64 n = rows(), i = selCol < 0 ? dir > 0 ? n - 1 : 0 : selRow; int fresh = selCol < 0, wrap = 0; if (!n || !F.count) { say("No matches found."); return; }
    for (u64 s = 0; s < n; s++) { if (dir > 0) { if (++i >= n) { i = 0; wrap = 1; } } else { if (!i) { i = n; wrap = 1; } i--; } u64 r = real(i); if (F.bits[r >> 6] >> (r & 63) & 1) { select_(i, selCol >= 0 ? selCol : MAX(k.col, 0)); say("%'llu matching row%s in the whole table%s", (unsigned long long)F.count, F.count == 1 ? "" : "s", !wrap || fresh ? "" : dir > 0 ? ". Continued from the top" : ". Continued from the bottom"); return; } }
    say("No matches in the rows shown.");
}
void grid_goto(void) {
    if (!c || !rows()) return; GtkWidget *b, *d = dialog_new("Go to row", "Go", &b), *e = entry_in(b, "Row number:", 0); gtk_widget_show_all(d); int r = run_dialog(d); u64 v = 0; for (const char *p = gtk_entry_get_text(GTK_ENTRY(e)); *p; p++) if (g_ascii_isdigit(*p) && v < 100000000000ull) v = v * 10 + (u64)(*p - '0'); gtk_widget_destroy(d); if (r != GTK_RESPONSE_OK || !v || !c) return;
    u64 all = c->nrows > (u64)c->header ? c->nrows - (u64)c->header : 0, i = v - 1, n = rows(); if (v > all) { say("The table does not have that many rows."); return; } if (order) { u32 want = (u32)(v - 1 + (u64)c->header); for (i = 0; i < n && order[i] != want; i++) {} if (i == n) { say("That row is hidden by the filter."); return; } } select_(i, MAX(selCol, 0)); gtk_widget_grab_focus(area);
}
/* every cell of one row, as readable text */
static GPtrArray *cells(u64 row) {
    GPtrArray *a = g_ptr_array_new_with_free_func(g_free); Block *b = block_load(c, c->h, row / BLOCK_ROWS); const char *p; u32 n, m; Field f; Buf s = {0}; if (b && row_of_block(c, b, (u32)(row % BLOCK_ROWS), &p, &n)) { const char *e = p + n; while (next_field(c, &p, e, &f)) { const char *t = field_text(&f, &s, &m); g_ptr_array_add(a, show_text(t, m)); } } block_free(b); free(s.b); return a;
}
static void copy_rows(void) {
    if (!c || selCol < 0) return; u64 a = MIN(anchor, selRow), b = MAX(anchor, selRow); if (b - a >= 1000 || extra->len > 1000) { warn("Copy works for up to 1,000 rows at a time. For more, filter the rows and save them to the vault."); return; } GArray *w = g_array_new(FALSE, FALSE, sizeof(u64)); if (extra->len) g_array_append_vals(w, extra->data, extra->len); for (u64 i = a; i <= b; i++) if (extra_at(i) < 0) g_array_append_val(w, i); qsort(w->data, w->len, sizeof(u64), cmp_row); u64 n = w->len; GString *o = g_string_new(NULL);
    for (u64 i = 0; i < n && o->len < (32u << 20); i++) { GPtrArray *r = cells(real(g_array_index(w, u64, i))); for (guint k = 0; k < r->len; k++) { char *t = r->pdata[k]; for (char *p = t; *p; p++) if (*p == '\t' || *p == '\n' || *p == '\r') *p = ' '; if (k) g_string_append_c(o, '\t'); g_string_append(o, t); } g_string_append_c(o, '\n'); g_ptr_array_free(r, TRUE); }
    if (o->len >= (32u << 20)) warn("That is too much text for the clipboard. Save the rows to the vault instead."); else { clip_text(o->str); say("Copied %llu row%s. It is cleared when the vault locks", (unsigned long long)n, n == 1 ? "" : "s"); } explicit_bzero(o->str, o->len); g_string_free(o, TRUE); g_array_free(w, TRUE);
}
static void copy_cell(void) { if (!c || selCol < 0) return; char *t = cell(real(selRow), selCol); clip_text(t); g_free(t); say("Copied. It is cleared when the vault locks"); }
void grid_copy(void) { if (anchor != selRow || extra->len) copy_rows(); else copy_cell(); }
void grid_all(void) { if (!c || !rows()) return; extra_drop(); selCol = MAX(selCol, 0); anchor = 0; selRow = rows() - 1; gtk_widget_queue_draw(area); }
static void on_detail(void) {
    if (!c || selCol < 0) return; GPtrArray *r = cells(real(selRow)); GString *s = g_string_new(NULL); for (guint k = 0; k < r->len && s->len < 4000000; k++) { if (k < (guint)ncol) g_string_append_printf(s, "%s: %s\n", head[k], (char *)r->pdata[k]); else g_string_append_printf(s, "Column %u: %s\n", k + 1, (char *)r->pdata[k]); } g_ptr_array_free(r, TRUE);
    GtkWidget *b, *d = dialog_new("Full row", "Close", &b), *sw = gtk_scrolled_window_new(NULL, NULL), *v = gtk_text_view_new(); gtk_widget_set_size_request(sw, 560, 380); gtk_text_view_set_editable(GTK_TEXT_VIEW(v), FALSE); gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(v), GTK_WRAP_WORD_CHAR); gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(v)), s->str, (int)s->len); clip_ours(v); gtk_container_add(GTK_CONTAINER(sw), v); gtk_box_pack_start(GTK_BOX(b), sw, TRUE, TRUE, 0); gtk_widget_show_all(d); run_dialog(d); gtk_widget_destroy(d); explicit_bzero(s->str, s->len); g_string_free(s, TRUE);
}
static void on_same(void) {                                                /* filter by the value of this cell, on top of the filter that is on */
    if (!c || selCol < 0) return; if (nk == CONDS && !any_) { warn("The filter already has four conditions. Clear one first."); return; } Block *b = block_load(c, c->h, real(selRow) / BLOCK_ROWS); const char *p, *t = ""; u32 n, m = 0; Field f; Buf s = {0}; if (b && row_of_block(c, b, (u32)(real(selRow) % BLOCK_ROWS), &p, &n)) { const char *e = p + n; for (int q = 0; next_field(c, &p, e, &f); q++) if (q == selCol) { t = field_text(&f, &s, &m); break; } }
    Cond k[CONDS]; int have = any_ ? 0 : nk, blank = 1, fits = m <= sizeof k[0].val - 1; memcpy(k, conds, sizeof k); for (u32 i = 0; i < m; i++) if (t[i] != ' ' && t[i] != '\t') blank = 0; if (fits) cond_set(&k[have], selCol, blank ? OP_BLANK : OP_EQ, t, blank ? 0 : (int)m); block_free(b); free(s.b); if (!fits) { warn("This cell is too long to filter by."); return; } if (view(k, have + 1, 0, 1, sortCol, desc)) bar_show();
}
static void on_up(void) { sort_by(selCol, 0); }
static void on_down(void) { sort_by(selCol, 1); }
static int total_run(void *x, Prog *p) { Work *w = x; return csv_totals(c, bits, w->sort, p, &w->t); }
static void on_total(void) {
    if (!c) return; if (selCol < 0) { say("Click a cell in the column you want to add up first"); return; }
    Work w = { .sort = selCol }; Prog p = {0}; if (!run_job("Adding up...", total_run, &w, &p) || !c) { job_result(&p); return; } Totals *t = &w.t;
    if (!t->numeric) info(head[selCol], "%'llu rows, %'llu blank. This column has no numbers.", (unsigned long long)t->rows, (unsigned long long)t->blank);
    else info(head[selCol], "Sum: %'.15g\nAverage: %'.10g\nSmallest: %'.15g\nLargest: %'.15g\n\n%'llu numbers in %'llu rows, %'llu blank.", t->sum, t->sum / (double)t->numeric, t->min, t->max, (unsigned long long)t->numeric, (unsigned long long)t->rows, (unsigned long long)t->blank);
}
static int save_run(void *x, Prog *p) { return csv_export(c, bits, order, rows(), sortCol >= 0, ((Work *)x)->w, p); }
void grid_save(void) {
    if (!c) return; char *q0 = g_strdup(fname), *dot = strrchr(q0, '.'), *sl = strrchr(q0, '/'); if (dot && (!sl || dot > sl)) *dot = 0; char *sug = g_strconcat(q0, kind == G_LINES ? " rows.txt" : " rows.csv", NULL), *n = ask_name("Save these rows", "The rows you see now become a new file inside the vault. Name:", sug); g_free(q0); g_free(sug); Work w = {0}; Prog p = {0}; if (!n || !vlt || !c) { g_free(n); return; }
    if (!(w.w = wr_new(vlt))) { g_free(n); warn("The file could not be created. The disk may be full."); return; }
    int ok = run_job("Saving the rows...", save_run, &w, &p); if (ok) { wchar_t *q = w_of(n); ok = wr_done(w.w, q, 0, NULL, 1, NULL); g_free(q); if (!ok) warn("The file could not be saved. The disk may be full."); else { app_changed(); say("Saved %s in the vault", n); } } else { wr_drop(w.w); job_result(&p); } g_free(n);
}

/* ---------- mouse and keys ---------- */
static gboolean press(GtkWidget *w, GdkEventButton *e, gpointer d) {
    (void)d; gtk_widget_grab_focus(w); if (!c) return FALSE;
    if (e->button == 3 && e->type == GDK_BUTTON_PRESS) { int k = col_at(e->x, NULL), top = e->y < RH; if (k < 0) return TRUE; u64 r = top ? MIN(selRow, MAX(rows(), 1) - 1) : (u64)((e->y - RH + gtk_adjustment_get_value(va)) / RH); if (!top && r >= rows()) return TRUE; int in = !top && (extra_at(r) >= 0 || (in_range(r) && anchor != selRow)); if (!rows()) return TRUE; if (in) { selCol = k; } else select_(r, k); gtk_widget_queue_draw(area); for (int i = 3; i < 9; i++) gtk_widget_set_sensitive(pItem[i], i == 4 || !top); gtk_widget_set_sensitive(pItem[2], sortCol >= 0); gtk_menu_popup_at_pointer(GTK_MENU(pop), (GdkEvent *)e); return TRUE; }
    if (e->button != 1) return FALSE;
    if (e->y < RH) { int k = edge_at(e->x); if (k >= 0) { dragCol = k; dragX = e->x; dragW = width[k]; } else if (e->type == GDK_BUTTON_PRESS && (k = col_at(e->x, NULL)) >= 0) sort_by(k, k == sortCol && !desc); return TRUE; }
    u64 r = (u64)((e->y - RH + gtk_adjustment_get_value(va)) / RH); if (r < rows()) { int k = col_at(e->x, NULL); if (e->state & GDK_CONTROL_MASK && e->type == GDK_BUTTON_PRESS) select_more(r, k); else if (e->state & GDK_SHIFT_MASK) select_to(r, k, 1); else select_(r, k); if (e->type == GDK_2BUTTON_PRESS) on_detail(); } return TRUE;
}
static gboolean release(GtkWidget *w, GdkEventButton *e, gpointer d) { (void)w; (void)e; (void)d; dragCol = -1; return FALSE; }
static gboolean motion(GtkWidget *w, GdkEventMotion *e, gpointer d) {
    (void)d; if (dragCol >= 0) { width[dragCol] = CLAMP(dragW + (int)(e->x - dragX), 30, 2000); limits(); return TRUE; }
    static int was; int on = c && e->y < RH && edge_at(e->x) >= 0; if (on != was) { GdkCursor *k = on ? gdk_cursor_new_from_name(gtk_widget_get_display(w), "col-resize") : NULL; gdk_window_set_cursor(gtk_widget_get_window(w), k); if (k) g_object_unref(k); was = on; } return FALSE;
}
static gboolean wheel(GtkWidget *w, GdkEventScroll *e, gpointer d) {
    (void)w; (void)d; double x = 0, y = 0; if (!gdk_event_get_scroll_deltas((GdkEvent *)e, &x, &y)) { if (e->direction == GDK_SCROLL_UP) y = -1; else if (e->direction == GDK_SCROLL_DOWN) y = 1; else if (e->direction == GDK_SCROLL_LEFT) x = -1; else x = 1; }
    if (e->state & GDK_SHIFT_MASK) { x += y; y = 0; } gtk_adjustment_set_value(va, gtk_adjustment_get_value(va) + y * RH * 3); gtk_adjustment_set_value(ha, gtk_adjustment_get_value(ha) + x * 60); return TRUE;
}
static gboolean key(GtkWidget *w, GdkEventKey *e, gpointer d) {
    (void)w; (void)d; if (!c || !rows()) return FALSE; u64 page = (u64)(gtk_adjustment_get_page_size(va) / RH), r = selRow; int k = selCol < 0 ? 0 : selCol;
    switch (e->keyval) {
    case GDK_KEY_Down: r++; break; case GDK_KEY_Up: if (r) r--; break; case GDK_KEY_Right: k++; break; case GDK_KEY_Left: if (k) k--; break; case GDK_KEY_Page_Down: r += page; break; case GDK_KEY_Page_Up: r = r > page ? r - page : 0; break;
    case GDK_KEY_Home: if (e->state & GDK_CONTROL_MASK) r = 0; else k = 0; break; case GDK_KEY_End: if (e->state & GDK_CONTROL_MASK) r = rows() - 1; else k = ncol - 1; break;
    case GDK_KEY_c: if (e->state & GDK_CONTROL_MASK) { grid_copy(); return TRUE; } return FALSE;
    case GDK_KEY_a: if (e->state & GDK_CONTROL_MASK) { grid_all(); return TRUE; } return FALSE;
    case GDK_KEY_Return: case GDK_KEY_KP_Enter: on_detail(); return TRUE;
    default: return FALSE;
    }
    if (e->state & GDK_SHIFT_MASK) select_to(r, k, 1); else select_(r, k); return TRUE;
}
void grid_find(void) { gtk_widget_grab_focus(find_); }
static GtkWidget *button(const char *t, GCallback f) { return btn(t, f, NULL); }

/* ---------- opening: a CSV file, one sheet of a workbook, one table of a JSON file, or plain lines ---------- */
static int book_count(void) { return !book ? 0 : kind == G_JSON ? json_count(book) : xlsx_count(book); }
static void book_free(void *b, int k) { if (b) { if (k == G_JSON) json_close(b); else xlsx_close(b); } }
typedef struct { File *f; const char *name; int kind, sheet; void *x; Csv *c; } Load;
static int load_run(void *v, Prog *p) {
    Load *t = v; if (t->kind == G_JSON) { if (!t->x) { wchar_t *w = w_of(t->name); t->x = json_open(t->f, w, p); g_free(w); if (!t->x) return 0; t->sheet = json_default(t->x); } return (t->c = json_begin(t->x, p)) && json_load(t->x, t->sheet, t->c, p); }
    if (t->kind == G_XLSX) {
        if (!t->x) { int k = xlsx_probe(t->f); if (k != 1) { p->failed = 1; lstrcpyW(p->err, k == 2 ? L"This is an old Excel file (.xls), or one protected with a password. Export it, open it in a spreadsheet program and save it as .xlsx without a password." : L"This does not look like an Excel file."); return 0; } if (!(t->x = xlsx_open(t->f, p))) return 0; int n = xlsx_count(t->x); for (t->sheet = 0; t->sheet < n - 1 && xlsx_hidden(t->x, t->sheet); t->sheet++) {} if (xlsx_hidden(t->x, t->sheet)) t->sheet = 0; }
        return (t->c = xlsx_begin(t->x, optHeader, p)) && xlsx_load(t->x, t->sheet, t->c, p);
    }
    int l = t->kind == G_LINES; return (t->c = csv_open(t->f, l ? 1 : optDelim, !l && optQuotes, !l && optHeader, p)) && csv_index(t->c, p);
}
static int load(Load *t, const char *text, int quiet) {                    /* 1 = t->c is ready */
    static const char *const b[] = { "Treat quotation marks as ordinary text" };
    for (;;) {
        Prog p = {0}; t->c = NULL; int ok = run_job(text, load_run, t, &p), bad = t->c && t->kind == G_CSV && optQuotes && t->c->badQuote; if (!vlt || locking() || p.cancel) { csv_close(t->c); t->c = NULL; if (vlt && !locking()) say("Stopped."); return 0; }
        if (bad) { char *s = ok ? g_strdup_printf("A quotation mark in row %'llu is never closed, so everything after it was read as one cell.", (unsigned long long)t->c->badRow) : g_strdup("This file has a quotation mark that is never closed, so the rows cannot be separated."); int r = choose("Open it again?", s, b, 1); g_free(s); if (r == 0) { optQuotes = 0; csv_close(t->c); continue; } if (!vlt || locking() || !ok) { csv_close(t->c); t->c = NULL; return 0; } }
        if (!ok) { csv_close(t->c); t->c = NULL; if (quiet && !bad) return -1; job_result(&p); } return ok;
    }
}
static void table_drop(void);
static void table_set(Csv *t);
static void on_header(void);
static void opts_show(void) { filling = 1; gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mHead), optHeader); gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mQuote), optQuotes); static const char ds[] = { 0, ',', ';', '\t', '|' }; for (int i = 0; i < 5; i++) if (ds[i] == optDelim) gtk_check_menu_item_set_active(GTK_CHECK_MENU_ITEM(mDelim[i]), TRUE); gtk_widget_set_sensitive(mHead, kind == G_CSV || kind == G_XLSX); gtk_widget_set_sensitive(mQuote, kind == G_CSV); gtk_widget_set_sensitive(mSepar, kind == G_CSV); filling = 0; }
static void notes(void) {
    if (kind == G_JSON && book) { const wchar_t *w = json_note(book); if (w[0]) { char *t = u8_of(w); say("Part of this file could not be read"); warn("%s", t); g_free(t); } else if (json_count(book) > 2) say("This file has %d tables: choose one at the top left", json_count(book) - 1); } else if (c->ncols > MAX_COLS) say("Showing the first %d of %d columns. Double-click a row to see them all", MAX_COLS, c->ncols); else say(c->nrows ? "Ready" : book ? "This sheet is empty" : "This file is empty");
}
int grid_open(File *f, const char *name, const char *title, int k, int quiet) {
    Load t = { .f = f, .name = name, .kind = k }; optDelim = 0; optQuotes = optHeader = 1; int r = load(&t, "Opening the table...", quiet && k == G_JSON); if (r <= 0) { book_free(t.x, k); return r; }
    grid_close(); kind = k; book = t.x; sheet = t.sheet; src = file_ref(f); fname = g_strdup(name); filling = 1; for (int i = 0; i < book_count(); i++) { char *s = u8_of(k == G_JSON ? json_name(book, i) : xlsx_name(book, i)), *h = g_strconcat(s, k == G_XLSX && xlsx_hidden(book, i) ? " (hidden)" : "", NULL); gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(sheets), h); g_free(s); g_free(h); } gtk_combo_box_set_active(GTK_COMBO_BOX(sheets), sheet); filling = 0; gtk_widget_set_visible(sheets, book != NULL);
    opts_show(); go_named("table", title); table_set(t.c); notes(); return 1;
}
static void on_sheet(void) {
    int i = gtk_combo_box_get_active(GTK_COMBO_BOX(sheets)); if (filling || !book || i < 0 || i == sheet) return; Load t = { .f = src, .name = fname, .kind = kind, .sheet = i, .x = book }; if (load(&t, "Loading the table...", 0) == 1) { sheet = i; table_set(t.c); notes(); } else if (c) { filling = 1; gtk_combo_box_set_active(GTK_COMBO_BOX(sheets), sheet); filling = 0; }
}
static void again(void) { Load t = { .f = src, .name = fname, .kind = kind }; if (load(&t, "Opening the table...", 0) == 1) table_set(t.c); if (c) opts_show(); }
static void on_quotes(void) { if (filling || !c || kind != G_CSV) return; optQuotes = !optQuotes; again(); }
static void on_delim(GtkWidget *m, gpointer d) { if (filling || !c || kind != G_CSV || !gtk_check_menu_item_get_active(GTK_CHECK_MENU_ITEM(m))) return; optDelim = GPOINTER_TO_INT(d); again(); }
static GtkWidget *tItem[6];
GtkWidget *grid_menu(void) {
    static const struct { const char *t; void (*f)(void); } it[4] = { { "Filter...\tCtrl+L", grid_filter }, { "Clear filter", on_unfilter }, { "Original order", on_unsort }, { "Save these rows to the vault...\tCtrl+E", grid_save } }; GtkWidget *m = gtk_menu_new(); for (int i = 0; i < 4; i++) { tItem[i] = gtk_menu_item_new_with_label(it[i].t); g_signal_connect(tItem[i], "activate", G_CALLBACK(it[i].f), NULL); gtk_menu_shell_append(GTK_MENU_SHELL(m), tItem[i]); } item(m, NULL, NULL, NULL);
    mHead = gtk_check_menu_item_new_with_label("First row is a header"); g_signal_connect(mHead, "toggled", G_CALLBACK(on_header), NULL); gtk_menu_shell_append(GTK_MENU_SHELL(m), mHead); mQuote = gtk_check_menu_item_new_with_label("Quotation marks group text"); g_signal_connect(mQuote, "toggled", G_CALLBACK(on_quotes), NULL); gtk_menu_shell_append(GTK_MENU_SHELL(m), mQuote);
    static const struct { const char *t; char c; } de[] = { { "Automatic", 0 }, { "Comma", ',' }, { "Semicolon", ';' }, { "Tab", '\t' }, { "Pipe", '|' } }; GtkWidget *s = gtk_menu_new(); GSList *gr = NULL; for (int i = 0; i < 5; i++) { mDelim[i] = gtk_radio_menu_item_new_with_label(gr, de[i].t); gr = gtk_radio_menu_item_get_group(GTK_RADIO_MENU_ITEM(mDelim[i])); g_signal_connect(mDelim[i], "toggled", G_CALLBACK(on_delim), GINT_TO_POINTER(de[i].c)); gtk_menu_shell_append(GTK_MENU_SHELL(s), mDelim[i]); } mSepar = gtk_menu_item_new_with_label("Separator"); gtk_menu_item_set_submenu(GTK_MENU_ITEM(mSepar), s); gtk_menu_shell_append(GTK_MENU_SHELL(m), mSepar); return m;
}
void grid_states(int on) { on = on && c; gtk_widget_set_sensitive(tItem[0], on); gtk_widget_set_sensitive(tItem[1], on && nk); gtk_widget_set_sensitive(tItem[2], on && sortCol >= 0); gtk_widget_set_sensitive(tItem[3], on); gtk_widget_set_sensitive(mHead, on && (kind == G_CSV || kind == G_XLSX)); gtk_widget_set_sensitive(mQuote, on && kind == G_CSV); gtk_widget_set_sensitive(mSepar, on && kind == G_CSV); }
GtkWidget *grid_new(void) {
    extra = g_array_new(FALSE, FALSE, sizeof(u64));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *g = gtk_grid_new(); gtk_container_set_border_width(GTK_CONTAINER(bar), 6);
    cols = gtk_combo_box_text_new(); ops = gtk_combo_box_text_new(); for (int i = 0; i < OP_COUNT; i++) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ops), op[i]); gtk_combo_box_set_active(GTK_COMBO_BOX(ops), 0);
    GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(cols)); g_object_set(cells->data, "ellipsize", PANGO_ELLIPSIZE_END, "width-chars", 16, NULL); g_list_free(cells);
    find_ = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(find_), "Filter, then press Enter"); gtk_entry_set_max_length(GTK_ENTRY(find_), 250); g_signal_connect(find_, "activate", G_CALLBACK(on_filter), NULL);
    sheets = gtk_combo_box_text_new(); gtk_widget_set_no_show_all(sheets, TRUE); cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(sheets)); g_object_set(cells->data, "ellipsize", PANGO_ELLIPSIZE_END, "width-chars", 16, NULL); g_list_free(cells); g_signal_connect(sheets, "changed", G_CALLBACK(on_sheet), NULL);
    static const struct { const char *t; void (*f)(void); } po[9] = { { "Sort ascending", on_up }, { "Sort descending", on_down }, { "Original order", on_unsort }, { "Filter by this value", on_same }, { "Column totals", on_total }, { "Copy cell", copy_cell }, { "Copy whole rows", copy_rows }, { "Show full row", on_detail }, { "Save these rows...", grid_save } }; pop = gtk_menu_new(); for (int i = 0; i < 9; i++) { pItem[i] = gtk_menu_item_new_with_label(po[i].t); g_signal_connect(pItem[i], "activate", G_CALLBACK(po[i].f), NULL); gtk_menu_shell_append(GTK_MENU_SHELL(pop), pItem[i]); } gtk_widget_show_all(pop);
    GtkWidget *b[] = { sheets, cols, ops, find_, button("Filter", on_filter), button("Show all", on_clear), button("Totals", on_total), button("Save rows", grid_save) }; for (int i = 0; i < 8; i++) gtk_box_pack_start(GTK_BOX(bar), b[i], i == 3, i == 3, 0);
    value = gtk_entry_new(); gtk_editable_set_editable(GTK_EDITABLE(value), FALSE); gtk_entry_set_placeholder_text(GTK_ENTRY(value), "Click a cell to see all of it here"); clip_ours(value); status = gtk_label_new(""); gtk_widget_set_halign(status, GTK_ALIGN_START); g_object_set(status, "margin", 6, NULL);
    area = gtk_drawing_area_new(); gtk_widget_set_name(area, "table"); gtk_widget_set_hexpand(area, TRUE); gtk_widget_set_vexpand(area, TRUE); gtk_widget_set_can_focus(area, TRUE); gtk_widget_add_events(area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_KEY_PRESS_MASK);
    ha = gtk_adjustment_new(0, 0, 1, 1, 1, 1); va = gtk_adjustment_new(0, 0, 1, 1, 1, 1); hbar = gtk_scrollbar_new(GTK_ORIENTATION_HORIZONTAL, ha); vbar = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, va);
    g_signal_connect(area, "draw", G_CALLBACK(draw), NULL); g_signal_connect(area, "size-allocate", G_CALLBACK(on_size), NULL); g_signal_connect(area, "button-press-event", G_CALLBACK(press), NULL); g_signal_connect(area, "button-release-event", G_CALLBACK(release), NULL); g_signal_connect(area, "motion-notify-event", G_CALLBACK(motion), NULL); g_signal_connect(area, "scroll-event", G_CALLBACK(wheel), NULL); g_signal_connect(area, "key-press-event", G_CALLBACK(key), NULL);
    g_signal_connect_swapped(ha, "value-changed", G_CALLBACK(gtk_widget_queue_draw), area); g_signal_connect_swapped(va, "value-changed", G_CALLBACK(gtk_widget_queue_draw), area);
    gtk_grid_attach(GTK_GRID(g), area, 0, 0, 1, 1); gtk_grid_attach(GTK_GRID(g), vbar, 1, 0, 1, 1); gtk_grid_attach(GTK_GRID(g), hbar, 0, 1, 1, 1);
    gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(box), value, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(box), g, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(box), status, FALSE, FALSE, 0); return box;
}
static void columns(void) {                                                /* names and widths, from the first rows */
    filling = 1; gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(cols)); for (int i = 0; i < ncol; i++) { explicit_bzero(head[i], strlen(head[i])); g_free(head[i]); head[i] = NULL; } ncol = MIN(c->ncols, MAX_COLS); gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cols), "Any column"); PangoLayout *l = gtk_widget_create_pango_layout(area, NULL); u64 n = MIN(rows(), 50);
    for (int k = 0; k < ncol; k++) {
        head[k] = c->header && c->nrows ? cell(0, k) : NULL; if (!head[k] || !*head[k]) { g_free(head[k]); head[k] = g_strdup_printf("Column %d", k + 1); } gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cols), head[k]); int w = 70, x;
        for (u64 i = 0; i <= n && k < 200; i++) { char *v = i ? cell(real(i - 1), k) : g_strdup(head[k]), q[400]; g_utf8_strncpy(q, v, MIN(g_utf8_strlen(v, 2000), 60)); pango_layout_set_text(l, q, -1); pango_layout_get_pixel_size(l, &x, NULL); w = MAX(w, x + (i ? 16 : 34)); g_free(v); } width[k] = MIN(w, 340);
    }
    g_object_unref(l); gtk_combo_box_set_active(GTK_COMBO_BOX(cols), 0); filling = 0;
}
static void view_drop(void) { free(bits); free(order); bits = NULL; order = NULL; count = 0; sortCol = -1; desc = 0; selRow = anchor = 0; selCol = -1; dragCol = -1; extra_drop(); nk = any_ = 0; explicit_bzero(conds, sizeof conds); found_drop(); gtk_entry_set_text(GTK_ENTRY(value), ""); }
static void table_drop(void) { cache_drop(); csv_close(c); c = NULL; view_drop(); }
static void table_set(Csv *t) { table_drop(); c = t; columns(); bar_show(); gtk_adjustment_set_value(ha, 0); gtk_adjustment_set_value(va, 0); limits(); say_rows(); gtk_widget_grab_focus(area); }
static void on_header(void) { if (filling || !c || (kind != G_CSV && kind != G_XLSX)) return; optHeader = !optHeader; view_drop(); c->header = optHeader; columns(); bar_show(); gtk_adjustment_set_value(va, 0); limits(); say_rows(); }
void grid_close(void) {
    table_drop(); for (int i = 0; i < ncol; i++) { explicit_bzero(head[i], strlen(head[i])); g_free(head[i]); head[i] = NULL; } ncol = 0; book_free(book, kind); book = NULL; file_free(src); src = NULL; g_clear_pointer(&fname, g_free);
    filling = 1; gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(sheets)); gtk_widget_hide(sheets); gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(cols)); gtk_combo_box_set_active(GTK_COMBO_BOX(ops), 0); gtk_entry_set_text(GTK_ENTRY(find_), ""); gtk_entry_set_text(GTK_ENTRY(value), ""); gtk_label_set_text(GTK_LABEL(status), ""); filling = 0; gtk_widget_queue_draw(area);
}
