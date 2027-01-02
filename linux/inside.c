/* Compressed files and the Black Box: looking inside, keeping what is found, making and unpacking archives.
   Everything untrusted is unpacked and decoded by the locked-down helper (../src/kid.c). What is opened goes to encrypted scratch files, never straight into the vault. */
#include "app.h"

typedef struct { Peek *a; char *title; wchar_t dir[600]; } Level;          /* a compressed file inside another one is one level deeper */
static Level lv[16]; static int nlv; static GtkWidget *view, *act[3], *pop; static GtkListStore *rows;
enum { A_NAME, A_TYPE, A_SIZE, A_TIME, A_BYTES, A_WHEN, A_KEY, A_ITEM, A_N };      /* A_ITEM -1: a folder */

static const wchar_t *base_w(const wchar_t *n) { const wchar_t *b = wcsrchr(n, '/'); return b ? b + 1 : n; }
static const char *base_of(const char *n) { const char *b = strrchr(n, '/'); return b ? b + 1 : n; }
int inside_depth(void) { return nlv; }
char *inside_path(const char *file) {                                      /* "notes.zip / folder / file.txt" */
    GString *s = g_string_new(NULL); for (int i = 0; i < nlv; i++) { if (s->len) g_string_append(s, " / "); g_string_append(s, lv[i].title); char *d = u8_of(lv[i].dir), **p = g_strsplit(d, "/", -1); for (char **q = p; *q; q++) if (**q) g_string_append_printf(s, " / %s", *q); g_strfreev(p); g_free(d); } if (file) g_string_append_printf(s, "%s%s", s->len ? " / " : "", file); return g_string_free(s, FALSE);
}
static GtkTreeSelection *sel(void) { return gtk_tree_view_get_selection(GTK_TREE_VIEW(view)); }
static int current(int *it, char **name) { GtkTreeModel *m; GtkTreeIter i; if (!nlv || !gtk_tree_selection_get_selected(sel(), &m, &i)) return 0; gtk_tree_model_get(m, &i, A_ITEM, it, A_NAME, name, -1); return 1; }
static void states(void) { int on = nlv && gtk_tree_selection_get_selected(sel(), NULL, NULL); for (int i = 0; i < 2; i++) gtk_widget_set_sensitive(act[i], on); gtk_widget_set_sensitive(act[2], nlv && peek_count(lv[nlv - 1].a)); }
static gint order(GtkTreeModel *m, GtkTreeIter *a, GtkTreeIter *b, gpointer by) {      /* folders always come first */
    int x, y, id, r = 0; GtkSortType o = GTK_SORT_ASCENDING; gtk_tree_sortable_get_sort_column_id(GTK_TREE_SORTABLE(m), &id, &o); gtk_tree_model_get(m, a, A_ITEM, &x, -1); gtk_tree_model_get(m, b, A_ITEM, &y, -1); if ((x < 0) != (y < 0)) { r = x < 0 ? -1 : 1; return o == GTK_SORT_DESCENDING ? -r : r; }
    int c = GPOINTER_TO_INT(by); if (c == A_TYPE || c == A_KEY) { char *p, *q; gtk_tree_model_get(m, a, c, &p, -1); gtk_tree_model_get(m, b, c, &q, -1); r = strcmp(p, q); g_free(p); g_free(q); } else { guint64 p, q; gtk_tree_model_get(m, a, c, &p, -1); gtk_tree_model_get(m, b, c, &q, -1); r = p < q ? -1 : p > q; }
    return r || c == A_KEY ? r : order(m, a, b, GINT_TO_POINTER(A_KEY));
}
static void row_add(const char *n, int it, u64 size, u64 time) {
    char *t = it < 0 ? g_strdup("Folder") : type_text(n), *z = g_format_size(size), *w = time ? time_text(time) : g_strdup(""), *f = g_utf8_casefold(n, -1), *k = g_utf8_collate_key_for_filename(f, -1); gtk_list_store_insert_with_values(rows, NULL, -1, A_NAME, n, A_TYPE, t, A_SIZE, z, A_TIME, w, A_BYTES, (guint64)size, A_WHEN, (guint64)time, A_KEY, k, A_ITEM, it, -1); g_free(t); g_free(z); g_free(w); g_free(f); g_free(k);
}
typedef struct { char *name; u64 size, time; } Fold;
static void fold_free(gpointer p) { Fold *f = p; g_free(f->name); g_free(f); }
static void show(const char *pick) {                                       /* lists the folder we are in */
    Level *v = &lv[nlv - 1]; int n = peek_count(v->a), dl = lstrlenW(v->dir), files = 0, sc = A_KEY; GtkSortType so = GTK_SORT_ASCENDING; GHashTable *h = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, fold_free);
    gtk_tree_sortable_get_sort_column_id(GTK_TREE_SORTABLE(rows), &sc, &so); gtk_tree_view_set_model(GTK_TREE_VIEW(view), NULL); gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(rows), GTK_TREE_SORTABLE_UNSORTED_SORT_COLUMN_ID, GTK_SORT_ASCENDING); gtk_list_store_clear(rows);
    for (int i = 0; i < n; i++) {
        const PeekItem *t = peek_item(v->a, i); if (dl && _wcsnicmp(t->name, v->dir, dl)) continue; char *c = u8_of(t->name + dl), *s = strchr(c, '/'); if (!s) { row_add(c, i, t->size, t->mtime); files++; g_free(c); continue; }
        *s = 0; char *k = g_utf8_casefold(c, -1); Fold *f = g_hash_table_lookup(h, k); if (f) { f->size += t->size; f->time = MAX(f->time, t->mtime); g_free(k); g_free(c); } else { f = g_new0(Fold, 1); *f = (Fold){ c, t->size, t->mtime }; g_hash_table_insert(h, k, f); }      /* one row for each folder, with everything in it added up */
    }
    int fo = (int)g_hash_table_size(h); GHashTableIter hi; gpointer p; g_hash_table_iter_init(&hi, h); while (g_hash_table_iter_next(&hi, NULL, &p)) { Fold *f = p; row_add(f->name, -1, f->size, f->time); } g_hash_table_destroy(h);
    gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(rows), sc, so); gtk_tree_view_set_model(GTK_TREE_VIEW(view), GTK_TREE_MODEL(rows)); GtkTreeIter i, first; gboolean ok = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(rows), &i), any = ok; if (ok) first = i;
    for (; ok && pick; ok = gtk_tree_model_iter_next(GTK_TREE_MODEL(rows), &i)) { char *c; gtk_tree_model_get(GTK_TREE_MODEL(rows), &i, A_NAME, &c, -1); int hit = !strcmp(c, pick); g_free(c); if (hit) { first = i; break; } }
    if (any) { GtkTreePath *q = gtk_tree_model_get_path(GTK_TREE_MODEL(rows), &first); gtk_tree_view_set_cursor(GTK_TREE_VIEW(view), q, NULL, FALSE); gtk_tree_view_scroll_to_cell(GTK_TREE_VIEW(view), q, NULL, FALSE, 0, 0); gtk_tree_path_free(q); }
    states(); char *ft = files_text((u64)files), *t = fo ? g_strdup_printf("%'d folder%s, %s", fo, fo == 1 ? "" : "s", ft) : g_strdup(ft); total(t); g_free(ft); g_free(t); char *w = inside_path(NULL); go_named("inside", w); g_free(w);
}
static void pop_level(void) { if (!nlv) return; nlv--; peek_free(lv[nlv].a); g_free(lv[nlv].title); explicit_bzero(&lv[nlv], sizeof lv[nlv]); }
void inside_close(void) { while (nlv) pop_level(); if (rows) gtk_list_store_clear(rows); }
void inside_focus(void) { gtk_widget_grab_focus(view); }
void inside_back(void) { int i; char *n = NULL; current(&i, &n); show(n); g_free(n); }
int inside_up(void) {
    if (!nlv) return 0; Level *v = &lv[nlv - 1]; char *from; int l = lstrlenW(v->dir); if (l) { v->dir[l - 1] = 0; wchar_t *b = (wchar_t *)base_w(v->dir); from = u8_of(b); *b = 0; } else { from = g_strdup(v->title); pop_level(); if (!nlv) { g_free(from); return 0; } } show(from); g_free(from); return 1;
}

