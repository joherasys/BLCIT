/* Tables: draws only the rows on screen, so the number of rows does not matter. The CSVIT engine (core.c) does the reading. */
#include "app.h"
#include <math.h>

static GtkWidget *area, *hbar, *vbar, *find_, *cols, *ops, *value, *status; static GtkAdjustment *ha, *va;
static Csv *c; static u64 *bits, count; static u32 *order; static int sortCol = -1, desc; static int width[MAX_COLS], ncol; static char *head[MAX_COLS];
static u64 selRow; static int selCol = -1, dragCol = -1, filling; static double dragX; static int dragW;
enum { RH = 24, NUM = 76, CACHE = 64 }; static struct { u64 k; Block *b; } cache[CACHE];

static void cache_drop(void) { for (int i = 0; i < CACHE; i++) { block_free(cache[i].b); cache[i].b = NULL; } }
static u64 rows(void) { return bits ? count : c && c->nrows > (u64)c->header ? c->nrows - (u64)c->header : 0; }
static u64 real(u64 i) { return order ? order[i] : i + (u64)c->header; }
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
    (void)d; int W = gtk_widget_get_allocated_width(w), H = gtk_widget_get_allocated_height(w); GtkStyleContext *s = gtk_widget_get_style_context(w); GdkRGBA fg; gtk_style_context_get_color(s, gtk_style_context_get_state(s), &fg);
    int dark = fg.red + fg.green + fg.blue > 1.5; double bg = dark ? 0.13 : 1, hd = dark ? 0.2 : 0.94; cairo_set_source_rgb(cr, bg, bg, bg); cairo_paint(cr); if (!c) return TRUE;
    double ox = gtk_adjustment_get_value(ha), oy = gtk_adjustment_get_value(va); u64 n = rows(), first = (u64)(oy / RH); PangoLayout *l = gtk_widget_create_pango_layout(w, NULL); pango_layout_set_ellipsize(l, PANGO_ELLIPSIZE_END); pango_layout_set_single_paragraph_mode(l, TRUE);
    for (u64 i = first; i < n; i++) {
        double y = RH + (double)i * RH - oy, x = NUM - ox; if (y > H) break; u64 r = real(i); char t[30];
        for (int k = 0; k < ncol && x < W; x += width[k++]) {
            if (x + width[k] < NUM) continue;
            if (i == selRow && k == selCol) { cairo_set_source_rgba(cr, 0.2, 0.5, 0.9, 0.3); cairo_rectangle(cr, x, y, width[k], RH); cairo_fill(cr); }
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
static void select_(u64 r, int k) {
    u64 n = rows(); if (!c || !n || k < 0) return; if (r >= n) r = n - 1; if (k >= ncol) k = ncol - 1; selRow = r; selCol = k; char *t = cell(real(r), k); gtk_entry_set_text(GTK_ENTRY(value), t); g_free(t);
    double y = (double)r * RH, oy = gtk_adjustment_get_value(va), h = gtk_adjustment_get_page_size(va), x = 0; for (int i = 0; i < k; i++) x += width[i]; if (y < oy) gtk_adjustment_set_value(va, y); else if (y + RH > oy + h) gtk_adjustment_set_value(va, y + RH - h);
    double ox = gtk_adjustment_get_value(ha), w = gtk_adjustment_get_page_size(ha) - NUM; if (x < ox) gtk_adjustment_set_value(ha, x); else if (x + width[k] > ox + w) gtk_adjustment_set_value(ha, MIN(x, x + width[k] - w)); gtk_widget_queue_draw(area);
}

/* ---------- filter, sort, totals ---------- */
typedef struct { Cond k; int any, sort, desc; u64 *bits, n; u32 *order; SortInfo si; Totals t; Wr *w; } Work;
static int work_run(void *x, Prog *p) {
    Work *w = x; if (w->any && !csv_filter(c, &w->k, 1, 0, p, &w->bits, &w->n)) return 0;
    if (!w->any) w->n = c->nrows > (u64)c->header ? c->nrows - (u64)c->header : 0;
    if (w->sort >= 0 && w->n) { if (!(w->order = csv_sort(c, w->bits, w->n, w->sort, w->desc, p, &w->si))) return 0; } else if (w->bits && !(w->order = csv_order(c, w->bits, w->n))) { p->failed = 1; lstrcpyW(p->err, L"Out of memory."); return 0; }
    return 1;
}
static void apply(int sort, int down) {
    if (!c || !c->indexed) return; Work w = { .sort = sort, .desc = down }; Prog p = {0}; const char *t = gtk_entry_get_text(GTK_ENTRY(find_)); int op = gtk_combo_box_get_active(GTK_COMBO_BOX(ops));
    w.any = *t || op == OP_BLANK || op == OP_NOTBLANK; if (w.any) cond_set(&w.k, gtk_combo_box_get_active(GTK_COMBO_BOX(cols)) - 1, op, t, (int)strlen(t));
    if (!w.any && sort < 0 && !bits && !order) return;
    if (!run_job(sort >= 0 ? "Sorting..." : "Filtering...", work_run, &w, &p) || !c) { free(w.bits); free(w.order); job_result(&p); return; }
    free(bits); free(order); bits = w.bits; order = w.order; count = w.n; sortCol = sort; desc = down; selCol = -1; gtk_entry_set_text(GTK_ENTRY(value), ""); gtk_adjustment_set_value(va, 0); limits(); say_rows();
    if (sort >= 0 && w.si.compared) say("Very long values were compared by their first %u bytes only", w.si.compared);
}
static void on_filter(void) { if (!filling) apply(sortCol, desc); }
static void on_clear(void) { filling = 1; gtk_entry_set_text(GTK_ENTRY(find_), ""); gtk_combo_box_set_active(GTK_COMBO_BOX(cols), 0); gtk_combo_box_set_active(GTK_COMBO_BOX(ops), 0); filling = 0; apply(-1, 0); }
static int total_run(void *x, Prog *p) { Work *w = x; return csv_totals(c, bits, w->sort, p, &w->t); }
static void on_total(void) {
    if (!c) return; if (selCol < 0) { say("Click a cell in the column you want to add up first"); return; }
    Work w = { .sort = selCol }; Prog p = {0}; if (!run_job("Adding up...", total_run, &w, &p) || !c) { job_result(&p); return; } Totals *t = &w.t;
    if (!t->numeric) info(head[selCol], "%'llu rows, %'llu blank. This column has no numbers.", (unsigned long long)t->rows, (unsigned long long)t->blank);
    else info(head[selCol], "Sum: %'.15g\nAverage: %'.10g\nSmallest: %'.15g\nLargest: %'.15g\n\n%'llu numbers in %'llu rows, %'llu blank.", t->sum, t->sum / (double)t->numeric, t->min, t->max, (unsigned long long)t->numeric, (unsigned long long)t->rows, (unsigned long long)t->blank);
}
static int save_run(void *x, Prog *p) { return csv_export(c, bits, order, rows(), sortCol >= 0, ((Work *)x)->w, p); }
static void on_save(void) {
    if (!c) return; char *n = ask_name("Save these rows", "The rows you see now become a new file inside the vault. Name:", "Rows.csv"); Work w = {0}; Prog p = {0}; if (!n || !vlt || !c) { g_free(n); return; }
    if (!(w.w = wr_new(vlt))) { g_free(n); warn("The file could not be created. The disk may be full."); return; }
    int ok = run_job("Saving the rows...", save_run, &w, &p); if (ok) { wchar_t *q = w_of(n); ok = wr_done(w.w, q, 0, NULL, 1, NULL); g_free(q); if (!ok) warn("The file could not be saved. The disk may be full."); else { app_changed(); say("Saved %s in the vault", n); } } else { wr_drop(w.w); job_result(&p); } g_free(n);
}

/* ---------- mouse and keys ---------- */
static gboolean press(GtkWidget *w, GdkEventButton *e, gpointer d) {
    (void)d; gtk_widget_grab_focus(w); if (!c || e->button != 1) return FALSE;
    if (e->y < RH) { int k = edge_at(e->x); if (k >= 0) { dragCol = k; dragX = e->x; dragW = width[k]; } else if (e->type == GDK_BUTTON_PRESS && (k = col_at(e->x, NULL)) >= 0) apply(k, k == sortCol && !desc); return TRUE; }
    u64 r = (u64)((e->y - RH + gtk_adjustment_get_value(va)) / RH); if (r < rows()) select_(r, col_at(e->x, NULL)); return TRUE;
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
    case GDK_KEY_c: if (e->state & GDK_CONTROL_MASK) { gtk_editable_select_region(GTK_EDITABLE(value), 0, -1); g_signal_emit_by_name(value, "copy-clipboard"); say("Copied. It is cleared when the vault locks"); return TRUE; } return FALSE;
    default: return FALSE;
    }
    select_(r, k); return TRUE;
}
void grid_find(void) { gtk_widget_grab_focus(find_); }
static GtkWidget *button(const char *t, GCallback f) { GtkWidget *b = gtk_button_new_with_label(t); g_signal_connect(b, "clicked", f, NULL); return b; }
GtkWidget *grid_new(void) {
    static const char *op[] = { "contains", "does not contain", "is", "is not", "starts with", "more than", "at least", "less than", "at most", "is blank", "is not blank" }; G_STATIC_ASSERT(G_N_ELEMENTS(op) == OP_COUNT);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *g = gtk_grid_new(); gtk_container_set_border_width(GTK_CONTAINER(bar), 6);
    cols = gtk_combo_box_text_new(); ops = gtk_combo_box_text_new(); for (int i = 0; i < OP_COUNT; i++) gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(ops), op[i]); gtk_combo_box_set_active(GTK_COMBO_BOX(ops), 0);
    GList *cells = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(cols)); g_object_set(cells->data, "ellipsize", PANGO_ELLIPSIZE_END, "width-chars", 16, NULL); g_list_free(cells);
    find_ = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(find_), "Filter, then press Enter"); gtk_entry_set_max_length(GTK_ENTRY(find_), 250); g_signal_connect(find_, "activate", G_CALLBACK(on_filter), NULL);
    GtkWidget *b[] = { cols, ops, find_, button("Filter", on_filter), button("Show all", on_clear), button("Totals", on_total), button("Save rows", on_save) }; for (int i = 0; i < 7; i++) gtk_box_pack_start(GTK_BOX(bar), b[i], i == 2, i == 2, 0);
    value = gtk_entry_new(); gtk_editable_set_editable(GTK_EDITABLE(value), FALSE); gtk_entry_set_placeholder_text(GTK_ENTRY(value), "Click a cell to see all of it here"); clip_ours(value); status = gtk_label_new(""); gtk_widget_set_halign(status, GTK_ALIGN_START); g_object_set(status, "margin", 6, NULL);
    area = gtk_drawing_area_new(); gtk_widget_set_name(area, "table"); gtk_widget_set_hexpand(area, TRUE); gtk_widget_set_vexpand(area, TRUE); gtk_widget_set_can_focus(area, TRUE); gtk_widget_add_events(area, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK | GDK_KEY_PRESS_MASK);
    ha = gtk_adjustment_new(0, 0, 1, 1, 1, 1); va = gtk_adjustment_new(0, 0, 1, 1, 1, 1); hbar = gtk_scrollbar_new(GTK_ORIENTATION_HORIZONTAL, ha); vbar = gtk_scrollbar_new(GTK_ORIENTATION_VERTICAL, va);
    g_signal_connect(area, "draw", G_CALLBACK(draw), NULL); g_signal_connect(area, "size-allocate", G_CALLBACK(on_size), NULL); g_signal_connect(area, "button-press-event", G_CALLBACK(press), NULL); g_signal_connect(area, "button-release-event", G_CALLBACK(release), NULL); g_signal_connect(area, "motion-notify-event", G_CALLBACK(motion), NULL); g_signal_connect(area, "scroll-event", G_CALLBACK(wheel), NULL); g_signal_connect(area, "key-press-event", G_CALLBACK(key), NULL);
    g_signal_connect_swapped(ha, "value-changed", G_CALLBACK(gtk_widget_queue_draw), area); g_signal_connect_swapped(va, "value-changed", G_CALLBACK(gtk_widget_queue_draw), area);
    gtk_grid_attach(GTK_GRID(g), area, 0, 0, 1, 1); gtk_grid_attach(GTK_GRID(g), vbar, 1, 0, 1, 1); gtk_grid_attach(GTK_GRID(g), hbar, 0, 1, 1, 1);
    gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(box), value, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(box), g, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(box), status, FALSE, FALSE, 0); return box;
}
void grid_show(Csv *t) {
    grid_close(); c = t; ncol = MIN(c->ncols, MAX_COLS); filling = 1; gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cols), "Any column"); PangoLayout *l = gtk_widget_create_pango_layout(area, NULL); u64 n = MIN(rows(), 50);
    for (int k = 0; k < ncol; k++) {
        head[k] = c->header && c->nrows ? cell(0, k) : NULL; if (!head[k] || !*head[k]) { g_free(head[k]); head[k] = g_strdup_printf("Column %d", k + 1); } gtk_combo_box_text_append_text(GTK_COMBO_BOX_TEXT(cols), head[k]); int w = 70, x;
        for (u64 i = 0; i <= n && k < 200; i++) { char *v = i ? cell(real(i - 1), k) : g_strdup(head[k]), q[400]; g_utf8_strncpy(q, v, MIN(g_utf8_strlen(v, 2000), 60)); pango_layout_set_text(l, q, -1); pango_layout_get_pixel_size(l, &x, NULL); w = MAX(w, x + (i ? 16 : 34)); g_free(v); } width[k] = MIN(w, 340);
    }
    g_object_unref(l); gtk_combo_box_set_active(GTK_COMBO_BOX(cols), 0); filling = 0; gtk_adjustment_set_value(ha, 0); gtk_adjustment_set_value(va, 0); limits(); say_rows(); gtk_widget_grab_focus(area);
}
void grid_close(void) {
    cache_drop(); csv_close(c); c = NULL; free(bits); free(order); bits = NULL; order = NULL; count = 0; sortCol = -1; desc = 0; selRow = 0; selCol = -1; dragCol = -1; for (int i = 0; i < ncol; i++) { explicit_bzero(head[i], strlen(head[i])); g_free(head[i]); head[i] = NULL; } ncol = 0;
    filling = 1; gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(cols)); gtk_combo_box_set_active(GTK_COMBO_BOX(ops), 0); gtk_entry_set_text(GTK_ENTRY(find_), ""); gtk_entry_set_text(GTK_ENTRY(value), ""); gtk_label_set_text(GTK_LABEL(status), ""); filling = 0; gtk_widget_queue_draw(area);
}
