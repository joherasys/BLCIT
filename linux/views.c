/* The text editor and the picture viewer. Everything is decrypted into memory only. */
#include "app.h"

/* ---------- text ---------- */
static GtkWidget *tv, *tfind, *tstat, *tsave, *twrap; static GtkTextBuffer *tb; static u8 tid[16]; static int topen, tro, tenc, tcrlf, tquiet; enum { E_UTF8, E_BOM, E_LE, E_BE, E_ANSI };
typedef struct { int ins, at, len; char *s; } Step; static GArray *steps;  /* for undo */
static void steps_clear(void) { for (guint i = 0; i < steps->len; i++) { Step *s = &g_array_index(steps, Step, i); explicit_bzero(s->s, strlen(s->s)); g_free(s->s); } g_array_set_size(steps, 0); }
static void tsay(const char *s) { static const char *e[] = { "UTF-8", "UTF-8", "UTF-16", "UTF-16", "Windows text" }; char *t = g_strdup_printf("%s%s%s", s, *s ? "  -  " : "", e[tenc]); gtk_label_set_text(GTK_LABEL(tstat), t); g_free(t); }
static void step_add(int ins, int at, const char *s, int bytes) {
    if (tquiet) return; int len = (int)g_utf8_strlen(s, bytes); Step *l = steps->len ? &g_array_index(steps, Step, steps->len - 1) : NULL;
    if (ins && len == 1 && *s != '\n' && l && l->ins && l->at + l->len == at && l->len < 40) { char *z = g_strdup_printf("%s%.*s", l->s, bytes, s); g_free(l->s); l->s = z; l->len++; return; }      /* typing is undone a stretch at a time */
    Step n = { ins, at, len, g_strndup(s, (gsize)bytes) }; g_array_append_val(steps, n);
}
static void on_ins(GtkTextBuffer *b, GtkTextIter *i, char *s, int n, gpointer d) { (void)b; (void)d; step_add(1, gtk_text_iter_get_offset(i), s, n < 0 ? (int)strlen(s) : n); }
static void on_del(GtkTextBuffer *b, GtkTextIter *i, GtkTextIter *e, gpointer d) { (void)d; if (tquiet) return; char *s = gtk_text_buffer_get_slice(b, i, e, TRUE); step_add(0, gtk_text_iter_get_offset(i), s, (int)strlen(s)); g_free(s); }
void text_undo(void) {
    if (!topen || tro || !steps->len) return; Step s = g_array_index(steps, Step, steps->len - 1); g_array_set_size(steps, steps->len - 1); GtkTextIter a, b; tquiet = 1; gtk_text_buffer_get_iter_at_offset(tb, &a, s.at);
    if (s.ins) { gtk_text_buffer_get_iter_at_offset(tb, &b, s.at + s.len); gtk_text_buffer_delete(tb, &a, &b); } else gtk_text_buffer_insert(tb, &a, s.s, -1);
    tquiet = 0; gtk_text_buffer_place_cursor(tb, &a); gtk_text_view_scroll_mark_onscreen(GTK_TEXT_VIEW(tv), gtk_text_buffer_get_insert(tb)); g_free(s.s);
}
static void set_text(const char *s, gssize n) { tquiet = 1; gtk_text_buffer_set_text(tb, s, (int)n); tquiet = 0; steps_clear(); gtk_text_buffer_set_modified(tb, FALSE); GtkTextIter a; gtk_text_buffer_get_start_iter(tb, &a); gtk_text_buffer_place_cursor(tb, &a); }
static char *get_text(void) { GtkTextIter a, b; gtk_text_buffer_get_bounds(tb, &a, &b); return gtk_text_buffer_get_text(tb, &a, &b, TRUE); }
static void tfind_go(int dir) {
    const char *q = gtk_entry_get_text(GTK_ENTRY(tfind)); GtkTextIter a, b, s, e; if (!*q) { gtk_widget_grab_focus(tfind); return; } gtk_text_buffer_get_selection_bounds(tb, &a, &b);
    for (int pass = 0; pass < 2; pass++) {
        if (dir > 0 ? gtk_text_iter_forward_search(&b, q, GTK_TEXT_SEARCH_CASE_INSENSITIVE | GTK_TEXT_SEARCH_TEXT_ONLY, &s, &e, NULL) : gtk_text_iter_backward_search(&a, q, GTK_TEXT_SEARCH_CASE_INSENSITIVE | GTK_TEXT_SEARCH_TEXT_ONLY, &s, &e, NULL)) { gtk_text_buffer_select_range(tb, &s, &e); gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(tv), &s, 0.1, FALSE, 0, 0); tsay(pass ? "Continued from the other end" : ""); return; }
        if (dir > 0) gtk_text_buffer_get_start_iter(tb, &b); else gtk_text_buffer_get_end_iter(tb, &a);
    }
    tsay("No matches found");
}
static void on_next(void) { tfind_go(1); }
static void on_prev(void) { tfind_go(-1); }
static void on_save(void) { text_save(0); }
static void on_wrap(void) { gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(tv), gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(twrap)) ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE); }
void text_wrap(void) { gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(twrap), !gtk_toggle_button_get_active(GTK_TOGGLE_BUTTON(twrap))); }
void text_copy(void) { g_signal_emit_by_name(tv, "copy-clipboard"); }
void text_all(void) { g_signal_emit_by_name(tv, "select-all", TRUE); }
static void on_pop(GtkTextView *v, GtkWidget *m, gpointer d) { (void)v; (void)d; if (!GTK_IS_MENU(m)) return; GtkWidget *i = gtk_menu_item_new_with_label("Undo"), *l = gtk_separator_menu_item_new(); gtk_widget_set_sensitive(i, !tro && steps->len); g_signal_connect(i, "activate", G_CALLBACK(text_undo), NULL); gtk_menu_shell_prepend(GTK_MENU_SHELL(m), l); gtk_menu_shell_prepend(GTK_MENU_SHELL(m), i); gtk_widget_show(i); gtk_widget_show(l); }
void text_next(int dir) { tfind_go(dir); }
void text_find(void) { gtk_widget_grab_focus(tfind); }
GtkWidget *text_new(void) {
    steps = g_array_new(FALSE, FALSE, sizeof(Step)); GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *sw = gtk_scrolled_window_new(NULL, NULL); gtk_container_set_border_width(GTK_CONTAINER(bar), 6);
    tsave = gtk_button_new_with_label("Save"); g_signal_connect(tsave, "clicked", G_CALLBACK(on_save), NULL); tfind = gtk_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(tfind), "Find text"); g_signal_connect(tfind, "activate", G_CALLBACK(on_next), NULL);
    GtkWidget *n = gtk_button_new_with_label("Find next"), *p = gtk_button_new_with_label("Find back"); g_signal_connect(n, "clicked", G_CALLBACK(on_next), NULL); g_signal_connect(p, "clicked", G_CALLBACK(on_prev), NULL); twrap = gtk_check_button_new_with_label("Wrap lines"); g_signal_connect(twrap, "toggled", G_CALLBACK(on_wrap), NULL);
    GtkWidget *w[] = { tsave, tfind, n, p, twrap }; for (int i = 0; i < 5; i++) gtk_box_pack_start(GTK_BOX(bar), w[i], i == 1, i == 1, 0);
    tv = gtk_text_view_new(); tb = gtk_text_view_get_buffer(GTK_TEXT_VIEW(tv)); gtk_text_view_set_monospace(GTK_TEXT_VIEW(tv), TRUE); gtk_text_view_set_left_margin(GTK_TEXT_VIEW(tv), 8); gtk_text_view_set_top_margin(GTK_TEXT_VIEW(tv), 6); gtk_text_view_set_accepts_tab(GTK_TEXT_VIEW(tv), TRUE); gtk_toggle_button_set_active(GTK_TOGGLE_BUTTON(twrap), TRUE);
    g_signal_connect(tb, "insert-text", G_CALLBACK(on_ins), NULL); g_signal_connect(tb, "delete-range", G_CALLBACK(on_del), NULL); g_signal_connect(tv, "populate-popup", G_CALLBACK(on_pop), NULL); clip_ours(tv); tstat = gtk_label_new(""); gtk_widget_set_halign(tstat, GTK_ALIGN_START); g_object_set(tstat, "margin", 6, NULL);
    gtk_container_add(GTK_CONTAINER(sw), tv); gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(box), sw, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(box), tstat, FALSE, FALSE, 0); return box;
}
int text_open(File *f, const u8 id[16], int ro) {
    size_t n = (size_t)file_size(f), at = 0; gsize m = 0; if (n > TEXT_MAX) return 0; char *b = malloc(n + 2), *t = NULL; Io *io = io_open(f); int ok = b && io && (!n || io_read(io, 0, b, n)); io_close(io); if (!ok) { free(b); return 0; }
    const u8 *u = (u8 *)b; int e = E_UTF8; if (n >= 3 && !memcmp(b, "\xEF\xBB\xBF", 3)) { e = E_BOM; at = 3; } else if (n >= 2 && u[0] == 0xFF && u[1] == 0xFE) { e = E_LE; at = 2; } else if (n >= 2 && u[0] == 0xFE && u[1] == 0xFF) { e = E_BE; at = 2; }
    if (e == E_LE || e == E_BE) t = g_convert(b + at, (gssize)((n - at) & ~(size_t)1), "UTF-8", e == E_LE ? "UTF-16LE" : "UTF-16BE", NULL, &m, NULL);
    else if (!memchr(b, 0, n)) { if (g_utf8_validate(b + at, (gssize)(n - at), NULL)) { m = n - at; t = g_strndup(b + at, m); } else { e = E_ANSI; t = g_convert(b, (gssize)n, "UTF-8", "WINDOWS-1252", NULL, &m, NULL); if (!t) t = g_convert(b, (gssize)n, "UTF-8", "ISO-8859-1", NULL, &m, NULL); } }
    explicit_bzero(b, n); free(b); if (!t || memchr(t, 0, m)) { g_free(t); return 0; }                                             /* not text */
    int cr = 0, lf = 0; for (gsize i = 0; i < m; i++) if (t[i] == '\n') { if (i && t[i - 1] == '\r') cr++; else lf++; }
    tenc = e; tcrlf = cr > lf; if (cr) { gsize k = 0; for (gsize i = 0; i < m; i++) if (t[i] != '\r' || i + 1 == m || t[i + 1] != '\n') t[k++] = t[i]; m = k; }
    memcpy(tid, id, 16); topen = 1; set_text(t, (gssize)m); explicit_bzero(t, m); g_free(t); tro = ro; gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), !ro); gtk_widget_set_sensitive(tsave, !ro); tsay(ro ? "For looking at only. To change it, keep it in the vault first" : "Ctrl+S saves into the vault"); gtk_widget_grab_focus(tv); return 1;
}
int text_dirty(void) { return topen && gtk_text_buffer_get_modified(tb); }
int text_save(int quiet) {
    if (!topen || tro || !vlt) return 0; char *s = get_text(), *t = s, *o = NULL; gsize n = strlen(s), m = 0; int e = tenc, ok = 0;
    if (tcrlf) { gsize k = 0, l = 0; for (gsize i = 0; i < n; i++) l += s[i] == '\n'; t = g_malloc(n + l + 1); for (gsize i = 0; i < n; i++) { if (s[i] == '\n') t[k++] = '\r'; t[k++] = s[i]; } t[k] = 0; explicit_bzero(s, n); g_free(s); n = k; }
    if (e == E_ANSI && !(o = g_convert(t, (gssize)n, "WINDOWS-1252", "UTF-8", NULL, &m, NULL))) e = E_UTF8;                          /* new letters need UTF-8 */
    if (e == E_LE || e == E_BE) o = g_convert(t, (gssize)n, e == E_LE ? "UTF-16LE" : "UTF-16BE", "UTF-8", NULL, &m, NULL);
    const char *mark = e == E_BOM ? "\xEF\xBB\xBF" : e == E_LE ? "\xFF\xFE" : e == E_BE ? "\xFE\xFF" : ""; if (!o) { o = t; m = n; t = NULL; }
    Wr *w = wr_new(vlt); if (w && wr_add(w, mark, strlen(mark)) && wr_add(w, o, m)) ok = wr_done(w, L"Text.txt", 0, tid, 1, tid); else wr_drop(w);
    explicit_bzero(o, m); g_free(o); if (t) { explicit_bzero(t, n); g_free(t); }
    if (ok) { tenc = e; gtk_text_buffer_set_modified(tb, FALSE); tsay("Saved, encrypted, in the vault"); if (!quiet) app_changed(); } else { tsay("Not saved"); if (!quiet) warn("The text could not be saved. The disk may be full.\n\nIt is still here in the window."); } return ok;
}
void text_close(void) { if (!topen) return; set_text("", 0); gtk_entry_set_text(GTK_ENTRY(tfind), ""); topen = 0; explicit_bzero(tid, 16); gtk_label_set_text(GTK_LABEL(tstat), ""); }
/* Text that could not be saved when the vault locked. Only the same vault can open it again. */
typedef struct Kept { struct Kept *next; u8 *b; size_t n; } Kept; static Kept *kept; typedef struct { u8 id[16]; int enc, crlf; char name[1800]; } KeptHead;
void text_lock(const char *name) {
    if (text_dirty() && !text_save(1)) {
        char *s = get_text(); size_t l = strlen(s), n = sizeof(KeptHead) + l + 1; u8 *b = g_malloc0(n); KeptHead *h = (KeptHead *)b; Kept *k = g_new0(Kept, 1);
        memcpy(h->id, tid, 16); h->enc = tenc; h->crlf = tcrlf; g_strlcpy(h->name, name, sizeof h->name); memcpy(b + sizeof *h, s, l); if ((k->b = vault_seal(vlt, b, n, &k->n))) { k->next = kept; kept = k; } else g_free(k);
        explicit_bzero(b, n); g_free(b); explicit_bzero(s, l); g_free(s);
    }
    text_close();
}
int text_kept(void) { return kept != NULL; }
char *text_restore(void) {
    for (Kept **p = &kept; *p; p = &(*p)->next) {
        Kept *k = *p; size_t n; u8 *b = vault_unseal(vlt, k->b, k->n, &n); if (!b) continue; KeptHead *h = (KeptHead *)b; memcpy(tid, h->id, 16); tenc = h->enc; tcrlf = h->crlf; topen = 1; tro = 0; gtk_text_view_set_editable(GTK_TEXT_VIEW(tv), TRUE); gtk_widget_set_sensitive(tsave, TRUE); char *name = g_strdup(h->name);
        set_text((char *)b + sizeof *h, -1); gtk_text_buffer_set_modified(tb, TRUE); tsay("Not saved yet"); *p = k->next; free(k->b); g_free(k); explicit_bzero(b, n); free(b); return name;
    }
    return NULL;
}