/* ---------- a possible zip bomb: the job waits while the window asks ---------- */
static struct { GMutex m; GCond c; int turn, waiting, answer; BoxSoFar s; } bomb;
static gboolean bomb_show(gpointer x) {
    int turn = GPOINTER_TO_INT(x); g_mutex_lock(&bomb.m); int mine = bomb.waiting && bomb.turn == turn; BoxSoFar s = bomb.s; g_mutex_unlock(&bomb.m); if (!mine) return G_SOURCE_REMOVE;
    static const char *const b[] = { "Stop. Nothing is kept", "Carry on. BLCIT asks again if it grows a lot more, and always leaves 5 GB of the disk free" }; char *i = g_format_size(s.in), *o = g_format_size(s.out), *f = files_text(s.files), *t = g_strdup_printf("So far, %s has turned into %s in %s, and it is not finished.\n\nSome files are made to fill up a computer this way. If you do not expect this much, stop.", i, o, f); int r = choose("This file is getting very big", t, b, 2); g_free(i); g_free(o); g_free(f); g_free(t);
    g_mutex_lock(&bomb.m); if (bomb.waiting && bomb.turn == turn) { bomb.answer = r == 1; bomb.waiting = 0; g_cond_signal(&bomb.c); } g_mutex_unlock(&bomb.m); return G_SOURCE_REMOVE;
}
static int bomb_ask(void *x, const BoxSoFar *s) {                          /* it never waits once it has been told to stop */
    Prog *p = x; g_mutex_lock(&bomb.m); int t = ++bomb.turn; bomb.s = *s; bomb.answer = 0; bomb.waiting = 1; g_idle_add(bomb_show, GINT_TO_POINTER(t)); while (bomb.waiting && !p->cancel) g_cond_wait_until(&bomb.c, &bomb.m, g_get_monotonic_time() + 100000); int a = !bomb.waiting && bomb.answer; bomb.waiting = 0; g_mutex_unlock(&bomb.m); return a;
}
/* A locked file: asks for its password. 1 = try again with it, 0 = the user gave up, -1 = that was not the problem */
static int ask_pass(const Prog *p, const char *name, char *o, int cap) {
    int bad = !lstrcmpW(p->err, bb_why(B_BADPASS)); if (!p->failed || (!bad && lstrcmpW(p->err, bb_why(B_LOCKED)))) return -1; if (!vlt || locking()) return 0;
    char *w = bad ? u8_of(bb_why(B_BADPASS)) : NULL, *t = w ? g_strdup_printf("%s\n%s", name, w) : g_strdup_printf("%s is locked. Type its password or passphrase:", name); GtkWidget *b, *d = dialog_new("Locked file", "Open", &b), *e = entry_in(b, t, 1); gtk_widget_show_all(d); int ok = run_dialog(d) == GTK_RESPONSE_OK && *gtk_entry_get_text(GTK_ENTRY(e)); if (ok) g_strlcpy(o, gtk_entry_get_text(GTK_ENTRY(e)), (gsize)cap); clear_entry(e); gtk_widget_destroy(d); g_free(w); g_free(t); return ok;
}

