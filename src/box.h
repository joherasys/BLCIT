/* Single-file vaults. This is the second half of vault.c, kept apart because it only deals with .blcit files. See FORMAT.md.

   0       header, twice (4 KB each)       keys, as in vault.key
   8192    root, twice (4 KB each)         where the current list is; the two are written in turn
   16384   everything else                 pieces of files, their records, and lists, in any order

   Nothing that either root can reach is ever overwritten, so a crash at any moment leaves the last or the one-before-last save. */
#define BHEAD 4096
#define BROOT 8192
#define BDATA 16384
#define HIST 200                      /* older versions remembered for each file */
#define UP4K(n) (((n) + 4095) & ~4095ull)

void (*vault_tap)(int, u64, const void *, size_t); u64 vault_limit; int vault_fail;

static int box_write(Box *b, u64 off, const void *p, size_t n) { if (vault_tap) vault_tap(0, off, p, n); if (vault_fail) return 0; return pwrite_(b->h, off, p, n); }
static int box_flush(Box *b) { if (vault_tap) vault_tap(1, 0, NULL, 0); return FlushFileBuffers(b->h); }
static void box_drop(Box *b) {
    if (!b || InterlockedDecrement(&b->refs)) return;
    if (b->h && b->h != INVALID_HANDLE_VALUE) CloseHandle(b->h);
    DeleteCriticalSection(&b->cs); free(b->fr); free(b->pd); free(b);
}

/* ---------- free space ---------- */
static void box_free(Box *b, u64 off, u64 len) {                         /* the caller holds b->cs; the list stays sorted and joined up */
    len = UP4K(len); if (!len) return;
    int i = 0; while (i < b->nfr && b->fr[i].off < off) i++;
    int l = i > 0 && b->fr[i - 1].off + b->fr[i - 1].len == off, r = i < b->nfr && off + len == b->fr[i].off;
    if (l && r) { b->fr[i - 1].len += len + b->fr[i].len; memmove(b->fr + i, b->fr + i + 1, (--b->nfr - i) * sizeof(Ext)); }
    else if (l) b->fr[i - 1].len += len;
    else if (r) { b->fr[i].off = off; b->fr[i].len += len; }
    else {
        if (b->nfr == b->cfr) { int c = b->cfr * 2 + 64; Ext *z = realloc(b->fr, c * sizeof *z); if (!z) return; b->fr = z; b->cfr = c; }    /* only wastes the space */
        memmove(b->fr + i + 1, b->fr + i, (b->nfr++ - i) * sizeof(Ext)); b->fr[i] = (Ext){ off, len };
    }
    while (b->nfr && b->fr[b->nfr - 1].off + b->fr[b->nfr - 1].len >= b->end) b->end = b->fr[--b->nfr].off;
}
/* Finds room for want bytes, or for at least least of them. low: never makes the file longer. */
static int box_alloc(Box *b, u64 want, u64 least, int low, Ext *o) {
    want = UP4K(want); least = UP4K(least); int k = -1; EnterCriticalSection(&b->cs);
    for (int i = 0; i < b->nfr && k < 0; i++) if (b->fr[i].len >= want) k = i;
    if (k < 0 && want > least) { for (int i = 0; i < b->nfr; i++) if (b->fr[i].len >= least && (low || b->fr[i].len >= (1u << 20)) && (k < 0 || b->fr[i].len > b->fr[k].len)) k = i; }
    int ok = 1;
    if (k >= 0) {
        if (want > b->fr[k].len) want = b->fr[k].len;
        o->off = b->fr[k].off; o->len = want; b->fr[k].off += want; b->fr[k].len -= want;
        if (!b->fr[k].len) memmove(b->fr + k, b->fr + k + 1, (--b->nfr - k) * sizeof(Ext));
    } else if (low) ok = 0;
    else { if (b->end + want > b->limit) want = least; if (b->end + want > b->limit) ok = 0; else { o->off = b->end; o->len = want; b->end += want; } }
    LeaveCriticalSection(&b->cs); return ok;
}
static void box_give(Box *b, Ext e) { EnterCriticalSection(&b->cs); box_free(b, e.off, e.len); LeaveCriticalSection(&b->cs); }
static void box_pend(Box *b, Ext e, u64 tag, int clean) {                /* tag: the first save that no longer points at it */
    if (!e.len) return;
    EnterCriticalSection(&b->cs);
    if (b->npd == b->cpd) { int c = b->cpd * 2 + 64; Pend *z = realloc(b->pd, c * sizeof *z); if (z) { b->pd = z; b->cpd = c; } }
    if (b->npd < b->cpd) b->pd[b->npd++] = (Pend){ e.off, e.len, tag, clean };
    LeaveCriticalSection(&b->cs);
}
static void pend_item(Vault *v, const Item *x) { for (int i = 0; i < x->next; i++) box_pend(v->bx, x->ext[i], v->seq + 1, 0); box_pend(v->bx, x->rec, v->seq + 1, 1); }
static void give_item(Vault *v, const Item *x) { for (int i = 0; i < x->next; i++) box_give(v->bx, x->ext[i]); if (x->rec.len) box_give(v->bx, x->rec); }     /* it was never saved */
static void box_settle(Vault *v) {                                       /* after a save: frees what neither root can reach, and cuts the end off */
    static const u8 Z[65536]; Box *b = v->bx; LARGE_INTEGER s; if (b->reading) return;
    EnterCriticalSection(&b->cs); int k = 0;
    for (int i = 0; i < b->npd; i++) {
        Pend p = b->pd[i]; if (p.tag >= v->seq) { b->pd[k++] = p; continue; }
        if (p.clean) for (u64 at = 0; at < p.len; at += sizeof Z) box_write(b, p.off + at, Z, p.len - at < sizeof Z ? (size_t)(p.len - at) : sizeof Z);     /* these held keys */
        box_free(b, p.off, p.len);
    }
    b->npd = k;
    if (GetFileSizeEx(b->h, &s) && (u64)s.QuadPart > b->end) { FILE_END_OF_FILE_INFO e; e.EndOfFile.QuadPart = (LONGLONG)b->end; if (vault_tap) vault_tap(2, b->end, NULL, 0); SetFileInformationByHandle(b->h, FileEndOfFileInfo, &e, sizeof e); }
    LeaveCriticalSection(&b->cs);
}
static int by_off(const void *a, const void *b) { u64 x = ((const Ext *)a)->off, y = ((const Ext *)b)->off; return x < y ? -1 : x > y; }

