/*
 * test_chanStrBlbAcFLSO - n processes' Channels in one, over agreementChain's
 * stand-in (acfake), each "process" its own Channel, seat and threads.
 *
 * usage: test_chanStrBlbAcFLSO mode max knobs seconds seat... [@ms:event:seat...]
 *  mode   g global, h hybrid; gs, hs: and what a seat sees of its Channel is
 *         now and then old when it acts on it
 *  max    every ring's
 *  knobs  acfake.h's, t= and m= always; 3t + 1 seats at least
 *  seat   putters,items,putUs,getters,getUs[,t][,sMS][,z][,qN][,o][,b][,d]
 *         : items each putter
 *         puts, the mean microseconds between, t: a Get gives up after a while
 *         and is made again, s: its Puts start then, z: it lies, its every
 *         message made up (give it no threads), q: each getter ends after N,
 *         its process going on, o: its threads wait in chanOne, for another
 *         Channel too, which now and then takes them away, b: one more of its
 *         threads waits in chanAll, for a Get and for another Channel that never
 *         can, d: each Put waits first for a Get there to wait
 *  event  cut, heal, out, in, kill (its loop ends, its threads go on), shut
 *         (its Channel), long (a Put there past the longest item, which shuts it)
 * usage: test_chanStrBlbAcFLSO hand
 *  one process of four, t of one, and no chain: it is handed positions, each
 *  a state that the arms reach only by chance, or not at all
 * usage: test_chanStrBlbAcFLSO lies seed count
 *  the same process, count times over, and the other three say anything at all:
 *  after every position its lists and its counts of them must agree.  Nothing
 *  is asked of the items, as three liars are more than t.  It says most built
 *  with -fsanitize=address
 *
 * Checked, whatever the arm:
 *  - every item gotten once, its octets as they were put
 *  - a putter's items in the order it put them: global, by their places
 *  - the common ring within what correct processes can put there, and in order
 *  - the replicated state the same at every seat after every position
 *  - global: every Get, in the order they run in the Stores, takes a later
 *    place than the one before, but for items that were in doubt
 *  - a seat goes round without waiting only to launch: not while it cannot
 *  - where more than t are shut the chain ends at every seat left, its Gets
 *    refused only then, and every Put that was taken gotten.  Where no more
 *    than t are, it does not
 *  - the end comes: every item put is gotten, but its own of a killed seat,
 *    and of the others' no more than it could have had: none, where it was
 *    killed before the first Put.  A liar left alive may
 *    take items and say nothing, so then the arm runs its time out
 */
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/time.h>
#include <sys/resource.h>
#include <sys/select.h>
#include "rmd128.h"
#include "sha256.h"
#include "acfake.h"
#include <pthread.h>
#include "chan.h"

/* what the seat sees of its Channel may be past by the time it acts on it: make it so */
static int Slow;

static chanOs_t
look(long w, chan_t *c, void **v, chanOp_t o)
{
  chanOs_t s;

  s = chanOp(w, c, v, o);
  if (Slow && w < 0 && !arc4random_uniform(4))
    usleep(arc4random_uniform(4) ? 100 : 3000);
  return (s);
}

#define chanOp look
#include "../Str/chanStrBlbAcFLSO.c"
#undef chanOp

#define MAXN 13
#define MAXP 16
#define MAXPOS 2000000

static void *rmd128Alloc(void) { return (malloc(rmd128tsize())); }
static void *sha256Alloc(void) { return (malloc(sha256tsize())); }
static const struct acHash Rmd128 = {
  "rmd128", rmd128Alloc, rmd128tsize, (void (*)(void *))rmd128init
, (void (*)(void *, const unsigned char *, unsigned int))rmd128update
, (void (*)(void *, unsigned char *))rmd128final, rmd128ktsize
, (void (*)(void *, const unsigned char *, unsigned int))rmd128kinit
, (void (*)(const void *, const unsigned char *, unsigned int, unsigned char *))rmd128khmac, rmd128hkdf, RMD128_SZ, 4 };
static const struct acHash Sha256 = {
  "sha256", sha256Alloc, sha256tsize, (void (*)(void *))sha256init
, (void (*)(void *, const unsigned char *, unsigned int))sha256update
, (void (*)(void *, unsigned char *))sha256final, sha256ktsize
, (void (*)(void *, const unsigned char *, unsigned int))sha256kinit
, (void (*)(const void *, const unsigned char *, unsigned int, unsigned char *))sha256khmac, sha256hkdf, SHA256_SZ, 5 };

struct seat {
  struct ctx *x;
  chan_t *c;
  struct ac *a;
  pthread_t l;
  unsigned long nap;
  unsigned long got;
  unsigned long kicks;
  unsigned long works;
  int news;                                 /* a position or a message since */
  int fd[2];
  int i;
  int np, items, pus, ng, gus, to, st, z, q;
  int kill;
  int dead;                                 /* its loop ended: 1 before the first Put, 2 after */
  int over;                                 /* the chain is done: 1 the Store says, 2 acWork too */
  int out;                                  /* outside the position that ended it */
  unsigned long end;                        /* the last place given by then, and one */
  int lz;                                   /* it lies, or did */
  int shut;
  int o;
  int b;
  int d;
  chan_t *y;                                /* the other Channel */
  int gone;                                 /* getters refused */
};

static struct seat S[MAXN];
static int N;
static int Glob;
static int Stop;
static chanSi_t Ri;
static pthread_mutex_t M = PTHREAD_MUTEX_INITIALIZER;
static unsigned long *Place[MAXN][MAXP];    /* by item: its place, global */
static unsigned char *Seen[MAXN][MAXP];     /* by item: 1 put, 2 gotten */
static unsigned long Want;
static const char *Why = "";                /* the last wrong */
#define WRONG(W) (++Bad, Why = (W))
static int Sh, T;                           /* Channels shut, and t */
static unsigned long Put, Got, Last, Late, Doubt, Bad, Dig, NonGet;
static unsigned long *Digest;               /* by position */
static unsigned long Lat[4096];             /* by 100 us */
static void (*Chain)(void *, const struct acChain *);
static void (*Message)(void *, const struct acMessage *);

static double
now(void)
{
  struct timespec t;

  clock_gettime(CLOCK_MONOTONIC, &t);
  return (t.tv_sec * 1e6 + t.tv_nsec / 1e3);
}

/* a seat's clock, which wraps */
static unsigned long
clk(void)
{
  struct timespec t;

  clock_gettime(CLOCK_MONOTONIC, &t);
  return (t.tv_sec * 1000000UL + t.tv_nsec / 1000);
}

/* the Store as it is, and the place of what it gives */
static chanSs_t
si(void *v, chanSo_t o, chanSw_t w, void **p)
{
  struct ctx *c = v;
  unsigned long q = 0;
  chanSs_t s;

  if (Glob && o == chanSoGet && p != &c->mv) {
    pthread_mutex_lock(&c->m);
    q = c->cu ? c->cu->q : 0;               /* past the end, its own */
    pthread_mutex_unlock(&c->m);
  }
  s = Ri(v, o, w, p);
  if (q) {
    chanBlb_t *b = *p;
    unsigned int k;

    pthread_mutex_lock(&M);
    if (b->l >= 16 && !(b->b[0] & 0x80) && b->b[0] < N && !S[b->b[0]].lz && b->b[1] < S[b->b[0]].np) {
      unsigned long *l = Place[b->b[0]][b->b[1]];

      memcpy(&k, b->b + 2, 4);
      l[k] = q;
      if ((k && l[k - 1] > q) || (l[k + 1] && l[k + 1] < q))
        WRONG("a putter's items out of order");
    }
    if (q < Last)
      ++Late;
    else
      Last = q;
    pthread_mutex_unlock(&M);
  }
  return (s);
}

static chanSs_t
sa(void *(*a)(void *, unsigned long), void (*f)(void *), void (*u)(void *)
 ,void (*w)(void *), void *x, chanSd_t *d, chanSi_t *i, void **v, va_list l)
{
  chanSs_t s;

  s = chanStrBlbAcFLSOa(a, f, u, w, x, d, i, v, l);
  Ri = *i;
  *i = si;
  return (s);
}

static void
kick(void *v)
{
  struct seat *s = v;

  ++s->kicks;
  if (write(s->fd[1], "", 1) < 0 && errno != EAGAIN)
    abort();
}

static void
rnds(void *v, unsigned char *b, unsigned int l)
{
  arc4random_buf(b, l);
  (void)v;
}

static int
snd(void *v, unsigned char d, const unsigned char *b, unsigned int l)
{
  (void)v; (void)d; (void)b; (void)l;
  return (1);
}

