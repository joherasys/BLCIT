/* What the windows share. */
#ifndef APP_H
#define APP_H
#include "vault.h"
#include "blackbox.h"
extern HINSTANCE hin; extern HWND hmain; extern HFONT font; extern Vault *vlt;
int  dpi(int v);
void app_clip(const wchar_t *s, size_t n);                 /* kept out of clipboard history; cleared when the vault locks */
int  app_ask_name(const wchar_t *title, const wchar_t *note, wchar_t *name, int cap);
void app_changed(void);                                    /* the vault's list has changed */

enum { G_CSV, G_XLSX, G_JSON, G_LINES };                   /* grid.c: tables */
HWND grid_create(HWND parent);
void grid_font(void);
void grid_open(File *f, const wchar_t *name, int kind);
void grid_close(void);
int  grid_busy(void);
void grid_command(int id);
int  grid_key(MSG *m);
void grid_menu(HMENU m);

#define TEXT_MAX (16u << 20)                               /* text.c: bigger text opens in the table view, one line per row */
HWND text_create(HWND parent);
void text_font(void);
int  text_open(File *f, const u8 id[16], int readonly);    /* 0 = this is not text */
int  text_save(void);
int  text_dirty(void);
void text_close(void);
void text_lock(void);                                      /* saves without asking and closes. What cannot be saved is kept in memory, sealed with the vault's key */
int  text_kept(void);                                      /* 1 = text_lock kept something that is still not saved */
int  text_restore(wchar_t *name, int cap);                 /* 1 = text kept by text_lock is back in the editor, still unsaved */
void text_command(int id);
int  text_key(MSG *m);

HWND img_create(HWND parent);                              /* image.c: pictures */
int  img_show(BoxPic *p);
void img_close(void);
void img_command(int id);

typedef void (*StripAsk)(wchar_t *text, int cap, Prog **p); /* strip.c: the progress strip. It asks what to show, ten times a second */
HWND strip_create(HWND parent, StripAsk ask);
void strip_begin(HWND h);
void strip_end(HWND h);
int  strip_place(HWND h, int show, int width, int y);
#endif
