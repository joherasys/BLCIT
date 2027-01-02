/* BLCIT for Linux: the window, the lock screen, the file list and everything that moves files in and out. The vault itself is ../src/vault.c, the same code as on Windows. */
#include "app.h"
#include "../src/crypto.h"
#include "../src/qr.h"
#include <glib/gstdio.h>
#include <locale.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/vfs.h>
#include <unistd.h>

#ifndef IDLE_MS
#define IDLE_MS (5 * 60 * 1000)
#endif
Vault *vlt; GtkWidget *win;
static GtkWidget *stack, *hdr, *htitle, *bBack, *bLock, *menus, *strip, *sbar, *stext, *sstop, *note, *total_, *bkText;
static GtkWidget *lSub, *lPick, *lPass, *lCode, *lGo, *lAlt; static GtkWidget *list, *search, *fbtn[10], *status_, *pm[10]; static GtkListStore *store;
static const char *page = "welcome"; static char *vpath_, *bkDir, *openName; static int wantLock, depth, quitting; static u64 lastInput, waitTo; static Tries tries; static char *mergeNext;
static GPtrArray *dialogs;

/* ---------- text and messages ---------- */
char *u8_of(const wchar_t *w) { int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL); char *o = g_malloc((gsize)n + 1); WideCharToMultiByte(CP_UTF8, 0, w, -1, o, n, NULL, NULL); return o; }
wchar_t *w_of(const char *s) { int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0); wchar_t *o = g_malloc(((gsize)n + 1) * 2); MultiByteToWideChar(CP_UTF8, 0, s, -1, o, n); return o; }
typedef struct { wchar_t w[1100]; } Path;
static int path_of(const char *s, Path *o) { char *c = g_canonicalize_filename(s, NULL); int ok = w_path(c, o->w, 980); g_free(c); return ok; }
static char *shown(const char *p) { return g_filename_display_name(p); }
int run_dialog(GtkWidget *d) { if (wantLock) return GTK_RESPONSE_CANCEL; depth++; g_ptr_array_add(dialogs, d); int r = gtk_dialog_run(GTK_DIALOG(d)); g_ptr_array_remove(dialogs, d); depth--; return wantLock ? GTK_RESPONSE_CANCEL : r; }
static void box_msg(GtkMessageType t, const char *head, const char *s) {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL, t, GTK_BUTTONS_OK, "%s", head ? head : s); gtk_window_set_title(GTK_WINDOW(d), "BLCIT"); if (head) gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", s); run_dialog(d); gtk_widget_destroy(d);
}
void warn(const char *f, ...) { va_list a; va_start(a, f); char *s = g_strdup_vprintf(f, a); va_end(a); box_msg(GTK_MESSAGE_WARNING, NULL, s); g_free(s); }
void info(const char *h, const char *f, ...) { va_list a; va_start(a, f); char *s = g_strdup_vprintf(f, a); va_end(a); box_msg(GTK_MESSAGE_INFO, h, s); g_free(s); }
void say(const char *f, ...) { va_list a; va_start(a, f); char *s = g_strdup_vprintf(f, a); va_end(a); gtk_label_set_text(GTK_LABEL(note), s); g_free(s); }
int choose(const char *head, const char *text, const char *const *b, int n) {
    GtkWidget *d = gtk_message_dialog_new(GTK_WINDOW(win), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_NONE, "%s", head); gtk_window_set_title(GTK_WINDOW(d), "BLCIT"); if (*text) gtk_message_dialog_format_secondary_text(GTK_MESSAGE_DIALOG(d), "%s", text);
    gtk_dialog_add_button(GTK_DIALOG(d), "Cancel", GTK_RESPONSE_CANCEL); for (int i = 0; i < n; i++) gtk_dialog_add_button(GTK_DIALOG(d), b[i], i); gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL);
    GtkWidget *area = gtk_dialog_get_widget_for_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL); gtk_orientable_set_orientation(GTK_ORIENTABLE(gtk_widget_get_parent(area)), GTK_ORIENTATION_VERTICAL); int r = run_dialog(d); gtk_widget_destroy(d); return r >= 0 && r < n ? r : -1;
}
GtkWidget *label_new(const char *t, int dim) { GtkWidget *l = gtk_label_new(t); gtk_label_set_line_wrap(GTK_LABEL(l), TRUE); gtk_label_set_xalign(GTK_LABEL(l), 0); gtk_label_set_max_width_chars(GTK_LABEL(l), 56); if (dim) gtk_style_context_add_class(gtk_widget_get_style_context(l), "dim-label"); return l; }
GtkWidget *dialog_new(const char *title, const char *ok, GtkWidget **box) {
    GtkWidget *d = gtk_dialog_new_with_buttons(title, GTK_WINDOW(win), GTK_DIALOG_MODAL | GTK_DIALOG_USE_HEADER_BAR, "Cancel", GTK_RESPONSE_CANCEL, ok, GTK_RESPONSE_OK, NULL), *b = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(b), 18); gtk_box_pack_start(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(d))), b, TRUE, TRUE, 0); gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK); gtk_window_set_resizable(GTK_WINDOW(d), FALSE); *box = b; if (!strcmp(ok, "Close")) gtk_widget_destroy(gtk_dialog_get_widget_for_response(GTK_DIALOG(d), GTK_RESPONSE_CANCEL)); return d;
}
GtkWidget *entry_in(GtkWidget *b, const char *label, int secret) { GtkWidget *e = gtk_entry_new(); gtk_box_pack_start(GTK_BOX(b), label_new(label, 0), FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(b), e, FALSE, FALSE, 0); gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE); if (secret) { gtk_entry_set_visibility(GTK_ENTRY(e), FALSE); gtk_entry_set_input_purpose(GTK_ENTRY(e), GTK_INPUT_PURPOSE_PASSWORD); gtk_entry_set_max_length(GTK_ENTRY(e), 250); } return e; }
static const char *text_in(GtkWidget *e) { return gtk_entry_get_text(GTK_ENTRY(e)); }
void clear_entry(GtkWidget *e) { gtk_entry_set_text(GTK_ENTRY(e), "********************************"); gtk_entry_set_text(GTK_ENTRY(e), ""); }
char *ask_name(const char *title, const char *nt, const char *name) {
    GtkWidget *b, *d = dialog_new(title, "OK", &b), *e = entry_in(b, nt, 0); gtk_entry_set_width_chars(GTK_ENTRY(e), 44); gtk_entry_set_text(GTK_ENTRY(e), name); gtk_widget_show_all(d); char *r = NULL; const char *s = strrchr(name, '/'), *x = strrchr(name, '.'); if (!x || (s && x < s)) x = name + strlen(name);
    gtk_widget_grab_focus(e); gtk_editable_select_region(GTK_EDITABLE(e), s ? (int)g_utf8_strlen(name, s + 1 - name) : 0, (int)g_utf8_strlen(name, x - name));
    if (run_dialog(d) == GTK_RESPONSE_OK && *text_in(e)) { wchar_t *w = w_of(text_in(e)), c[580]; name_clean(w, c, 580); g_free(w); r = u8_of(c); } gtk_widget_destroy(d); return r;
}
static char *pick(const char *title, GtkFileChooserAction act, const char *ok, const char *name, int vaults) {
    GtkWidget *d = gtk_file_chooser_dialog_new(title, GTK_WINDOW(win), act, "Cancel", GTK_RESPONSE_CANCEL, ok, GTK_RESPONSE_ACCEPT, NULL); gtk_file_chooser_set_local_only(GTK_FILE_CHOOSER(d), TRUE); if (name) gtk_file_chooser_set_current_name(GTK_FILE_CHOOSER(d), name); gtk_file_chooser_set_create_folders(GTK_FILE_CHOOSER(d), TRUE);
    if (vaults) { GtkFileFilter *f = gtk_file_filter_new(), *g = gtk_file_filter_new(); gtk_file_filter_set_name(f, "BLCIT vaults (*.blcit)"); gtk_file_filter_add_pattern(f, "*.blcit"); gtk_file_filter_set_name(g, "All files"); gtk_file_filter_add_pattern(g, "*"); gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), f); gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), g); }
    char *r = run_dialog(d) == GTK_RESPONSE_ACCEPT ? gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d)) : NULL; gtk_widget_destroy(d); return r;
}
char *files_text(u64 n) { return g_strdup_printf("%'llu file%s", (unsigned long long)n, n == 1 ? "" : "s"); }

char *pick_file(const char *title, const char *ok, const char *filter, const char *const *ends) {
    GtkWidget *d = gtk_file_chooser_dialog_new(title, GTK_WINDOW(win), GTK_FILE_CHOOSER_ACTION_OPEN, "Cancel", GTK_RESPONSE_CANCEL, ok, GTK_RESPONSE_ACCEPT, NULL); GtkFileFilter *f = gtk_file_filter_new(), *g = gtk_file_filter_new(); gtk_file_chooser_set_local_only(GTK_FILE_CHOOSER(d), TRUE); gtk_file_filter_set_name(f, filter);
    for (; *ends; ends++) { GString *s = g_string_new("*."); for (const char *p = *ends; *p; p++) if (g_ascii_isalpha(*p)) g_string_append_printf(s, "[%c%c]", *p, g_ascii_toupper(*p)); else g_string_append_c(s, *p); gtk_file_filter_add_pattern(f, s->str); g_string_free(s, TRUE); } gtk_file_filter_set_name(g, "All files"); gtk_file_filter_add_pattern(g, "*"); gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), f); gtk_file_chooser_add_filter(GTK_FILE_CHOOSER(d), g);
    char *r = run_dialog(d) == GTK_RESPONSE_ACCEPT ? gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d)) : NULL; gtk_widget_destroy(d); return r;
}
int locking(void) { return wantLock; }
void total(const char *s) { gtk_label_set_text(GTK_LABEL(total_), s); }

/* ---------- clipboard: what was copied from the vault goes when it locks ---------- */
static int clipMine;
static void on_copy(void) { clipMine = 2; }
static void clip_owner(void) { clipMine = clipMine == 2; }
void clip_ours(GtkWidget *w) { g_signal_connect(w, "copy-clipboard", G_CALLBACK(on_copy), NULL); g_signal_connect(w, "cut-clipboard", G_CALLBACK(on_copy), NULL); }
void clip_text(const char *s) { clipMine = 2; gtk_clipboard_set_text(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), s, -1); }
static void clip_clear(void) { if (clipMine) { GtkClipboard *c = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD); gtk_clipboard_set_text(c, "", 0); gtk_clipboard_clear(c); } clipMine = 0; }

/* ---------- settings: only where things are, never anything secret ---------- */
typedef struct { char *path, *bk; } Known; static GArray *known; static char *confDir, *confFile;
#define KN(i) g_array_index(known, Known, i)
static void known_save(void) {
    GKeyFile *k = g_key_file_new(); for (guint i = 0; i < known->len; i++) { char s[20]; sprintf(s, "vault%u", i + 1); g_key_file_set_string(k, s, "path", KN(i).path); g_key_file_set_string(k, s, "backup", KN(i).bk); } if (vpath_) g_key_file_set_string(k, "BLCIT", "last", vpath_);
    if (g_key_file_save_to_file(k, confFile, NULL)) chmod(confFile, 0600); g_key_file_free(k);
}
static int known_find(const char *p) { for (guint i = 0; i < known->len; i++) if (!strcmp(KN(i).path, p)) return (int)i; return -1; }
static void set_str(char **o, const char *s) { char *n = g_strdup(s); g_free(*o); *o = n; }
static void known_pick(int i) { if (i >= 0) { set_str(&vpath_, KN(i).path); set_str(&bkDir, KN(i).bk); } }
static void known_put(const char *p, const char *bk) { int i = known_find(p); if (i < 0) { Known n = { g_strdup(p), g_strdup(bk) }; g_array_append_val(known, n); } else set_str(&KN(i).bk, bk); known_save(); }
static int is_vault(const char *p) { Path w; return p && path_of(p, &w) && vault_exists(w.w); }
static void settings_init(void) {
    confDir = g_build_filename(g_get_user_config_dir(), "blcit", NULL); g_mkdir_with_parents(confDir, 0700); confFile = g_build_filename(confDir, "settings.ini", NULL); w_path(confDir, vault_tries_dir, 1000); known = g_array_new(FALSE, FALSE, sizeof(Known)); bkDir = g_strdup("");
    GKeyFile *k = g_key_file_new(); if (g_key_file_load_from_file(k, confFile, 0, NULL)) { for (int i = 1; i < 50; i++) { char s[20]; sprintf(s, "vault%d", i); char *p = g_key_file_get_string(k, s, "path", NULL), *b = g_key_file_get_string(k, s, "backup", NULL); if (!p) break; Known n = { p, b ? b : g_strdup("") }; g_array_append_val(known, n); } vpath_ = g_key_file_get_string(k, "BLCIT", "last", NULL); } g_key_file_free(k);
    int i = vpath_ ? known_find(vpath_) : -1; if (i < 0 || !is_vault(vpath_)) for (guint j = 0; j < known->len; j++) if (is_vault(KN(j).path)) { i = (int)j; break; } known_pick(i);
}

