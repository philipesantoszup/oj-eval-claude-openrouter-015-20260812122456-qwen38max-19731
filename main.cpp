// Problem 015 - File Storage (ACMOJ 2545)
//
// Key-value database stored in a single file, organized as a B+ tree.
//   composite key = (index[<=64 bytes, zero padded], value[u32])  -- unique
//   find(idx) streams all values for idx in ascending order via the leaf chain
//
// The file persists across process invocations: if it exists it is reused,
// otherwise it is created (the judge cleans files between independent cases).
//
// Layout (4096-byte blocks):
//   block 0        : header { magic u32, root u32, nblocks u32 }
//   leaf block     : [next u32][cnt u16][type=1 u8][pad u8] + cnt records
//   internal block : [pad u32][cnt u16][type=2 u8][pad u8]
//                    + children u32[MAX_IKEY+1] + keys Rec[MAX_IKEY]
//   record (68 B)  : idx[64] + value u32
//
// Only O(tree height) blocks are held in memory (small write-through block
// cache + a few static buffers), keeping RSS far below the 5 MiB limit.
// Deletes do not merge nodes: total blocks stay bounded by #inserts/30.

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

static const int BLOCK = 4096;
static const int IDXLEN = 64;
static const int MAX_LEAF = 60;            // 8 + 60*68 = 4088 <= 4096
static const int MAX_IKEY = 56;            // 8 + 57*4 + 56*68 = 4044 <= 4096
static const int REC_OFF = 8;              // leaf records offset
static const int CH_OFF = 8;               // internal children offset
static const int KEY_OFF = 8 + 4 * (MAX_IKEY + 1); // internal keys offset
static const int NCACHE = 256;             // direct-mapped block cache
static const char DB_FILE[] = "fst.db";
static const u32 MAGIC = 0x31424446u;      // 'FDB1'

struct Rec {
    u8 idx[IDXLEN];
    u32 val;
};
static_assert(sizeof(Rec) == 68, "Rec must be 68 bytes");

static int g_fd = -1;
static u32 g_root = 0;
static u32 g_nblocks = 0;

// write-through direct-mapped block cache
static u32 g_cid[NCACHE];
static u8 g_cvalid[NCACHE];
static u8 g_cdata[NCACHE][BLOCK];

static u8 g_desc[BLOCK] __attribute__((aligned(16)));      // descent/leaf buffer
static u8 g_scratch[BLOCK] __attribute__((aligned(16)));   // node rework buffer
static u8 g_scratch2[BLOCK] __attribute__((aligned(16)));  // right-block buffer
static Rec g_tmp[MAX_LEAF + 1];    // 61 records for leaf split
static Rec g_tkeys[MAX_IKEY + 1];  // 57 keys for internal split
static u32 g_tch[MAX_IKEY + 2];    // 58 children for internal split

static u32 g_pid[8];   // block ids of internal nodes on descent path
static int g_pslot[8]; // child slot taken at each of them
static int g_plen = 0;

// fast batched output
static char g_obuf[1 << 16];
static int g_olen = 0;
static void out_flush() {
    if (g_olen) { fwrite(g_obuf, 1, g_olen, stdout); g_olen = 0; }
}
static inline void out_char(char c) {
    if (g_olen >= (int)sizeof(g_obuf) - 1) out_flush();
    g_obuf[g_olen++] = c;
}
static inline void out_u32(u32 v) {
    char t[10];
    int n = 0;
    do { t[n++] = (char)('0' + v % 10); v /= 10; } while (v);
    while (n) out_char(t[--n]);
}
static inline void out_str(const char* s) {
    while (*s) out_char(*s++);
}

static inline u32 rd32(const u8* p) { u32 v; memcpy(&v, p, 4); return v; }
static inline u16 rd16(const u8* p) { u16 v; memcpy(&v, p, 2); return v; }
static inline void wr32(u8* p, u32 v) { memcpy(p, &v, 4); }
static inline void wr16(u8* p, u16 v) { memcpy(p, &v, 2); }

static void blk_read(u32 id, u8* buf) {
    int s = (int)(id % NCACHE);
    if (g_cvalid[s] && g_cid[s] == id) { memcpy(buf, g_cdata[s], BLOCK); return; }
    if (pread(g_fd, buf, BLOCK, (off_t)id * BLOCK) != BLOCK) {
        fprintf(stderr, "read error\n"); exit(1);
    }
    memcpy(g_cdata[s], buf, BLOCK); g_cid[s] = id; g_cvalid[s] = 1;
}

static void blk_write(u32 id, const u8* buf) {
    if (pwrite(g_fd, buf, BLOCK, (off_t)id * BLOCK) != BLOCK) {
        fprintf(stderr, "write error\n"); exit(1);
    }
    int s = (int)(id % NCACHE);
    memcpy(g_cdata[s], buf, BLOCK); g_cid[s] = id; g_cvalid[s] = 1;
}