/* ---------- writing a file's pieces ---------- */
static int box_grow(File *f, u32 bytes) {                                /* makes sure the next piece has a place */
    Ext e; Ext *l = f->next ? &f->ext[f->next - 1] : NULL;
    if (l && l->len + bytes <= f->room) { l->len += bytes; return 1; }
    u64 used = f->sealed * CT, want = bytes < CT ? bytes : used < 16 * CT ? 4 * CT : used < 1024 * CT ? used / CT / 2 * CT : 1024 * CT;
    if (!box_alloc(f->bx, want, bytes, f->low, &e)) return 0;
    Ext *z = realloc(f->ext, (f->next + 1) * sizeof *z); if (!z) { box_give(f->bx, e); return 0; }
    f->ext = z; if (f->next && f->room > UP4K(z[f->next - 1].len)) { Ext r = { z[f->next - 1].off + UP4K(z[f->next - 1].len), f->room - UP4K(z[f->next - 1].len) }; box_give(f->bx, r); }
    f->room = e.len; z[f->next++] = (Ext){ e.off, bytes }; return 1;
}
static void box_trim(File *f) {                                          /* gives back what the last stretch did not need */
    if (!f->next) return; Ext *l = &f->ext[f->next - 1]; u64 u = UP4K(l->len);
    if (f->room > u) { Ext r = { l->off + u, f->room - u }; box_give(f->bx, r); f->room = u; }
}
static File *box_file(Vault *v, const Item *x) {
    File *f = calloc(1, sizeof *f); if (!f) return NULL;
    f->refs = 1; memcpy(f->key, x->key, 32); f->size = x->size; f->sealed = (x->size + CH - 1) / CH; f->next = x->next; InitializeSRWLock(&f->lk);
    if (!(f->ext = malloc((x->next + 1) * sizeof(Ext)))) { free(f); return NULL; }
    if (x->next) memcpy(f->ext, x->ext, x->next * sizeof(Ext));
    f->bx = v->bx; f->h = v->bx->h; f->reads = 1; InterlockedIncrement(&v->bx->refs); InterlockedIncrement(&v->bx->reading); return f;
}
static File *box_newfile(Vault *v, const u8 key[32], int low) {
    File *f = calloc(1, sizeof *f); if (!f) return NULL;
    f->refs = 1; f->h = v->bx->h; memcpy(f->key, key, 32); InitializeSRWLock(&f->lk); lstrcpynW(f->dir, v->room, PATHS); f->bx = v->bx; f->low = low; InterlockedIncrement(&v->bx->refs);
    if (!(f->tail = malloc(CH)) || !gcm_key(&f->g, key)) { file_free(f); return NULL; }
    return f;
}