/* ---------- jobs ---------- */
typedef struct { JobFn f; void *ctx; Prog *p; int r; volatile gint done; GMainLoop *l; } Job; static Job *job; static Prog chk; static const char *jobText; static u64 jobT0; int jobBox; static LONG64 jobWas;
static gpointer job_thread(gpointer x) { Job *j = x; vault_checks = &chk; j->r = j->f(j->ctx, j->p); g_atomic_int_set(&j->done, 1); return NULL; }
static gboolean job_tick(gpointer x) {
    Job *j = x; Prog *p = chk.total > 0 ? &chk : j->p; if (!jobBox || p->done != jobWas) lastInput = GetTickCount64(); jobWas = p->done; if (g_atomic_int_get(&j->done)) { g_main_loop_quit(j->l); return G_SOURCE_REMOVE; } if (wantLock) InterlockedExchange(&j->p->cancel, 1);
    double f = p->total > 0 ? (double)p->done / (double)p->total : 0; gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(sbar), CLAMP(f, 0, 1)); u64 s = (GetTickCount64() - jobT0) / 1000, left = f > 0.02 && p == j->p && s > 3 ? (u64)((double)s / f * (1 - f)) : 0;
    char *t = j->p->cancel ? g_strdup("Stopping...") : p == &chk ? g_strdup("Checking what was written...") : left > 90 ? g_strdup_printf("%s about %llu minutes left", jobText, (unsigned long long)(left + 30) / 60) : left ? g_strdup_printf("%s about %llu seconds left", jobText, (unsigned long long)left) : g_strdup(jobText); gtk_label_set_text(GTK_LABEL(stext), t); g_free(t); return G_SOURCE_CONTINUE;
}
static void on_stop(void) { if (job) InterlockedExchange(&job->p->cancel, 1); }
int run_job(const char *text, JobFn f, void *ctx, Prog *p) {
    if (job || wantLock) { jobBox = 0; return 0; } lastInput = GetTickCount64(); jobWas = 0; Job j = { .f = f, .ctx = ctx, .p = p, .l = g_main_loop_new(NULL, FALSE) }; job = &j; jobText = text; jobT0 = GetTickCount64(); memset(&chk, 0, sizeof chk); depth++;
    gtk_widget_set_sensitive(stack, FALSE); gtk_widget_set_sensitive(bBack, FALSE); gtk_widget_set_sensitive(menus, FALSE); gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(sbar), 0); gtk_label_set_text(GTK_LABEL(stext), text); GThread *t = g_thread_new("job", job_thread, &j); g_timeout_add(50, job_tick, &j);
    for (int i = 0; i < 6 && !g_atomic_int_get(&j.done); i++) g_usleep(20000);                                                 /* quick work does not make the strip flash */
    if (!g_atomic_int_get(&j.done)) gtk_widget_show(strip); g_main_loop_run(j.l); g_thread_join(t); g_main_loop_unref(j.l); gtk_widget_hide(strip); gtk_widget_set_sensitive(stack, TRUE); gtk_widget_set_sensitive(bBack, TRUE); gtk_widget_set_sensitive(menus, TRUE); job = NULL; jobBox = 0; depth--; return j.r;
}
void job_result(const Prog *p) { if (p->cancel || wantLock) { say("Stopped."); return; } char *t = u8_of(p->err); say("The task did not finish."); warn("%s", *t ? t : "The task did not finish."); g_free(t); }

/* ---------- backup: a quiet thread of its own, after every change ---------- */
static GThread *bkT; static Prog bpr; static int bkAgain; static guint bkTurn; typedef struct { guint turn; int ok; } BkEnd; static char *bkErr;
static int vault_file_in(const char *dir, Path *o) { wchar_t c[11]; vault_code_of(vlt, c); char *l = u8_of(vault_label(vlt)), *k = u8_of(c), *n = g_strdup_printf("%s/%s-%s.blcit", dir, l, k); int ok = path_of(n, o); g_free(l); g_free(k); g_free(n); return ok; }
static int backup_now(Prog *p) { Path t; int n; if (!*bkDir) return 1; if (!(vault_is_file(vlt) ? vault_file_in(bkDir, &t) : path_of(bkDir, &t))) { p->failed = 1; lstrcpyW(p->err, L"The backup folder's name is too long."); return 0; } return vault_backup(vlt, t.w, p, &n); }
static void bk_start(void);
static void list_load(void);
static gboolean bk_done(gpointer x) {
    BkEnd *e = x; int mine = e->turn == bkTurn && bkT, ok = e->ok; g_free(e); if (!mine) return G_SOURCE_REMOVE; g_thread_join(bkT); bkT = NULL; if (!vlt) return G_SOURCE_REMOVE;
    g_free(bkErr); bkErr = ok ? NULL : u8_of(bpr.err); gtk_button_set_label(GTK_BUTTON(bkText), ok ? "Backup is up to date" : "Backup failed (click)"); if (bkAgain) bk_start(); return G_SOURCE_REMOVE;
}
static gpointer bk_run(gpointer x) { BkEnd *e = x; e->ok = backup_now(&bpr); g_idle_add(bk_done, e); return NULL; }
static void bk_start(void) {
    if (!vlt) return; if (!*bkDir) { gtk_button_set_label(GTK_BUTTON(bkText), "No backup"); return; } if (bkT) { bkAgain = 1; return; }
    memset(&bpr, 0, sizeof bpr); bkAgain = 0; BkEnd *e = g_new0(BkEnd, 1); e->turn = ++bkTurn; gtk_button_set_label(GTK_BUTTON(bkText), "Backing up..."); bkT = g_thread_new("backup", bk_run, e);
}
void bk_stop(void) { if (bkT) { InterlockedExchange(&bpr.cancel, 1); g_thread_join(bkT); bkT = NULL; bkTurn++; } bkAgain = 0; }
void app_changed(void) { list_load(); bk_start(); }

/* ---------- the file list ---------- */
enum { C_NAME, C_DIR, C_TYPE, C_SIZE, C_ADDED, C_BYTES, C_WHEN, C_ROW, C_N }; static Item *row; static int nrow;
int kind_of(const char *n) {                                               /* the same lists as on Windows */
    static const struct { int k; const char *const e[40]; } l[] = { { K_TABLE, { "csv", "tsv" } }, { K_EXCEL, { "xlsx", "xlsm" } }, { K_JSON, { "json", "jsonl", "ndjson", "ldjson", "geojson", "topojson", "jsonc", "json5", "jsonld", "har", "ipynb", "webmanifest", "map" } }, { K_IMG, { "jpg", "jpeg", "png", "bmp", "gif", "jfif", "tif", "tiff", "ico", "webp", "heic" } },
        { K_TEXT, { "txt", "log", "md", "ini", "cfg", "conf", "xml", "html", "htm", "css", "js", "ts", "c", "h", "cpp", "py", "bat", "ps1", "sh", "sql", "yml", "yaml", "toml", "srt", "env", "tex", "rtf" } } };
    wchar_t *w = w_of(n); int ar = archive_kind(w); g_free(w); if (ar) return K_AR; const char *d = strrchr(n, '.'), *s = strrchr(n, '/'); if (!d || (s && d < s)) return K_OTHER; for (gsize k = 0; k < G_N_ELEMENTS(l); k++) for (int i = 0; l[k].e[i]; i++) if (!g_ascii_strcasecmp(d + 1, l[k].e[i])) return l[k].k; return K_OTHER;
}
char *type_text(const char *n) { static const char *const ty[] = { NULL, "CSV table", "Excel workbook", "JSON", "Text", "Picture", "Compressed" }; int k = kind_of(n); if (k) return g_strdup(ty[k]); const char *s = strrchr(n, '/'), *b = s ? s + 1 : n, *d = strrchr(b, '.'); if (!d || !d[1] || strlen(d) > 12) return g_strdup("File"); char *u = g_utf8_strup(d + 1, -1), *t = g_strdup_printf("%s file", u); g_free(u); return t; }
char *time_text(u64 t) { GDateTime *u = g_date_time_new_from_unix_local((gint64)(t / 10000000) - 11644473600ll); char *s = u ? g_date_time_format(u, "%Y-%m-%d %H:%M") : g_strdup(""); if (u) g_date_time_unref(u); return s; }
static GtkTreeSelection *sel(void) { return gtk_tree_view_get_selection(GTK_TREE_VIEW(list)); }
u8 (*selected(int *n))[16] {
    GtkTreeModel *m; GList *l = gtk_tree_selection_get_selected_rows(sel(), &m), *p; u8 (*o)[16] = g_malloc((g_list_length(l) + 1) * 16); *n = 0;
    for (p = l; p; p = p->next) { GtkTreeIter i; int r; if (gtk_tree_model_get_iter(m, &i, p->data)) { gtk_tree_model_get(m, &i, C_ROW, &r, -1); if (r < nrow) memcpy(o[(*n)++], row[r].id, 16); } } g_list_free_full(l, (GDestroyNotify)gtk_tree_path_free); return o;
}
static int sel_archive(void) { int n; u8 (*a)[16] = selected(&n); int r = 0; if (n == 1) for (int i = 0; i < nrow; i++) if (!memcmp(row[i].id, a[0], 16)) { char *u = u8_of(row[i].name); r = kind_of(u) == K_AR; g_free(u); break; } g_free(a); return r; }
static void buttons(void) { int n = list ? gtk_tree_selection_count_selected_rows(sel()) : 0, on[10] = { 1, 1, 1, n == 1, n > 0, n > 0, n == 1 && sel_archive(), n == 1, n > 0, 1 }; for (int i = 0; i < 10; i++) gtk_widget_set_sensitive(fbtn[i], on[i]); }
static void list_show(void) {
    int ns; u8 (*keep)[16] = selected(&ns); char *q = g_utf8_casefold(text_in(search), -1); u64 sum = 0; gtk_tree_view_set_model(GTK_TREE_VIEW(list), NULL); int sc; GtkSortType so; gboolean sorted = gtk_tree_sortable_get_sort_column_id(GTK_TREE_SORTABLE(store), &sc, &so); gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(store), GTK_TREE_SORTABLE_UNSORTED_SORT_COLUMN_ID, GTK_SORT_ASCENDING); gtk_list_store_clear(store);
    for (int i = 0; i < nrow; i++) {
        sum += row[i].size; char *n = u8_of(row[i].name); if (*q) { char *f = g_utf8_casefold(n, -1); int hit = strstr(f, q) != NULL; g_free(f); if (!hit) { g_free(n); continue; } }
        char *s = strrchr(n, '/'), *b = s ? s + 1 : n; char *t = row[i].missing ? g_strdup("Missing") : type_text(n), *z = g_format_size(row[i].size), *a = time_text(row[i].added); if (s) *s = 0;
        gtk_list_store_insert_with_values(store, NULL, -1, C_NAME, b, C_DIR, s ? n : "", C_TYPE, t, C_SIZE, z, C_ADDED, a, C_BYTES, (guint64)row[i].size, C_WHEN, (guint64)row[i].added, C_ROW, i, -1); g_free(t); g_free(z); g_free(a); g_free(n);
    }
    gtk_tree_sortable_set_sort_column_id(GTK_TREE_SORTABLE(store), sorted ? sc : C_NAME, sorted ? so : GTK_SORT_ASCENDING); gtk_tree_view_set_model(GTK_TREE_VIEW(list), GTK_TREE_MODEL(store));
    if (ns && ns < 2000) { GtkTreeIter i; for (gboolean ok = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(store), &i); ok; ok = gtk_tree_model_iter_next(GTK_TREE_MODEL(store), &i)) { int r; gtk_tree_model_get(GTK_TREE_MODEL(store), &i, C_ROW, &r, -1); for (int k = 0; k < ns; k++) if (!memcmp(row[r].id, keep[k], 16)) { gtk_tree_selection_select_iter(sel(), &i); break; } } }
    g_free(keep); g_free(q); char *f = files_text((u64)nrow), *z = g_format_size(sum), *t = g_strdup_printf("%s, %s", f, z); if (!strcmp(page, "files")) total(t); g_free(f); g_free(z); g_free(t); buttons();
}
static void list_load(void) {
    Item *it = NULL; int n = vlt ? vault_list(vlt, &it) : 0; if (n < 0) return; int ns = 0; u8 (*keep)[16] = selected(&ns); items_free(row, nrow); row = it; nrow = n; gtk_list_store_clear(store); list_show();
    if (ns && ns < 2000) { GtkTreeIter i; for (gboolean ok = gtk_tree_model_get_iter_first(GTK_TREE_MODEL(store), &i); ok; ok = gtk_tree_model_iter_next(GTK_TREE_MODEL(store), &i)) { int r; gtk_tree_model_get(GTK_TREE_MODEL(store), &i, C_ROW, &r, -1); for (int k = 0; k < ns; k++) if (!memcmp(row[r].id, keep[k], 16)) { gtk_tree_selection_select_iter(sel(), &i); break; } } } g_free(keep); buttons();
}