// compare record key with (k, v): <0 / 0 / >0
static int rec_cmp(const Rec* r, const u8* k, u32 v) {
    int c = memcmp(r->idx, k, IDXLEN);
    if (c != 0) return c;
    if (r->val < v) return -1;
    if (r->val > v) return 1;
    return 0;
}

// first position in leaf with record >= (k, v)
static int leaf_lb(const u8* b, const u8* k, u32 v) {
    int lo = 0, hi = rd16(b + 4);
    const Rec* rs = (const Rec*)(b + REC_OFF);
    while (lo < hi) {
        int m = (lo + hi) >> 1;
        if (rec_cmp(&rs[m], k, v) < 0) lo = m + 1; else hi = m;
    }
    return lo;
}

// Descend from the root towards (k, v). On return the leaf block content is
// in g_desc; internal path recorded in g_pid/g_pslot. Returns leaf block id.
static u32 descend(const u8* k, u32 v) {
    g_plen = 0;
    u32 cur = g_root;
    blk_read(cur, g_desc);
    while (g_desc[6] == 2) {
        int cnt = rd16(g_desc + 4);
        const Rec* keys = (const Rec*)(g_desc + KEY_OFF);
        int lo = 0, hi = cnt;
        while (lo < hi) { // pos = #keys <= (k,v)
            int m = (lo + hi) >> 1;
            if (rec_cmp(&keys[m], k, v) <= 0) lo = m + 1; else hi = m;
        }
        g_pid[g_plen] = cur;
        g_pslot[g_plen] = lo;
        g_plen++;
        cur = rd32(g_desc + CH_OFF + 4 * lo);
        blk_read(cur, g_desc);
    }
    return cur;
}

static void flush_header() {
    u8 b[BLOCK];
    memset(b, 0, BLOCK);
    wr32(b, MAGIC);
    wr32(b + 4, g_root);
    wr32(b + 8, g_nblocks);
    blk_write(0, b);
}

static void open_db() {
    g_fd = open(DB_FILE, O_RDWR | O_CREAT, 0644);
    if (g_fd < 0) { fprintf(stderr, "cannot open db\n"); exit(1); }
    u8 b[BLOCK];
    bool ok = false;
    if (pread(g_fd, b, BLOCK, 0) == BLOCK && rd32(b) == MAGIC) {
        g_root = rd32(b + 4);
        g_nblocks = rd32(b + 8);
        if (g_root >= 1 && g_nblocks > g_root) ok = true;
    }
    if (!ok) {
        memset(b, 0, BLOCK); // empty leaf: next=0, cnt=0
        b[6] = 1;
        g_root = 1;
        g_nblocks = 2;
        blk_write(1, b);
        flush_header();
    }
}

// After a child split, insert separator key `sep` with new right child
// `rchild` into the parent chain (recorded in g_pid/g_pslot).
// leftblk is the block id of the split leaf (the old root when g_plen == 0).
static void finish_split(const Rec* sep0, u32 rchild, u32 leftblk) {
    Rec sep = *sep0;
    for (int lvl = g_plen - 1; lvl >= 0; lvl--) {
        u32 nid = g_pid[lvl];
        blk_read(nid, g_scratch);
        int cnt = rd16(g_scratch + 4);
        int pos = g_pslot[lvl]; // key goes to pos, child to pos+1
        Rec* keys = (Rec*)(g_scratch + KEY_OFF);
        u32* ch = (u32*)(g_scratch + CH_OFF);
        if (cnt < MAX_IKEY) {
            memmove(keys + pos + 1, keys + pos, sizeof(Rec) * (cnt - pos));
            memmove(ch + pos + 2, ch + pos + 1, 4 * (cnt - pos));
            keys[pos] = sep;
            ch[pos + 1] = rchild;
            wr16(g_scratch + 4, (u16)(cnt + 1));
            blk_write(nid, g_scratch);
            return;
        }
        // internal node full: split 57 keys / 58 children -> 28 + up + 28
        for (int i = 0; i < pos; i++) { g_tkeys[i] = keys[i]; g_tch[i] = ch[i]; }
        g_tch[pos] = ch[pos];
        g_tkeys[pos] = sep;
        g_tch[pos + 1] = rchild;
        for (int i = pos; i < cnt; i++) { g_tkeys[i + 1] = keys[i]; g_tch[i + 2] = ch[i + 1]; }
        const int M = MAX_IKEY / 2; // 28
        Rec up = g_tkeys[M];
        wr16(g_scratch + 4, (u16)M);
        memcpy(keys, g_tkeys, M * sizeof(Rec));
        memcpy(ch, g_tch, (M + 1) * sizeof(u32));
        blk_write(nid, g_scratch);
        u32 rnid = g_nblocks++;
        memset(g_scratch2, 0, BLOCK);
        g_scratch2[6] = 2;
        wr16(g_scratch2 + 4, (u16)(MAX_IKEY - M)); // 28
        memcpy(g_scratch2 + KEY_OFF, g_tkeys + M + 1, (MAX_IKEY - M) * sizeof(Rec));
        memcpy(g_scratch2 + CH_OFF, g_tch + M + 1, (MAX_IKEY - M + 1) * sizeof(u32));
        blk_write(rnid, g_scratch2);
        sep = up;
        rchild = rnid;
    }
    // the root itself split: grow a new root
    u32 nr = g_nblocks++;
    memset(g_scratch2, 0, BLOCK);
    g_scratch2[6] = 2;
    wr16(g_scratch2 + 4, 1);
    wr32(g_scratch2 + CH_OFF, g_plen > 0 ? g_pid[0] : leftblk);
    wr32(g_scratch2 + CH_OFF + 4, rchild);
    memcpy(g_scratch2 + KEY_OFF, &sep, sizeof(Rec));
    blk_write(nr, g_scratch2);
    g_root = nr;
}