/* ---------- the list ---------- */
static void put_item(Bytes *b, const Item *x) {
    u32 l = lstrlenW(x->name), d = lstrlenW(x->dev), h = x->nh, e = x->next;
    badd(b, x->id, 16); badd(b, x->fid, 16); badd(b, x->key, 32); badd(b, x->sha, 32); badd(b, &x->size, 8); badd(b, &x->added, 8); badd(b, &x->modified, 8); badd(b, &x->ntime, 8); badd(b, &x->alive, 8);
    badd(b, &l, 4); badd(b, x->name, l * 2); badd(b, &d, 4); badd(b, x->dev, d * 2); badd(b, &h, 4); if (h) badd(b, x->hist, h * 8);
    badd(b, &e, 4); if (e) badd(b, x->ext, e * 16); badd(b, &x->rec, 16);
}
static int get_item(Take *t, Item *x, wchar_t *nm, u64 end) {            /* x owns hist and ext afterwards, not the name */
    u32 l, d, h, e; memset(x, 0, sizeof *x);
    take(t, x->id, 16); take(t, x->fid, 16); take(t, x->key, 32); take(t, x->sha, 32); take(t, &x->size, 8); take(t, &x->added, 8); take(t, &x->modified, 8); take(t, &x->ntime, 8); take(t, &x->alive, 8);
    take(t, &l, 4); if (t->bad || l >= NAME_CAP) return 0;
    take(t, nm, l * 2); nm[l] = 0; x->name = nm; take(t, &d, 4); if (t->bad || d > 31) return 0;
    take(t, x->dev, d * 2); take(t, &h, 4); if (t->bad || h > HIST || !(x->hist = malloc(h * 8 + 1))) return 0;
    take(t, x->hist, h * 8); x->nh = h; take(t, &e, 4); if (t->bad || e > (size_t)(t->e - t->p) / 16 || !(x->ext = malloc(e * 16 + 1))) return 0;
    take(t, x->ext, e * 16); x->next = e; take(t, &x->rec, 16); u64 sum = 0;
    for (u32 i = 0; i < e; i++) { Ext q = x->ext[i]; if (q.off < BDATA || (q.off & 4095) || q.off > end || q.len > end - q.off || !q.len || (i + 1 < e && q.len % CT)) return 0; sum += q.len; }
    if (x->rec.off < BDATA || (x->rec.off & 4095) || x->rec.off > end || x->rec.len > end - x->rec.off) return 0;
    return !t->bad && sum == body_end(x->size) - HEAD;
}
static void item_clear(Item *x) { free(x->hist); free(x->ext); wipe(x, sizeof *x); }
static u8 *seal_box(Vault *v, const char *magic, const void *p, size_t n, size_t *on) {    /* magic, nonce, sealed; tied to this vault */
    u8 aad[24], *o = malloc(n + 36); Gcm g; if (!o) return NULL;
    memcpy(o, magic, 8); memcpy(aad, magic, 8); memcpy(aad + 8, v->head.vid, 16); *on = n + 36;
    if (!rnd(o + 8, 12) || !gcm_key(&g, v->kIndex)) { free(o); return NULL; }
    int ok = gcm_seal(&g, o + 8, aad, 24, p, n, o + 20, o + 20 + n); gcm_free(&g); if (!ok) { free(o); o = NULL; } return o;
}
static int open_box(Vault *v, const char *magic, u8 *o, size_t on) {     /* in place; the content starts at o + 20 */
    u8 aad[24]; Gcm g; if (on < 36 || memcmp(o, magic, 8) || !gcm_key(&g, v->kIndex)) return 0;
    memcpy(aad, magic, 8); memcpy(aad + 8, v->head.vid, 16); int ok = gcm_open(&g, o + 8, aad, 24, o + 20, on - 36, o + 20, o + on - 16); gcm_free(&g); return ok;
}
u8 *vault_seal(Vault *v, const void *p, size_t n, size_t *on) { return seal_box(v, "BLCITMEM", p, n, on); }
u8 *vault_unseal(Vault *v, const u8 *p, size_t n, size_t *on) {
    u8 *o = n >= 36 ? malloc(n) : NULL; if (!o) return NULL; memcpy(o, p, n); if (!open_box(v, "BLCITMEM", o, n)) { wipe(o, n); free(o); return NULL; }
    *on = n - 36; memmove(o, o + 20, n - 36); wipe(o + n - 36, 36); return o;
}
static int box_record(Vault *v, Item *x, int low) {                      /* the file's own copy of its list entry; it knows its own size first */
    Bytes b = {0}; size_t on; put_item(&b, x); size_t n = b.n; u32 len = (u32)n + 40; bfree(&b); if (!n) return 0;
    if (!box_alloc(v->bx, len, len, low, &x->rec)) { x->rec.len = 0; return 0; }
    x->rec.len = len; put_item(&b, x); u8 *o = b.bad ? NULL : seal_box(v, "BLCITREC", b.b, b.n, &on), *w = o ? malloc(on + 4) : NULL; int ok = 0;
    if (w) { memcpy(w, o, 8); memcpy(w + 8, &len, 4); memcpy(w + 12, o + 8, on - 8); ok = box_write(v->bx, x->rec.off, w, on + 4); }
    free(w); free(o); bfree(&b); return ok;
}
static int box_commit(Vault *v) {                                        /* the caller holds v->cs */
    Bytes b = {0}; u32 ver = 1, cnt = v->n, tn = v->nt; u64 seq = v->seq + 1; Ext e; size_t on; u8 page[4096] = {0}; if (v->ro) return 0;
    badd(&b, &ver, 4); badd(&b, &cnt, 4); badd(&b, &tn, 4); badd(&b, &seq, 8);
    for (int i = 0; i < v->n; i++) put_item(&b, &v->it[i]);
    for (int i = 0; i < v->nt; i++) { Tomb *t = &v->tb[i]; u32 h = t->nh; badd(&b, t->fid, 16); badd(&b, t->id, 16); badd(&b, &t->when, 8); badd(&b, &h, 4); if (h) badd(&b, t->hist, h * 8); }
    u8 *o = b.bad ? NULL : seal_box(v, "BLCITLST", b.b, b.n, &on); bfree(&b); if (!o) return 0;
    if (!box_alloc(v->bx, on, on, 0, &e)) { free(o); return 0; }
    e.len = on; int ok = box_write(v->bx, e.off, o, on) && box_flush(v->bx); free(o); if (!ok) { box_give(v->bx, e); return 0; }
    u64 r[3] = { seq, e.off, e.len }; if (!(o = seal_box(v, "BLCITROT", r, 24, &on))) { box_give(v->bx, e); return 0; }
    memcpy(page, o, on); free(o);
    if (!box_write(v->bx, BROOT + (seq & 1) * 4096, page, 4096) || !box_flush(v->bx)) { box_pend(v->bx, e, seq, 1); return 0; }      /* the next save writes the same root again */
    box_pend(v->bx, v->list, seq, 1); v->list = e; v->seq = seq; box_settle(v); return 1;
}
static int box_tidy2(Vault *v) {                                         /* the second half of box_tidy */
    int ok = box_commit(v); for (int i = 0; ok && i < 2 && !v->bx->reading && vault_slack(v) > (1u << 20); i++) ok = box_commit(v); return ok;
}
static int box_tidy(Vault *v) { return box_commit(v) && box_tidy2(v); }  /* saves twice, so neither list has the old keys; then moves the lists themselves off the end of the file */
typedef struct { Item *it; int n; Tomb *tb; int nt; u64 seq; Ext at; } Listing;
static void listing_free(Listing *l) { for (int i = 0; i < l->n; i++) { free(l->it[i].name); item_clear(&l->it[i]); } for (int i = 0; i < l->nt; i++) free(l->tb[i].hist); free(l->it); free(l->tb); memset(l, 0, sizeof *l); }
static int box_root(Vault *v, int slot, u64 end, Listing *l) {           /* 1 = this root and its list are whole */
    u8 r[64]; u64 q[3]; u32 ver, cnt, tn; u64 s; wchar_t nm[NAME_CAP]; memset(l, 0, sizeof *l);
    if (!pread_(v->bx->h, BROOT + slot * 4096, r, 60) || !open_box(v, "BLCITROT", r, 60)) return 0;
    memcpy(q, r + 20, 24); l->seq = q[0]; l->at = (Ext){ q[1], q[2] }; if ((int)(q[0] & 1) != slot || q[1] > end || q[2] > end - q[1] || q[2] < 56 || q[2] > (1u << 30)) return 0;
    u8 *b = malloc((size_t)q[2]); int ok = b && pread_(v->bx->h, q[1], b, (size_t)q[2]) && open_box(v, "BLCITLST", b, (size_t)q[2]);
    if (ok) {
        Take t = { b + 20, b + q[2] - 16, 0 }; take(&t, &ver, 4); take(&t, &cnt, 4); take(&t, &tn, 4); take(&t, &s, 8);
        ok = !t.bad && ver == 1 && s == q[0] && cnt <= q[2] / 100 && tn <= q[2] / 40 && (l->it = calloc(cnt + 1, sizeof(Item))) && (l->tb = calloc(tn + 1, sizeof(Tomb)));
        for (u32 i = 0; ok && i < cnt; i++) { Item *x = &l->it[i]; ok = get_item(&t, x, nm, end); x->name = _wcsdup(nm); l->n++; ok = ok && x->name; }
        for (u32 i = 0; ok && i < tn; i++) { Tomb *x = &l->tb[i]; u32 h; take(&t, x->fid, 16); take(&t, x->id, 16); take(&t, &x->when, 8); take(&t, &h, 4); if (t.bad || h > HIST || !(x->hist = malloc(h * 8 + 1))) { ok = 0; break; } take(&t, x->hist, h * 8); x->nh = h; l->nt++; ok = !t.bad; }
    }
    if (b) wipe(b, (size_t)q[2]);
    free(b); if (!ok) { u64 k = l->seq; listing_free(l); l->seq = k; } return ok;
}
static int hist_has(const u8 *h, int n, const u8 id[16]) { for (int i = 0; i < n; i++) if (!memcmp(h + i * 8, id, 8)) return 1; return 0; }
static void hist_add(u8 **h, int *n, const u8 *ids, int k, int stride) { /* newest last; the oldest fall off */
    u8 *z = realloc(*h, (*n + k) * 8 + 1); if (!z) return; *h = z;
    for (int i = 0; i < k; i++) if (!hist_has(z, *n, ids + i * stride)) memcpy(z + 8 * (*n)++, ids + i * stride, 8);
    if (*n > HIST) { memmove(z, z + (*n - HIST) * 8, HIST * 8); *n = HIST; }
}
static int find_fid(const Vault *v, const u8 fid[16]) { for (int i = 0; i < v->n; i++) if (!memcmp(v->it[i].fid, fid, 16)) return i; return -1; }
static int find_tomb(const Vault *v, const u8 fid[16]) { for (int i = 0; i < v->nt; i++) if (!memcmp(v->tb[i].fid, fid, 16)) return i; return -1; }
static void tomb_drop(Vault *v, int i) { free(v->tb[i].hist); v->tb[i] = v->tb[--v->nt]; }
static int tomb_put(Vault *v, const u8 fid[16], const u8 id[16], u64 when, const u8 *h, int nh) {
    int i = find_tomb(v, fid); if (i >= 0) { if (v->tb[i].when >= when) return 1; tomb_drop(v, i); }
    if (v->nt == v->ct) { int c = v->ct * 2 + 64; Tomb *z = realloc(v->tb, c * sizeof *z); if (!z) return 0; v->tb = z; v->ct = c; }
    Tomb t = {0}; memcpy(t.fid, fid, 16); memcpy(t.id, id, 16); t.when = when; hist_add(&t.hist, &t.nh, h, nh, 8); v->tb[v->nt++] = t; return 1;
}
/* Both lists are unreadable, or the newer one is: look through the whole file for records, and keep every file that still checks out. */
static void box_scan(Vault *v, u64 end) {
    u8 *b = malloc(1u << 20); if (!b) return;
    for (u64 at = BDATA; at < end; at += 1u << 20) {
        size_t n = end - at < (1u << 20) ? (size_t)(end - at) : 1u << 20; if (!pread_(v->bx->h, at, b, n)) continue;
        for (size_t p = 0; p + 40 < n; p += 4096) if (!memcmp(b + p, "BLCITREC", 8)) {
            u32 len; memcpy(&len, b + p + 8, 4); if (len < 40 || len > 65536 || len > end - at - p) continue;
            u8 *r = malloc(len); wchar_t nm[NAME_CAP], u[NAME_CAP]; Item x; if (!r) continue;
            if (pread_(v->bx->h, at + p, r, len)) {
                memmove(r + 8, r + 12, len - 12);
                if (open_box(v, "BLCITREC", r, len - 4)) {
                    Take t = { r + 20, r + len - 20, 0 }; int ok = get_item(&t, &x, nm, end) && x.rec.off == at + p, i = ok ? find_fid(v, x.fid) : -1;
                    if (ok && (find(v, x.id) >= 0 || (i >= 0 && hist_has(v->it[i].hist, v->it[i].nh, x.id)))) ok = 0;                  /* already known */
                    if (ok && i >= 0 && !hist_has(x.hist, x.nh, v->it[i].id)) { memcpy(x.fid, x.id, 16); i = -1; }                   /* the marked half of a merge */
                    if (ok) { File *f = box_file(v, &x); ok = f && check_file(f, x.sha); file_free(f); }
                    if (ok) { if (i >= 0) { lstrcpynW(nm, v->it[i].name, NAME_CAP); drop_item(v, i); } unique_name(v, nm, NULL, u); x.name = u; if (!add_item(v, &x)) item_clear(&x); } else item_clear(&x);
                }
                wipe(r, len);
            }
            free(r);
        }
    }
    free(b);
}