/* ---------- moving between screens ---------- */
static void tries_load(void);
static void pick_fill(void) {                                              /* copies of one vault also show their folder */
    gtk_combo_box_text_remove_all(GTK_COMBO_BOX_TEXT(lPick)); int k = 0;
    for (guint i = 0; i < known->len; i++) { Path p; wchar_t l[64], c[11]; if (!path_of(KN(i).path, &p) || !vault_exists(p.w)) continue; char id[12], *t; if (vault_peek(p.w, l, c)) { char *a = u8_of(l), *b = u8_of(c); t = g_strdup_printf("%s  (%s)", a, b); g_free(a); g_free(b); for (guint j = 0; j < known->len; j++) { Path o; wchar_t l2[64], c2[11]; if (j != i && path_of(KN(j).path, &o) && vault_peek(o.w, l2, c2) && !lstrcmpW(c, c2)) { char *d = g_path_get_dirname(KN(i).path), *q = shown(d); b = t; t = g_strdup_printf("%s  in %s", b, q); g_free(b); g_free(d); g_free(q); break; } } } else { char *a = g_path_get_basename(KN(i).path), *b = shown(a); t = g_strdup_printf("%s  (version 1 folder)", b); g_free(a); g_free(b); } sprintf(id, "%u", i); gtk_combo_box_text_append(GTK_COMBO_BOX_TEXT(lPick), id, t); g_free(t); if (vpath_ && !strcmp(KN(i).path, vpath_)) gtk_combo_box_set_active(GTK_COMBO_BOX(lPick), k); k++; }
}
static void go(const char *s) {
    page = s; int out = !strcmp(s, "welcome") || !strcmp(s, "locked"), files = !strcmp(s, "files"), in = !strcmp(s, "inside"); gtk_widget_set_visible(status_, !out); gtk_widget_set_visible(total_, files || in); gtk_button_set_label(GTK_BUTTON(bBack), inside_depth() ? "\342\206\220 Back" : "\342\206\220 Files"); gtk_stack_set_visible_child_name(GTK_STACK(stack), s); gtk_widget_set_visible(bBack, !out && !files); gtk_widget_set_visible(bLock, !out); gtk_widget_set_visible(menus, !out);
    char *t = NULL; if (!out && vlt) { char *l = vault_is_file(vlt) ? u8_of(vault_label(vlt)) : g_strdup("Vault"); t = files ? g_strdup(l) : g_strdup(openName ? openName : l); g_free(l); } gtk_window_set_title(GTK_WINDOW(win), "BLCIT"); gtk_label_set_text(GTK_LABEL(htitle), t ? t : "BLCIT"); g_free(t);       /* the real title stays plain: other programs can read it */
    if (!strcmp(s, "locked")) { pick_fill(); tries_load(); if (gtk_widget_get_sensitive(lPass)) gtk_widget_grab_focus(lPass); } if (files) gtk_widget_grab_focus(list); if (in) inside_focus();
}
void go_named(const char *s, const char *title) { char *t = g_strdup(title); g_free(openName); openName = t; go(s); }
static int close_view(void) {                                              /* 0 = the user wants to stay */
    if (!strcmp(page, "text")) { if (text_dirty()) { static const char *const b[] = { "Save the changes", "Throw the changes away" }; int r = choose("Save your changes?", openName ? openName : "", b, 2); if (r < 0 || (r == 0 && !text_save(0))) return 0; } text_close(); }
    else if (!strcmp(page, "table")) grid_close(); else if (!strcmp(page, "image")) image_close(); return 1;
}
static int leave_view(void) { if (!close_view()) return 0; if (vlt && strcmp(page, "files")) { inside_close(); g_clear_pointer(&openName, g_free); go("files"); list_show(); } return 1; }      /* all the way out */
static void go_back(void) {                                                /* one step: file, folder, compressed file, vault */
    if (!vlt || !strcmp(page, "files")) return; say("%s", ""); if (!strcmp(page, "inside")) { if (!inside_up()) leave_view(); } else if (close_view()) { if (inside_depth()) inside_back(); else leave_view(); }
}

/* ---------- locking and unlocking ---------- */
static u64 now_ft(void) { FILETIME f; GetSystemTimeAsFileTime(&f); return (u64)f.dwHighDateTime << 32 | f.dwLowDateTime; }
static void tries_text(void) {
    static char last[300]; char t[300]; u64 tick = GetTickCount64(); int left = TRY_MAX - (int)tries.count, s = waitTo > tick ? (int)((waitTo - tick + 999) / 1000) : 0;
    if (left <= 0) strcpy(t, "The password was wrong 7 times, so only your recovery key opens this vault now. Your files are safe."); else if (s) sprintf(t, "Wrong password. You can try again in %d:%02d.\n%d %s left. After that, only your recovery key works.", s / 60, s % 60, left, left == 1 ? "try" : "tries");
    else if (tries.count) sprintf(t, "The vault is locked.\n%d password %s left. After that, only your recovery key works.", left, left == 1 ? "try" : "tries"); else strcpy(t, mergeNext ? "Unlock the vault to merge the other copy into it." : "The vault is locked.");
    int on = left > 0 && !s; gtk_widget_set_sensitive(lPass, on); gtk_widget_set_sensitive(lCode, on); gtk_widget_set_sensitive(lGo, on); if (strcmp(t, last)) { strcpy(last, t); gtk_label_set_text(GTK_LABEL(lSub), t); }
}
static void tries_load(void) {
    static const int wait[TRY_MAX] = { 0, 0, 0, 30, 60, 120, 300 }; Path p; memset(&tries, 0, sizeof tries); if (vpath_ && path_of(vpath_, &p)) vault_tries(p.w, &tries); waitTo = 0; u64 n = now_ft();
    if (tries.count && tries.count < TRY_MAX) { u64 ms = (u64)wait[tries.count] * 1000, w = tries.when[tries.count - 1], gone = n > w ? (n - w) / 10000 : 0; if (gone < ms) waitTo = GetTickCount64() + ms - gone; } tries_text();
}
static void tries_report(const Tries *t) {
    if (!t->count) return; GString *s = g_string_new(NULL); g_string_printf(s, "Since this vault was last opened, a wrong password was typed %u time%s:\n", t->count, t->count == 1 ? "" : "s"); for (u32 i = 0; i < t->count; i++) { char *w = time_text(t->when[i]); g_string_append_printf(s, "\n%s", w); g_free(w); }
    g_string_append(s, "\n\nIf this was not you, someone tried to get in. Change the password if they might know it."); warn("%s", s->str); g_string_free(s, TRUE);
}
static const char *code_why(int r) { return r == CODE_USED ? "That code was already used. Wait for the next one." : r == CODE_WAIT ? "Too many wrong codes. Wait 30 seconds, then try again." : "That code is not right. If it keeps failing, check that the clocks on this computer and your phone are correct."; }
static int check_code(Vault *v, const u8 *otp, const char *s) { wchar_t *w = w_of(s); int r = v ? vault_code(v, w) : code_check(otp, w); g_free(w); return r; }
static void why(int r) { char *t = u8_of(vault_why(r)); warn("%s", t); g_free(t); }
static void merge_with(const char *path);
static void opened(Vault *v) {
    vlt = v; known_put(vpath_, bkDir); clear_entry(lPass); clear_entry(lCode); gtk_entry_set_text(GTK_ENTRY(search), ""); lastInput = GetTickCount64(); list_load(); say(nrow ? "Ready" : "Drag files into this window to encrypt them"); go("files"); list_show();
    if (vault_repaired(v)) warn("The vault's list was damaged, so BLCIT rebuilt it from an older copy and from the files themselves. Please check that everything is here.\n\nSome names may be older ones."); bk_start(); char *t = vlt ? text_restore() : NULL;
    if (t) { g_free(openName); openName = t; go("text"); warn("This text could not be saved when the vault locked, so BLCIT kept it. It is still not saved. Press Ctrl+S to save it."); } else if (mergeNext && vlt) { char *m = mergeNext; mergeNext = NULL; merge_with(m); g_free(m); } g_clear_pointer(&mergeNext, g_free);
}
static void do_lock(void) {
    wantLock = 0; if (!vlt) return; if (!strcmp(page, "text")) text_lock(openName ? openName : "Text.txt"); else if (!strcmp(page, "table")) grid_close(); else if (!strcmp(page, "image")) image_close();
    text_close(); grid_close(); image_close(); inside_close(); bk_stop(); clip_clear(); gtk_entry_set_text(GTK_ENTRY(search), ""); gtk_list_store_clear(store); for (int i = 0; i < nrow; i++) wipe(row[i].name, wcslen(row[i].name) * 2); items_free(row, nrow); row = NULL; nrow = 0; g_clear_pointer(&openName, g_free); say("%s", ""); gtk_label_set_text(GTK_LABEL(total_), ""); vault_close(vlt); vlt = NULL; gtk_widget_show(stack); go("locked");
}
/* Hides everything at once and closes open dialogs. The real work happens when nothing else is running. */
static void lock_soon(void) { if (!vlt) return; wantLock = 1; gtk_widget_hide(stack); gtk_widget_hide(status_); gtk_label_set_text(GTK_LABEL(htitle), "BLCIT"); if (job) InterlockedExchange(&job->p->cancel, 1); for (guint i = dialogs->len; i-- > 0;) gtk_dialog_response(GTK_DIALOG(g_ptr_array_index(dialogs, i)), GTK_RESPONSE_CANCEL); }
typedef struct { const wchar_t *path; const char *pw; const u8 *rec; Vault *v; int r; } OpenCtx;
static int open_run(void *x, Prog *p) { OpenCtx *o = x; (void)p; o->r = vault_open(o->path, o->pw, o->rec, &o->v); return 1; }
static int open_vault(const char *pw, const u8 *rec, Vault **v) { Path p; Prog q = {0}; *v = NULL; if (!vpath_ || !path_of(vpath_, &p)) return V_NOFILE; OpenCtx o = { p.w, pw, rec, NULL, V_NOMEM }; run_job("Opening the vault...", open_run, &o, &q); *v = o.r == V_OK ? o.v : NULL; return o.r; }
static void do_unlock(void) {
    if (vlt || job) return; tries_load(); if (!gtk_widget_get_sensitive(lGo)) return; if (!*text_in(lPass)) { gtk_widget_grab_focus(lPass); return; } if (!*text_in(lCode)) { gtk_widget_grab_focus(lCode); return; }
    char *pw = g_strdup(text_in(lPass)), *c = g_strdup(text_in(lCode)); Vault *v; int r = open_vault(pw, NULL, &v); explicit_bzero(pw, strlen(pw)); g_free(pw);
    if (r != V_OK) { g_free(c); if (r == V_BADKEY || r == V_LOCKED) clear_entry(lPass); tries_load(); int left = TRY_MAX - (int)tries.count; if (r == V_BADKEY && left > 0) warn("That password is not right.\n\n%d %s left. After that, only your recovery key opens the vault. Nothing is deleted.", left, left == 1 ? "try is" : "tries are"); else why(r == V_BADKEY ? V_LOCKED : r); gtk_widget_grab_focus(lPass); return; }
    r = check_code(v, NULL, c); g_free(c); if (r != CODE_OK) { vault_close(v); warn("%s", code_why(r)); clear_entry(lCode); gtk_widget_grab_focus(lCode); return; } Tries was; vault_tries_clear(v, &was); opened(v); if (vlt) tries_report(&was);
}