static void
same(struct ctx *c)
{
  struct itm *i;
  unsigned long h;
  unsigned int j;

  pthread_mutex_lock(&c->m);
#define H(V) (h = (h ^ (unsigned long)(V)) * 16777619UL)
  if (c->ap != S[c->me].nap) {
    S[c->me].nap = c->ap;
    h = 2166136261UL;
    for (i = c->q; i; i = i->n)
      H(i->q);
    for (i = c->bk; i; i = i->n)
      H(i->q);
    H(c->nd); H(c->ed); H(c->bn); H(c->qn); H(c->cs); H(c->qs); H(c->th); H(c->tn); H(c->tb); H(c->tw); H(c->wn);
    for (j = 0; j < c->wn; ++j)
      H(c->wq[j]);
    for (j = 0; j < c->n; ++j) {
      H(c->e[j].dt); H(c->e[j].db); H(c->e[j].w); H(c->e[j].c); H(c->e[j].bl); H(c->e[j].ll); H(c->e[j].q); H(c->e[j].in); H(c->e[j].p); H(c->e[j].x); H(c->e[j].o); H(c->e[j].z); H(c->e[j].gv);
      for (i = c->e[j].d; i; i = i->n)
        H(i->q);
    }
    pthread_mutex_lock(&M);
    for (i = c->q; i && i->n; i = i->n)
      if (i->q >= i->n->q)
        WRONG("the common ring out of order");
    for (j = 0; j < c->n; ++j)
      if (c->e[j].c > (S[j].lz ? c->n + 4 : c->n + 1) * (c->mx + 1))
        WRONG("one has too many in common");
    if (c->ed && !S[c->me].end) {
      S[c->me].end = c->qs + 1;
      if (!c->e[c->me].in || !c->e[c->me].o)
        S[c->me].out = 1;
      else if (c->rn && !S[c->me].lz)
        WRONG("held at the end");
    } else if (c->ed && S[c->me].end != c->qs + 1)
      WRONG("landed past the end");
    for (j = 0; j < c->n; ++j)
      if (c->e[j].b && c->e[j].bs > c->ml)
        WRONG("let grow");
    if (c->ap < MAXPOS) {
      if (!Digest[c->ap]) {
        Digest[c->ap] = h;
        for (j = 0; j < c->n; ++j)
          if (c->e[j].dt)
            ++Doubt;
      } else if (Digest[c->ap] != h)
        ++Dig;
    }
    pthread_mutex_unlock(&M);
  }
  pthread_mutex_unlock(&c->m);
}

static void tchain(void *v, const struct acChain *h) { Chain(v, h); same(v); S[((struct ctx *)v)->me].news = 1; }
static void tmessage(void *v, const struct acMessage *h) { Message(v, h); same(v); S[((struct ctx *)v)->me].news = 1; }

static int Lie;
static unsigned long Forged;

/* a message no Store would make, in the place of the one it made */
static unsigned int
lie(void *v, unsigned char *mb, unsigned int mm)
{
  struct ctx *c = v;
  unsigned int i, k, l;

  if (!mb)
    return (1);
  pthread_mutex_lock(&c->m);
  while (c->rn) {                           /* what it was given, it keeps */
    free(c->r[c->rh]);
    if (++c->rh == c->rm)
      c->rh = 0;
    --c->rn;
  }
  if ((l = c->fl))
    goto exit;
  if (mm > c->mm)
    mm = c->mm;
  arc4random_buf(c->fb, mm);
  if (!arc4random_uniform(16)) {            /* short, or no items' octets at all */
    l = 1 + arc4random_uniform(HDR + 4);
    goto exit;
  }
  if (arc4random_uniform(8)) {              /* its turn, the one before, the one after */
    k = c->tn + arc4random_uniform(3) - 1;
    if (c->th == c->me)
      k = c->tn;
    for (i = 0; i < 4; ++i)
      c->fb[1 + i] = k >> 8 * (3 - i);
  }
  if (arc4random_uniform(4))                /* taken, and wants, near what could be */
    for (k = arc4random_uniform(c->mx + 3), i = 0; i < 4; ++i)
      c->fb[5 + i] = k >> 8 * (3 - i);
  if (arc4random_uniform(4))
    for (k = arc4random_uniform(c->mx + 3), i = 0; i < 4; ++i)
      c->fb[9 + i] = k >> 8 * (3 - i);
  for (l = HDR; l + 4 < mm && arc4random_uniform(4); ) {
    k = arc4random_uniform(4) ? arc4random_uniform(60) : 0;
    if (k > mm - l - 4)
      k = mm - l - 4;
    c->fb[l] = c->fb[l + 1] = c->fb[l + 2] = 0;
    c->fb[l + 3] = k;
    if (!arc4random_uniform(4000))
      c->fb[l] = 0xff;                      /* an item that never ends */
    for (l += 4; k; --k)
      c->fb[l++] |= 0x80;                   /* no seat's */
  }
exit:
  c->fl = l;
  memcpy(mb, c->fb, l);
  pthread_mutex_unlock(&c->m);
  return (l);
}

static void *
loop(void *v)
{
  struct seat *s = v;
  struct timeval tv;
  fd_set f;
  char b[64];
  long w;
  unsigned int r;
  int z;

  /* the stand-in polls: were the Store called after its every acWork, a kick
   * not made would never show */
  s->news = 1;
  for (;;) {
    pthread_mutex_lock(&M);
    r = Stop || s->kill;
    z = s->z;
    pthread_mutex_unlock(&M);
    if (r)
      break;
    w = acWork(s->a, clk());
    r = 0;
    if (z)
      s->news = 1;
    if (s->news && (s->news = 0, (r = chanStrBlbAcFLSOdo(s->x)) & chanStrBlbAcFLSOstop)) {
      fprintf(stderr, "seat %d stopped\n", s->i);
      exit(1);
    }
    if (z && !arc4random_uniform(8))
      acAvailable(s->a);
    if (r & chanStrBlbAcFLSOend || w == -1) {
      pthread_mutex_lock(&M);
      s->over |= (r & chanStrBlbAcFLSOend ? 1 : 0) | (w == -1 ? 2 : 0);
      pthread_mutex_unlock(&M);
      if (w == -1)
        break;
    }
    if (r & chanStrBlbAcFLSOwork) {
      pthread_mutex_lock(&M);
      ++s->works;
      pthread_mutex_unlock(&M);
      continue;
    }
    if (w < 0 || w > 20000)
      w = 20000;
    tv.tv_sec = 0;
    tv.tv_usec = w;
    FD_ZERO(&f);
    FD_SET(s->fd[0], &f);
    if (select(s->fd[0] + 1, &f, 0, 0, &tv) > 0)
      for (s->news = 1; read(s->fd[0], b, sizeof (b)) == sizeof (b); );
  }
  acFree(s->a);
  pthread_mutex_lock(&M);
  s->dead = Put ? 2 : 1;
  pthread_mutex_unlock(&M);
  for (z = 0; !z; usleep(10000)) {
    pthread_mutex_lock(&M);
    z = Stop;
    pthread_mutex_unlock(&M);
  }
  chanShut(s->c);
  pthread_mutex_lock(&s->x->m);
  s->x->sh = 1;
  pthread_cond_broadcast(&s->x->v);
  pthread_mutex_unlock(&s->x->m);
  chanClose(s->c);
  return (0);
}

static void
think(int us)
{
  if (us)
    usleep(arc4random_uniform(2 * us));
}

struct arg { struct seat *s; int t; };

/* the operation, or, now and then, another Channel's instead of it */
static chanOs_t
both(struct seat *s, long w, chan_t *c, chanBlb_t **b, chanOp_t o)
{
  chanArr_t a[2];
  void *v;
  unsigned int i;

  if (!s->o)
    return (chanOp(w, c, (void **)b, o));
  a[0].c = s->y; a[0].v = &v; a[0].o = chanOpGet;
  a[1].c = c; a[1].v = (void **)b; a[1].o = o;
  while ((i = chanOne(w, 2, a)) == 1 && a[0].s == chanOsGet)
    if (arc4random_uniform(2))
      usleep(arc4random_uniform(2000));     /* and is gone a while */
  return (i ? a[i - 1].s : chanOsNop);
}

static void *
other(void *v)
{
  struct seat *s = v;
  void *b = s;

  for (;;) {
    usleep(arc4random_uniform(1500));
    chanOp(0, s->y, &b, chanOpPut);
  }
  return (0);
}

/* first in line, and holds nobody up */
static void *
never(void *v)
{
  struct seat *s = v;
  chanArr_t a[2];
  void *b[2];

  if (!(a[1].c = chanCreate(0, 0)))
    exit(2);
  a[0].c = s->c; a[0].v = &b[0]; a[0].o = chanOpGet;
  a[1].v = &b[1]; a[1].o = chanOpGet;
  if (chanAll(0, 2, a) != chanAlEvt || a[0].s != chanOsSht) {
    pthread_mutex_lock(&M);
    WRONG("a chanAll that never could");
    pthread_mutex_unlock(&M);
  }
  chanClose(a[1].c);
  chanClose(s->c);
  return (0);
}