/* ---------- opening and creating ---------- */
#define BTRY 2048                     /* the count of wrong passwords, in the unused second half of each header page */
static void box_tries(HANDLE f, Tries *t) { Tries z; memset(t, 0, sizeof *t); for (int i = 0; i < 2; i++) if (pread_(f, (u64)i * BHEAD + BTRY, &z, sizeof z) && tries_ok(&z) && z.seq > t->seq) *t = z; }
static int box_tries_put(Box *b, Tries *t) { if (!tries_seal(t)) return 0; for (int i = 0; i < 2; i++) if (!box_write(b, (u64)i * BHEAD + BTRY, t, sizeof *t) || !box_flush(b)) return 0; return 1; }
#pragma pack(push, 1)
typedef struct { char magic[8]; u32 version, zero; u64 seq; char label[160]; VHead v; u8 sha[32]; } BHeader;
#pragma pack(pop)
static int head_sum(const BHeader *h, u8 o[32]) { Sha s; return sha_begin(&s) && sha_add(&s, h, offsetof(BHeader, sha)) && sha_end(&s, o); }
static int box_head_save(Vault *v) {                                     /* both copies, one after the other, so one is always whole */
    u8 page[BTRY] = {0}; BHeader *h = (BHeader *)page;                   /* the count of wrong passwords, after it, stays */
    _Static_assert(sizeof(BHeader) <= BTRY && sizeof(Tries) <= BHEAD - BTRY, "header page"); memcpy(h->magic, "BLCITBOX", 8); h->version = 1; h->seq = v->hseq + 1; h->v = v->head;
    WideCharToMultiByte(CP_UTF8, 0, v->label, -1, h->label, sizeof h->label, NULL, NULL);
    int bad = (int)(h->seq & 1); if (!head_sum(h, h->sha)) return 0;
    for (int i = 0; i < 2; i++) if (!box_write(v->bx, (u64)((bad + i) & 1) * BHEAD, page, sizeof page) || !box_flush(v->bx)) return 0;
    v->hseq++; return 1;
}
static int box_head_load(HANDLE f, BHeader *o) {                         /* how many copies are whole and up to date; 0 = none */
    BHeader h; u8 s[32]; int got = 0;
    for (int i = 0; i < 2; i++) if (pread_(f, (u64)i * BHEAD, &h, sizeof h) && !memcmp(h.magic, "BLCITBOX", 8) && head_sum(&h, s) && !memcmp(s, h.sha, 32) && (!got || h.seq >= o->seq)) { got = got && h.seq == o->seq ? 2 : 1; *o = h; } else if (got == 1 && i == 1) break;
    return got;
}
static int box_handle(Vault *v, const wchar_t *path, DWORD how, int ro) {
    Box *b = calloc(1, sizeof *b); wchar_t root[PATHS], fs[32] = L""; if (!b) return 0;
    InitializeCriticalSection(&b->cs); b->refs = 1; b->end = BDATA; b->limit = ~0ull >> 1; v->bx = b; v->ro = ro;
    lstrcpynW(v->dir, path, 1000); lstrcpynW(v->room, path, 1000); wchar_t *c = wcsrchr(v->room, '\\'); if (c) *c = 0;
    if (GetVolumePathNameW(path, root, PATHS) && GetVolumeInformationW(root, NULL, 0, NULL, NULL, NULL, fs, 32) && !_wcsnicmp(fs, L"FAT", 3)) b->limit = 0xFFFFFFFFull - 65536;
    if (vault_limit) b->limit = vault_limit;
    /* nobody else may even read it while it is open, so nobody can copy it half-way through a change */
    b->h = CreateFileW(path, ro ? GENERIC_READ : GENERIC_READ | GENERIC_WRITE, ro ? FILE_SHARE_READ : 0, NULL, how, FILE_FLAG_OVERLAPPED | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED, NULL);
    return b->h != INVALID_HANDLE_VALUE;
}
static Vault *box_vault(void) { Vault *v = calloc(1, sizeof *v); if (v) { InitializeCriticalSection(&v->cs); VirtualLock(v, sizeof *v); } return v; }
static int box_free_map(Vault *v, const Listing *old, u64 end) {         /* everything the two lists do not mention is free */
    int n = 2, k = 0; const Item *a[2] = { v->it, old->it }; int cnt[2] = { v->n, old->n }; for (int w = 0; w < 2; w++) for (int i = 0; i < cnt[w]; i++) n += a[w][i].next + 1;
    Ext *e = malloc(n * sizeof *e); if (!e) return 0;
    for (int w = 0; w < 2; w++) for (int i = 0; i < cnt[w]; i++) { for (int j = 0; j < a[w][i].next; j++) e[k++] = a[w][i].ext[j]; e[k++] = a[w][i].rec; }
    e[k++] = v->list; e[k++] = old->at; qsort(e, k, sizeof *e, by_off); u64 at = BDATA; Box *b = v->bx; b->end = UP4K(end); if (b->end < BDATA) b->end = BDATA;
    for (int i = 0; i < k; i++) { if (!e[i].len) continue; if (e[i].off > at) box_free(b, at, e[i].off - at); u64 z = e[i].off + UP4K(e[i].len); if (z > at) at = z; }
    if (b->end > at) box_free(b, at, b->end - at);
    b->end = b->end > at ? at : b->end;
    /* what only the older list mentions becomes free after the next save */
    for (int i = 0; i < old->n; i++) { const Item *x = &old->it[i]; int m = find(v, x->id); if (m >= 0 && v->it[m].rec.off == x->rec.off) continue; for (int j = 0; j < x->next; j++) box_pend(b, x->ext[j], v->seq, 0); box_pend(b, x->rec, v->seq, 1); }
    box_pend(b, old->at, v->seq, 1); free(e); return 1;
}
/* like: open it with the key of this vault instead of a password (for backups and merging). */
static int box_open(const wchar_t *path, const char *pw, const u8 *rec, const Vault *like, int ro, Vault **out) {
    Vault *v = box_vault(); BHeader h; LARGE_INTEGER s; int why = V_IOERR; u8 k[32]; *out = NULL; if (!v) return V_NOMEM;
    if (!box_handle(v, path, OPEN_EXISTING, ro)) { why = GetLastError() == ERROR_SHARING_VIOLATION ? V_INUSE : V_IOERR; v->bx->h = NULL; vault_close(v); return why; }
    int heads = box_head_load(v->bx->h, &h); if (!heads || !GetFileSizeEx(v->bx->h, &s)) { vault_close(v); return V_DAMAGED; }
    if (h.version != 1 || h.v.version != 1) { vault_close(v); return V_NEWER; }
    if (like) { if (memcmp(h.v.vid, like->head.vid, 16)) { vault_close(v); return V_BADKEY; } memcpy(v->mk, like->mk, 32); }
    else {
        Tries t; box_tries(v->bx->h, &t); if (pw && t.count >= TRY_MAX) { vault_close(v); return V_LOCKED; }
        why = unlock_mk(&h.v, pw, rec, v->mk);
        if (pw && why == V_BADKEY) { t.when[t.count++] = now(); if (!box_tries_put(v->bx, &t)) why = V_IOERR; }
        if (why != V_OK) { vault_close(v); return why; }
    }
    v->head = h.v; v->hseq = h.seq; h.label[sizeof h.label - 1] = 0; MultiByteToWideChar(CP_UTF8, 0, h.label, -1, v->label, 64);
    if (!derive(v) || (!like && (!sub_key(v->mk, "BLCIT codes", k) || !unwrap(k, h.v.otpNonce, &h.v, h.v.otpWrap, 20, v->otp)))) { vault_close(v); return V_DAMAGED; }
    wipe(k, 32); Listing l[2]; int got[2]; u64 end = (u64)s.QuadPart; for (int i = 0; i < 2; i++) got[i] = box_root(v, i, end, &l[i]);
    int w = got[0] && (!got[1] || l[0].seq > l[1].seq) ? 0 : 1; Listing none = {0}, *old = &none; u64 top = l[0].seq > l[1].seq ? l[0].seq : l[1].seq;
    if (got[w]) {
        v->it = l[w].it; v->n = l[w].n; v->cap = v->n + 1; v->tb = l[w].tb; v->nt = l[w].nt; v->ct = v->nt + 1; v->seq = l[w].seq; v->list = l[w].at; if (got[w ^ 1]) old = &l[w ^ 1];
        memset(&l[w], 0, sizeof l[w]);
        if (!got[w ^ 1] && top > v->seq) v->repaired = 1;                /* a newer list existed, and is now unreadable */
    } else { v->repaired = 1; v->seq = top + 1; }
    int ok = 1; if (v->repaired && !ro) box_scan(v, end);
    if (!ro) { if (heads < 2) box_head_save(v); ok = box_free_map(v, old, end); if (ok && v->repaired) ok = box_commit(v) && box_commit(v); }
    listing_free(&l[0]); listing_free(&l[1]); if (!ok) { vault_close(v); return V_IOERR; }
    *out = v; return V_OK;
}
static int box_create(const wchar_t *path, const wchar_t *label, const VHead *h, const u8 mk[32], Vault **out) {     /* a new, empty vault file with these keys */
    Vault *v = box_vault(); *out = NULL; if (!v) return V_NOMEM;
    if (!box_handle(v, path, CREATE_NEW, 0)) { v->bx->h = NULL; vault_close(v); return V_IOERR; }
    v->head = *h; memcpy(v->mk, mk, 32); lstrcpynW(v->label, label, 64);
    if (!derive(v) || !box_head_save(v) || !box_commit(v)) { vault_close(v); DeleteFileW(path); return V_IOERR; }
    *out = v; return V_OK;
}
int vault_make(const wchar_t *path, const wchar_t *label, const u8 vid[16], const char *pw, const u8 otp[20], const u8 rec[20], Vault **out) {
    Vault *t = box_vault(); int why = V_NOMEM; *out = NULL; if (!t) return V_NOMEM;
    memcpy(t->head.magic, VMAGIC, 8); t->head.version = 1; t->head.logN = 17; t->head.r = 8; t->head.p = 1; memcpy(t->head.vid, vid, 16);
    if (rnd(t->mk, 32) && derive(t) && set_password(t, pw) && set_otp(t, otp) && set_recovery(t, rec) && (why = box_create(path, label, &t->head, t->mk, out)) == V_OK) memcpy((*out)->otp, otp, 20);
    vault_close(t); return why;
}
int vault_is_file(Vault *v) { return v->bx != NULL; }
const wchar_t *vault_label(Vault *v) { return v->label; }
void vault_code10(const u8 vid[16], wchar_t o[11]) {                     /* no 0, 1, I or O */
    static const char A[] = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ"; u64 x = 0; for (int i = 0; i < 7; i++) x = x << 8 | vid[i];
    for (int i = 0; i < 10; i++) { o[i] = A[x >> 51 & 31]; x <<= 5; } o[10] = 0;
}
void vault_tries(const wchar_t *path, Tries *t) {
    VHead h; memset(t, 0, sizeof *t);
    if (box_is(path)) { HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL); if (f != INVALID_HANDLE_VALUE) { box_tries(f, t); CloseHandle(f); } }
    else if (head_load(path, &h, 0) || head_load(path, &h, 1)) tries_folder(h.vid, t);
}
int vault_tries_clear(Vault *v, Tries *was) {
    if (v->bx) box_tries(v->bx->h, was); else tries_folder(v->head.vid, was);
    if (!was->count) return 1;
    Tries t; memset(&t, 0, sizeof t); t.seq = was->seq; return v->bx ? box_tries_put(v->bx, &t) : tries_folder_put(v->head.vid, &t);
}
void vault_code_of(Vault *v, wchar_t o[11]) { vault_code10(v->head.vid, o); }
int vault_peek(const wchar_t *path, wchar_t label[64], wchar_t code[11]) {
    HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, NULL, OPEN_EXISTING, 0, NULL); BHeader h; if (f == INVALID_HANDLE_VALUE) return 0;
    int ok = box_head_load(f, &h); CloseHandle(f); if (!ok) return 0;
    h.label[sizeof h.label - 1] = 0; MultiByteToWideChar(CP_UTF8, 0, h.label, -1, label, 64); vault_code10(h.v.vid, code); return 1;
}

