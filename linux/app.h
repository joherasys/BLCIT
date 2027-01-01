/* What the parts of the Linux window share. */
#ifndef LINUX_APP_H
#define LINUX_APP_H
#include <gtk/gtk.h>
#include "../src/vault.h"
#include "../src/core.h"
#include "../src/xlsx.h"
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
int  run_job(const char *text, JobFn f, void *ctx, Prog *p);               /* in a thread, with progress and a Stop button. Returns what f returned */
void job_result(const Prog *p);                                            /* says why a job failed, unless it was stopped */
void app_changed(void);
void clip_ours(GtkWidget *w);                                              /* what is copied from w is cleared when the vault locks */

GtkWidget *grid_new(void);                                                 /* grid.c: tables */
void grid_show(Csv *c);                                                    /* takes c over */
void grid_close(void);
void grid_find(void);

#define TEXT_MAX (16u << 20)                                               /* views.c: text and pictures */
GtkWidget *text_new(void);
int  text_open(File *f, const u8 id[16]);                                  /* 0 = not text */
int  text_dirty(void);
int  text_save(int quiet);
void text_close(void);
void text_find(void);
void text_undo(void);
void text_lock(const char *name);                                          /* saves and closes; what cannot be saved is kept, sealed */
int  text_kept(void);
char *text_restore(void);                                                  /* the name of text that is back, still unsaved, or NULL */
GtkWidget *image_new(void);
int  image_open(File *f);
void image_close(void);
#endif
