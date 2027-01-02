/* What the parts of the Linux window share. */
#ifndef LINUX_APP_H
#define LINUX_APP_H
#include <gtk/gtk.h>
#include "../src/vault.h"
#include "../src/core.h"
#include "../src/xlsx.h"
#include "../src/blackbox.h"
extern Vault *vlt; extern GtkWidget *win;
char *u8_of(const wchar_t *w);                                             /* g_free both */
wchar_t *w_of(const char *s);
void warn(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
void info(const char *head, const char *fmt, ...) G_GNUC_PRINTF(2, 3);
void say(const char *fmt, ...) G_GNUC_PRINTF(1, 2);
int  choose(const char *head, const char *text, const char *const *b, int n);      /* the button's number, or -1 */
int  run_dialog(GtkWidget *d);                                             /* every dialog goes through here, so that locking can close it */
GtkWidget *dialog_new(const char *title, const char *ok, GtkWidget **box);
GtkWidget *label_new(const char *t, int dim);
char *ask_name(const char *title, const char *note, const char *name);
typedef int (*JobFn)(void *ctx, Prog *p);
extern int jobBox;                                                         /* 1 = the next job opens untrusted files. If it hangs, the vault still locks by itself */
int  run_job(const char *text, JobFn f, void *ctx, Prog *p);               /* in a thread, with progress and a Stop button. Returns what f returned */
void job_result(const Prog *p);                                            /* says why a job failed, unless it was stopped */
void app_changed(void);
void clip_text(const char *s);                                              /* copies s, and clears it when the vault locks */
void clip_ours(GtkWidget *w);                                              /* what is copied from w is cleared when the vault locks */

GtkWidget *grid_new(void);                                                 /* grid.c: tables */
enum { G_CSV, G_XLSX, G_JSON, G_LINES };
int  grid_open(File *f, const char *name, const char *title, int kind, int quiet);    /* goes to the table. 0 = could not be opened, and quiet or not, the user knows why; quiet: -1 = it is broken JSON, nothing was said */
void grid_next(int dir);
void grid_goto(void);
void grid_filter(void);
void grid_save(void);
void grid_copy(void);
void grid_all(void);
GtkWidget *grid_menu(void);                                                /* the Table menu */
void grid_states(int on);                                                  /* before it opens. on: a table is on the screen */
void grid_close(void);
void grid_find(void);

#define TEXT_MAX (16u << 20)                                               /* views.c: text and pictures */
GtkWidget *text_new(void);
int  text_open(File *f, const u8 id[16], int ro);                          /* 0 = not text. ro: only for looking at */
int  text_dirty(void);
int  text_save(int quiet);
void text_close(void);
void text_find(void);
void text_next(int dir);
void text_undo(void);
void text_lock(const char *name);                                          /* saves and closes; what cannot be saved is kept, sealed */
int  text_kept(void);
char *text_restore(void);                                                  /* the name of text that is back, still unsaved, or NULL */
GtkWidget *image_new(void);
int  image_show(BoxPic *p);                                                /* takes the pixels over. 0 = too big to show */
void image_close(void);
void image_fit(void);
void text_wrap(void);
void text_copy(void);
void text_all(void);

enum { K_OTHER, K_TABLE, K_EXCEL, K_JSON, K_TEXT, K_IMG, K_AR };           /* main.c */
int  kind_of(const char *name);
char *type_text(const char *name);                                         /* g_free these */
char *time_text(u64 t);
char *files_text(u64 n);
char *pick_file(const char *title, const char *ok, const char *filter, const char *const *ends);
GtkWidget *entry_in(GtkWidget *box, const char *label, int secret);
void clear_entry(GtkWidget *e);
GtkWidget *btn(const char *t, GCallback f, gpointer d);
void item(GtkWidget *menu, const char *t, GCallback f, gpointer d);
u8 (*selected(int *n))[16];
int  locking(void);                                                        /* the vault is about to lock: show nothing more */
void bk_stop(void);
void total(const char *s);                                                 /* the count at the bottom */
void go_named(const char *page, const char *title);
void show_file(File *f, const char *name, const u8 *id, int asText, int csv);      /* id NULL: it came out of a compressed file, so it can only be looked at */

GtkWidget *inside_new(void);                                               /* inside.c: compressed files and the Black Box */
int  inside_depth(void);                                                   /* how many compressed files deep we are */
char *inside_path(const char *file);
void inside_back(void);                                                    /* shows the list again, after a file in it was closed */
int  inside_up(void);                                                      /* one folder or compressed file up. 0 = that was the last one */
void inside_close(void);
void inside_focus(void);
void inside_look(File *f, const char *name);                               /* opens a compressed file or a picture that is in the vault */
void box_look(File *f, const char *path, const char *name);                /* all the way down, in the Black Box */
void box_pick(void);
void inside_open(int asText);
void inside_keep(void);
void do_zip(void);
void do_unzip(void);
#endif