/* ---------- adding and deleting ---------- */
static Wr *box_wr(Vault *v) {
    Wr *w = calloc(1, sizeof *w); if (!w) return NULL;
    w->v = v; if (!rnd(w->x.id, 16) || !rnd(w->x.key, 32) || !sha_begin(&w->s)) { free(w); return NULL; }
    if (!(w->f = box_newfile(v, w->x.key, 0))) { wr_drop(w); return NULL; } return w;
}
static void box_undo(File *f) { if (f && f->bx) { box_trim(f); for (int i = 0; i < f->next; i++) box_give(f->bx, f->ext[i]); f->next = 0; } }
static int box_finish(File *f) { u32 left = (u32)(f->size - f->sealed * CH); if (left && !seal_tail(f, left)) return 0; f->sealed = (f->size + CH - 1) / CH; box_trim(f); return 1; }
static int box_wr_done(Wr *w, const wchar_t *name, u64 modified, const u8 *replace, int save, u8 id[16]) {
    File *f = w->f; Vault *v = w->v; wchar_t u[NAME_CAP]; Item x = w->x; DWORD dn = 32; int ok = !w->bad && sha_end(&w->s, x.sha) && box_finish(f) && check_file(f, x.sha);
    x.size = f->size; x.added = x.ntime = x.alive = now(); x.modified = modified ? modified : x.added; memcpy(x.fid, x.id, 16); if (!GetComputerNameW(x.dev, &dn)) x.dev[0] = 0;
    EnterCriticalSection(&v->cs); int old = replace ? find(v, replace) : -1; Item was; memset(&was, 0, sizeof was);
    if (old >= 0) { Item *o = &v->it[old]; x.added = o->added; x.ntime = o->ntime; memcpy(x.fid, o->fid, 16); hist_add(&x.hist, &x.nh, o->hist, o->nh, 8); hist_add(&x.hist, &x.nh, o->id, 1, 16); lstrcpynW(u, o->name, NAME_CAP); }
    else unique_name(v, name, NULL, u);
    x.name = u; x.next = f->next; x.ext = malloc((f->next + 1) * sizeof(Ext)); ok = ok && x.ext; if (ok && f->next) memcpy(x.ext, f->ext, f->next * sizeof(Ext));
    if (ok && (ok = box_record(v, &x, 0))) {
        ok = add_item(v, &x);
        if (!ok) box_give(v->bx, x.rec);
        else {
            if (old >= 0) { was = v->it[old]; v->it[old] = v->it[--v->n]; }                          /* set aside until the save has worked */
            if (save && !box_commit(v)) {                                /* put everything back as it was */
                int m = find(v, x.id); free(v->it[m].name); v->it[m] = v->it[--v->n]; if (old >= 0) { v->it[v->n++] = was; was.name = NULL; was.ext = NULL; was.hist = NULL; }
                box_pend(v->bx, x.rec, v->seq + 1, 1); for (int i = 0; i < x.next; i++) box_pend(v->bx, x.ext[i], v->seq + 1, 0);
                f->next = 0; ok = 0;                                     /* the failed root may point here, so it is not free yet */
            } else { f->next = 0; if (old >= 0) { u64 q = v->seq; if (save) v->seq--; pend_item(v, &was); v->seq = q; } }
        }
    } else if (x.rec.len) box_give(v->bx, x.rec);
    LeaveCriticalSection(&v->cs);
    free(was.name); free(was.ext); free(was.hist); if (!ok) { free(x.ext); free(x.hist); box_undo(f); }
    if (ok && id) memcpy(id, x.id, 16);
    wipe(&x, sizeof x); wr_drop(w); return ok;
}
static int box_delete(Vault *v, const u8 (*ids)[16], int n, int force) {
    Item *was = calloc((size_t)n + 1, sizeof *was); int nw = 0, ok = 1; if (!was) return 0; EnterCriticalSection(&v->cs);
    for (int k = 0; k < n; k++) { int i = find(v, ids[k]); if (i < 0) continue; Item *x = &v->it[i]; tomb_put(v, x->fid, x->id, now(), x->hist, x->nh); was[nw++] = *x; v->it[i] = v->it[--v->n]; }     /* set aside until the save has worked */
    if (nw) {
        u64 q = v->seq; ok = box_commit(v);
        if (ok || force) { u64 s = v->seq; v->seq = q; for (int k = 0; k < nw; k++) { pend_item(v, &was[k]); item_free(&was[k]); } v->seq = s; if (ok) box_tidy2(v); }
        else for (int k = 0; k < nw; k++) { int t = find_tomb(v, was[k].fid); if (t >= 0) tomb_drop(v, t); v->it[v->n++] = was[k]; }     /* not saved: they are still in the vault */
    }
    LeaveCriticalSection(&v->cs); wipe(was, (size_t)nw * sizeof *was); free(was); return ok;
}