/* ---------- opening ---------- */
typedef struct { File *f, *keep; Peek *in, *sub; int item, asText, bb, csv, img, stage; BoxPic pic; BoxHow how; char pass[1010]; wchar_t name[600], path[1100]; } Look;      /* in: where it is, not owned */
static void look_free(Look *j) { file_free(j->f); file_free(j->keep); peek_free(j->sub); if (j->pic.px) { explicit_bzero(j->pic.px, (size_t)j->pic.w * j->pic.h * 4); VirtualFree(j->pic.px, 0, MEM_RELEASE); } explicit_bzero(j, sizeof *j); g_free(j); }
static int kind_w(const wchar_t *n) { char *u = u8_of(n); int k = kind_of(u); g_free(u); return k; }
/* From version 2.43 the picture library starts a locked-down program of its own for each picture, which our helper is not allowed to do. There it is used directly. */
#ifndef OWN_JAIL
#define OWN_JAIL (gdk_pixbuf_major_version > 2 || gdk_pixbuf_minor_version > 42)
#endif
static void psize(GdkPixbufLoader *l, int w, int h, gpointer big) { if (w < 1 || h < 1 || (u64)w * (u64)h > 250000000ull) { *(int *)big = 1; gdk_pixbuf_loader_set_size(l, 1, 1); } }      /* a tiny file can claim to be enormous */
static int picture(File *f, BoxPic *o, Prog *p) {
    if (!OWN_JAIL) return bb_picture(f, o, p);
    u64 n = file_size(f); int big = 0, ok = 0; u8 *b = n && n <= 512u << 20 ? malloc((size_t)n) : NULL; Io *io = io_open(f); memset(o, 0, sizeof *o);
    if (b && io && io_read(io, 0, b, (size_t)n)) {
        GdkPixbufLoader *l = gdk_pixbuf_loader_new(); g_signal_connect(l, "size-prepared", G_CALLBACK(psize), &big); ok = gdk_pixbuf_loader_write(l, b, (gsize)n, NULL); ok &= gdk_pixbuf_loader_close(l, NULL);
        GdkPixbuf *x = ok && !big ? gdk_pixbuf_loader_get_pixbuf(l) : NULL; x = x ? gdk_pixbuf_apply_embedded_orientation(x) : NULL; ok = 0;
        if (x) {
            int w = gdk_pixbuf_get_width(x), h = gdk_pixbuf_get_height(x), c = gdk_pixbuf_get_n_channels(x), step = gdk_pixbuf_get_rowstride(x); u8 *s = gdk_pixbuf_get_pixels(x);
            if ((u64)w * (u64)h <= 250000000ull && (o->px = VirtualAlloc(NULL, (size_t)w * h * 4, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE))) { for (int j = 0; j < h; j++) { const u8 *q = s + (size_t)j * step; u8 *d = o->px + (size_t)j * w * 4; for (int i = 0; i < w; i++, q += c, d += 4) { u32 a = c == 4 ? q[3] : 255; d[0] = (u8)((q[2] * a + 127) / 255); d[1] = (u8)((q[1] * a + 127) / 255); d[2] = (u8)((q[0] * a + 127) / 255); d[3] = (u8)a; } } o->w = (u32)w; o->h = (u32)h; ok = 1; }
            explicit_bzero(s, gdk_pixbuf_get_byte_length(x)); g_object_unref(x);
        }
        g_object_unref(l);
    }
    if (io) io_close(io); if (b) { explicit_bzero(b, (size_t)n); free(b); } if (!ok && !p->cancel) { p->failed = 1; lstrcpynW(p->err, L"This picture could not be opened. It may be damaged, or of a type this computer cannot show.", 400); } return ok;
}
/* Opens what was clicked. A compressed file is opened as well, and a plain .gz goes straight on to the one file inside it. The same as peek_run in ../src/main.c. */
static int look_run(void *x, Prog *p) {
    Look *j = x; j->how.ask = bomb_ask; j->how.ctx = p; j->how.pass = j->pass[0] ? j->pass : NULL;
    if (j->bb) { j->how.deep = 1; j->stage = 2; j->sub = bb_open(j->f, j->path, j->name, &j->how, p); return j->sub != NULL; }
    j->stage = 1; int inner = j->in != NULL; if (j->in) j->f = peek_read(j->in, j->item, p);
    while (j->f && !j->asText && archive_kind(j->name)) {
        j->stage = 2; inner = 1; Peek *k = peek_with(j->f, j->name, &j->how, p); if (!k) { file_free(j->f); j->f = NULL; break; }
        if (!peek_single(k)) { j->sub = k; break; }
        j->stage = 4; File *g = peek_read(k, 0, p); lstrcpynW(j->name, peek_item(k, 0)->name, 600); peek_free(k); file_free(j->f); j->f = g;
    }
    int k = j->asText || j->sub || !j->f ? 0 : kind_w(j->name); if (j->f) j->stage = 3;
    if (k == K_IMG) return j->img = picture(j->f, &j->pic, p);
    if (inner && (k == K_EXCEL || k == K_JSON)) {
        File *g = bb_table(j->f, j->name, k == K_JSON, &j->sub, p);
        if (g) { file_free(j->f); j->f = g; j->csv = 1; } else if (!j->sub) { if (k == K_JSON && !p->cancel) { p->failed = 0; p->err[0] = 0; j->asText = 1; } else { file_free(j->f); j->f = NULL; } }      /* JSON with mistakes in it is still text */
    }
    return j->f != NULL;
}
static void look(Look *j, const char *text) {
    wchar_t first[600]; Prog p; int ok, r; lstrcpynW(first, j->name, 600); j->keep = j->f ? file_ref(j->f) : NULL; say("%s", "");
    for (;;) {
        memset(&p, 0, sizeof p); jobBox = 1; ok = run_job(text, look_run, j, &p); if (!vlt || locking()) { look_free(j); return; } if (ok || j->sub) break;
        char *n = u8_of(base_w(j->name)); r = p.cancel ? -1 : ask_pass(&p, n, j->pass, sizeof j->pass); g_free(n); if (!r) { look_free(j); return; }
        if (r < 0) { char *e = u8_of(p.err); look_free(j); if (p.cancel) say("Stopped."); else warn("%s", *e ? e : "This file could not be opened."); g_free(e); return; }
        if (j->in && j->stage == 1) { peek_pass(j->in, j->pass); explicit_bzero(j->pass, sizeof j->pass); } file_free(j->f); j->f = j->keep ? file_ref(j->keep) : NULL; lstrcpyW(j->name, first); text = "Unlocking...";
    }
    char *n = u8_of(base_w(j->name));
    if (j->sub) {
        if (nlv == 16) warn("These compressed files are nested too deeply."); else {
            Level *v = &lv[nlv++]; v->a = j->sub; j->sub = NULL; v->title = j->bb ? g_strconcat("Black Box / ", n, NULL) : g_strdup(n); v->dir[0] = 0; show(NULL);
            if (j->bb) { char *s = j->how.skipped ? g_strdup_printf(" Links left out: %u.", j->how.skipped) : g_strdup(""); say("%s%s", j->how.unsure ? "Unpacked, but if the files look like nonsense, the password was wrong." : "Unpacked in the Black Box. Nothing has been added to your vault.", s); g_free(s); }
        }
    } else if (j->img) { char *full = u8_of(j->name), *t = nlv ? inside_path(n) : g_strdup(full); if (image_show(&j->pic)) go_named("image", t); else warn("This picture is too big to show."); g_free(full); g_free(t); }
    else show_file(j->f, n, NULL, j->asText, j->csv);
    g_free(n); look_free(j);
}
void inside_look(File *f, const char *name) { Look *j = g_new0(Look, 1); wchar_t *w = w_of(name); lstrcpynW(j->name, w, 600); g_free(w); j->f = f; look(j, "Opening..."); }      /* takes f over */
void box_look(File *f, const char *path, const char *name) { Look *j = g_new0(Look, 1); wchar_t *w = w_of(name); lstrcpynW(j->name, w, 600); g_free(w); j->f = f; j->bb = 1; if (path && !w_path(path, j->path, 1000)) { warn("That path is too long."); look_free(j); return; } look(j, "Opening in the Black Box..."); }
void box_pick(void) {                                                      /* a file from this computer. It is never added to the vault */
    static const char *const e[] = { "bin", "zip", "7z", "rar", "tar", "gz", "tgz", "xz", "txz", "bz2", "tbz2", "zst", "tzst", "cab", "enc", NULL }; if (!vlt) return; char *p = pick_file("Open in the Black Box", "Open", "Locked and compressed files", e); if (p && vlt && !locking()) { char *b = g_path_get_basename(p), *n = g_filename_display_name(b); g_strdelimit(n, "\\", '_'); box_look(NULL, p, n); g_free(b); g_free(n); } g_free(p);
}
static void open_row(int asText) {                                         /* a folder opens; a file is unpacked to scratch and shown */
    int it; char *n; if (!current(&it, &n)) return; Level *v = &lv[nlv - 1]; if (it < 0) { wchar_t *w = w_of(n); int l = lstrlenW(v->dir); if (l + lstrlenW(w) + 2 < 600) { lstrcpyW(v->dir + l, w); lstrcatW(v->dir, L"/"); say("%s", ""); show(NULL); } g_free(w); g_free(n); return; }
    Look *j = g_new0(Look, 1); j->in = v->a; j->item = it; j->asText = asText; wchar_t *w = w_of(n); lstrcpynW(j->name, w, 600); g_free(w); g_free(n); look(j, "Opening...");
}
static void on_open(void) { open_row(0); }
static void on_text(void) { open_row(1); }