static void *
putter(void *v)
{
  struct arg *a = v;
  chan_t *c = a->s->c;
  chanBlb_t *b;
  double t;
  unsigned int i, k, l;

  usleep(a->s->st * 1000);
  for (k = 0; k < (unsigned int)a->s->items; ++k) {
    think(a->s->pus);
    if (a->s->d)
      chanOp(0, c, 0, chanOpPut);
    l = 16 + (arc4random_uniform(8) ? arc4random_uniform(40) : arc4random_uniform(1500));
    b = malloc(chanBlb_tSize(l));
    b->l = l;
    b->b[0] = a->s->i;
    b->b[1] = a->t;
    memcpy(b->b + 2, &k, 4);
    t = now();
    memcpy(b->b + 6, &t, 8);
    for (i = 14; i < l; ++i)
      b->b[i] = i * 7 + k;
    pthread_mutex_lock(&M);
    Seen[a->s->i][a->t][k] = 1;
    ++Put;
    pthread_mutex_unlock(&M);
    if (both(a->s, 0, c, &b, chanOpPut) != chanOsPut) {
      pthread_mutex_lock(&M);
      Seen[a->s->i][a->t][k] = 0;
      --Put;
      Want -= a->s->items - k;
      if (Sh + Lie <= T && !a->s->shut)
        WRONG("refused a Put too soon");
      pthread_mutex_unlock(&M);
      free(b);
      break;
    }
  }
  chanClose(c);
  return (0);
}

static void *
getter(void *v)
{
  struct arg *a = v;
  chan_t *c = a->s->c;
  chanBlb_t *b;
  double t;
  unsigned int i, k;
  int n;
  chanOs_t s;

  for (n = 0; !a->s->q || n < a->s->q; ) {
    s = both(a->s, a->s->to ? 1 + arc4random_uniform(2000000) : 0, c, &b, chanOpGet);
    if (s == chanOsTmo) {
      pthread_mutex_lock(&M);
      ++NonGet;
      pthread_mutex_unlock(&M);
      think(3000);
      continue;
    }
    if (s != chanOsGet) {
      pthread_mutex_lock(&M);
      ++a->s->gone;
      pthread_mutex_unlock(&M);
      break;
    }
    if (Lie && (b->l < 16 || b->b[0] & 0x80)) {
      pthread_mutex_lock(&M);
      ++Forged;
      pthread_mutex_unlock(&M);
      free(b);
      continue;
    }
    ++n;
    memcpy(&k, b->b + 2, 4);
    memcpy(&t, b->b + 6, 8);
    for (i = 14; i < b->l && b->b[i] == (unsigned char)(i * 7 + k); ++i);
    pthread_mutex_lock(&M);
    if (i != b->l || b->b[0] >= N || b->b[1] >= S[b->b[0]].np || k >= (unsigned int)S[b->b[0]].items
     || Seen[b->b[0]][b->b[1]][k] != 1)
      WRONG("gotten twice, or not as put");
    else
      Seen[b->b[0]][b->b[1]][k] = 2;
    ++Got;
    ++a->s->got;
    k = (now() - t) / 100;
    ++Lat[k < 4096 ? k : 4095];
    pthread_mutex_unlock(&M);
    free(b);
    think(a->s->gus);
  }
  chanClose(c);
  return (0);
}

/* by seat, in the next position: 0 left out, 1 a noop, 2 a message */
/* 3 agreed with no message, 4 what it proposed itself */
static struct { int k; unsigned int l; unsigned char b[64]; } U[4];

static void
say(int j, int f, unsigned int turn, unsigned int taken, unsigned int want, int items)
{
  unsigned char *b = U[j].b;

  memset(b, 0, sizeof (U[j].b));
  b[0] = f;
  b[4] = turn;
  b[8] = taken;
  b[12] = want;
  for (U[j].k = 2, U[j].l = HDR; items; --items) {
    b[U[j].l + 3] = 1;
    b[U[j].l + 4] = 'x';
    U[j].l += 5;
  }
}

static int Last1;                           /* the next is the chain's last */
static int Few;                             /* allocations left */
static void *few(void *v, unsigned long l) { return (Few-- > 0 ? realloc(v, l) : 0); }

/* the position, its reports in order, and every seat a noop in the next */
static void
fold(struct ctx *c, struct acCb *cb)
{
  struct acChain h;
  struct acMessage m;
  unsigned char subset[1], kind[4];
  static unsigned int p;
  int j;

  memset(&h, 0, sizeof (h));
  h.position = ++p;
  h.end = Last1;
  h.subset = subset;
  h.kind = kind;
  for (subset[0] = 0, j = 0; j < 4; ++j) {
    kind[j] = U[j].k > 1 ? AC_PAYLOAD : AC_NOOP;
    if (U[j].k)
      subset[0] |= 1 << j;
  }
  if (U[0].k == 2)
    memcpy(c->fb, U[0].b, c->fl = U[0].l);
  cb->chain(c, &h);
  for (j = 1; j < 4; ++j)
    if (U[j].k) {
      memset(&m, 0, sizeof (m));
      m.position = p;
      m.member = j;
      m.kind = kind[j];
      m.verdict = U[j].k == 3 ? AC_INCONSISTENT : AC_PASS;
      if (U[j].k == 2) {
        m.msg = U[j].b;
        m.len = U[j].l;
      }
      cb->message(c, &m);
    }
  for (j = 0; j < 4; ++j)
    U[j].k = 1;
}

/* a Get that waits, and is refused */
static void *
parked(void *h)
{
  void *b;

  if (chanOp(0, h, &b, chanOpGet) == chanOsGet)
    free(b);
  chanClose(h);
  return (0);
}

/* a Channel that says, asked, that a Get is to come */
static void
tocome(void *v)
{
  ((struct ctx *)v)->nc = 0;
}

/* a Put that waits */
static void *
putone(void *h)
{
  chanBlb_t *b;

  b = malloc(chanBlb_tSize(1));
  b->l = 1;
  b->b[0] = 'z';
  if (chanOp(0, h, (void **)&b, chanOpPut) != chanOsPut)
    free(b);
  chanClose(h);
  return (0);
}

/* and one that gives up before it can */
static void *
brief(void *h)
{
  void *b;

  if (chanOp(20000000, h, &b, chanOpGet) == chanOsGet)
    free(b);
  chanClose(h);
  return (0);
}

static unsigned long Rs;                    /* the lies, the same from the same seed */

static unsigned int
rr(unsigned int n)
{
  Rs = (Rs * 1103515245UL + 12345UL) & 0xffffffffUL;
  return ((unsigned int)(Rs >> 16) % n);
}