/* ---------- copying between vaults that share a key ---------- */
/* Moves the sealed pieces as they are, but opens each one to check it. o gets everything of x, with its new place. o->name is not set. */
static int box_copy(Vault *to, Vault *from, const Item *x, int low, Item *o, Prog *pr) {
    static const wchar_t *HURT = L"A file in the vault is damaged and could not be copied."; File *a = NULL, *f = box_newfile(to, x->key, low); u8 *raw = malloc(READ_AHEAD * CT), *pl = malloc(CH), non[12], got[32]; Sha s; int ok = 0, shaOn = 0;
    if (from->bx) a = box_file(from, x); else a = vault_file(from, x->id);
    memset(o, 0, sizeof *o); if (f && a && raw && pl && sha_begin(&s)) ok = shaOn = 1; else fail(pr, a ? L"Out of memory." : HURT);
    u64 n = (x->size + CH - 1) / CH;
    for (u64 c = 0; ok && c < n;) {
        u64 run, at = piece_at(a, c, &run), k = n - c < READ_AHEAD ? n - c : READ_AHEAD; if (k > run) k = run;
        size_t len = 0; for (u64 i = 0; i < k; i++) len += c + i + 1 == n ? (size_t)(x->size - (n - 1) * CH) + 16 : CT;
        if (pr->cancel) { ok = 0; break; }
        if (!k || !pread_(a->h, at, raw, len)) { ok = fail(pr, HURT); break; }
        if (!low && !disk_room(to->room, len)) { ok = fail(pr, L"There is not enough free disk space."); break; }
        for (u64 i = 0; ok && i < k; i++) {
            u32 m = c + i + 1 == n ? (u32)(x->size - (n - 1) * CH) : CH; u64 r2, dst; nonce_of(c + i, non);
            if (!gcm_open(&f->g, non, NULL, 0, raw + i * CT, m, pl, raw + i * CT + m) || !sha_add(&s, pl, m)) ok = fail(pr, HURT);
            else if (!box_grow(f, m + 16)) { ok = 0; if (!low) fail(pr, to->bx->limit < (1ull << 33) ? L"This drive cannot hold files over 4 GB. Use a drive with exFAT or NTFS." : L"Out of memory."); }
            else { dst = piece_at(f, c + i, &r2); if (!r2 || !box_write(to->bx, dst, raw + i * CT, m + 16)) ok = fail(pr, L"Writing failed. The drive may be full or disconnected."); f->sealed++; f->size += m; }
        }
        c += k; InterlockedExchangeAdd64(&pr->done, len);
    }
    if (shaOn && (!sha_end(&s, got) || memcmp(got, x->sha, 32)) && ok) ok = fail(pr, HURT);
    if (ok) { box_trim(f); if (!check_file(f, x->sha)) ok = fail(pr, L"A copied file did not match the original."); }
    if (ok) {
        *o = *x; o->name = NULL; o->hist = NULL; o->nh = 0; o->ext = malloc((f->next + 1) * sizeof(Ext)); o->next = f->next; hist_add(&o->hist, &o->nh, x->hist, x->nh, 8); if (o->ext && f->next) memcpy(o->ext, f->ext, f->next * sizeof(Ext));
        Item t = *o; t.name = x->name; ok = o->ext && box_record(to, &t, low); o->rec = t.rec;
        if (!ok) { if (t.rec.len) box_give(to->bx, t.rec); free(o->ext); free(o->hist); memset(o, 0, sizeof *o); if (!low) fail(pr, L"Writing failed. The drive may be full."); }
    }
    if (!ok) box_undo(f);
    if (pl) wipe(pl, CH);
    free(pl); free(raw); file_free(a); file_free(f); return ok;
}
static int item_dup(const Item *x, Item *o) {
    *o = *x; o->name = _wcsdup(x->name); o->hist = malloc(x->nh * 8 + 1); o->ext = malloc((x->next + 1) * sizeof(Ext)); if (o->hist && x->nh) memcpy(o->hist, x->hist, x->nh * 8);
    if (o->ext && x->next) memcpy(o->ext, x->ext, x->next * sizeof(Ext)); return o->name && o->hist && o->ext;
}
static Item *snapshot(Vault *v, int *n) {                                /* a full copy of the list, for work that must not hold the lock */
    EnterCriticalSection(&v->cs); int k = v->n, ok = 1; Item *a = calloc(k + 1, sizeof *a); for (int i = 0; a && i < k; i++) ok &= item_dup(&v->it[i], &a[i]);
    LeaveCriticalSection(&v->cs); *n = k; if (a && !ok) { for (int i = 0; i < k; i++) { free(a[i].name); item_clear(&a[i]); } free(a); a = NULL; } return a;
}
static void snap_free(Item *a, int n) { for (int i = 0; a && i < n; i++) { free(a[i].name); item_clear(&a[i]); } free(a); }