/* ---------- pictures: the Black Box's helper has already decoded them ---------- */
static GtkWidget *pic, *pfit; static cairo_surface_t *ps; static BoxPic px; static int fit = 1, drag; static double zoom = 1, ox, oy, gx, gy;
static double fit_zoom(void) { double a = (double)gtk_widget_get_allocated_width(pic) / px.w, b = (double)gtk_widget_get_allocated_height(pic) / px.h, z = MIN(a, b); return z > 1 ? 1 : z > 0 ? z : 1; }
static void place(void) {
    if (!ps) return; double W = gtk_widget_get_allocated_width(pic), H = gtk_widget_get_allocated_height(pic); if (fit) zoom = fit_zoom(); double w = px.w * zoom, h = px.h * zoom; ox = w <= W ? (W - w) / 2 : CLAMP(ox, W - w, 0); oy = h <= H ? (H - h) / 2 : CLAMP(oy, H - h, 0); const char *t = fit ? "Full size" : "Fit to the window"; if (strcmp(gtk_button_get_label(GTK_BUTTON(pfit)), t)) gtk_button_set_label(GTK_BUTTON(pfit), t);      /* setting it again while sizes are being worked out would leave it blank */ gtk_widget_queue_draw(pic);
}
static gboolean pdraw(GtkWidget *w, cairo_t *cr, gpointer d) {
    (void)w; (void)d; cairo_set_source_rgb(cr, 0.13, 0.13, 0.15); cairo_paint(cr); if (!ps) return TRUE; cairo_translate(cr, ox, oy); cairo_scale(cr, zoom, zoom); cairo_rectangle(cr, 0, 0, px.w, px.h); cairo_clip(cr); cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr);      /* see-through parts are white */
    cairo_set_source_surface(cr, ps, 0, 0); if (zoom > 1) cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_NEAREST); cairo_paint(cr); return TRUE;
}
static void on_fit(void) { if (!ps) return; fit = !fit; if (!fit) zoom = 1; place(); }
static gboolean pwheel(GtkWidget *w, GdkEventScroll *e, gpointer d) {
    (void)w; (void)d; double x = 0, y = 0, was = zoom, low; if (!ps) return TRUE; if (!gdk_event_get_scroll_deltas((GdkEvent *)e, &x, &y)) y = e->direction == GDK_SCROLL_UP ? -1 : e->direction == GDK_SCROLL_DOWN ? 1 : 0; if (y == 0) return TRUE;
    low = MIN(fit_zoom(), 0.1); zoom = CLAMP(zoom * (y < 0 ? 1.25 : 0.8), low, 16); ox = e->x - (e->x - ox) * zoom / was; oy = e->y - (e->y - oy) * zoom / was; fit = 0; place(); return TRUE;
}
static gboolean ppress(GtkWidget *w, GdkEventButton *e, gpointer d) { (void)d; gtk_widget_grab_focus(w); if (e->button != 1) return FALSE; if (e->type == GDK_2BUTTON_PRESS) { drag = 0; on_fit(); } else if (e->type == GDK_BUTTON_PRESS) { drag = 1; gx = e->x; gy = e->y; } return TRUE; }
static gboolean pfree(GtkWidget *w, GdkEventButton *e, gpointer d) { (void)w; (void)e; (void)d; drag = 0; return FALSE; }
static gboolean pmove(GtkWidget *w, GdkEventMotion *e, gpointer d) { (void)w; (void)d; if (!drag) return FALSE; ox += e->x - gx; oy += e->y - gy; gx = e->x; gy = e->y; place(); return TRUE; }
GtkWidget *image_new(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6); gtk_container_set_border_width(GTK_CONTAINER(bar), 6); pfit = gtk_button_new_with_label("Full size"); g_signal_connect(pfit, "clicked", G_CALLBACK(on_fit), NULL); gtk_box_pack_start(GTK_BOX(bar), pfit, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(bar), label_new("The mouse wheel zooms, and dragging moves the picture", 1), FALSE, FALSE, 6);
    pic = gtk_drawing_area_new(); gtk_widget_set_name(pic, "picture"); gtk_widget_set_can_focus(pic, TRUE); gtk_widget_add_events(pic, GDK_BUTTON_PRESS_MASK | GDK_BUTTON_RELEASE_MASK | GDK_POINTER_MOTION_MASK | GDK_SCROLL_MASK | GDK_SMOOTH_SCROLL_MASK); g_signal_connect(pic, "draw", G_CALLBACK(pdraw), NULL); g_signal_connect(pic, "size-allocate", G_CALLBACK(place), NULL); g_signal_connect(pic, "scroll-event", G_CALLBACK(pwheel), NULL); g_signal_connect(pic, "button-press-event", G_CALLBACK(ppress), NULL); g_signal_connect(pic, "button-release-event", G_CALLBACK(pfree), NULL); g_signal_connect(pic, "motion-notify-event", G_CALLBACK(pmove), NULL);
    gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(box), pic, TRUE, TRUE, 0); return box;
}
void image_fit(void) { on_fit(); }
int image_show(BoxPic *p) {
    image_close(); if (!p->px || p->w > 32767 || p->h > 32767) return 0; cairo_surface_t *s = cairo_image_surface_create_for_data(p->px, CAIRO_FORMAT_ARGB32, (int)p->w, (int)p->h, (int)p->w * 4); if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) { cairo_surface_destroy(s); return 0; }
    ps = s; px = *p; p->px = NULL; fit = 1; drag = 0; place(); return 1;
}
void image_close(void) { if (ps) { cairo_surface_destroy(ps); ps = NULL; explicit_bzero(px.px, (size_t)px.w * px.h * 4); VirtualFree(px.px, 0, MEM_RELEASE); px.px = NULL; } gtk_widget_queue_draw(pic); }