/* count 0: the cases; else so many Stores among liars */
static int
hand(unsigned long seed, int count)
{
  struct acPar par;
  struct acCb cb;
  struct ctx *c;
  struct ac *a;
  chan_t *h;
  chanBlb_t *b;
  unsigned char g[SHA256_SZ], mb[4096];
  unsigned long q;
  void (*w)(void *);
  pthread_t t;
  struct seat o;
  struct itm *m, *n;
  unsigned long np;                         /* positions */
  unsigned int hd[4];                       /* held, by whose */
  unsigned int k, l;
  int i, j, bad, gl, mx, ne;

  for (bad = ne = 0, np = 0, i = 0; i < (count ? count : 68); ++i) {
    memset(g, i, sizeof (g));
    Rs = seed + i;
    if (count) {
      for (j = 0; j < 8; ++j)
        rr(2);
      gl = rr(2);
      mx = rr(6);
    } else {
      gl = i == 3 || i == 7 || i == 8 || i == 11 || i == 12 || (i > 14 && i < 58 && i & 1);
      mx = i == 52 || i == 56 ? 0 : 4;
    }
    if (!acFakeNew(4, "t=1,m=4096", g, SHA256_SZ, RMD128_SZ)
     || !(h = chanCreate(free, chanStrBlbAcFLSOa, gl ? chanStrBlbAcFLSOglobal : chanStrBlbAcFLSOhybrid, (unsigned int)mx, 64u, kick, &S[0], &c)))
      return (2);
    memset(&cb, 0, sizeof (cb));
    chanStrBlbAcFLSOcb(c, &cb);
    cb.send = snd;
    cb.random = rnds;
    memset(&par, 0, sizeof (par));
    par.commit = par.kdf = &Sha256;
    par.sign = &Rmd128;
    par.bwLimit = 2500000;
    par.abandon = 100;
    par.dgramMax = 508;
    par.n = 4;
    par.t = 1;
    if (!(a = acInit(&par, &cb)) || !chanStrBlbAcFLSOgo(c, h, a))
      return (2);
    for (j = 0; j < 4; ++j)
      U[j].k = 1;
#define IS(X, W) if (!(X)) { ++bad; printf("FAILED hand %d: %s\n", i, W); }
    if (count) {
      for (l = 0; l < 80; ++l) {
        for (j = rr(4); j; --j) {
          b = malloc(chanBlb_tSize(9));
          b->l = 1 + rr(9);
          memset(b->b, 'o', 9);
          if (chanOp(-1, h, (void **)&b, chanOpPut) != chanOsPut)
            free(b);
        }
        for (j = rr(4); j; --j)
          if (chanOp(-1, h, (void **)&b, chanOpGet) == chanOsGet)
            free(b);
        chanStrBlbAcFLSOdo(c);
        if (c->ed) {
          ++ne;
          break;
        }
        if (!rr(4))
          usleep(100);                      /* its threads run */
        for (j = 1; j < 4; ++j) {
          unsigned int turn, took, want, a;

          /* mostly what could be so, or it is refused at once */
          pthread_mutex_lock(&c->m);
          turn = rr(3) ? c->tn : c->e[j].dt;
          took = c->g ? (j == (int)c->th ? c->tb : c->e[j].db) + rr(3) : c->e[j].gv - !rr(4);
          pthread_mutex_unlock(&c->m);
          if (!rr(5))
            took = (unsigned int)Rs;
          want = rr(5);
          if (!rr(9))
            want = (unsigned int)Rs;
          if ((a = rr(10)) < 3) {
            U[j].k = a == 2 ? 3 : (int)a;
            continue;
          }
          say(j, rr(12) ? rr(256) & ~SHUTS : rr(256), 0, 0, 0, a < 8 ? rr(4) : 0);
          for (k = 0; k < 4; ++k) {
            U[j].b[1 + k] = turn >> (24 - 8 * k);
            U[j].b[5 + k] = took >> (24 - 8 * k);
            U[j].b[9 + k] = want >> (24 - 8 * k);
          }
          if (a == 8)                       /* no items, but octets */
            for (k = rr(40); k; --k)
              U[j].b[U[j].l++] = rr(6) ? rr(3) * !rr(3) : rr(256);
          else if (a == 9)                  /* or not all of the header */
            U[j].l = rr(HDR);
        }
        U[0].k = cb.propose(c, mb, sizeof (mb)) ? 4 : 1;
        if (!rr(8))
          U[0].k = 0;
        fold(c, &cb);
        ++np;
        IS(!c->st, "stopped");
        pthread_mutex_lock(&c->m);
        if (!c->ed) {
          memset(hd, 0, sizeof (hd));
          for (k = 0, n = 0, m = c->q; m; n = m, m = m->n, ++k)
            ++hd[m->f];
          IS(k == c->qn && c->qt == (n ? &n->n : &c->q), "the common ring");
          for (k = 0, m = c->bk; m; m = m->n, ++k) {
            ++hd[m->f];
            IS(!m->n || m->q < m->n->q, "what is to go back, out of order");
          }
          IS(k == c->bn, "what is to go back");
          for (k = 0, j = 0; j < 4; ++j) {
            for (m = c->e[j].d; m; m = m->n)
              ++hd[m->f];
            k += c->e[j].q != 0;
          }
          for (j = 0; j < 4; ++j) {
            IS(hd[j] == c->e[j].c, "how many are whose");
            IS(c->e[j].w <= c->mx + 1, "one wants more than it can hold");
            IS(c->e[j].ll < sizeof (c->e[j].lb) || c->e[j].z
             || ((unsigned int)c->e[j].lb[0] << 24 | (unsigned int)c->e[j].lb[1] << 16 | (unsigned int)c->e[j].lb[2] << 8 | c->e[j].lb[3]) <= c->ml, "an item too long begun");
          }
          IS(c->tw <= c->mx + 1, "a turn for more than can be held");
          IS(k == c->wn, "who wants");
          for (k = 0; k < c->wn; ++k)
            for (j = 0; j < (int)k; ++j)
              IS(c->wq[j] != c->wq[k], "one wants twice");
          IS(c->rn <= c->rm && c->cs <= c->mx && c->s <= c->mx, "a size");
        }
        pthread_mutex_unlock(&c->m);
        if (bad) {
          printf("seed %lu position %u\n", seed + i, l);
          return (1);
        }
      }
    } else switch (i) {

    case 0:                                 /* said it held nothing, and was given an item there */
      say(1, SHUTS, 0, 0, 0, 0); say(2, EMPTY | HUNGRY, 0, 0, 1, 0); say(3, SHUTS, 0, 0, 0, 1); fold(c, &cb);
      IS(c->nd && c->e[2].gv == 1, "not given");
      say(0, EMPTY, 0, 0, 0, 0); say(1, EMPTY, 0, 0, 0, 0); say(3, EMPTY, 0, 0, 0, 0); fold(c, &cb);
      IS(!c->ed, "the end over an item given since");
      break;

    case 1:                                 /* the same, said again ahead of the delivery */
      say(1, SHUTS, 0, 0, 0, 0); say(2, HUNGRY, 0, 0, 1, 0); say(3, SHUTS, 0, 0, 0, 1); fold(c, &cb);
      say(0, EMPTY, 0, 0, 0, 0); say(1, EMPTY, 0, 0, 0, 0); say(2, EMPTY, 0, 0, 0, 0); say(3, EMPTY, 0, 0, 0, 0); fold(c, &cb);
      IS(!c->ed, "the end on a word said before the item was given");
      say(2, EMPTY, 0, 1, 0, 0); fold(c, &cb);
      IS(c->ed, "no end once all hold nothing");
      break;

    case 2:                                 /* past the end nothing lands */
      say(0, EMPTY, 0, 0, 0, 0); say(1, SHUTS | EMPTY, 0, 0, 0, 0); say(2, SHUTS | EMPTY | HUNGRY, 0, 0, 2, 0); U[3].k = 0; fold(c, &cb);
      IS(c->ed, "no end without the one left out");
      q = c->qs;
      say(3, 0, 0, 0, 0, 1); fold(c, &cb);
      IS(c->qs == q && !c->qn && !c->e[2].gv, "landed past the end");
      break;

    case 3:                                 /* the turn's items, not taken, gone on without: its own */
      say(0, 0, 0, 0, 3, 0); say(3, 0, 0, 0, 0, 3); fold(c, &cb);
      IS(c->th == 0 && c->qn == 3, "no turn");
      chanStrBlbAcFLSOdo(c);
      IS(chanOp(1000000000, h, (void **)&b, chanOpGet) == chanOsGet, "nothing to get");
      free(b);
      U[0].k = 0; say(1, SHUTS | EMPTY, 0, 0, 0, 0); say(2, SHUTS | EMPTY, 0, 0, 0, 0); say(3, EMPTY, 0, 0, 0, 0); fold(c, &cb);
      IS(c->ed && c->rn == 2, "what it had not taken is lost");
      for (j = 0; j < 2; ++j) {
        chanStrBlbAcFLSOdo(c);
        if (chanOp(1000000000, h, (void **)&b, chanOpGet) == chanOsGet)
          free(b);
        else
          IS(0, "its own Get does not have it");
      }
      chanStrBlbAcFLSOdo(c);
      IS(chanOp(1000000000, h, (void **)&b, chanOpGet) == chanOsSht, "not shut after");
      break;

    case 4:                                 /* no word of holding nothing while a Put can still come */
      chanOpen(h);
      pthread_create(&t, 0, parked, h);     /* so it has something to say */
      pthread_detach(t);
      while (chanOp(-1, h, 0, chanOpPut) != chanOsPut)
        usleep(1000);
      say(1, SHUTS, 0, 0, 0, 0); say(2, SHUTS, 0, 0, 0, 0); fold(c, &cb);
      IS(c->nd && cb.propose(c, mb, sizeof (mb)) && !(mb[0] & EMPTY), "holds nothing, and a Put can come");
      c->fl = 0;
      chanStrBlbAcFLSOdo(c);
      IS(!(c->t & chanSsCanPut), "Puts still taken");
      IS(cb.propose(c, mb, sizeof (mb)) && mb[0] & EMPTY, "does not say it holds nothing");
      break;

    case 5:                                 /* an item in a message that never landed: its own */
      b = malloc(chanBlb_tSize(1));
      b->l = 1;
      b->b[0] = 'x';
      IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut, "no Put");
      say(1, SHUTS | HUNGRY, 0, 0, 1, 0); say(2, SHUTS, 0, 0, 0, 0); fold(c, &cb);
      IS(cb.propose(c, mb, sizeof (mb)) == HDR + 5 && !c->rn, "not proposed");
      U[0].k = 0; say(1, EMPTY, 0, 0, 0, 0); say(2, EMPTY, 0, 0, 0, 0); say(3, EMPTY, 0, 0, 0, 0); fold(c, &cb);
      IS(c->ed && c->rn == 1, "what did not land is lost");
      break;

    case 6:                                 /* the same, and a Put that was coming all along */
      b = malloc(chanBlb_tSize(1));
      b->l = 1;
      b->b[0] = 'x';
      IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut, "no Put");
      say(1, HUNGRY, 0, 0, 1, 0); fold(c, &cb);
      IS(cb.propose(c, mb, sizeof (mb)) == HDR + 5, "not proposed");
      U[0].k = 0; say(1, SHUTS | EMPTY, 0, 0, 0, 0); say(2, SHUTS | EMPTY, 0, 0, 0, 0); say(3, EMPTY, 0, 0, 0, 0); fold(c, &cb);
      b = malloc(chanBlb_tSize(1));
      b->l = 1;
      b->b[0] = 'y';
      IS(c->ed && chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut && c->rn == 2 && c->rn <= c->rm, "past its ring");
      for (j = 0; j < 2; ++j) {
        chanStrBlbAcFLSOdo(c);
        if (chanOp(1000000000, h, (void **)&b, chanOpGet) == chanOsGet) {
          IS(b->b[0] == 'x' + j, "not in order");
          free(b);
        } else
          IS(0, "its own Get does not have it");
      }
      break;

    case 7:                                 /* the end came some other way, in this one's turn */
    case 8:                                 /* and with no memory for it */
      say(0, 0, 0, 0, 3, 0); say(3, 0, 0, 0, 0, 3); fold(c, &cb);
      chanStrBlbAcFLSOdo(c);
      if (i == 8) {
        Few = 4;                            /* the position's and its messages', and no ring's */
        c->a = few;
      }
      Last1 = 1;
      fold(c, &cb);
      Last1 = 0;
      c->a = (void *(*)(void *, unsigned long))realloc;
      IS(i == 7 ? c->ed && c->rn == 3 : c->st && Few == -1, "not ended, or not stopped");
      IS(chanOp(-1, h, (void **)&b, chanOpGet) == chanOsGet && b->l == 1 && b->b[0] == 'x', "a Get of nothing");
      free(b);
      IS(!!(chanStrBlbAcFLSOdo(c) & chanStrBlbAcFLSOstop) == (i == 8), "stopped, or not");
      break;

    case 9:                                 /* one that never said it is gone: another position shows it */
      say(0, SHUTS | EMPTY, 0, 0, 0, 0); say(1, SHUTS | EMPTY, 0, 0, 0, 0); say(2, SHUTS | EMPTY, 0, 0, 0, 0); fold(c, &cb);
      chanStrBlbAcFLSOdo(c);
      IS(!c->ed && cb.propose(c, 0, 0), "nothing would launch the position that ends it");
      U[3].k = 0; fold(c, &cb);
      IS(c->ed, "no end without the one gone");
      break;

    case 10:                                /* a Get that empties the ring at the end: there is that to say */
      c->s = 4;
      for (j = 0; j < 2; ++j) {
        b = malloc(chanBlb_tSize(1));
        b->l = 1;
        IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut, "no Put");
        chanStrBlbAcFLSOdo(c);
      }
      say(1, SHUTS, 0, 0, 0, 0); say(2, SHUTS, 0, 0, 0, 0); fold(c, &cb);
      chanStrBlbAcFLSOdo(c);
      for (j = 0; j < 2; ++j) {
        IS(!c->kd, "kicked early");
        IS(chanOp(-1, h, (void **)&b, chanOpGet) == chanOsGet, "no Get");
        free(b);
      }
      IS(c->kd, "emptied, and no kick");
      break;

    case 11:                                /* what was in doubt goes back to its place, ahead of what came since */
      say(1, 0, 0, 0, 3, 0); say(3, 0, 0, 0, 0, 3); fold(c, &cb);
      IS(c->th == 1 && c->qn == 3, "no turn");
      U[1].k = 0; say(2, 0, 0, 0, 0, 2); fold(c, &cb);
      IS(c->e[1].dt && c->qn == 2, "not in doubt");
      say(1, FINAL, 1, 1, 0, 0); fold(c, &cb);
      IS(!c->e[1].dt && c->qn == 4 && c->q->q == 2 && c->q->n->q == 3 && c->q->n->n->q == 4, "back, but not to their places");
      break;

    case 12:                                /* the common ring is full: a Put here stays, and one of these cannot flood it */
      say(1, 0, 0, 0, 0, 2); say(2, 0, 0, 0, 0, 1); say(0, 0, 0, 0, 0, 1); fold(c, &cb);
      b = malloc(chanBlb_tSize(1));
      b->l = 1;
      IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut, "no Put");
      b = malloc(chanBlb_tSize(1));
      b->l = 1;
      IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsTmo, "a Put past the ring's size");
      free(b);
      IS(c->qn == 4 && !cb.propose(c, 0, 0) && !cb.propose(c, mb, sizeof (mb)), "put to a full ring");
      for (j = 0; j < 6; ++j) {
        say(1, 0, 0, 0, 0, 10); fold(c, &cb);
      }
      IS(c->e[1].c == (4 + 4) * (4 + 1), "no bound on one's items");
      break;

    case 13:                                /* its own ring is FIFO, and one item, wanted, leaves at once */
      c->s = 4;
      for (j = 0; j < 3; ++j) {
        b = malloc(chanBlb_tSize(1));
        b->l = 1;
        b->b[0] = 'a' + j;
        IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut, "no Put");
      }
      for (j = 0; j < 2; ++j) {
        IS(chanOp(-1, h, (void **)&b, chanOpGet) == chanOsGet && b->b[0] == 'a' + j, "not the oldest");
        free(b);
      }
      say(1, HUNGRY, 0, 0, 1, 0); fold(c, &cb);
      IS(cb.propose(c, 0, 0) && cb.propose(c, mb, sizeof (mb)) == HDR + 5 && mb[HDR + 4] == 'c', "waits to fill");
      break;

    case 14:                                /* a member agreed with no message */
      q = c->qs;
      say(1, 0, 0, 0, 0, 2); U[1].k = 3; say(2, 0, 0, 0, 0, 1); fold(c, &cb);
      IS(c->qs == q + 1 && c->e[1].in && !c->mh && !c->ph, "no message, and something of it");
      break;

    case 36:                                /* one asked for comes once its Channel is shut: it goes on to the others */
      chanOpen(h);
      pthread_create(&t, 0, parked, h);
      pthread_detach(t);
      while (chanOp(-1, h, 0, chanOpPut) != chanOsPut)
        usleep(1000);
      IS(cb.propose(c, mb, sizeof (mb)) && mb[12] == 1, "does not ask");
      say(1, 0, 0, 0, 0, 1); U[0].k = 4; fold(c, &cb);
      chanShut(h);
      chanStrBlbAcFLSOdo(c);
      IS(c->rn == 1 && chanOp(-1, h, (void **)&b, chanOpGet) == chanOsSht, "a Get after one was refused");
      IS(cb.propose(c, mb, sizeof (mb)) == HDR + 5 && !c->rn, "kept from the others");
      break;

    case 37:
    case 38:                                /* one too long: shut at once, and what is here goes on */
      c->s = 4;
      for (j = 0; j < 3; ++j) {
        b = malloc(chanBlb_tSize(65));
        b->l = j == 2 ? 65 : 1;
        IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut, "no Put");
      }
      chanStrBlbAcFLSOdo(c);
      IS(c->rn == 2 && chanOp(-1, h, (void **)&b, chanOpGet) == chanOsSht, "a Get after one too long");
      IS(cb.propose(c, mb, sizeof (mb)) == HDR + 5 && c->rn == 1, "kept from the others");
      break;

    case 39:                                /* a turn asked for by a Get that gave up: it may be back, so longer next */
    case 41:                                /* by a chanAll that can not go for another Channel: no longer for that */
      chanOpen(h);
      o.c = h;
      pthread_create(&t, 0, i == 39 ? brief : never, i == 39 ? (void *)h : &o);
      pthread_detach(t);
      while (chanOp(-1, h, 0, chanOpPut) != chanOsPut)
        usleep(1000);
      IS(cb.propose(c, mb, sizeof (mb)) && mb[12] == 1, "does not ask");
      while (i == 39 && chanOp(-1, h, 0, chanOpPut) == chanOsPut)
        usleep(1000);
      U[0].k = 4; say(1, 0, 0, 0, 1, 0); say(3, 0, 0, 0, 0, 2); fold(c, &cb);
      IS(c->th == 0 && c->qn == 2, "no turn");
      chanStrBlbAcFLSOdo(c);
      usleep(20000);                        /* it looks */
      IS(!cb.propose(c, mb, sizeof (mb)) || !(mb[0] & FINAL), "waits for no Get");
      U[0].k = c->fl ? 4 : 1; fold(c, &cb);
      IS(cb.propose(c, mb, sizeof (mb)) && mb[0] & FINAL, "keeps the turn");
      IS(c->ch == (i == 39 ? 2 : 1), "how long it waits next");
      IS(chanOp(-1, h, (void **)&b, chanOpGet) == chanOsTmo, "a Get after the turn");
      break;

    case 42:                                /* no memory once past the end: none is needed */
      b = malloc(chanBlb_tSize(1));
      b->l = 1;
      b->b[0] = 'x';
      IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut, "no Put");
      say(1, SHUTS | HUNGRY, 0, 0, 1, 0); say(2, SHUTS, 0, 0, 0, 0); fold(c, &cb);
      IS(cb.propose(c, mb, sizeof (mb)) == HDR + 5 && !c->rn, "not proposed");
      U[0].k = 0; say(1, EMPTY, 0, 0, 0, 0); say(2, EMPTY, 0, 0, 0, 0); say(3, EMPTY, 0, 0, 0, 0); fold(c, &cb);
      Few = 0;
      c->a = few;
      fold(c, &cb);
      c->a = (void *(*)(void *, unsigned long))realloc;
      IS(!(chanStrBlbAcFLSOdo(c) & chanStrBlbAcFLSOstop), "stopped past the end");
      IS(chanOp(1000000000, h, (void **)&b, chanOpGet) == chanOsGet && b->b[0] == 'x', "its own Get does not have it");
      free(b);
      break;

    case 43:
    case 44:                                /* a Get that comes to an idle seat is heard, and while it waits the seat rests */
      for (j = 0; j < 3; ++j) {
        chanStrBlbAcFLSOdo(c);
        usleep(5000);
      }
      IS(!c->kd, "kicked for nothing");
      chanOpen(h);
      pthread_create(&t, 0, parked, h);
      pthread_detach(t);
      for (j = 0; j < 1000 && (pthread_mutex_lock(&c->m), !c->kd); ++j) {
        pthread_mutex_unlock(&c->m);
        usleep(1000);
      }
      IS(c->kd, "a Get waits, and no kick");
      pthread_mutex_unlock(&c->m);
      chanStrBlbAcFLSOdo(c);
      IS(cb.propose(c, mb, sizeof (mb)) && mb[12] == 1, "does not ask");
      U[0].k = 4; fold(c, &cb);
      q = S[0].kicks;
      for (j = 0; j < 50; ++j) {
        chanStrBlbAcFLSOdo(c);
        usleep(1000);
      }
      IS(S[0].kicks - q < 3, "goes round while a Get waits");
      break;

    case 45:
    case 46:                                /* a shutdown is heard by an idle seat, a Get waiting or not */
      if (i == 46) {
        chanOpen(h);
        pthread_create(&t, 0, parked, h);
        pthread_detach(t);
        while (chanOp(-1, h, 0, chanOpPut) != chanOsPut)
          usleep(1000);
      }
      for (j = 0; j < 3; ++j) {
        chanStrBlbAcFLSOdo(c);
        usleep(5000);
      }
      IS(!c->kd, "kicked for nothing");
      chanShut(h);
      for (j = 0; j < 1000 && (pthread_mutex_lock(&c->m), !c->kd); ++j) {
        pthread_mutex_unlock(&c->m);
        usleep(1000);
      }
      IS(c->kd && c->sh, "shut, and no kick");
      pthread_mutex_unlock(&c->m);
      break;

    case 48:                                /* a Put that waits is heard, though Gets came: the common ring has room */
      for (j = 0; j < 2; ++j) {
        b = malloc(chanBlb_tSize(1));
        b->l = 1;
        IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut, "no Put");
        if (!j && chanOp(-1, h, (void **)&b, chanOpGet) == chanOsGet)
          free(b);
      }
      chanStrBlbAcFLSOdo(c);
      usleep(5000);
      IS(!c->kd && !cb.propose(c, 0, 0), "a reason, and none waits");
      chanOpen(h);
      pthread_create(&t, 0, putone, h);
      pthread_detach(t);
      for (j = 0; j < 1000 && (pthread_mutex_lock(&c->m), !c->kd); ++j) {
        pthread_mutex_unlock(&c->m);
        usleep(1000);
      }
      IS(c->kd, "a Put waits, and no kick");
      pthread_mutex_unlock(&c->m);
      IS(cb.propose(c, 0, 0), "a Put waits, there is room, and no reason");
      q = S[0].kicks;
      for (j = 0; j < 50; ++j) {
        chanStrBlbAcFLSOdo(c);
        usleep(1000);
      }
      IS(S[0].kicks - q < 3, "goes round while a Put waits");
      break;

    case 49:                                /* a turn, one gotten, no other to come and others wait: it closes at once */
      chanOpen(h);
      pthread_create(&t, 0, parked, h);
      pthread_detach(t);
      while (chanOp(-1, h, 0, chanOpPut) != chanOsPut)
        usleep(1000);
      c->gs = 1;
      IS(cb.propose(c, mb, sizeof (mb)) && mb[12] == 2, "does not ask");
      U[0].k = 4; say(1, 0, 0, 0, 1, 0); say(3, 0, 0, 0, 0, 2); fold(c, &cb);
      IS(c->th == 0 && c->qn == 2, "no turn");
      chanStrBlbAcFLSOdo(c);
      for (j = 0; j < 1000 && (pthread_mutex_lock(&c->m), !c->tk); ++j) {
        pthread_mutex_unlock(&c->m);
        usleep(1000);
      }
      IS(c->tk == 1 && c->tw == 2, "none gotten");
      pthread_mutex_unlock(&c->m);
      IS(cb.propose(c, mb, sizeof (mb)) && mb[0] & FINAL, "keeps the turn with none to come");
      break;

    case 51:                                /* the same, and the Channel says one is to come: kept, for as long as it says */
      chanOpen(h);
      pthread_create(&t, 0, parked, h);
      pthread_detach(t);
      while (chanOp(-1, h, 0, chanOpPut) != chanOsPut)
        usleep(1000);
      c->gs = 1;
      IS(cb.propose(c, mb, sizeof (mb)) && mb[12] == 2, "does not ask");
      U[0].k = 4; say(1, 0, 0, 0, 1, 0); say(3, 0, 0, 0, 0, 2); fold(c, &cb);
      chanStrBlbAcFLSOdo(c);
      for (j = 0; j < 1000 && (pthread_mutex_lock(&c->m), !c->tk); ++j) {
        pthread_mutex_unlock(&c->m);
        usleep(1000);
      }
      IS(c->tk == 1 && c->tw == 2, "none gotten");
      pthread_mutex_unlock(&c->m);
      w = c->w;
      c->w = tocome;
      c->x = c;
      IS(!cb.propose(c, mb, sizeof (mb)) || !(mb[0] & FINAL), "closes the turn with one to come");
      c->w = w;
      c->x = h;
      U[0].k = c->fl ? 4 : 1; fold(c, &cb);
      IS(cb.propose(c, mb, sizeof (mb)) && mb[0] & FINAL, "keeps the turn");
      break;

    case 52:                                /* a Get of one from the others leaves one of its own first: it is heard, with a Put that waits */
    case 54:                                /* or another process that wants */
      say(1, 0, 0, 0, i == 54 ? 2 : 0, 0); say(3, 0, 0, 0, 0, 1); U[0].k = 3; say(0, 0, 0, 0, 1, 0); fold(c, &cb);
      IS(c->rn == 1, "not given");
      b = malloc(chanBlb_tSize(1));
      b->l = 1;
      IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut && c->rn == 2, "no Put"); /* the Channel has not asked yet */
      chanStrBlbAcFLSOdo(c);
      if (i == 52) {
        chanOpen(h);
        pthread_create(&t, 0, putone, h);
        pthread_detach(t);
        while (chanOp(-1, h, 0, chanOpGet) != chanOsGet)
          usleep(1000);
      }
      for (j = 0; j < 3; ++j) {
        usleep(5000);
        chanStrBlbAcFLSOdo(c);
      }
      IS(!c->kd && !cb.propose(c, 0, 0), "a reason before the Get");
      IS(chanOp(-1, h, (void **)&b, chanOpGet) == chanOsGet, "no Get");
      free(b);
      IS(c->kd, "one of its own can go, and no kick");
      IS(cb.propose(c, 0, 0), "one of its own can go, and no reason");
      break;

    case 56:                                /* but one from the others, first, goes to none: no position is spent on it */
      for (j = 0; j < 2; ++j) {                  /* two positions, one each */
        say(3, 0, 0, j, 0, 1); say(0, 0, 0, j, 1, 0); fold(c, &cb);
      }
      IS(c->rn == 2, "not given");
      chanStrBlbAcFLSOdo(c);
      chanOpen(h);
      pthread_create(&t, 0, putone, h);
      pthread_detach(t);
      while (chanOp(-1, h, 0, chanOpGet) != chanOsGet)
        usleep(1000);
      IS(chanOp(-1, h, (void **)&b, chanOpGet) == chanOsGet, "no Get");
      free(b);
      IS(c->rn == 1 && !cb.propose(c, 0, 0), "a reason, and none can go");
      break;

    case 57:                                /* gone on without in its turn, and back saying it took more than it was given */
      say(1, 0, 0, 0, 3, 0); say(3, 0, 0, 0, 0, 3); fold(c, &cb);
      IS(c->th == 1 && c->tw == 3 && c->qn == 3, "no turn");
      U[1].k = 0; fold(c, &cb);
      IS(c->e[1].dt == 1 && !c->qn && c->e[3].c == 3, "not in doubt");
      say(1, 0, 1, 200, 0, 0); fold(c, &cb);
      IS(c->e[1].dt == 1 && c->e[1].d && c->e[3].c == 3, "believed");
      say(1, 0, 1, 1, 0, 0); fold(c, &cb);
      IS(c->e[1].dt == 1 && c->e[3].c == 2, "a true count not taken");
      say(1, FINAL, 1, 200, 0, 0); fold(c, &cb);
      IS(!c->e[1].dt && !c->e[1].d && c->qn == 2 && c->e[3].c == 2, "the rest not back");
      IS(c->q && c->q->n && !c->q->n->n && c->q->q < c->q->n->q, "back out of order");
      break;

    case 58: case 59: case 60: case 61: case 62: case 63: case 64: case 65:
      if (i > 58)                           /* its ring begun near its end: what is left when all ends comes in order */
        c->rh = c->rm - (i - 58);
      c->s = 4;
      c->t |= chanSsCanPut;
      chanStrBlbAcFLSOdo(c);
      for (j = 0; j < 4; ++j) {
        b = malloc(chanBlb_tSize(1));
        b->l = 1;
        b->b[0] = 'a' + j;
        if (chanOp(-1, h, (void **)&b, chanOpPut) != chanOsPut) {
          free(b);
          break;
        }
      }
      q = j;
      IS(q > 2, "no room");
      say(1, SHUTS | HUNGRY, 0, 0, 1, 0); say(2, SHUTS, 0, 0, 0, 0); fold(c, &cb);
      IS(cb.propose(c, mb, sizeof (mb)) > HDR && c->rn + 1 == q, "not one proposed");
      U[0].k = 0; say(1, EMPTY, 0, 0, 0, 0); say(2, EMPTY, 0, 0, 0, 0); say(3, EMPTY, 0, 0, 0, 0); fold(c, &cb);
      IS(c->ed && c->rn == q, "one lost at the end");
      chanStrBlbAcFLSOdo(c);
      for (j = 0; j < (int)q; ++j)
        if (chanOp(1000000000, h, (void **)&b, chanOpGet) == chanOsGet) {
          IS(b->b[0] == 'a' + j, "out of order");
          free(b);
        } else
          IS(0, "not gotten");
      break;

    case 66:                                /* shut, and none to Get here: its ring goes to the others, in order */
    case 67:                                /* the same, and the Channel was last told that none can be gotten */
      c->rh = c->rm - 1;
      c->s = 4;
      c->t |= chanSsCanPut;
      chanStrBlbAcFLSOdo(c);
      for (j = 0; j < 3; ++j) {
        b = malloc(chanBlb_tSize(1));
        b->l = 1;
        b->b[0] = 'a' + j;
        IS(chanOp(-1, h, (void **)&b, chanOpPut) == chanOsPut, "no room");
      }
      chanShut(h);
      for (j = 0; j < 1000 && (pthread_mutex_lock(&c->m), !c->sh); ++j) {
        pthread_mutex_unlock(&c->m);
        usleep(1000);
      }
      IS(c->sh, "not shut");
      if (i == 67)
        c->t &= ~chanSsCanGet;
      pthread_mutex_unlock(&c->m);
      say(1, HUNGRY, 0, 0, 4, 0); fold(c, &cb);
      IS(cb.propose(c, mb, sizeof (mb)) == HDR + 15 && !c->rn, "some left");
      IS(mb[HDR + 4] == 'a' && mb[HDR + 9] == 'b' && mb[HDR + 14] == 'c', "out of order");
      break;

    default:                                /* no memory from each allocation on, and then some again */
      Few = (i - 15) / 2;
      c->a = few;
      for (j = 0; j < 2; ++j) {
        b = malloc(chanBlb_tSize(1));
        b->l = 1;
        if (chanOp(-1, h, (void **)&b, chanOpPut) != chanOsPut)
          free(b);
        chanStrBlbAcFLSOdo(c);
      }
      j = cb.propose(c, mb, sizeof (mb));
      IS(!c->st, "stopped, with nothing delivered lost");
      say(1, HUNGRY, 0, 0, 2, 0); say(3, 0, 0, 0, 0, 2);
      if (j)
        U[0].k = 4;
      fold(c, &cb);
      c->a = (void *(*)(void *, unsigned long))realloc;
      chanStrBlbAcFLSOdo(c);
      if (!c->st) {
        U[0].k = cb.propose(c, mb, sizeof (mb)) ? 4 : 1;
        U[1].k = 0; say(2, SHUTS | EMPTY, 0, 0, 0, 0); say(3, SHUTS | EMPTY, 0, 0, 0, 0); fold(c, &cb);
      }
      if (c->st)
        IS(chanStrBlbAcFLSOdo(c) & chanStrBlbAcFLSOstop, "stopped, and does not say so");
      break;
    }
    chanShut(h);
    usleep(20000);                          /* its three threads leave */
    acFree(a);
    chanClose(h);
  }
  if (count)
    printf("ok lies: %lu positions, %d ends\n", np, ne);
  else
    printf("%s hand\n", bad ? "FAILED" : "ok");
  return (bad != 0);
}