/* Makes the vault file at path hold exactly what v holds, copying only what it does not have yet. Used for the backup and for "Save a copy". */
static int box_sync(Vault *v, const wchar_t *path, Prog *pr, int *copied) {
    Vault *d; int r, n, ok = 1, fresh = 0; *copied = 0; Item *a; u64 since = 0;
    if (!lstrcmpiW(path, v->dir)) return fail(pr, L"The copy must be a different file from the vault itself.");
    if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES) { wchar_t dir[PATHS]; lstrcpynW(dir, path, PATHS); wchar_t *c = wcsrchr(dir, '\\'); if (c) { *c = 0; if (c - dir > 2) make_dirs(dir); } r = box_create(path, v->label, &v->head, v->mk, &d); fresh = 1; }
    else if (!box_is(path)) return fail(pr, L"Another file with that name is already there.");
    else r = box_open(path, NULL, NULL, v, 0, &d);
    if (r == V_BADKEY) return fail(pr, L"There is already a different vault with that name there.");
    if (r == V_INUSE) return fail(pr, L"The copy is open in another program or window.");
    if (r != V_OK) return fail(pr, fresh ? L"The copy could not be created there. The drive may be full, disconnected or read-only." : L"The copy that is already there is damaged. Move it away, then try again.");
    EnterCriticalSection(&v->cs);                                        /* never write over changes that this vault has not seen */
    for (int i = 0; ok && i < d->n; i++) {
        Item *x = &d->it[i]; int m = find_fid(v, x->fid), t = find_tomb(v, x->fid);
        if (m >= 0) ok = !memcmp(v->it[m].id, x->id, 16) || hist_has(v->it[m].hist, v->it[m].nh, x->id);
        else ok = t >= 0 && (!memcmp(v->tb[t].id, x->id, 16) || hist_has(v->tb[t].hist, v->tb[t].nh, x->id));
    }
    LeaveCriticalSection(&v->cs);
    if (!ok) { vault_close(d); return fail(pr, L"The copy that is already there has changes this vault does not have. Use \"Merge another copy\" first, so nothing is lost."); }
    if (!(a = snapshot(v, &n))) { vault_close(d); return fail(pr, L"Out of memory."); }
    u64 all = 1; for (int i = 0; i < n; i++) if (find(d, a[i].id) < 0) all += a[i].size; InterlockedExchange64(&pr->done, 0); InterlockedExchange64(&pr->total, all);
    for (int i = 0; ok && i < n; i++) {
        int m = find(d, a[i].id); if (pr->cancel) { ok = 0; break; }
        if (m < 0) {
            Item o; EnterCriticalSection(&v->cs); int here = find(v, a[i].id); if (here >= 0) { InterlockedIncrement(&v->bx->reading); } LeaveCriticalSection(&v->cs);
            if (here < 0) continue;                                      /* deleted or edited meanwhile; the copy keeps the version it has, and the next run picks that up */
            ok = box_copy(d, v, &a[i], 0, &o, pr); InterlockedDecrement(&v->bx->reading); if (!ok) break;
            int k = find_fid(d, o.fid); if (k >= 0) { pend_item(d, &d->it[k]); drop_item(d, k); }
            o.name = a[i].name; if (!add_item(d, &o)) { give_item(d, &o); item_clear(&o); ok = fail(pr, L"Out of memory."); break; }
            ++*copied; if ((since += o.size) > (1ull << 30)) { since = 0; ok = box_commit(d); }            /* so a stopped copy can carry on later */
        } else { memcpy(d->it[m].fid, a[i].fid, 16); wchar_t *c = _wcsdup(a[i].name); if (c) { free(d->it[m].name); d->it[m].name = c; } d->it[m].ntime = a[i].ntime; d->it[m].alive = a[i].alive; hist_add(&d->it[m].hist, &d->it[m].nh, a[i].hist, a[i].nh, 8); }
    }
    if (ok) {
        for (int i = d->n; i-- > 0;) { int k; for (k = 0; k < n && memcmp(a[k].id, d->it[i].id, 16) && memcmp(a[k].fid, d->it[i].fid, 16); k++) {} if (k == n) { pend_item(d, &d->it[i]); drop_item(d, i); } }
        EnterCriticalSection(&v->cs); for (int i = 0; i < v->nt; i++) if (find_fid(d, v->tb[i].fid) < 0) tomb_put(d, v->tb[i].fid, v->tb[i].id, v->tb[i].when, v->tb[i].hist, v->tb[i].nh);
        for (int i = d->nt; i-- > 0;) if (find_tomb(v, d->tb[i].fid) < 0) tomb_drop(d, i);
        int same = !memcmp(&d->head, &v->head, sizeof v->head) && !lstrcmpW(d->label, v->label); d->head = v->head; lstrcpynW(d->label, v->label, 64); LeaveCriticalSection(&v->cs);
        ok = (same || box_head_save(d)) && box_tidy(d); if (!ok) fail(pr, L"Writing the copy failed. The drive may be full or disconnected.");
    } else if (*copied) box_commit(d);
    snap_free(a, n); vault_close(d); if (!ok && fresh && !*copied) DeleteFileW(path);
    return ok;
}
int vault_convert(Vault *old, const wchar_t *path, const wchar_t *label, Prog *pr, int *files, int *missing) {
    Vault *d; int n; Item *a; *files = *missing = 0; if (old->bx) return fail(pr, L"This vault is already a single file.");
    if (box_create(path, label, &old->head, old->mk, &d) != V_OK) return fail(pr, L"The new file could not be created there. Choose another place or name.");
    if (!(a = snapshot(old, &n))) { vault_close(d); DeleteFileW(path); return fail(pr, L"Out of memory."); }
    u64 all = 1; int ok = 1; for (int i = 0; i < n; i++) all += a[i].size; InterlockedExchange64(&pr->total, all);
    for (int i = 0; ok && i < n; i++) {
        Item o; if (a[i].missing) { ++*missing; continue; }
        memcpy(a[i].fid, a[i].id, 16); a[i].ntime = a[i].alive = a[i].added;
        if (!(ok = box_copy(d, old, &a[i], 0, &o, pr))) break;
        o.name = a[i].name; if (!add_item(d, &o)) { item_clear(&o); ok = fail(pr, L"Out of memory."); } else ++*files;
    }
    if (ok && !(ok = box_commit(d) && box_commit(d))) fail(pr, L"Writing failed. The disk may be full.");
    vault_close(d);
    if (ok) {                                                            /* open the finished file again and read every byte of it */
        ok = box_open(path, NULL, NULL, old, 1, &d) == V_OK && d->n == *files;
        for (int i = 0; ok && i < n; i++) { if (a[i].missing) continue; int m = find(d, a[i].id); File *f = m < 0 ? NULL : box_file(d, &d->it[m]); ok = f && d->it[m].size == a[i].size && !lstrcmpW(d->it[m].name, a[i].name) && !memcmp(d->it[m].sha, a[i].sha, 32) && check_file(f, a[i].sha); file_free(f); if (pr->cancel) ok = 0; }
        if (d) vault_close(d);
        if (!ok && !pr->cancel) fail(pr, L"The finished file did not match the old vault, so it was deleted. Your old vault has not been changed.");
    }
    snap_free(a, n); if (!ok) DeleteFileW(path); return ok;
}