/* ---------- setting up: password, QR code, recovery key ---------- */
typedef struct { char pw[1100]; u8 otp[20], rec[20], vid[16]; char *name, *dir, *bk, code[12]; Qr q; } Setup;
static void setup_free(Setup *s) { g_free(s->name); g_free(s->dir); g_free(s->bk); explicit_bzero(s, sizeof *s); g_free(s); }
static int new_password(GtkWidget *a, GtkWidget *b, char *o) {
    if (g_utf8_strlen(text_in(a), -1) < 10) warn("Use at least 10 characters. A few random words are strong and easy to remember."); else if (strcmp(text_in(a), text_in(b))) warn("The two passwords are not the same."); else { g_strlcpy(o, text_in(a), 1100); return 1; } gtk_widget_grab_focus(a); return 0;
}
static int good_label(const char *in) {
    wchar_t *w = w_of(in), c[600]; name_clean(w, c, 600); int ok = *w && lstrlenW(w) <= LABEL_MAX && !lstrcmpW(w, c) && !wcschr(w, '/') && !wcschr(w, '%'); g_free(w); if (!ok) warn("Give the vault a name of up to 40 characters, without any of these: \\ / : * ? \" < > | %%"); return ok;
}
static void on_browse(GtkWidget *b, gpointer e) { (void)b; char *p = pick("Choose a folder", GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "Choose", NULL, 0); if (p) { gtk_entry_set_text(GTK_ENTRY(e), p); g_free(p); } }
static GtkWidget *folder_in(GtkWidget *b, const char *label, const char *v) { GtkWidget *h = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6), *e = gtk_entry_new(), *k = gtk_button_new_with_label("Browse..."); gtk_entry_set_text(GTK_ENTRY(e), v); gtk_entry_set_width_chars(GTK_ENTRY(e), 40); g_signal_connect(k, "clicked", G_CALLBACK(on_browse), e); gtk_box_pack_start(GTK_BOX(h), e, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(h), k, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(b), label_new(label, 0), FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(b), h, FALSE, FALSE, 0); return e; }
static char *home_dir(void) { return g_build_filename(g_get_home_dir(), "BLCIT Vaults", NULL); }
static int ask_new(Setup *s) {
    GtkWidget *b, *d = dialog_new("New vault", "Next", &b); char *h = home_dir(); GtkWidget *n = entry_in(b, "Name (anyone who sees the file can read it)", 0), *a = entry_in(b, "Password, at least 10 characters", 1), *c = entry_in(b, "The password again", 1), *f = folder_in(b, "Folder for the vault", h), *k = folder_in(b, "Folder for an encrypted backup (may be left empty)", ""); g_free(h);
    gtk_box_pack_start(GTK_BOX(b), label_new("If you lose the password and the recovery key, nobody can open the vault.", 1), FALSE, FALSE, 4); gtk_widget_show_all(d); int ok = 0;
    while (!ok && run_dialog(d) == GTK_RESPONSE_OK) { const char *x = text_in(f), *y = text_in(k); if (!good_label(text_in(n)) || !new_password(a, c, s->pw)) continue; if (!g_path_is_absolute(x)) warn("Choose a folder for the vault."); else if (*y && (!g_path_is_absolute(y) || !strcmp(x, y))) warn("Choose a different folder for the backup."); else if (is_vault(x) || (*y && is_vault(y))) warn("That folder is a version 1 vault. Choose another folder."); else ok = 1; }
    if (ok) { s->name = g_strdup(text_in(n)); s->dir = g_strdup(text_in(f)); s->bk = g_strdup(text_in(k)); } clear_entry(a); clear_entry(c); gtk_widget_destroy(d); return ok;
}
static gboolean qdraw(GtkWidget *w, cairo_t *cr, gpointer x) { Qr *q = x; int W = gtk_widget_get_allocated_width(w), c = W / (q->n + 8), o = (W - c * q->n) / 2; cairo_set_source_rgb(cr, 1, 1, 1); cairo_paint(cr); cairo_set_source_rgb(cr, 0, 0, 0); cairo_set_antialias(cr, CAIRO_ANTIALIAS_NONE); for (int y = 0; y < q->n; y++) for (int i = 0; i < q->n; i++) if (q->m[y][i]) cairo_rectangle(cr, o + i * c, o + y * c, c, c); cairo_fill(cr); return TRUE; }
static int ask_qr(Setup *s) {
    if (!rnd(s->otp, 20)) return 0; char b[40], t[60], u[260], nm[120] = "Vault"; b32_enc(s->otp, 20, b); if (s->code[0]) { int z = 0; for (const char *c = s->name; *c;) { int l = g_utf8_next_char(c) - c, plain = l == 1 && g_ascii_isalnum(*c); if (z + (plain ? 1 : l * 3) > 66) break; if (plain) nm[z++] = *c; else for (int i = 0; i < l; i++) z += sprintf(nm + z, "%%%02X", (u8)c[i]); c += l; } sprintf(nm + z, "-%s", s->code); }
    snprintf(u, sizeof u, "otpauth://totp/BLCIT:%s?secret=%s&issuer=BLCIT", nm, b); if (!qr_make(&s->q, u)) return 0; int k = 0; for (int i = 0; b[i]; i++) { if (i && i % 4 == 0) t[k++] = ' '; t[k++] = b[i]; } t[k] = 0;
    GtkWidget *x, *d = dialog_new("Your authenticator app", "Next", &x), *q = gtk_drawing_area_new(), *l; gtk_widget_set_size_request(q, 260, 260); gtk_widget_set_halign(q, GTK_ALIGN_CENTER); g_signal_connect(q, "draw", G_CALLBACK(qdraw), &s->q); gtk_box_pack_start(GTK_BOX(x), label_new("Scan this with Google Authenticator or a similar app on your phone.", 0), FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(x), q, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(x), label_new("Or type this into the app:", 1), FALSE, FALSE, 0); l = label_new(t, 0); gtk_label_set_selectable(GTK_LABEL(l), TRUE); gtk_box_pack_start(GTK_BOX(x), l, FALSE, FALSE, 0); GtkWidget *e = entry_in(x, "The 6-digit code that the app shows now", 0); gtk_widget_show_all(d); gtk_widget_grab_focus(e); int ok = 0;
    while (!ok && run_dialog(d) == GTK_RESPONSE_OK) { int r = check_code(NULL, s->otp, text_in(e)); if (r == CODE_OK) ok = 1; else { warn("%s", code_why(r)); gtk_entry_set_text(GTK_ENTRY(e), ""); gtk_widget_grab_focus(e); } } gtk_widget_destroy(d); explicit_bzero(b, sizeof b); explicit_bzero(t, sizeof t); explicit_bzero(u, sizeof u); return ok;
}
static void print_page(GtkPrintOperation *o, GtkPrintContext *c, int n, gpointer key) {
    (void)o; (void)n; cairo_t *cr = gtk_print_context_get_cairo_context(c); PangoLayout *l = gtk_print_context_create_pango_layout(c); char *m = g_markup_printf_escaped("<span size='large'>BLCIT recovery key</span>\n\n<span font='monospace bold 13'>%s</span>\n\nThis key opens the vault without the password or the phone.\nKeep this page somewhere safe, away from the computer.\nAnyone who has this key and the vault can read everything in it.", (char *)key); pango_layout_set_markup(l, m, -1); cairo_move_to(cr, 30, 30); pango_cairo_show_layout(cr, l); g_object_unref(l); g_free(m);
}
static void on_print(GtkWidget *b, gpointer key) { (void)b; GtkPrintOperation *o = gtk_print_operation_new(); GError *e = NULL; gtk_print_operation_set_n_pages(o, 1); gtk_print_operation_set_job_name(o, "BLCIT"); g_signal_connect(o, "draw-page", G_CALLBACK(print_page), key); depth++; GtkPrintOperationResult r = gtk_print_operation_run(o, GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG, GTK_WINDOW(win), &e); depth--; if (r == GTK_PRINT_OPERATION_RESULT_ERROR) warn("The page could not be printed. Write the key down instead."); g_clear_error(&e); g_object_unref(o); }
static int ask_rec(Setup *s) {
    if (!rnd(s->rec, 20)) return 0; char b[40], t[60]; b32_enc(s->rec, 20, b); int k = 0; for (int i = 0; b[i]; i++) { if (i && i % 4 == 0) t[k++] = '-'; t[k++] = b[i]; } t[k] = 0; GtkWidget *x, *d = dialog_new("Your recovery key", "Done", &x), *l = label_new("", 0), *p = gtk_button_new_with_label("Print..."); char *m = g_strdup_printf("<span font='monospace bold 13'>%s</span>", t); gtk_label_set_markup(GTK_LABEL(l), m); g_free(m); gtk_label_set_selectable(GTK_LABEL(l), TRUE);
    gtk_box_pack_start(GTK_BOX(x), label_new("Write this down or print it, and keep it away from the computer. It opens the vault if you lose the phone or forget the password.", 0), FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(x), l, FALSE, FALSE, 6); g_signal_connect(p, "clicked", G_CALLBACK(on_print), t); gtk_box_pack_start(GTK_BOX(x), p, FALSE, FALSE, 0); GtkWidget *e = entry_in(x, "To show that you have it, type its last 4 characters", 0); gtk_widget_show_all(d); gtk_widget_grab_focus(e); int ok = 0;
    while (!ok && run_dialog(d) == GTK_RESPONSE_OK) { if (!g_ascii_strcasecmp(text_in(e), t + strlen(t) - 4)) ok = 1; else warn("Those are not the last 4 characters of the key. Check what you wrote down or printed."); } gtk_widget_destroy(d); explicit_bzero(b, sizeof b); explicit_bzero(t, sizeof t); return ok;
}
/* mode 0: old and new. 1: only new. 2: only confirm the old one */
static int ask_pass(Setup *s, int mode) {
    GtkWidget *x, *d = dialog_new(mode == 2 ? "Confirm it is you" : mode ? "Choose a new password" : "Change password", "OK", &x), *o = mode == 1 ? NULL : entry_in(x, "Current password", 1), *a = mode == 2 ? NULL : entry_in(x, "New password, at least 10 characters", 1), *b = a ? entry_in(x, "The new password again", 1) : NULL; gtk_widget_show_all(d); int ok = 0;
    while (!ok && run_dialog(d) == GTK_RESPONSE_OK) { if (o && !vault_password_ok(vlt, text_in(o))) { warn("The current password is not right."); continue; } ok = !a || new_password(a, b, s->pw); } if (o) clear_entry(o); if (a) { clear_entry(a); clear_entry(b); } gtk_widget_destroy(d); return ok;
}
static void setup_name(Setup *s, Vault *v) { if (vault_is_file(v)) { wchar_t c[11]; s->name = u8_of(vault_label(v)); vault_code_of(v, c); char *k = u8_of(c); strcpy(s->code, k); g_free(k); } }
static void do_create(void) {
    Setup *s = g_new0(Setup, 1); Vault *v = NULL; Path p; if (!rnd(s->vid, 16)) { setup_free(s); return; } wchar_t c[11]; vault_code10(s->vid, c); char *k = u8_of(c); strcpy(s->code, k);
    if (ask_new(s) && ask_qr(s) && ask_rec(s)) { g_mkdir_with_parents(s->dir, 0700); char *n = g_strdup_printf("%s/%s-%s.blcit", s->dir, s->name, k), *f = g_canonicalize_filename(n, NULL); g_free(n); wchar_t *l = w_of(s->name); int r = path_of(f, &p) ? vault_make(p.w, l, s->vid, s->pw, s->otp, s->rec, &v) : V_IOERR; g_free(l); if (r == V_OK) { set_str(&vpath_, f); set_str(&bkDir, s->bk); opened(v); } else if (r == V_IOERR) warn("The vault file could not be created in that folder."); else why(r); g_free(f); }
    g_free(k); setup_free(s);
}
static void do_recover(void) {
    GtkWidget *x, *d = dialog_new("Use the recovery key", "Next", &x), *e = entry_in(x, "The recovery key, 32 letters and numbers", 0); gtk_entry_set_width_chars(GTK_ENTRY(e), 44); gtk_widget_show_all(d); u8 rec[24]; int ok = 0; while (!ok && run_dialog(d) == GTK_RESPONSE_OK) { ok = b32_dec(text_in(e), rec, 24) == 20; if (!ok) warn("A recovery key has 32 letters and numbers. Check that none is missing."); } clear_entry(e); gtk_widget_destroy(d); if (!ok) return;
    Vault *v; int r = open_vault(NULL, rec, &v); explicit_bzero(rec, 24); if (r != V_OK) { if (r == V_BADKEY) warn("That recovery key does not open this vault. Check it letter by letter."); else why(r); return; } Setup *s = g_new0(Setup, 1); setup_name(s, v);
    if (!ask_pass(s, 1) || !ask_qr(s)) { vault_close(v); info("Nothing was changed", "The vault is still locked."); } else if (!vault_rekey(v, s->pw, s->otp, NULL)) { vault_close(v); warn("The changes could not be saved. Nothing was changed."); }
    else { Tries was; vault_tries_clear(v, &was); opened(v); if (vlt) { tries_report(&was); info("Your new password and authenticator code now work", "The old ones do not.\n\nYour recovery key has not changed. Delete the old BLCIT entry from your authenticator app if it is still there."); } } setup_free(s);
}
static void do_setting(GtkWidget *m, gpointer what) {
    (void)m; int id = GPOINTER_TO_INT(what), ok = 0; if (!vlt) return; Setup *s = g_new0(Setup, 1); setup_name(s, vlt); if (!id) { if (ask_pass(s, 0) && vlt) ok = vault_rekey(vlt, s->pw, NULL, NULL) ? 1 : -1; } else if (ask_pass(s, 2) && (id == 1 ? ask_qr(s) : ask_rec(s)) && vlt) ok = vault_rekey(vlt, NULL, id == 1 ? s->otp : NULL, id == 2 ? s->rec : NULL) ? 1 : -1;
    setup_free(s); if (ok < 0) warn("The change could not be saved. Nothing was changed."); else if (ok) { bk_start(); info("Done", "%s", !id ? "The new password is set." : id == 1 ? "The new authenticator code is set. Delete the old BLCIT entry from your app." : "The new recovery key is set. The old one no longer works, so destroy it."); }
}
static int ask_code(const char *why_) { GtkWidget *x, *d = dialog_new("Enter a code", "OK", &x), *e = entry_in(x, why_, 0); gtk_widget_show_all(d); int ok = 0; while (!ok && run_dialog(d) == GTK_RESPONSE_OK && vlt) { int r = check_code(vlt, NULL, text_in(e)); if (r == CODE_OK) ok = 1; else { warn("%s", code_why(r)); gtk_entry_set_text(GTK_ENTRY(e), ""); gtk_widget_grab_focus(e); } } gtk_widget_destroy(d); return ok; }