int
main(int argc, char **argv)
{
  static struct arg A[MAXN][2 * MAXP];
  struct { double at; char w[8]; int s; } ev[64];
  struct rusage ru;
  struct acPar par;
  struct acCb cb;
  struct acFake *fk;
  pthread_t t;
  double t0, t1;
  unsigned long l, lo;
  int es;
  unsigned char g[SHA256_SZ], psk[AC_PSK];
  char *k;
  int i, j, ne, ms, tf, mx, bad;

  if ((argc == 2 && !strcmp(argv[1], "hand")) || (argc == 4 && !strcmp(argv[1], "lies"))) {
    chanInit((void *(*)(void *, unsigned long))realloc, free);
    if (pipe(S[0].fd))
      return (2);
    fcntl(S[0].fd[1], F_SETFL, O_NONBLOCK);
    alarm(60);
    return (argc == 2 ? hand(0, 0) : (i = atoi(argv[3])) > 0 ? hand(strtoul(argv[2], 0, 0), i) : 2);
  }
  if (argc < 8 || !(k = strstr(argv[3], "t=")) || (tf = atoi(k + 2)) < 0)
    return (2);
  setvbuf(stdout, 0, _IOLBF, 0);
  Glob = argv[1][0] == 'g';
  Slow = argv[1][1] == 's';
  mx = atoi(argv[2]);
  alarm(atoi(argv[4]) + 20);
  Digest = calloc(MAXPOS, sizeof (*Digest));
  for (es = ne = 0, i = 5; i < argc; ++i)
    if (argv[i][0] == '@') {
      if (sscanf(argv[i], "@%d:%7[a-z]:%d", &ms, ev[ne].w, &ev[ne].s) != 3)
        return (2);
      es |= !strcmp(ev[ne].w, "shut") || !strcmp(ev[ne].w, "long");
      ev[ne++].at = ms * 1e3;
    } else {
      S[N].i = N;
      if (sscanf(argv[i], "%d,%d,%d,%d,%d", &S[N].np, &S[N].items, &S[N].pus, &S[N].ng, &S[N].gus) != 5)
        return (2);
      S[N].to = strstr(argv[i], ",t") != 0;
      if ((k = strstr(argv[i], ",s")))
        S[N].st = atoi(k + 2);
      if ((k = strstr(argv[i], ",q")))
        S[N].q = atoi(k + 2);
      if ((S[N].z = strstr(argv[i], ",z") != 0))
        S[N].lz = ++Lie;
      S[N].o = strstr(argv[i], ",o") != 0;
      S[N].b = strstr(argv[i], ",b") != 0;
      S[N].d = strstr(argv[i], ",d") != 0;
      ++N;
    }
  chanInit((void *(*)(void *, unsigned long))realloc, free);
  arc4random_buf(g, sizeof (g));
  if (!(fk = acFakeNew(N, argv[3], g, SHA256_SZ, RMD128_SZ)))
    return (2);
  memset(&par, 0, sizeof (par));
  par.commit = par.kdf = &Sha256;
  par.sign = &Rmd128;
  par.bwLimit = 2500000;
  par.abandon = 100;
  par.dgramMax = 508;
  if ((k = strstr(argv[3], "S=")))
    par.mlsS = atoi(k + 2);
  par.n = N;
  par.t = T = tf;
  for (i = 0; i < N; ++i) {
    Want += S[i].np * S[i].items;
    for (j = 0; j < S[i].np; ++j)
      if (!(Seen[i][j] = calloc(S[i].items + 1, 1)) || !(Place[i][j] = calloc(S[i].items + 2, sizeof (*Place[i][j]))))
        return (2);
    if (pipe(S[i].fd))
      return (2);
    fcntl(S[i].fd[0], F_SETFL, O_NONBLOCK);
    fcntl(S[i].fd[1], F_SETFL, O_NONBLOCK);
    if (!(S[i].c = chanCreate(free, sa, Glob ? chanStrBlbAcFLSOglobal : chanStrBlbAcFLSOhybrid, mx, 2048u, kick, &S[i], &S[i].x)))
      return (2);
    memset(&cb, 0, sizeof (cb));
    chanStrBlbAcFLSOcb(S[i].x, &cb);
    cb.send = snd;
    cb.random = rnds;
    Chain = cb.chain;
    cb.chain = tchain;
    Message = cb.message;
    cb.message = tmessage;
    if (S[i].z)
      cb.propose = lie;
    par.self = i;
    if (!(S[i].a = acInit(&par, &cb)) || !chanStrBlbAcFLSOgo(S[i].x, S[i].c, S[i].a))
      return (2);
  }
  for (i = 0; i < N; ++i)
    for (j = i + 1; j < N; ++j) {
      arc4random_buf(psk, sizeof (psk));
      if (acDeal(S[i].a, j, psk, acPub(S[j].a)) || acDeal(S[j].a, i, psk, acPub(S[i].a)))
        return (2);
    }
  t0 = now();
  for (i = 0; i < N; ++i)
    if (acGo(S[i].a, g, clk()))
      return (2);
  for (i = 0; i < N; ++i) {
    pthread_create(&S[i].l, 0, loop, &S[i]);
    if (S[i].o) {
      if (!(S[i].y = chanCreate(0, 0)))
        return (2);
      pthread_create(&t, 0, other, &S[i]);
      pthread_detach(t);
    }
    if (S[i].b) {
      chanOpen(S[i].c);
      pthread_create(&t, 0, never, &S[i]);
      pthread_detach(t);
      while (chanOp(-1, S[i].c, 0, chanOpPut) != chanOsPut)
        usleep(100);
    }
    for (j = 0; j < S[i].ng + S[i].np; ++j) {
      A[i][j].s = &S[i];
      A[i][j].t = j < S[i].np ? j : j - S[i].np;
      chanOpen(S[i].c);
      pthread_create(&t, 0, j < S[i].np ? putter : getter, &A[i][j]);
      pthread_detach(t);
    }
  }
  for (j = 0, l = 0; ; ) {
    usleep(1000);
    t1 = now() - t0;
    for (i = 0; i < ne; ++i)
      if (ev[i].at && t1 >= ev[i].at) {
        ev[i].at = 0;
        if (!strcmp(ev[i].w, "cut") || !strcmp(ev[i].w, "heal"))
          acFakeCut(fk, ev[i].s, ev[i].w[0] == 'c');
        else if (!strcmp(ev[i].w, "out") || !strcmp(ev[i].w, "in"))
          acFakeOut(fk, ev[i].s, ev[i].w[0] == 'o');
        else if (!strcmp(ev[i].w, "shut")) {
          pthread_mutex_lock(&M);
          ++Sh;
          S[ev[i].s].shut = 1;
          pthread_mutex_unlock(&M);
          chanShut(S[ev[i].s].c);
        } else if (!strcmp(ev[i].w, "long")) {
          chanBlb_t *b = malloc(chanBlb_tSize(2049));

          pthread_mutex_lock(&M);
          ++Sh;
          S[ev[i].s].shut = 1;
          pthread_mutex_unlock(&M);
          b->l = 2049;
          if (chanOp(2000000000, S[ev[i].s].c, (void **)&b, chanOpPut) != chanOsPut)
            free(b);
        } else {
          j = 1;
          pthread_mutex_lock(&M);
          S[ev[i].s].z = 0;
          S[ev[i].s].kill = 1;
          pthread_mutex_unlock(&M);
        }
      }
    pthread_mutex_lock(&M);
    /* a killed seat's own may be lost, and as many of the others' as it could
     * have had: its own are counted, or a loss of theirs would pass for one */
    for (l = 0, i = 0; i < N; ++i)
      if (S[i].lz && es)
        l += Want;
      else if (S[i].kill && S[i].dead != 1) {
        int p, q;

        l += Glob ? mx + 1 : 3 * (mx + 1);
        for (p = 0; p < S[i].np; ++p)
          for (q = 0; q < S[i].items; ++q)
            l += Seen[i][p][q] != 2;
      }
    for (lo = 0, tf = 0, i = 0; i < N; ++i)
      if (S[i].out && S[i].over & 1 && !S[i].kill) {
        if (pthread_mutex_trylock(&S[i].x->m)) {
          tf = 1;                           /* a seat takes M with this held: not both ways */
          break;
        }
        lo += S[i].x->rn;                   /* its own to keep, exactly */
        pthread_mutex_unlock(&S[i].x->m);
      }
    l += lo;
    ms = !tf && Got + l >= Want;
    for (i = 0; i < ne; ++i)                /* the shuts, and what comes with them, all to happen */
      ms &= !ev[i].at || !es;
    for (i = 0; i < N; ++i)
      ms &= S[i].kill ? S[i].dead != 0 : Sh <= T || (S[i].over == 3 && (S[i].q || S[i].gone == S[i].ng));
    pthread_mutex_unlock(&M);
    getrusage(RUSAGE_SELF, &ru);
#ifdef __APPLE__
    ru.ru_maxrss /= 1024;
#endif
    if (ru.ru_maxrss > 1024L * 1024) {
      printf("past its memory\n");
      return (1);
    }
    if (ms || t1 > atoi(argv[4]) * 1e6)
      break;
  }
  if (j)
    usleep(300000);                         /* a second Get of one would come now */
  pthread_mutex_lock(&M);
  for (i = tf = 0; i < N; ++i)
    tf |= S[i].z;
  for (i = ne = 0; i < N; ++i)
    if (S[i].works > 2UL * acFakeFolded(fk, i) + 100)
      ++ne;                                 /* spun */
  for (i = 0; Sh + Lie <= T && i < N; ++i)  /* a liar can say it is shut */
    if (S[i].over)
      WRONG("an end not asked for");
  bad = (tf ? !Got : !ms) || Bad || Dig || ne || (Glob && Late && !Doubt) || (!j && !tf && Got + lo != Want);
  for (l = 0, i = 0; i < 4096 && l <= Got / 2; ++i)
    l += Lat[i];
  j = i;
  for (; i < 4096 && l <= Got - Got / 100; ++i)
    l += Lat[i];
  printf("%s %s max %d: %lu of %lu gotten in %.2f s, p50 %.1f p99 %.1f ms, %u positions, wrong %lu %s, state differs %lu, out of order %lu, in doubt %lu, gave up %lu, forged %lu, spun %d, by seat"
   ,bad ? "FAILED" : "ok", Glob ? "global" : "hybrid", mx, Got, Want, (now() - t0) / 1e6, j / 10., i / 10.
   ,acFakeFolded(fk, 0), Bad, Why, Dig, Late, Doubt, NonGet, Forged, ne);
  for (i = 0; i < N; ++i)
    printf(" %lu", S[i].got);
  printf("\n");
  if (bad)
    for (i = 0; i < N; ++i) {
      struct ctx *c = S[i].x;

      printf(" %d: t %d ring %u/%u common %u/%u want %u turn %u(%u) taken %u/%u+%u mine %u cl %d cu %d kd %d ar %d fl %u ob %d nd %d ed %d x %d o %d over %d gone %d in %d doubt %u applied %lu folded %u gw %d pw %d\n"
       ,i, (int)c->t, c->rn, c->s, c->qn, c->cs, c->wn, c->th, c->tn, c->tk, c->tb, c->tw, c->mt, c->cl, c->cu != 0
       ,c->kd, c->wg.ar + 2 * c->wp.ar, c->fl, c->ob != 0, c->nd, c->ed, c->e[i].x, c->e[i].o, S[i].over, S[i].gone, c->e[i].in, c->e[i].dt, c->ap, acFakeFolded(fk, i)
       ,chanOp(-1, S[i].c, 0, chanOpPut) == chanOsPut, chanOp(-1, S[i].c, 0, chanOpGet) == chanOsGet);
    }
  pthread_mutex_unlock(&M);
  if (bad)
    _exit(1);
  pthread_mutex_lock(&M);
  Stop = 1;
  pthread_mutex_unlock(&M);
  for (i = 0; i < N; ++i)
    pthread_join(S[i].l, 0);
  acFakeFree(fk);
  usleep(50000);
  return (0);
}