/* ---------- from the box into the vault ---------- */
typedef struct { Peek *in; int *pick, n, scan, done, failed; u64 bytes; wchar_t into[200]; GString *rep; } Keep;
static void left_out(Keep *j, const wchar_t *name, const char *why) { char *n = u8_of(name); j->failed++; if (j->rep->len < 2000) g_string_append_printf(j->rep, "%s: %s\n", n, why); else if (!g_str_has_suffix(j->rep->str, "...")) g_string_append(j->rep, "..."); g_free(n); }
/* Each file is checked by the virus scanner first, and what it reports, or cannot check, stays out. */
static int keep_run(void *x, Prog *p) {
    enum { STEP = 1 << 20 }; Keep *j = x; u8 *b = malloc(STEP), id[16]; u64 sum = 0; if (!b) { p->failed = 1; lstrcpyW(p->err, L"Out of memory."); return 0; }
    for (int i = 0; i < j->n && !p->cancel; i++) {
        const PeekItem *t = peek_item(j->in, j->pick[i]); wchar_t n[1300], c[600]; swprintf(n, 1300, L"%ls%ls%ls", j->into, j->into[0] ? L"/" : L"", t->name); name_clean(n, c, 600);
        File *f = peek_read(j->in, j->pick[i], p); InterlockedExchange64(&p->total, (LONG64)j->bytes + 1); InterlockedExchange64(&p->done, (LONG64)sum); if (p->cancel) { file_free(f); break; }
        if (!f) { char *e = u8_of(p->err); left_out(j, t->name, e); g_free(e); p->failed = 0; p->err[0] = 0; continue; }
        int r = j->scan ? bb_scan(f, t->name, p) : 1; if (p->cancel) { file_free(f); break; }
        if (r != 1) { left_out(j, t->name, r ? "left in the box, because the virus scanner could not check it" : "left in the box, because the virus scanner says it is harmful"); file_free(f); continue; }
        Wr *w = wr_new(vlt); Io *io = io_open(f); int ok = w && io; u64 at = 0, z = file_size(f); while (ok && at < z && !p->cancel) { size_t k = z - at < STEP ? (size_t)(z - at) : STEP; ok = io_read(io, at, b, k) && wr_add(w, b, k); at += k; InterlockedExchangeAdd64(&p->done, (LONG64)k); }
        io_close(io); file_free(f); if (!ok || p->cancel) { if (w) wr_drop(w); if (p->cancel) break; left_out(j, t->name, "could not be saved. The disk may be full"); break; }
        if (wr_done(w, c, t->mtime, NULL, 0, id)) j->done++; else { left_out(j, t->name, "could not be saved. The disk may be full"); break; } sum += z;
    }
    explicit_bzero(b, STEP); free(b); int ok = !j->done || vault_save(vlt); if (!ok) { p->failed = 1; lstrcpyW(p->err, L"The vault's list could not be saved. The disk may be full."); } return ok;
}
static char *plain(const char *s) { char **p = g_strsplit(s, "_", -1), *o = g_strjoinv("__", p); g_strfreev(p); return o; }      /* on a button, one _ would be a shortcut mark */
static void on_keep(void) {                                                /* the file or folder that is selected, or everything here */
    if (!nlv || !vlt) return; Level *v = &lv[nlv - 1]; int it = -1, n = peek_count(v->a), dl = lstrlenW(v->dir); char *name = NULL; int have = current(&it, &name); wchar_t pre[1300], *wn = w_of(have ? name : ""); swprintf(pre, 1300, L"%ls%ls/", v->dir, wn); g_free(wn); int pl = lstrlenW(pre), *a = g_new(int, n + 1), *b = g_new(int, n + 1), na = 0, nb = 0, ra = 0, rb = 0; u64 za = 0, zb = 0;
    for (int i = 0; i < n; i++) { const PeekItem *t = peek_item(v->a, i); int risk = bb_can_run(t->name); if (have && (it >= 0 ? i == it : !_wcsnicmp(t->name, pre, pl))) { a[na++] = i; za += t->size; ra += risk; } if (!dl || !_wcsnicmp(t->name, v->dir, dl)) { b[nb++] = i; zb += t->size; rb += risk; } }
    int scan = bb_scanner(), q = -1; char *fa = files_text((u64)na), *fb = files_text((u64)nb), *sa = g_format_size(za), *sb = g_format_size(zb), *e = plain(have ? name : ""), *one = g_strdup_printf("%s\n%s, %s", e, fa, sa), *all = g_strdup_printf("Everything here\n%s, %s", fb, sb), *fr = files_text((u64)rb); const char *c[2] = { one, all }; int k = 2; if (!na) { c[0] = all; k = 1; } else if (na == nb) k = 1;
    GString *t = g_string_new(scan ? "The files are checked by this computer's virus scanner first. Anything it reports stays out." : "There is no virus scanner running on this computer, so these files will NOT be checked. To have them checked, install ClamAV (the package clamav-daemon)."); if (rb) g_string_append_printf(t, "\n\nBe careful: %s here can run programs%s. No scanner finds everything, so do not export and open these unless you trust where they came from.", fr, ra && ra != rb ? ", also among those you selected" : "");
    if (nb) q = choose("Keep in the vault?", t->str, c, k); if (q >= 0 && !na) q = 1; g_string_free(t, TRUE); g_free(fa); g_free(fb); g_free(sa); g_free(sb); g_free(e); g_free(one); g_free(all); g_free(fr); g_free(name);
    if (q >= 0 && vlt && !locking()) {
        Keep j = { .in = v->a, .pick = q ? b : a, .n = q ? nb : na, .bytes = q ? zb : za, .scan = scan, .rep = g_string_new(NULL) }; Prog p = {0}; const char *s = strrchr(v->title, '/'); s = s ? s + (s[1] == ' ' ? 2 : 1) : v->title; wchar_t *w = w_of(s); lstrcpynW(j.into, w, 200); g_free(w); wchar_t *d = wcsrchr(j.into, '.'); if (d && d != j.into) *d = 0; if ((d = wcsrchr(j.into, '.')) && !lstrcmpiW(d, L".tar")) *d = 0;
        bk_stop(); jobBox = 1; int ok = run_job(scan ? "Checking and keeping..." : "Keeping...", keep_run, &j, &p); app_changed(); char *f = files_text((u64)j.done); if (!ok) job_result(&p); else { say("Kept %s in the vault%s", f, p.cancel ? ". Stopped early" : ""); if (j.rep->len) warn("Kept %s in the vault.\n\n%s", f, j.rep->str); } g_free(f); g_string_free(j.rep, TRUE);
    }
    g_free(a); g_free(b);
}
void inside_keep(void) { on_keep(); }
void inside_open(int asText) { open_row(asText); }