/* ---------- bringing files in ---------- */
typedef struct { char *path, *name; u64 size; } In1; typedef struct { GArray *in; GPtrArray *dirs; u64 bytes; int scramble, done, gone, kept, failed, bkFail, no; GString *rep; } Import;
static int inside(const char *p, const char *dir) { size_t n = strlen(dir); while (n > 1 && dir[n - 1] == '/') n--; return n && !strncmp(p, dir, n) && (!p[n] || p[n] == '/' || n == 1); }
static int forbidden(const char *p) {
    static const char *const sys[] = { "/bin", "/boot", "/dev", "/etc", "/lib", "/lib32", "/lib64", "/opt", "/proc", "/root", "/run", "/sbin", "/snap", "/sys", "/usr", "/var" }; if (inside(p, "/run/media") || inside(p, "/var/tmp")) {} else for (gsize i = 0; i < G_N_ELEMENTS(sys); i++) if (inside(p, sys[i])) return 1;
    if (inside(g_get_home_dir(), p) || inside(p, confDir) || is_vault(p)) return 1; if (*bkDir && (inside(p, bkDir) || inside(bkDir, p))) return 1; for (guint i = 0; i < known->len; i++) if (inside(KN(i).path, p) || inside(p, KN(i).path)) return 1; return 0;
}
static void gather(Import *j, const char *path, const char *name, int deep) {
    struct stat t; if (deep > 40 || j->in->len >= 200000 || lstat(path, &t) || S_ISLNK(t.st_mode)) return; if (forbidden(path)) { j->no++; return; } if (S_ISREG(t.st_mode)) { In1 a = { g_strdup(path), g_strdup(name), (u64)t.st_size }; g_array_append_val(j->in, a); j->bytes += a.size; return; } if (!S_ISDIR(t.st_mode)) return;
    g_ptr_array_add(j->dirs, g_strdup(path)); GDir *d = g_dir_open(path, 0, NULL); if (!d) return; const char *e; while ((e = g_dir_read_name(d))) { char *p = g_build_filename(path, e, NULL), *c = g_strdup(e); g_strdelimit(c, "\\", '_'); char *n = g_strdup_printf("%s/%s", name, c); gather(j, p, n, deep + 1); g_free(p); g_free(c); g_free(n); } g_dir_close(d);
}
static void rep(Import *j, const char *n, const char *w) { if (j->rep->len < 2000) g_string_append_printf(j->rep, "%s: %s\n", n, w); else if (!g_str_has_suffix(j->rep->str, "...")) g_string_append(j->rep, "..."); }
static int import_run(void *x, Prog *p) {
    enum { BATCH = 32 }; Import *j = x; Source *s = g_new0(Source, BATCH); guint who[BATCH], i = 0; int ok = 1; InterlockedExchange64(&p->total, (LONG64)j->bytes + 1);
    while (ok && i < j->in->len && !p->cancel) {
        int k = 0; u64 sum = 0; while (i < j->in->len && k < BATCH && sum < (1ull << 30) && !p->cancel) { In1 *a = &g_array_index(j->in, In1, i); Path w; wchar_t *n = w_of(a->name); p->failed = 0; p->err[0] = 0; if (!w_path(a->path, w.w, 1000)) { j->failed++; rep(j, a->name, "the path is too long"); } else if (vault_import(vlt, w.w, n, &s[k], p)) { who[k++] = i; sum += a->size; j->done++; } else if (!p->cancel) { char *e = u8_of(p->err); j->failed++; rep(j, a->name, e); g_free(e); } g_free(n); i++; }
        p->failed = 0; p->err[0] = 0; int safe = k && vault_save(vlt); if (k && !safe) { ok = 0; p->failed = 1; lstrcpyW(p->err, L"The vault's list could not be saved. The disk may be full. No originals were touched."); }
        if (safe && j->scramble && *bkDir) { Prog b = {0}; if (!backup_now(&b)) { safe = 0; j->bkFail = 1; } }                          /* nothing is ruined until both copies exist */
        for (int q = 0; q < k; q++) { if (!j->scramble || !safe) { source_close(&s[q]); j->kept++; continue; } int r = source_scramble(&s[q]); if (r == ORIG_GONE) j->gone++; else { j->kept++; rep(j, g_array_index(j->in, In1, who[q]).name, r == ORIG_LINKED ? "original kept, because it has a second name (hard link)" : r == ORIG_LOCKED ? "original kept, because it is read-only or in use" : "the original could not be fully removed. Check it yourself"); } }
    }
    if (j->scramble && !j->bkFail) for (guint d = j->dirs->len; d-- > 0;) rmdir(g_ptr_array_index(j->dirs, d)); g_free(s); return ok;                  /* only works on folders that are now empty */
}
static void add_paths(char **v) {
    if (!vlt || job) return; Import j = { g_array_new(FALSE, FALSE, sizeof(In1)), g_ptr_array_new_with_free_func(g_free), 0 }; j.rep = g_string_new(NULL); GString *what = g_string_new(NULL); int many = 0; for (; *v; v++) { char *r = realpath(*v, NULL); if (!r) continue; char *b = g_path_get_basename(r); g_strdelimit(b, "\\", '_'); gather(&j, r, b, 0); g_free(b); if (many++ < 5) { char *q = shown(r); g_string_append_printf(what, "%s\n", q); g_free(q); } free(r); } if (many > 5) g_string_append_printf(what, "and %d more\n", many - 5);
    if (!j.in->len) warn("%s", j.no ? "System folders, your whole home folder and vaults cannot be added." : "There are no files to add."); else {
        static const char *const b[] = { "Encrypt, and keep the originals", "Encrypt, then scramble and delete the originals" }; char *f = files_text(j.in->len), *z = g_format_size(j.bytes), *h = g_strdup_printf("Add %s (%s) to the vault?", f, z), *t = g_strdup_printf("%s\n%s\n\nIf you scramble the originals, each one is ruined with a random key that is never saved, but only after its vault copy has been checked. That cannot be undone.%s", what->str, *bkDir ? "Your backup copy is updated before any original is touched." : "You have no backup. If the vault is lost, these files are lost too.", j.no ? "\n\nSystem folders and vaults are left out." : ""); int r = choose(h, t, b, 2); g_free(f); g_free(z); g_free(h); g_free(t);
        if (r >= 0 && vlt && !wantLock) { Prog p = {0}; j.scramble = r == 1; bk_stop(); int ok = run_job("Encrypting...", import_run, &j, &p); app_changed(); f = files_text((u64)j.done); say("Added %s%s", f, p.cancel ? ". Stopped early" : ""); if (j.scramble && j.gone) say("Added %s. Originals scrambled and deleted: %d%s", f, j.gone, p.cancel ? ". Stopped early" : ""); g_free(f);
            if (j.bkFail) warn("The backup could not be written, so the originals were kept. Check the backup folder in the Settings menu."); else if (!ok) job_result(&p); else if (j.rep->len) warn("Some files need your attention:\n\n%s", j.rep->str); }
    }
    for (guint i = 0; i < j.in->len; i++) { g_free(g_array_index(j.in, In1, i).path); g_free(g_array_index(j.in, In1, i).name); } g_array_free(j.in, TRUE); g_ptr_array_free(j.dirs, TRUE); g_string_free(j.rep, TRUE); g_string_free(what, TRUE);
}
static void do_add(GtkWidget *w, gpointer dirs) {
    (void)w; if (!vlt) return; GtkWidget *d = gtk_file_chooser_dialog_new(dirs ? "Add folders to the vault" : "Add files to the vault", GTK_WINDOW(win), dirs ? GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER : GTK_FILE_CHOOSER_ACTION_OPEN, "Cancel", GTK_RESPONSE_CANCEL, "Add", GTK_RESPONSE_ACCEPT, NULL); gtk_file_chooser_set_select_multiple(GTK_FILE_CHOOSER(d), TRUE);
    GSList *l = run_dialog(d) == GTK_RESPONSE_ACCEPT ? gtk_file_chooser_get_filenames(GTK_FILE_CHOOSER(d)) : NULL; gtk_widget_destroy(d); char **v = g_new0(char *, g_slist_length(l) + 1); int n = 0; for (GSList *p = l; p; p = p->next) v[n++] = p->data; g_slist_free(l); if (n) add_paths(v); g_strfreev(v);
}
static void take_file(const char *path);
static gboolean drop_later(gpointer x) {
    char **u = x, **v = g_new0(char *, g_strv_length(u) + 1); int n = 0; for (char **p = u; *p; p++) { char *f = g_filename_from_uri(*p, NULL, NULL); if (f) v[n++] = f; } g_strfreev(u); if (!n || depth) { g_strfreev(v); return G_SOURCE_REMOVE; }
    if (!vlt) { if (n == 1) take_file(v[0]); } else { Path p; wchar_t l[64], a[11], b[11]; if (n == 1 && vault_is_file(vlt) && path_of(v[0], &p) && vault_peek(p.w, l, a) && (vault_code_of(vlt, b), !lstrcmpW(a, b))) merge_with(v[0]); else if (leave_view()) add_paths(v); } g_strfreev(v); return G_SOURCE_REMOVE;
}
static void on_drop(GtkWidget *w, GdkDragContext *c, int x, int y, GtkSelectionData *s, guint i, guint t, gpointer d) { (void)w; (void)x; (void)y; (void)i; (void)d; char **u = gtk_selection_data_get_uris(s); gtk_drag_finish(c, u != NULL, FALSE, t); if (u) g_idle_add(drop_later, u); }

/* ---------- opening, exporting, changing ---------- */
static int one(u8 id[16], char **name) { int n; u8 (*a)[16] = selected(&n); Item x; int ok = n == 1 && vlt && vault_item(vlt, a[0], &x); if (ok) { memcpy(id, a[0], 16); *name = u8_of(x.name); free(x.name); if (x.missing) { warn("This file is missing from the vault folder, and the backup does not have it either."); g_free(*name); ok = 0; } } g_free(a); return ok; }
static int binary(File *f) { u8 b[4096]; size_t n = MIN(file_size(f), sizeof b); Io *io = io_open(f); int bad = !io || !io_read(io, 0, b, n) || (n > 1 && !(b[0] == 0xFF && b[1] == 0xFE) && !(b[0] == 0xFE && b[1] == 0xFF) && memchr(b, 0, n)); io_close(io); return bad; }
void show_file(File *f, const char *name, const u8 *id, int asText, int csv) {
    static const u8 none[16]; int k = asText ? K_TEXT : csv ? K_TABLE : kind_of(name), r = 1; char *t = id ? g_strdup(name) : inside_path(name); const char *bad = k == K_TEXT ? "This file is not text." : !id ? "BLCIT cannot show this kind of file. To use it in another program, choose Keep in vault, then export it from there." : "BLCIT can keep this kind of file safe, but cannot show it. Use Export to open it in another program.";
    if (k == K_TABLE || k == K_EXCEL || k == K_JSON) { r = grid_open(f, name, t, k == K_TABLE ? G_CSV : k == K_EXCEL ? G_XLSX : G_JSON, 1); if (r >= 0) { g_free(t); return; } k = K_TEXT; }      /* JSON with mistakes in it is still text */
    if (file_size(f) > TEXT_MAX) { if (binary(f)) warn("%s", bad); else grid_open(f, name, t, G_LINES, 0); } else if (text_open(f, id ? id : none, !id)) { go_named("text", t); if (r < 0) say("This file has mistakes in it, so it is shown as text"); } else warn("%s", bad); g_free(t);
}
static void open_it(int asText) {
    if (!strcmp(page, "inside")) { inside_open(asText); return; } u8 id[16]; char *n; if (strcmp(page, "files") || !one(id, &n)) return; File *f = vault_file(vlt, id); if (!f) { warn("This file could not be opened."); g_free(n); return; } int k = asText ? K_TEXT : kind_of(n); say("%s", "");
    wchar_t *w = w_of(n); int bin = k == K_AR && archive_kind(w) == AR_BIN; g_free(w); if (bin) box_look(f, NULL, n); else if (k == K_AR || k == K_IMG) inside_look(f, n); else { show_file(f, n, id, asText, 0); file_free(f); } g_free(n);
}
static void do_open(void) { open_it(0); }
static void do_opentext(void) { open_it(1); }
static void do_boxvault(void) { u8 id[16]; char *n; if (!one(id, &n)) return; File *f = vault_file(vlt, id); if (f) box_look(f, NULL, n); else warn("This file could not be opened."); g_free(n); }
static void do_showdir(void) { if (!vlt) return; char *d = vault_is_file(vlt) ? g_path_get_dirname(vpath_) : g_strdup(vpath_), *u = g_filename_to_uri(d, NULL, NULL); if (!u || !gtk_show_uri_on_window(GTK_WINDOW(win), u, GDK_CURRENT_TIME, NULL)) { char *s = shown(d); info("The vault is in this folder", "%s", s); g_free(s); } g_free(d); g_free(u); }
static void do_newtext(void) {
    if (!vlt || !leave_view()) return; char *n = ask_name("New text file", "Name (use / to put it in a folder):", "Notes.txt"); u8 id[16]; if (!n || !vlt || wantLock) { g_free(n); return; } char *b = strrchr(n, '/'); if (!strchr(b ? b : n, '.')) { char *m = g_strconcat(n, ".txt", NULL); g_free(n); n = m; }
    wchar_t *w = w_of(n); Wr *o = wr_new(vlt); int ok = o && wr_done(o, w, 0, NULL, 1, id); g_free(w); g_free(n); if (!ok) { warn("The file could not be created. The disk may be full."); return; } app_changed(); File *f = vault_file(vlt, id); Item x; if (f && vault_item(vlt, id, &x)) { char *t = u8_of(x.name); free(x.name); if (text_open(f, id, 0)) go_named("text", t); g_free(t); } file_free(f);
}
typedef struct { u8 (*id)[16]; int n, done, failed; const char *dir, *file; GString *rep; } Export;
static int export_run(void *x, Prog *p) {
    Export *e = x; u64 sum = 0; for (int i = 0; i < e->n; i++) { Item t; if (vault_item(vlt, e->id[i], &t)) { sum += t.size; free(t.name); } } InterlockedExchange64(&p->total, (LONG64)sum + 1);
    for (int i = 0; i < e->n && !p->cancel; i++) {
        Item t; Path w; if (!vault_item(vlt, e->id[i], &t)) continue; wchar_t c[620]; name_clean(t.name, c, 600); free(t.name); char *n = u8_of(c), *o = e->file ? g_strdup(e->file) : g_build_filename(e->dir, n, NULL);
        if (!e->file) { char *d = g_path_get_dirname(o); g_mkdir_with_parents(d, 0700); g_free(d); char *dot = strrchr(o, '.'), *s = strrchr(o, '/'); if (!dot || dot <= s + 1) dot = o + strlen(o); char *base = g_strndup(o, (gsize)(dot - o)), *ext = g_strdup(dot); struct stat z; for (int k = 2; !lstat(o, &z); k++) { g_free(o); o = g_strdup_printf("%s (%d)%s", base, k, ext); } g_free(base); g_free(ext); }
        p->failed = 0; p->err[0] = 0; if (w_path(o, w.w, 1000) && vault_export(vlt, e->id[i], w.w, p)) e->done++; else if (!p->cancel) { e->failed++; char *y = u8_of(p->err); if (e->rep->len < 2000) g_string_append_printf(e->rep, "%s: %s\n", n, *y ? y : "the path is too long"); g_free(y); } g_free(n); g_free(o);
    } p->failed = 0; return 1;
}
static void do_export(void) {
    Export e = {0}; if (!vlt) return; e.id = selected(&e.n); char *o = NULL; if (e.n == 1) { Item x; if (vault_item(vlt, e.id[0], &x)) { char *n = u8_of(x.name), *s = strrchr(n, '/'); free(x.name); o = pick("Export a readable copy", GTK_FILE_CHOOSER_ACTION_SAVE, "Export", s ? s + 1 : n, 0); g_free(n); } struct stat t; if (o && !lstat(o, &t)) { warn("A file with that name is already there. BLCIT never replaces files, so choose another name."); g_clear_pointer(&o, g_free); } e.file = o; } else if (e.n) { o = pick("Export readable copies to this folder", GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "Export here", NULL, 0); e.dir = o; }
    if (o && vlt && !vault_is_file(vlt) && inside(o, vpath_)) warn("Choose a folder outside the vault."); else if (o && vlt && ask_code("The exported copy will NOT be encrypted.\nEnter a new code from your authenticator app to continue.") && vlt) { Prog p = {0}; e.rep = g_string_new(NULL); run_job("Exporting...", export_run, &e, &p); char *f = files_text((u64)e.done); say("Exported %s%s", f, p.cancel ? ". Stopped early" : ""); g_free(f); if (e.rep->len) warn("%s", e.rep->str); g_string_free(e.rep, TRUE); } g_free(o); g_free(e.id);
}
static void do_rename(void) { u8 id[16]; char *n; if (!one(id, &n)) return; char *m = ask_name("Rename", "New name (use / to put it in a folder):", n); if (m && vlt) { wchar_t *w = w_of(m); if (!vault_rename(vlt, id, w)) warn("The name could not be changed."); g_free(w); app_changed(); } g_free(m); g_free(n); }
static void do_delete(void) {
    int n; if (!vlt) return; u8 (*id)[16] = selected(&n); if (!n) { g_free(id); return; } static const char *const b[] = { "Delete for good" }; char *f = files_text((u64)n), *h = g_strdup_printf("Delete %s from the vault?", f); if (choose(h, "This also removes the backup copy. It cannot be undone.", b, 1) == 0 && vlt) { int ok = vault_delete(vlt, (const u8 (*)[16])id, n); app_changed(); if (ok) say("Deleted"); else warn("Nothing was deleted, because the vault's list could not be saved. The disk may be full."); } g_free(f); g_free(h); g_free(id);
}