static void do_insert(const u8* k, u32 v) {
    u32 cur = descend(k, v);
    int cnt = rd16(g_desc + 4);
    Rec* rs = (Rec*)(g_desc + REC_OFF);
    int pos = leaf_lb(g_desc, k, v);
    if (pos < cnt && rec_cmp(&rs[pos], k, v) == 0) return; // already present
    if (cnt < MAX_LEAF) {
        memmove(rs + pos + 1, rs + pos, sizeof(Rec) * (cnt - pos));
        memcpy(rs[pos].idx, k, IDXLEN);
        rs[pos].val = v;
        wr16(g_desc + 4, (u16)(cnt + 1));
        blk_write(cur, g_desc);
        return;
    }
    // leaf full: split 61 records -> 30 left, 31 right
    for (int i = 0; i < pos; i++) g_tmp[i] = rs[i];
    memcpy(g_tmp[pos].idx, k, IDXLEN);
    g_tmp[pos].val = v;
    for (int i = pos; i < cnt; i++) g_tmp[i + 1] = rs[i];
    const int L = MAX_LEAF / 2; // 30
    u32 rid = g_nblocks++;
    memset(g_scratch2, 0, BLOCK);
    g_scratch2[6] = 1;
    wr16(g_scratch2 + 4, (u16)(MAX_LEAF + 1 - L)); // 31
    wr32(g_scratch2 + 0, rd32(g_desc + 0));        // right.next = old left.next
    memcpy(g_scratch2 + REC_OFF, g_tmp + L, (MAX_LEAF + 1 - L) * sizeof(Rec));
    blk_write(rid, g_scratch2);
    wr16(g_desc + 4, (u16)L);
    wr32(g_desc + 0, rid);                          // left.next = right
    memcpy(g_desc + REC_OFF, g_tmp, L * sizeof(Rec));
    blk_write(cur, g_desc);
    finish_split(&g_tmp[L], rid, cur);              // separator = first right record
    flush_header();
}

static void do_delete(const u8* k, u32 v) {
    u32 cur = descend(k, v);
    int cnt = rd16(g_desc + 4);
    Rec* rs = (Rec*)(g_desc + REC_OFF);
    int pos = leaf_lb(g_desc, k, v);
    if (pos < cnt && rec_cmp(&rs[pos], k, v) == 0) {
        memmove(rs + pos, rs + pos + 1, sizeof(Rec) * (cnt - pos - 1));
        wr16(g_desc + 4, (u16)(cnt - 1));
        blk_write(cur, g_desc);
    }
}

static void do_find(const u8* k) {
    u32 cur = descend(k, 0);
    bool any = false;
    bool stop = false;
    int pos = leaf_lb(g_desc, k, 0);
    while (!stop) {
        int cnt = rd16(g_desc + 4);
        Rec* rs = (Rec*)(g_desc + REC_OFF);
        for (int i = pos; i < cnt; i++) {
            if (memcmp(rs[i].idx, k, IDXLEN) != 0) { stop = true; break; }
            if (any) out_char(' ');
            out_u32(rs[i].val);
            any = true;
        }
        if (stop) break;
        cur = rd32(g_desc); // next leaf
        if (cur == 0) break;
        blk_read(cur, g_desc);
        pos = 0;
    }
    if (!any) out_str("null");
    out_char('\n');
}

int main() {
    open_db();
    int n;
    if (scanf("%d", &n) != 1) return 0;
    char cmd[16], idx[70];
    static u8 k64[IDXLEN];
    unsigned v;
    for (int i = 0; i < n; i++) {
        if (scanf("%15s", cmd) != 1) break;
        if (cmd[0] == 'i') {
            if (scanf("%64s %u", idx, &v) != 2) break;
            memset(k64, 0, IDXLEN);
            memcpy(k64, idx, strlen(idx));
            do_insert(k64, v);
        } else if (cmd[0] == 'd') {
            if (scanf("%64s %u", idx, &v) != 2) break;
            memset(k64, 0, IDXLEN);
            memcpy(k64, idx, strlen(idx));
            do_delete(k64, v);
        } else {
            if (scanf("%64s", idx) != 1) break;
            memset(k64, 0, IDXLEN);
            memcpy(k64, idx, strlen(idx));
            do_find(k64);
        }
    }
    out_flush();
    fflush(stdout);
    return 0;
}