/* ---------- making and unpacking archives in the vault ---------- */
typedef struct { u8 (*id)[16]; int n, count, zip; const wchar_t *name; BoxHow how; char pass[1010]; } Pack;
static int pack_run(void *x, Prog *p) { Pack *j = x; u8 id[16]; if (j->zip) return zip_make(vlt, (const u8 (*)[16])j->id, j->n, j->name, p, id); j->how.ask = bomb_ask; j->how.ctx = p; j->how.pass = j->pass[0] ? j->pass : NULL; return archive_unpack(vlt, j->id[0], &j->how, p, &j->count); }
static char *name_of(const u8 id[16]) { Item x; if (!vlt || !vault_item(vlt, id, &x)) return NULL; char *n = u8_of(x.name); free(x.name); return n; }
void do_zip(void) {
    if (!vlt) return; Pack j = { .zip = 1 }; j.id = selected(&j.n); char *n = j.n == 1 ? name_of(j.id[0]) : NULL, *m = NULL; if (!j.n) { g_free(j.id); return; } if (n) { char *d = strrchr(n, '.'), *s = strrchr(n, '/'); if (d && (!s || d > s)) *d = 0; } char *sug = g_strconcat(n ? n : "Archive", ".zip", NULL); m = ask_name("Compress to a zip file", "The zip file stays inside the vault. Name:", sug);
    if (m && vlt && !locking()) { if (strlen(m) < 4 || g_ascii_strcasecmp(m + strlen(m) - 4, ".zip")) { char *q = g_strconcat(m, ".zip", NULL); g_free(m); m = q; } wchar_t *w = w_of(m); j.name = w; Prog p = {0}; bk_stop(); int ok = run_job("Compressing...", pack_run, &j, &p); app_changed(); if (ok) say("Made %s", m); else job_result(&p); g_free(w); } g_free(n); g_free(m); g_free(sug); g_free(j.id);
}
void do_unzip(void) {
    if (!vlt) return; Pack *j = g_new0(Pack, 1); j->id = selected(&j->n); char *n = j->n == 1 ? name_of(j->id[0]) : NULL; static const char *const b[] = { "Extract inside the vault" }; if (n && kind_of(n) != K_AR) warn("This is not a compressed file that BLCIT knows.");
    else if (n) { char *t = g_strdup_printf("%s\n\nThe Black Box unpacks it safely. The files go into a folder with the same name. The compressed file stays.", n); int go = choose("Extract this file?", t, b, 1) == 0; g_free(t); const char *s = "Extracting...";
        while (go && vlt && !locking()) { Prog p = {0}; bk_stop(); jobBox = 1; int ok = run_job(s, pack_run, j, &p), r; app_changed(); if (ok) { char *f = files_text((u64)j->count); say("Extracted %s", f); g_free(f); break; } if (p.cancel || (r = ask_pass(&p, base_of(n), j->pass, sizeof j->pass)) < 0) { job_result(&p); break; } if (!r) break; s = "Unlocking..."; } }
    g_free(n); g_free(j->id); explicit_bzero(j, sizeof *j); g_free(j);
}