/* ---------- copies and merging ---------- */
typedef struct { const wchar_t *path, *label; int what, del, n, miss; Merge m; } VaultCtx; enum { W_COPY, W_LOOK, W_MERGE, W_SHRINK, W_SINGLE };
static int vault_run(void *x, Prog *p) { VaultCtx *c = x; switch (c->what) { case W_COPY: return vault_backup(vlt, c->path, p, &c->n); case W_SHRINK: return vault_shrink(vlt, p); case W_SINGLE: return vault_convert(vlt, c->path, c->label, p, &c->n, &c->miss); default: return vault_merge(vlt, c->path, c->what == W_MERGE, c->del, &c->m, p); } }
static int vault_work(const char *t, VaultCtx *c) { Prog p = {0}; bk_stop(); int ok = run_job(t, vault_run, c, &p); if (c->what != W_LOOK) app_changed(); else bk_start(); if (!ok) job_result(&p); return ok; }
static void merge_with(const char *path) {
    Path w; if (!vlt || job) return; if (!path_of(path, &w)) { warn("That path is too long."); return; } VaultCtx c = { .path = w.w, .what = W_LOOK }; if (!vault_work("Comparing the two copies...", &c) || !vlt || wantLock) return; Merge *m = &c.m;
    if (!m->added && !m->updated && !m->both && !m->renamed && !m->delThere) { info("The other copy has nothing new for this vault", "%s", m->delHere ? "It still has some files that you deleted here. They stay deleted." : ""); return; } GString *s = g_string_new(NULL);
    const struct { int n; const char *t; } l[] = { { m->added, "only in the other copy: added here" }, { m->updated, "newer in the other copy: updated here" }, { m->both, "edited in both: you get both versions, one marked with its device" }, { m->renamed, "renamed in the other copy: renamed here" }, { m->delHere, "that you deleted here: stay deleted" }, { m->delThere, "deleted in the other copy, but still here: choose below" } }; for (int i = 0; i < 6; i++) if (l[i].n) { char *f = files_text((u64)l[i].n); g_string_append_printf(s, "%s %s\n", f, l[i].t); g_free(f); }
    static const char *const one_[] = { "Merge" }, *const two[] = { "Merge, and keep those files here", "Merge, and delete those files here too" }; int r = choose("Merge the other copy into this vault?", s->str, m->delThere ? two : one_, m->delThere ? 2 : 1); g_string_free(s, TRUE); if (r < 0 || !vlt) { say("Nothing was merged."); return; }
    c.what = W_MERGE; c.del = r == 1; if (vault_work("Merging...", &c) && vlt) { say("Merged: %d added, %d updated, %d edited on both", m->added, m->updated, m->both); info("This vault now has everything from both copies", "The other copy has not been changed. To bring the other device up to date, use File, Save a copy of the vault to, and put that copy on it. Or open the other copy there and merge this one into it."); }
}
static void do_merge(void) { char *p = vlt ? pick("Pick the other copy of this vault", GTK_FILE_CHOOSER_ACTION_OPEN, "Compare", NULL, 1) : NULL; if (p && vlt) merge_with(p); g_free(p); }
static char *with_end(char *p) { if (p && !g_str_has_suffix(p, ".blcit")) { char *q = g_strconcat(p, ".blcit", NULL); g_free(p); return q; } return p; }
static void do_copyto(void) {
    if (!vlt || !vault_is_file(vlt)) return; Path w; wchar_t c[11]; vault_code_of(vlt, c); char *l = u8_of(vault_label(vlt)), *k = u8_of(c), *n = g_strdup_printf("%s-%s.blcit", l, k), *p = with_end(pick("Save a complete copy, for example on a USB stick", GTK_FILE_CHOOSER_ACTION_SAVE, "Save a copy", n, 1)); g_free(l); g_free(k); g_free(n);
    if (p && vlt) { VaultCtx x = { .what = W_COPY, .path = w.w }; if (!path_of(p, &w)) warn("That path is too long."); else if (vault_work("Saving a copy...", &x)) { char *s = shown(p); say("Saved a complete copy to %s", s); g_free(s); } } g_free(p);
}
static void do_shrink(void) { if (!vlt) return; u64 n = vault_slack(vlt); if (n < (1u << 20)) { info("Nothing to do", "There is no free space worth giving back."); return; } static const char *const b[] = { "Make the vault file smaller" }; char *z = g_format_size(n), *t = g_strdup_printf("Deleted files left %s of gaps in the vault file. New files use those gaps by themselves, so this is only needed if you want the file smaller now.", z); if (choose("Give free space back?", t, b, 1) == 0 && vlt) { VaultCtx c = { .what = W_SHRINK }; if (vault_work("Moving files closer together...", &c)) say("The vault file is smaller now"); } g_free(z); g_free(t); }
static void do_single(void) {
    if (!vlt || vault_is_file(vlt)) return; char *n = ask_name("Make a single-file copy", "Name of the new vault (anyone who sees the file can read it):", "My vault"); if (!n || !vlt || !good_label(n)) { g_free(n); return; } wchar_t c[11], *l = w_of(n); vault_code_of(vlt, c); char *k = u8_of(c), *f = g_strdup_printf("%s-%s.blcit", n, k), *p = with_end(pick("Where should the new vault file go?", GTK_FILE_CHOOSER_ACTION_SAVE, "Make it", f, 1)); Path w; struct stat t;
    if (p && vlt) { VaultCtx x = { .what = W_SINGLE, .path = w.w, .label = l }; if (!lstat(p, &t)) warn("A file with that name is already there. BLCIT never replaces files, so choose another name."); else if (!path_of(p, &w)) warn("That path is too long."); else if (vault_work("Copying every file into one, and checking each...", &x)) { known_put(p, ""); info("Your single-file vault is ready", "%d files copied, then read back and compared.%s\n\nYour old vault has not been changed. From now on the two are separate. Lock this one and choose the new one from the list to open it. The same password, phone code and recovery key open it.", x.n, x.miss ? " Some could not be copied, because they are missing from the old vault." : ""); } } g_free(n); g_free(l); g_free(k); g_free(f); g_free(p);
}
static void do_backupdir(void) {
    if (!vlt) return; static const char *const b[] = { "Choose a folder", "Turn the backup off" }; char *s = shown(bkDir); int r = choose("Encrypted backup", *bkDir ? s : "The backup is off.", b, *bkDir ? 2 : 1); g_free(s); if (r < 0 || !vlt) return; char *p = r ? g_strdup("") : pick("Where should the encrypted backup go?", GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER, "Choose", NULL, 0); if (!p || !vlt) { g_free(p); return; }
    if (*p) { char *h = g_path_get_dirname(vpath_); int f = vault_is_file(vlt), bad = f ? !strcmp(h, p) || is_vault(p) : inside(p, vpath_) || inside(vpath_, p); g_free(h); if (bad) { warn("The backup folder must be separate from the vault folder, and must not be a version 1 vault."); g_free(p); return; } if (!f && !is_vault(p)) { char *q = g_build_filename(p, "BLCIT Backup", NULL); g_free(p); p = q; } }
    bk_stop(); set_str(&bkDir, p); g_free(p); known_put(vpath_, bkDir); bk_start();
}
static void on_bk(void) { if (bkErr) warn("%s", bkErr); else if (vlt && !*bkDir) do_backupdir(); else bk_start(); }

/* ---------- a vault from anywhere: a USB stick, a backup, a Windows computer ---------- */
typedef struct { const wchar_t *from, *to; } CopyCtx; static int copy_run(void *x, Prog *p) { CopyCtx *c = x; (void)p; return CopyFileW(c->from, c->to, TRUE); }
static int away(const char *p) { struct statfs s; if (statfs(p, &s)) return 0; return inside(p, "/media") || inside(p, "/mnt") || inside(p, "/run/media") || (u32)s.f_type == 0x4d44 || (u32)s.f_type == 0x2011BAB0 || (u32)s.f_type == 0x65735546 || (u32)s.f_type == 0x5346544e || (u32)s.f_type == 0x7366746e; }
static void take_file(const char *path) {
    if (vlt || job) return; char *p = g_canonicalize_filename(path, NULL); Path w; wchar_t n[64], c[11], n2[64], c2[11]; if (!path_of(p, &w) || !vault_exists(w.w)) { warn("That is not a BLCIT vault."); goto out; } int i = known_find(p); if (i >= 0) { known_pick(i); go("locked"); goto out; }
    if (g_file_test(p, G_FILE_TEST_IS_DIR)) { set_str(&vpath_, p); set_str(&bkDir, ""); known_put(p, ""); go("locked"); goto out; } if (!vault_peek(w.w, n, c)) { warn("This vault file could not be read. It may be damaged, or not completely copied."); goto out; }
    for (guint k = 0; k < known->len; k++) { Path q; if (path_of(KN(k).path, &q) && vault_peek(q.w, n2, c2) && !lstrcmpW(c, c2)) { static const char *const b[] = { "Merge this copy into the vault on this computer", "Open this copy by itself" }; char *s = shown(KN(k).path), *t = g_strdup_printf("It is already on this computer at:\n%s\n\nThe file you picked is another copy of it. If you merge, you unlock your vault first, and see what would change before anything does.", s); int r = choose("You already have this vault", t, b, 2); g_free(s); g_free(t); if (r < 0) goto out; if (!r) { known_pick((int)k); g_free(mergeNext); mergeNext = g_strdup(p); go("locked"); goto out; } break; } }
    if (away(p)) {
        static const char *const b[] = { "Copy it to this computer and use that", "Use it where it is" }; int r = choose("Where should this vault live?", "It is on a removable drive, or on a Windows or network drive. A vault you work with is safer and faster on this computer. If you copy it, the file you picked stays as it is.", b, 2); if (r < 0) goto out;
        if (!r) { char *h = home_dir(), *bn = g_path_get_basename(p), *to = g_build_filename(h, bn, NULL), *part = g_strconcat(to, ".part", NULL); g_mkdir_with_parents(h, 0700); Path a, z; Prog q = {0}; CopyCtx x = { w.w, a.w }; g_unlink(part); int ok = !g_file_test(to, G_FILE_TEST_EXISTS) && path_of(part, &a) && path_of(to, &z) && run_job("Copying the vault to this computer...", copy_run, &x, &q) && vault_peek(a.w, n2, c2) && MoveFileExW(a.w, z.w, MOVEFILE_WRITE_THROUGH); if (!ok) g_unlink(part); else { g_free(p); p = g_strdup(to); } g_free(h); g_free(bn); g_free(to); g_free(part); if (!ok) { warn("The vault could not be copied. Check the free disk space, and that it is not already in the folder \"BLCIT Vaults\"."); goto out; } }
    }
    set_str(&vpath_, p); set_str(&bkDir, ""); known_put(p, ""); go("locked");
out: g_free(p);
}
static void do_existing(void) { static const char *const b[] = { "A vault file, whose name ends in .blcit", "A version 1 vault: a folder with \"vault.key\" in it" }; int r = choose("What do you want to open?", "", b, 2); char *p = r < 0 ? NULL : pick("Open a vault", r ? GTK_FILE_CHOOSER_ACTION_SELECT_FOLDER : GTK_FILE_CHOOSER_ACTION_OPEN, "Open", NULL, !r); if (p) take_file(p); g_free(p); }