/* ---------- merging two copies of the same vault ---------- */
static void mark_name(const wchar_t *name, const wchar_t *dev, wchar_t *o) {  /* "a.txt" becomes "a (from PHONE).txt" */
    const wchar_t *s = wcsrchr(name, '/'), *d = wcsrchr(name, '.'); if (d && d <= (s ? s + 1 : name)) d = NULL; int l = d ? (int)(d - name) : lstrlenW(name); if (l > NAME_CAP - 100) l = NAME_CAP - 100;
    swprintf(o, NAME_CAP, L"%.*ls (from %ls)%.20ls", l, name, dev[0] ? dev : L"another device", d ? d : L"");
}
static int later(const Item *a, const Item *b) { return a->modified != b->modified ? a->modified > b->modified : memcmp(a->id, b->id, 16) > 0; }     /* both devices must choose the same one */
static int merge_add(Vault *v, Vault *o, const Item *t, const u8 fid[16], const wchar_t *name, Prog *pr) {
    Item x = *t, n; wchar_t u[NAME_CAP]; memcpy(x.fid, fid, 16); if (!box_copy(v, o, &x, 0, &n, pr)) return 0;
    unique_name(v, name, NULL, u); n.name = u; if (add_item(v, &n)) return 1;
    give_item(v, &n); item_clear(&n); return fail(pr, L"Out of memory.");
}
int vault_merge(Vault *v, const wchar_t *path, int apply, int alsoDelete, Merge *m, Prog *pr) {
    Vault *o; memset(m, 0, sizeof *m); if (!v->bx) return fail(pr, L"Only single-file vaults can be merged.");
    if (!lstrcmpiW(path, v->dir)) return fail(pr, L"That is the vault that is open now. Pick the other copy.");
    if (!box_is(path)) return fail(pr, L"That file is not a BLCIT vault.");
    int r = box_open(path, NULL, NULL, v, 1, &o), ok = 1;
    if (r != V_OK) return fail(pr, r == V_BADKEY ? L"That is a different vault, not a copy of this one. Different vaults are never mixed." : r == V_INUSE ? L"That copy is open in another program or window." : L"That copy is damaged and could not be read.");
    if (o->repaired) { vault_close(o); return fail(pr, L"That copy is damaged. Open it by itself once, so BLCIT can repair it, then try again."); }
    EnterCriticalSection(&v->cs); u64 all = 1; if (apply) { for (int i = 0; i < o->n; i++) if (find(v, o->it[i].id) < 0) all += o->it[i].size; InterlockedExchange64(&pr->total, all); }
    int mine = v->n;                                                     /* first, what the other copy deleted */
    for (int i = mine; ok && i-- > 0;) {
        Item *x = &v->it[i]; int t = find_tomb(o, x->fid); if (t < 0 || find_fid(o, x->fid) >= 0) continue; Tomb *q = &o->tb[t];
        if (x->alive > q->when || (memcmp(q->id, x->id, 16) && !hist_has(q->hist, q->nh, x->id))) continue;          /* brought back or edited here since */
        m->delThere++; if (!apply) continue;
        if (alsoDelete) { tomb_put(v, q->fid, q->id, q->when, q->hist, q->nh); pend_item(v, x); drop_item(v, i); } else x->alive = now();
    }
    for (int i = 0; ok && i < o->n; i++) {
        Item *t = &o->it[i]; int k = find_fid(v, t->fid), g = find_tomb(v, t->fid); u8 f2[32]; Sha s; if (pr->cancel) { ok = 0; break; }
        if (k < 0) {
            if (g >= 0 && t->alive <= v->tb[g].when && (!memcmp(v->tb[g].id, t->id, 16) || hist_has(v->tb[g].hist, v->tb[g].nh, t->id))) { m->delHere++; continue; }
            m->added++; if (apply && (ok = merge_add(v, o, t, t->fid, t->name, pr)) && g >= 0) tomb_drop(v, find_tomb(v, t->fid)); continue;
        }
        Item *x = &v->it[k]; int same = !memcmp(x->id, t->id, 16), newer = !same && hist_has(t->hist, t->nh, x->id), older = !same && !newer && hist_has(x->hist, x->nh, t->id), named = t->ntime > x->ntime && lstrcmpW(t->name, x->name);
        if (apply && t->alive > x->alive) x->alive = t->alive;
        if (same || older) {
            m->renamed += named; if (!apply) continue;
            hist_add(&x->hist, &x->nh, t->hist, t->nh, 8);
        } else if (newer) {
            m->updated++; if (!apply) continue;
            Item n; if (!(ok = box_copy(v, o, t, 0, &n, pr))) break;
            x = &v->it[k]; n.name = x->name; n.ntime = x->ntime; n.alive = n.alive > x->alive ? n.alive : x->alive; hist_add(&n.hist, &n.nh, x->hist, x->nh, 8); pend_item(v, x); free(x->ext); free(x->hist); *x = n;
        } else {                                                         /* edited on both: the later one keeps the name, the other gets a mark */
            Item *lose = later(t, x) ? x : t; wchar_t nm[NAME_CAP], u[NAME_CAP]; int won = lose == x;
            ok = sha_begin(&s) && sha_add(&s, t->fid, 16) && sha_add(&s, lose->id, 16) && sha_end(&s, f2); if (!ok) break;
            m->both++; if (!apply) continue;
            mark_name(x->name, lose->dev, nm);
            if (won) {                                                   /* ours becomes the marked one, theirs takes its place */
                Item n; if (!(ok = box_copy(v, o, t, 0, &n, pr))) break;
                x = &v->it[k]; n.name = x->name; n.ntime = x->ntime; n.alive = now(); hist_add(&n.hist, &n.nh, x->hist, x->nh, 8); hist_add(&n.hist, &n.nh, x->id, 1, 16);
                Item l = *x; l.name = NULL; memcpy(l.fid, f2, 16); l.ntime = now(); l.alive = now(); *x = n; unique_name(v, nm, NULL, u); l.name = u; if (find_fid(v, f2) < 0) { if (!add_item(v, &l)) ok = fail(pr, L"Out of memory."); } else { pend_item(v, &l); item_clear(&l); }
            } else {
                hist_add(&x->hist, &x->nh, t->hist, t->nh, 8); hist_add(&x->hist, &x->nh, t->id, 1, 16); x->alive = now();
                if (find_fid(v, f2) < 0) ok = merge_add(v, o, t, f2, nm, pr);
            }
            continue;
        }
        x = &v->it[k = find_fid(v, t->fid)];
        if (named) { wchar_t u[NAME_CAP]; unique_name(v, t->name, x->id, u); wchar_t *c = _wcsdup(u); if (c) { free(x->name); x->name = c; x->ntime = t->ntime; } }
    }
    if (apply && ok) for (int i = 0; i < o->nt; i++) if (find_fid(v, o->tb[i].fid) < 0) tomb_put(v, o->tb[i].fid, o->tb[i].id, o->tb[i].when, o->tb[i].hist, o->tb[i].nh);
    if (apply) { if (!(box_commit(v) && box_commit(v))) ok = fail(pr, L"The vault's list could not be saved. The disk may be full."); }        /* also after a stop: what was merged so far is complete */
    LeaveCriticalSection(&v->cs); vault_close(o); return ok;
}

/* ---------- giving free space back ---------- */
u64 vault_slack(Vault *v) { u64 n = 0; if (!v->bx) return 0; EnterCriticalSection(&v->bx->cs); for (int i = 0; i < v->bx->nfr; i++) n += v->bx->fr[i].len; LeaveCriticalSection(&v->bx->cs); return n; }
int vault_shrink(Vault *v, Prog *pr) {                                   /* moves files from the end into the gaps, one group at a time */
    if (!v->bx) return 1; EnterCriticalSection(&v->cs); int ok = box_commit(v) && box_commit(v); u64 start = v->bx->end; InterlockedExchange64(&pr->total, vault_slack(v) + 1);
    for (;;) {
        u64 moved = 0; int any = 0, full = 0;
        for (int g = 0; ok && !full && g < 64 && moved < (256ull << 20) && !pr->cancel; g++) {
            int k = -1; u64 far_ = 0; for (int i = 0; i < v->n; i++) { Item *x = &v->it[i]; u64 e = x->rec.off + x->rec.len; for (int j = 0; j < x->next; j++) if (x->ext[j].off + x->ext[j].len > e) e = x->ext[j].off + x->ext[j].len; if (e > far_) { far_ = e; k = i; } }
            if (k < 0) break;
            Item n, *x = &v->it[k]; u64 low = 0; EnterCriticalSection(&v->bx->cs); for (int i = 0; i < v->bx->nfr; i++) if (v->bx->fr[i].off < far_) low += v->bx->fr[i].len; LeaveCriticalSection(&v->bx->cs);
            if (low < x->size + x->size / 64 + (1u << 17)) { full = 1; break; }
            Prog q = {0}; if (!box_copy(v, v, x, 1, &n, &q)) { full = 1; if (q.failed) ok = fail(pr, q.err); break; }
            x = &v->it[k]; n.name = x->name; u64 to = n.rec.off; for (int j = 0; j < n.next; j++) if (n.ext[j].off + n.ext[j].len > to) to = n.ext[j].off + n.ext[j].len;
            if (to >= far_) { n.name = NULL; give_item(v, &n); item_clear(&n); full = 1; break; }
            pend_item(v, x); free(x->ext); free(x->hist); *x = n; moved += n.size + 1; any = 1;
        }
        if (ok) ok = box_commit(v) && box_commit(v);
        InterlockedExchange64(&pr->done, start > v->bx->end ? start - v->bx->end : 0); if (!ok || !any || pr->cancel) break;
    }
    LeaveCriticalSection(&v->cs); return ok;
}