/* ---------- the list ---------- */
static gboolean on_menu(GtkWidget *w, GdkEventButton *e, gpointer d) { (void)d; if (e->button != 3) return FALSE; GtkTreePath *p; if (gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(w), (int)e->x, (int)e->y, &p, NULL, NULL, NULL)) { gtk_tree_view_set_cursor(GTK_TREE_VIEW(w), p, NULL, FALSE); gtk_tree_path_free(p); gtk_menu_popup_at_pointer(GTK_MENU(pop), (GdkEvent *)e); } return TRUE; }
GtkWidget *inside_new(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0), *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *sw = gtk_scrolled_window_new(NULL, NULL); gtk_container_set_border_width(GTK_CONTAINER(bar), 6); act[0] = btn("Open", G_CALLBACK(on_open), NULL); act[1] = btn("Open as text", G_CALLBACK(on_text), NULL); act[2] = btn("Keep in vault", G_CALLBACK(on_keep), NULL); for (int i = 0; i < 3; i++) gtk_box_pack_start(GTK_BOX(bar), act[i], FALSE, FALSE, 0);
    rows = gtk_list_store_new(A_N, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_UINT64, G_TYPE_UINT64, G_TYPE_STRING, G_TYPE_INT); static const int by[] = { A_TYPE, A_BYTES, A_WHEN, A_KEY }; for (int i = 0; i < 4; i++) gtk_tree_sortable_set_sort_func(GTK_TREE_SORTABLE(rows), by[i], order, GINT_TO_POINTER(by[i]), NULL); gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(rows), A_KEY, GTK_SORT_ASCENDING);
    view = gtk_tree_view_new_with_model(GTK_TREE_MODEL(rows)); gtk_tree_view_set_enable_search(GTK_TREE_VIEW(view), FALSE); static const struct { const char *t; int w, sort; float x; } col[] = { { "Name", 420, A_KEY, 0 }, { "Type", 150, A_TYPE, 0 }, { "Size", 110, A_BYTES, 1 }, { "Changed", 160, A_WHEN, 0 } };
    for (int i = 0; i < 4; i++) { GtkCellRenderer *r = gtk_cell_renderer_text_new(); g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, "xalign", col[i].x, "single-paragraph-mode", TRUE, NULL); GtkTreeViewColumn *c = gtk_tree_view_column_new_with_attributes(col[i].t, r, "text", i, NULL); gtk_tree_view_column_set_sizing(c, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(c, col[i].w); gtk_tree_view_column_set_resizable(c, TRUE); gtk_tree_view_column_set_expand(c, i == 0); gtk_tree_view_column_set_sort_column_id(c, col[i].sort); gtk_tree_view_append_column(GTK_TREE_VIEW(view), c); } gtk_tree_view_set_fixed_height_mode(GTK_TREE_VIEW(view), TRUE);
    pop = gtk_menu_new(); item(pop, "Open", G_CALLBACK(on_open), NULL); item(pop, "Open as text", G_CALLBACK(on_text), NULL); item(pop, NULL, NULL, NULL); item(pop, "Keep in vault...", G_CALLBACK(on_keep), NULL); gtk_widget_show_all(pop); gtk_menu_attach_to_widget(GTK_MENU(pop), view, NULL);
    g_signal_connect(view, "row-activated", G_CALLBACK(on_open), NULL); g_signal_connect(view, "button-press-event", G_CALLBACK(on_menu), NULL); g_signal_connect(sel(), "changed", G_CALLBACK(states), NULL); gtk_container_add(GTK_CONTAINER(sw), view); gtk_box_pack_start(GTK_BOX(box), bar, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(box), sw, TRUE, TRUE, 0); return box;
}