/* ---------- the window ---------- */
static void on_pick(GtkComboBox *c) { const char *id = gtk_combo_box_get_active_id(c); if (!id || vlt) return; int i = atoi(id); if (!vpath_ || strcmp(KN(i).path, vpath_)) { known_pick(i); g_clear_pointer(&mergeNext, g_free); clear_entry(lPass); tries_load(); } }
static void on_back(void) { go_back(); }
static int held(void) { return depth > 0; }
static int on_page(const char *s) { return vlt && !strcmp(page, s); }
static void do_find(void) { if (on_page("files")) gtk_widget_grab_focus(search); else if (on_page("text")) text_find(); else if (on_page("table")) grid_find(); }
static void find_next(int dir) { if (on_page("text")) text_next(dir); else if (on_page("table")) grid_next(dir); }
static gboolean on_key(GtkWidget *w, GdkEventKey *e, gpointer d) {
    (void)w; (void)d; if (job && e->keyval == GDK_KEY_Escape) { on_stop(); return TRUE; } if (vlt && job && (e->state & GDK_CONTROL_MASK) && gdk_keyval_to_lower(e->keyval) == GDK_KEY_l) { lock_soon(); return TRUE; } if (!vlt || held()) return FALSE; int ctrl = (e->state & GDK_CONTROL_MASK) != 0, files = !strcmp(page, "files"), text = !strcmp(page, "text"), typing = GTK_IS_ENTRY(gtk_window_get_focus(GTK_WINDOW(win))); guint k = gdk_keyval_to_lower(e->keyval);
    int table = !strcmp(page, "table"), shift = (e->state & GDK_SHIFT_MASK) != 0;
    if (ctrl) switch (k) {
    case 'l': if (table && !shift) grid_filter(); else lock_soon(); return TRUE; case 'n': do_newtext(); return TRUE; case 's': if (text) text_save(0); return text; case 'z': if (text && !typing) { text_undo(); return TRUE; } return FALSE; case 'f': do_find(); return TRUE; case 'g': if (table) grid_goto(); return table; case 'e': if (table) grid_save(); return table;
    default: return FALSE; }
    if (k == GDK_KEY_F3) { find_next(shift ? -1 : 1); return TRUE; }
    if (k == GDK_KEY_Escape) { if (files) gtk_entry_set_text(GTK_ENTRY(search), ""); else go_back(); return TRUE; } if (files && !typing && k == GDK_KEY_Delete) { do_delete(); return TRUE; } if (files && !typing && k == GDK_KEY_F2) { do_rename(); return TRUE; } return FALSE;
}
static gboolean on_close(void) { if (held()) { if (job) on_stop(); return TRUE; } if (vlt && !leave_view()) return TRUE; if (text_kept()) { static const char *const b[] = { "Close and lose the text" }; if (choose("Some text is still not saved", "It could not be saved when the vault locked, so BLCIT is keeping it until you unlock that vault again. Closing BLCIT throws it away.", b, 1)) return TRUE; } quitting = 1; do_lock(); gtk_main_quit(); return TRUE; }
static void on_event(GdkEvent *e, gpointer d) { (void)d; switch (e->type) { case GDK_KEY_PRESS: case GDK_BUTTON_PRESS: case GDK_SCROLL: case GDK_MOTION_NOTIFY: case GDK_TOUCH_BEGIN: lastInput = GetTickCount64(); default: break; } gtk_main_do_event(e); }
static gboolean on_tick(gpointer d) { (void)d; if (vlt && !wantLock && GetTickCount64() - lastInput > IDLE_MS) lock_soon(); if (wantLock && !depth) do_lock(); if (!vlt && !strcmp(page, "locked") && waitTo) { if (waitTo <= GetTickCount64()) waitTo = 0; tries_text(); } return G_SOURCE_CONTINUE; }
static void on_bus(GDBusConnection *c, const char *from, const char *obj, const char *iface, const char *sig, GVariant *v, gpointer d) { (void)c; (void)from; (void)obj; (void)iface; (void)d; gboolean on = !strcmp(sig, "Lock"); if (!on && g_variant_is_of_type(v, G_VARIANT_TYPE("(b)"))) g_variant_get(v, "(b)", &on); if (on) lock_soon(); }
static void watch_bus(void) {                                              /* the screen was locked, or the computer is going to sleep */
    GDBusConnection *s = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL), *u = g_bus_get_sync(G_BUS_TYPE_SESSION, NULL, NULL); if (s) { g_dbus_connection_set_exit_on_close(s, FALSE); g_dbus_connection_signal_subscribe(s, "org.freedesktop.login1", "org.freedesktop.login1.Manager", "PrepareForSleep", NULL, NULL, 0, on_bus, NULL, NULL); g_dbus_connection_signal_subscribe(s, "org.freedesktop.login1", "org.freedesktop.login1.Session", "Lock", NULL, NULL, 0, on_bus, NULL, NULL); } if (u) { g_dbus_connection_set_exit_on_close(u, FALSE); g_dbus_connection_signal_subscribe(u, NULL, NULL, "ActiveChanged", NULL, NULL, 0, on_bus, NULL, NULL); }
}
static void do_about(void) { info("BLCIT " BLCIT_VERSION " for Linux", "An encrypted vault with table, text, picture and zip tools inside, and a Black Box for files you do not trust. AES-256-GCM, with keys made by scrypt. It opens the same .blcit files as BLCIT 2 for Windows.\n\nMIT licence. github.com/joherasys/BLCIT"); }
GtkWidget *btn(const char *t, GCallback f, gpointer d) { GtkWidget *b = gtk_button_new_with_label(t); g_signal_connect(b, "clicked", f, d); return b; }
void item(GtkWidget *m, const char *t, GCallback f, gpointer d) { GtkWidget *i = t ? gtk_menu_item_new_with_label(t) : gtk_separator_menu_item_new(); if (t) g_signal_connect(i, "activate", f, d); gtk_menu_shell_append(GTK_MENU_SHELL(m), i); }
static GtkWidget *front(void) { GtkWidget *v = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8), *t = gtk_label_new("BLCIT"); gtk_widget_set_name(t, "title"); gtk_widget_set_size_request(v, 380, -1); gtk_widget_set_halign(v, GTK_ALIGN_CENTER); gtk_widget_set_valign(v, GTK_ALIGN_CENTER); gtk_box_pack_start(GTK_BOX(v), t, FALSE, FALSE, 0); return v; }
static gboolean on_menu(GtkWidget *w, GdkEventButton *e, gpointer m) { (void)w; if (e->button != 3) return FALSE; GtkTreePath *p; if (gtk_tree_view_get_path_at_pos(GTK_TREE_VIEW(list), (int)e->x, (int)e->y, &p, NULL, NULL, NULL)) { if (!gtk_tree_selection_path_is_selected(sel(), p)) { gtk_tree_selection_unselect_all(sel()); gtk_tree_selection_select_path(sel(), p); } gtk_tree_path_free(p); int n = gtk_tree_selection_count_selected_rows(sel()), z = sel_archive(), on[] = { n == 1, n == 1, n == 1, 1, 1, z, n == 1, 1 }; for (int i = 0; i < 8; i++) gtk_widget_set_sensitive(pm[i], on[i]); gtk_menu_popup_at_pointer(GTK_MENU(m), (GdkEvent *)e); } return TRUE; }
/* ---------- the menus: the same ones as on Windows ---------- */
enum { M_ADD, M_ADDDIR, M_NEW, M_OPEN, M_TEXT, M_BOX, M_KEEP, M_SAVE, M_BACK, M_OUT, M_ZIP, M_UNZIP, M_RENAME, M_DELETE, M_SINGLE, M_COPYTO, M_MERGE, M_LOCK, M_EXIT, M_COPY, M_ALL, M_FIND, M_NEXT, M_PREV, M_GOTO, M_WRAP, M_FIT, M_PASS, M_CODE, M_REC, M_BKDIR, M_BKNOW, M_SHOW, M_SHRINK, M_ABOUT, M_COUNT, M_LINE };
static GtkWidget *mi[M_COUNT];
static void command(GtkWidget *w, gpointer d) {
    (void)w; if (!vlt || held()) return; GtkWidget *fo = gtk_window_get_focus(GTK_WINDOW(win)); int table = on_page("table"), text = on_page("text");
    switch (GPOINTER_TO_INT(d)) {
    case M_ADD: do_add(NULL, NULL); break; case M_ADDDIR: do_add(NULL, GINT_TO_POINTER(1)); break; case M_NEW: do_newtext(); break; case M_OPEN: open_it(0); break; case M_TEXT: open_it(1); break; case M_BOX: box_pick(); break; case M_KEEP: inside_keep(); break; case M_SAVE: text_save(0); break; case M_BACK: go_back(); break;
    case M_OUT: do_export(); break; case M_ZIP: do_zip(); break; case M_UNZIP: do_unzip(); break; case M_RENAME: do_rename(); break; case M_DELETE: do_delete(); break; case M_SINGLE: do_single(); break; case M_COPYTO: do_copyto(); break; case M_MERGE: do_merge(); break; case M_LOCK: lock_soon(); break; case M_EXIT: gtk_window_close(GTK_WINDOW(win)); break;
    case M_COPY: if (GTK_IS_ENTRY(fo)) gtk_editable_copy_clipboard(GTK_EDITABLE(fo)); else if (table) grid_copy(); else if (text) text_copy(); break; case M_ALL: if (on_page("files")) gtk_tree_selection_select_all(sel()); else if (text) text_all(); else if (table) grid_all(); break;
    case M_FIND: do_find(); break; case M_NEXT: find_next(1); break; case M_PREV: find_next(-1); break; case M_GOTO: grid_goto(); break; case M_WRAP: text_wrap(); break; case M_FIT: image_fit(); break;
    case M_PASS: do_setting(NULL, GINT_TO_POINTER(0)); break; case M_CODE: do_setting(NULL, GINT_TO_POINTER(1)); break; case M_REC: do_setting(NULL, GINT_TO_POINTER(2)); break; case M_BKDIR: do_backupdir(); break; case M_BKNOW: if (*bkDir) bk_start(); else do_backupdir(); break; case M_SHOW: do_showdir(); break; case M_SHRINK: do_shrink(); break; case M_ABOUT: do_about(); break;
    }
}
static void menu_state(void) {
    int f = on_page("files"), in = on_page("inside"), t = on_page("text"), g = on_page("table"), n = f ? gtk_tree_selection_count_selected_rows(sel()) : 0, one_ = vlt && vault_is_file(vlt), on[M_COUNT]; for (int i = 0; i < M_COUNT; i++) on[i] = vlt != NULL;
    on[M_ADD] = on[M_ADDDIR] = on[M_BOX] = f; on[M_OPEN] = on[M_TEXT] = n == 1 || in; on[M_KEEP] = in; on[M_SAVE] = on[M_WRAP] = t; on[M_BACK] = !f; on[M_OUT] = on[M_ZIP] = on[M_DELETE] = n > 0; on[M_UNZIP] = f && sel_archive(); on[M_RENAME] = n == 1; on[M_SINGLE] = f && !one_; on[M_COPYTO] = on[M_MERGE] = on[M_SHRINK] = f && one_; on[M_COPY] = on[M_NEXT] = on[M_PREV] = t || g; on[M_ALL] = on[M_FIND] = f || t || g; on[M_GOTO] = g; on[M_FIT] = on_page("image");
    for (int i = 0; i < M_COUNT; i++) gtk_widget_set_sensitive(mi[i], on[i]); grid_states(g);
}
static GtkWidget *menu_bar(void) {
    static const struct { const char *t; int id; } l[3][24] = {
        { { "Add files...", M_ADD }, { "Add a folder...", M_ADDDIR }, { "New text file...\tCtrl+N", M_NEW }, { NULL, M_LINE }, { "Open\tEnter", M_OPEN }, { "Open as text", M_TEXT }, { "Open in the Black Box...", M_BOX }, { "Keep in vault...", M_KEEP }, { "Save text\tCtrl+S", M_SAVE }, { "Back\tEsc", M_BACK }, { NULL, M_LINE }, { "Export a readable copy...", M_OUT }, { "Compress to zip...", M_ZIP }, { "Extract...", M_UNZIP }, { "Rename...\tF2", M_RENAME }, { "Delete...\tDel", M_DELETE }, { NULL, M_LINE }, { "Make a single-file copy of this vault...", M_SINGLE }, { "Save a copy of the vault to...", M_COPYTO }, { "Merge another copy of this vault...", M_MERGE }, { NULL, M_LINE }, { "Lock\tCtrl+Shift+L", M_LOCK }, { "Exit", M_EXIT } },
        { { "Copy\tCtrl+C", M_COPY }, { "Select all\tCtrl+A", M_ALL }, { NULL, M_LINE }, { "Find\tCtrl+F", M_FIND }, { "Find next\tF3", M_NEXT }, { "Find previous\tShift+F3", M_PREV }, { "Go to row...\tCtrl+G", M_GOTO }, { NULL, M_LINE }, { "Wrap lines", M_WRAP }, { "Picture: fit or full size", M_FIT } },
        { { "Change password...", M_PASS }, { "New authenticator QR code...", M_CODE }, { "New recovery key...", M_REC }, { NULL, M_LINE }, { "Backup folder...", M_BKDIR }, { "Back up now", M_BKNOW }, { "Show the vault in its folder", M_SHOW }, { "Give free space back...", M_SHRINK }, { NULL, M_LINE }, { "About BLCIT", M_ABOUT } } };
    static const char *const top[] = { "File", "Edit", "Table", "Settings" }; GtkWidget *b = gtk_menu_bar_new();
    for (int k = 0; k < 4; k++) { GtkWidget *i = gtk_menu_item_new_with_label(top[k]), *m = k == 2 ? grid_menu() : gtk_menu_new(); int a = k > 2 ? 2 : k; for (int q = 0; k != 2 && q < 24 && (l[a][q].t || l[a][q].id == M_LINE); q++) { item(m, l[a][q].t, G_CALLBACK(command), GINT_TO_POINTER(l[a][q].id)); if (l[a][q].t) { GList *c = gtk_container_get_children(GTK_CONTAINER(m)); mi[l[a][q].id] = g_list_last(c)->data; g_list_free(c); } } gtk_menu_item_set_submenu(GTK_MENU_ITEM(i), m); g_signal_connect(i, "select", G_CALLBACK(menu_state), NULL); gtk_menu_shell_append(GTK_MENU_SHELL(b), i); } return b;
}
static void build(void) {
    win = gtk_window_new(GTK_WINDOW_TOPLEVEL); gtk_window_set_default_size(GTK_WINDOW(win), 1100, 680); gtk_window_set_icon_name(GTK_WINDOW(win), "blcit"); hdr = gtk_header_bar_new(); gtk_header_bar_set_show_close_button(GTK_HEADER_BAR(hdr), TRUE); htitle = gtk_label_new("BLCIT"); gtk_style_context_add_class(gtk_widget_get_style_context(htitle), "title"); gtk_label_set_ellipsize(GTK_LABEL(htitle), PANGO_ELLIPSIZE_MIDDLE); gtk_header_bar_set_custom_title(GTK_HEADER_BAR(hdr), htitle);      /* a header bar's own title would be passed on as the window's title, which other programs can read */ gtk_window_set_titlebar(GTK_WINDOW(win), hdr);
    bBack = btn("\342\206\220 Files", G_CALLBACK(on_back), NULL); bLock = btn("Lock", G_CALLBACK(lock_soon), NULL); gtk_header_bar_pack_start(GTK_HEADER_BAR(hdr), bBack); gtk_header_bar_pack_end(GTK_HEADER_BAR(hdr), bLock);
    GtkWidget *all = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0); gtk_container_add(GTK_CONTAINER(win), all); menus = menu_bar(); gtk_box_pack_start(GTK_BOX(all), menus, FALSE, FALSE, 0); stack = gtk_stack_new(); gtk_box_pack_start(GTK_BOX(all), stack, TRUE, TRUE, 0);
    GtkWidget *w = front(), *sub = label_new("A locked place for your files. Everything you drop in is encrypted, and opens only here.", 0); gtk_label_set_justify(GTK_LABEL(sub), GTK_JUSTIFY_CENTER); gtk_label_set_xalign(GTK_LABEL(sub), 0.5f); gtk_box_pack_start(GTK_BOX(w), sub, FALSE, FALSE, 8); gtk_box_pack_start(GTK_BOX(w), btn("Create a new vault", G_CALLBACK(do_create), NULL), FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(w), btn("Open an existing vault", G_CALLBACK(do_existing), NULL), FALSE, FALSE, 0); gtk_stack_add_named(GTK_STACK(stack), w, "welcome");
    w = front(); lSub = label_new("", 0); gtk_label_set_justify(GTK_LABEL(lSub), GTK_JUSTIFY_CENTER); gtk_label_set_xalign(GTK_LABEL(lSub), 0.5f); gtk_box_pack_start(GTK_BOX(w), lSub, FALSE, FALSE, 6); lPick = gtk_combo_box_text_new(); { GList *r = gtk_cell_layout_get_cells(GTK_CELL_LAYOUT(lPick)); g_object_set(r->data, "ellipsize", PANGO_ELLIPSIZE_MIDDLE, NULL); g_list_free(r); } g_signal_connect(lPick, "changed", G_CALLBACK(on_pick), NULL); gtk_box_pack_start(GTK_BOX(w), lPick, FALSE, FALSE, 0); lPass = entry_in(w, "Password", 1); lCode = entry_in(w, "Code from your authenticator app", 0); gtk_entry_set_max_length(GTK_ENTRY(lCode), 7); g_signal_connect(lPass, "activate", G_CALLBACK(do_unlock), NULL); g_signal_connect(lCode, "activate", G_CALLBACK(do_unlock), NULL);
    lGo = btn("Unlock", G_CALLBACK(do_unlock), NULL); gtk_style_context_add_class(gtk_widget_get_style_context(lGo), "suggested-action"); lAlt = btn("I lost my password or phone", G_CALLBACK(do_recover), NULL); GtkWidget *two = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6); gtk_box_set_homogeneous(GTK_BOX(two), TRUE); gtk_box_pack_start(GTK_BOX(two), btn("Open another vault", G_CALLBACK(do_existing), NULL), TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(two), btn("New vault", G_CALLBACK(do_create), NULL), TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(w), lGo, FALSE, FALSE, 4); gtk_box_pack_start(GTK_BOX(w), lAlt, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(w), two, FALSE, FALSE, 0); gtk_stack_add_named(GTK_STACK(stack), w, "locked");
    w = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0); GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6); gtk_container_set_border_width(GTK_CONTAINER(bar), 6); fbtn[0] = btn("Add files", G_CALLBACK(do_add), NULL); fbtn[1] = btn("Add folder", G_CALLBACK(do_add), GINT_TO_POINTER(1)); fbtn[2] = btn("New text file", G_CALLBACK(do_newtext), NULL); fbtn[3] = btn("Open", G_CALLBACK(do_open), NULL); fbtn[4] = btn("Export", G_CALLBACK(do_export), NULL); fbtn[5] = btn("Compress", G_CALLBACK(do_zip), NULL); fbtn[6] = btn("Extract", G_CALLBACK(do_unzip), NULL); fbtn[7] = btn("Rename", G_CALLBACK(do_rename), NULL); fbtn[8] = btn("Delete", G_CALLBACK(do_delete), NULL); fbtn[9] = btn("Black Box", G_CALLBACK(box_pick), NULL); for (int i = 0; i < 10; i++) gtk_box_pack_start(GTK_BOX(bar), fbtn[i], FALSE, FALSE, 0);
    search = gtk_search_entry_new(); gtk_entry_set_placeholder_text(GTK_ENTRY(search), "Search names"); gtk_box_pack_end(GTK_BOX(bar), search, FALSE, FALSE, 0); store = gtk_list_store_new(C_N, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_STRING, G_TYPE_UINT64, G_TYPE_UINT64, G_TYPE_INT); list = gtk_tree_view_new_with_model(GTK_TREE_MODEL(store)); gtk_tree_view_set_enable_search(GTK_TREE_VIEW(list), FALSE); gtk_tree_view_set_rubber_banding(GTK_TREE_VIEW(list), TRUE); gtk_tree_selection_set_mode(sel(), GTK_SELECTION_MULTIPLE); g_signal_connect(sel(), "changed", G_CALLBACK(buttons), NULL); g_signal_connect(list, "row-activated", G_CALLBACK(do_open), NULL);
    static const struct { const char *t; int w, sort; float x; } col[] = { { "Name", 340, C_NAME, 0 }, { "Folder", 200, C_DIR, 0 }, { "Type", 130, C_TYPE, 0 }, { "Size", 100, C_BYTES, 1 }, { "Added", 150, C_WHEN, 0 } }; for (int i = 0; i < 5; i++) { GtkCellRenderer *r = gtk_cell_renderer_text_new(); g_object_set(r, "ellipsize", PANGO_ELLIPSIZE_END, "xalign", col[i].x, "single-paragraph-mode", TRUE, NULL); GtkTreeViewColumn *c = gtk_tree_view_column_new_with_attributes(col[i].t, r, "text", i, NULL); gtk_tree_view_column_set_sizing(c, GTK_TREE_VIEW_COLUMN_FIXED); gtk_tree_view_column_set_fixed_width(c, col[i].w); gtk_tree_view_column_set_resizable(c, TRUE); gtk_tree_view_column_set_expand(c, i == 0); gtk_tree_view_column_set_sort_column_id(c, col[i].sort); gtk_tree_view_append_column(GTK_TREE_VIEW(list), c); } gtk_tree_view_set_fixed_height_mode(GTK_TREE_VIEW(list), TRUE);
    g_signal_connect(search, "search-changed", G_CALLBACK(list_show), NULL); GtkWidget *cm = gtk_menu_new(); static const struct { const char *t; void (*f)(void); } ci[] = { { "Open", do_open }, { "Open as text", do_opentext }, { "Open in the Black Box", do_boxvault }, { "Export a readable copy...", do_export }, { "Compress to zip...", do_zip }, { "Extract...", do_unzip }, { "Rename...", do_rename }, { "Delete...", do_delete } }; for (int i = 0; i < 8; i++) { if (i == 3 || i == 6) item(cm, NULL, NULL, NULL); pm[i] = gtk_menu_item_new_with_label(ci[i].t); g_signal_connect(pm[i], "activate", G_CALLBACK(ci[i].f), NULL); gtk_menu_shell_append(GTK_MENU_SHELL(cm), pm[i]); } gtk_widget_show_all(cm); gtk_menu_attach_to_widget(GTK_MENU(cm), list, NULL); g_signal_connect(list, "button-press-event", G_CALLBACK(on_menu), cm);
    GtkWidget *sw = gtk_scrolled_window_new(NULL, NULL), *st = status_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 16); gtk_container_add(GTK_CONTAINER(sw), list); gtk_container_set_border_width(GTK_CONTAINER(st), 4); note = gtk_label_new(""); total_ = gtk_label_new(""); bkText = btn("", G_CALLBACK(on_bk), NULL); gtk_button_set_relief(GTK_BUTTON(bkText), GTK_RELIEF_NONE); gtk_label_set_ellipsize(GTK_LABEL(note), PANGO_ELLIPSIZE_END); gtk_label_set_xalign(GTK_LABEL(note), 0); gtk_box_pack_start(GTK_BOX(st), note, TRUE, TRUE, 4); gtk_box_pack_end(GTK_BOX(st), bkText, FALSE, FALSE, 0); gtk_box_pack_end(GTK_BOX(st), total_, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(w), bar, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(w), sw, TRUE, TRUE, 0); gtk_stack_add_named(GTK_STACK(stack), w, "files");
    gtk_stack_add_named(GTK_STACK(stack), text_new(), "text"); gtk_stack_add_named(GTK_STACK(stack), grid_new(), "table"); gtk_stack_add_named(GTK_STACK(stack), image_new(), "image"); gtk_stack_add_named(GTK_STACK(stack), inside_new(), "inside");
    strip = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10); gtk_container_set_border_width(GTK_CONTAINER(strip), 8); stext = gtk_label_new(""); sbar = gtk_progress_bar_new(); gtk_widget_set_valign(sbar, GTK_ALIGN_CENTER); sstop = btn("Stop", G_CALLBACK(on_stop), NULL); gtk_box_pack_start(GTK_BOX(strip), stext, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(strip), sbar, TRUE, TRUE, 0); gtk_box_pack_start(GTK_BOX(strip), sstop, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(all), strip, FALSE, FALSE, 0); gtk_box_pack_start(GTK_BOX(all), st, FALSE, FALSE, 0);
    GtkCssProvider *css = gtk_css_provider_new(); gtk_css_provider_load_from_data(css, "#title { font-size: 34px; font-weight: bold; color: #2a6cc4; }", -1, NULL); gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(css), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION); g_object_unref(css);
    gtk_drag_dest_set(win, GTK_DEST_DEFAULT_ALL, NULL, 0, GDK_ACTION_COPY); gtk_drag_dest_add_uri_targets(win); g_signal_connect(win, "drag-data-received", G_CALLBACK(on_drop), NULL); g_signal_connect(win, "key-press-event", G_CALLBACK(on_key), NULL); g_signal_connect(win, "delete-event", G_CALLBACK(on_close), NULL); g_signal_connect(gtk_clipboard_get(GDK_SELECTION_CLIPBOARD), "owner-change", G_CALLBACK(clip_owner), NULL); gtk_widget_show_all(all); gtk_widget_hide(strip); gtk_widget_show_all(hdr);
}
/* The file picker tells the desktop's "Recent files" list what was picked. This handler is what would write it to the disk. */
static void no_recent(GtkRecentManager *m) { (void)m; }
int main(int ac, char **av) {
    struct rlimit no = { 0, 0 }; setrlimit(RLIMIT_CORE, &no); prctl(PR_SET_DUMPABLE, 0); umask(077);        /* a crash must not write decrypted data to the disk, and other programs of this user must not read our memory */
    if (ac > 1 && !strcmp(av[1], "--version")) { puts("BLCIT " BLCIT_VERSION " for Linux"); return 0; } gtk_init(&ac, &av); setlocale(LC_NUMERIC, ""); if (!crypto_init()) { fputs("blcit: encryption could not be started\n", stderr); return 1; }
    ((GtkRecentManagerClass *)g_type_class_ref(GTK_TYPE_RECENT_MANAGER))->changed = no_recent; g_set_prgname("blcit"); g_set_application_name("BLCIT"); dialogs = g_ptr_array_new(); settings_init(); temp_clean(); build(); gdk_event_handler_set(on_event, NULL, NULL); lastInput = GetTickCount64(); go(vpath_ && is_vault(vpath_) ? "locked" : "welcome"); gtk_widget_show(win); watch_bus(); g_timeout_add(250, on_tick, NULL); if (ac > 1) take_file(av[1]); gtk_main(); return 0;
}
