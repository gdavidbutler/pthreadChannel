/*
 * Regression test for the ingress framers, Blb/chanBlbChn*Igr: what a peer sends
 * is cut into reads anywhere, and can be anything.
 *
 * Each is run by itself, its input a script, with no chanBlb and no descriptor.
 * All it allocates ends where a page that can not be touched begins, so to go
 * past it ends the test there and then, with no sanitizer.
 *
 * Checked, of every case:
 *  - the items are the ones named, and no more
 *  - when it has ended it holds nothing
 * and of a case marked for it, with its input
 *  - in two reads, cut at every octet, and an octet a read
 *  - an initial blob up to every octet, and the rest read
 *  - ended at every octet, by the input and by a cancel in the read
 *  - refused by the Channel after every item, and cancelled in that Put
 *
 * No wait here is timed, so it is safe in make check.  Not here: egress, and
 * the transports.
 */

/* Generated with Claude Code (https://claude.ai/code) */

#define _DEFAULT_SOURCE /* MAP_ANON */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/mman.h>
#include <pthread.h>
#include "chan.h"
#include "chanBlb.h"
#include "chanBlbChnVlq.h"
#include "chanBlbChnNetstring.h"
#include "chanBlbChnFcgi.h"
#include "chanBlbChnNetconf10.h"
#include "chanBlbChnNetconf11.h"
#include "chanBlbChnHttp1.h"

struct str {
  const char *s;
  unsigned int l;
};
#define S(A) {A, sizeof (A) - 1}

#define Y50 "yyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyyy"
#define Y300 Y50 Y50 Y50 Y50 Y50 Y50
#define GET "GET /b HTTP/1.1\r\n\r\n"
#define POST "POST /a HTTP/1.1\r\n"
#define CHK "Transfer-Encoding: chunked\r\n"
#define HELLO "5\r\nhello\r\n"
#define LAST "0\r\n\r\n"

static const struct cas {
  const char *n;                          /* name */
  void *(*f)(struct chanBlbIgrCtx *);
  struct str b;                           /* initial blob */
  struct str r[3];                        /* reads */
  struct str w[10];                       /* items wanted */
  unsigned int m;                         /* maximum, 0 none */
  unsigned int y;                         /* and one more read, of so many y */
  int a;                                  /* cut it everywhere too: one read, no blob, no maximum */
} Cas[] = {
  {"vlq", chanBlbChnVlqIgr, {0, 0}
  ,{S("\005hello\000\003abc\202\020" Y300 Y50 Y50 "\001z")}
  ,{S("hello"), S(""), S("abc"), S(Y300 Y50 Y50), S("z")}, 0, 0, 0}
 ,{"vlq, cut", chanBlbChnVlqIgr, {0, 0}
  ,{S("\005hello\000\003abc\200\026" Y50 Y50 Y50 "\001z")}
  ,{S("hello"), S(""), S("abc"), S(Y50 Y50 Y50), S("z")}, 0, 0, 1}
 ,{"vlq, two in what is read ahead, cut", chanBlbChnVlqIgr, {0, 0}
  ,{S("\005hello\003abc")}
  ,{S("hello"), S("abc")}, 0, 0, 1}
 ,{"vlq, length that wraps", chanBlbChnVlqIgr, {0, 0}
  ,{S("\216\376\376\376\177")}
  ,{{0, 0}}, 0, 50000, 0}

 ,{"netstring, cut", chanBlbChnNetstringIgr, {0, 0}
  ,{S("5:hello,0:,3:a,c,12:hello world!,1:z,")}
  ,{S("hello"), S(""), S("a,c"), S("hello world!"), S("z")}, 0, 0, 1}
 ,{"netstring, two in what is read ahead, cut", chanBlbChnNetstringIgr, {0, 0}
  ,{S("5:hello,3:abc,")}
  ,{S("hello"), S("abc")}, 0, 0, 1}
 ,{"netstring, length that wraps", chanBlbChnNetstringIgr, {0, 0}
  ,{S("4294967295:")}
  ,{{0, 0}}, 0, 50000, 0}
 ,{"netstring, past the maximum", chanBlbChnNetstringIgr, {0, 0}
  ,{S("1:a,11:hello world,")}
  ,{S("a")}, 10, 0, 0}
 ,{"netstring, not ended, with a comma later", chanBlbChnNetstringIgr, {0, 0}
  ,{S("1:aX1:b,")}
  ,{{0, 0}}, 0, 0, 0}

 ,{"fcgi, cut", chanBlbChnFcgiIgr, {0, 0}
  ,{S("\001\005\000\001\000\003\001\000abcP\001\005\000\001\000\000\000\000\001\006\000\002\000\002\000\000yz")}
  ,{S("\005\000\001abc"), S("\005\000\001"), S("\006\000\002yz")}, 0, 0, 1}

 ,{"netconf10, cut", chanBlbChnNetconf10Igr, {0, 0}
  ,{S("hello]]>]]>]]>]]>b]]>]]>c]]>]>]]>]]>")}
  ,{S("hello"), S(""), S("b"), S("c]]>]>")}, 0, 0, 1}
 ,{"netconf10, blob past the maximum", chanBlbChnNetconf10Igr, S("a]]>]]>" Y300)
  ,{{0, 0}}
  ,{S("a")}, 100, 0, 0}

 ,{"netconf11, cut", chanBlbChnNetconf11Igr, {0, 0}
  ,{S("\n#5\nhello\n#3\nabc\n##\n\n##\n\n#12\nhello world!\n##\n")}
  ,{S("helloabc"), S(""), S("hello world!")}, 0, 0, 1}
 ,{"netconf11, chunk of a length that wraps", chanBlbChnNetconf11Igr, {0, 0}
  ,{S("\n#4294967295\n")}
  ,{{0, 0}}, 0, 50000, 0}
 ,{"netconf11, chunk of a length that wraps to 1", chanBlbChnNetconf11Igr, {0, 0}
  ,{S("\n#4294967297\na\n##\n")}
  ,{{0, 0}}, 0, 0, 0}
 ,{"netconf11, chunks of a sum that wraps", chanBlbChnNetconf11Igr, {0, 0}
  ,{S("\n#10\n0123456789\n#4294967289\n")}
  ,{{0, 0}}, 1000, 50000, 0}
 ,{"netconf11, chunks past the maximum", chanBlbChnNetconf11Igr, {0, 0}
  ,{S("\n#6\n012345\n#6\n012345\n##\n")}
  ,{{0, 0}}, 10, 0, 0}

 ,{"http1, cut", chanBlbChnHttp1Igr, {0, 0}
  ,{S(POST "Host: tt\r\nContent-Length:  12\r\nX: cccccccccccccccccccccccccccccc\r\n\r\nhello\r\nworld"
      POST "Transfer-Encoding: gzip, deflate, chunked\r\nCookie: tttttttttttttttttttttttttttttt\r\n\r\n"
      "5;x=y\r\nhello\r\nC\r\nabcdefghijkl\r\n0\r\nT: 1\r\n\r\n" GET POST "content-length:0\r\n\r\n" GET)}
  ,{S(POST "Host: tt\r\nContent-Length:  12\r\nX: cccccccccccccccccccccccccccccc\r\n\r\n"), S("hello\r\nworld")
   ,S(POST "Transfer-Encoding: gzip, deflate, chunked\r\nCookie: tttttttttttttttttttttttttttttt\r\n\r\n")
   ,S("5;x=y\r\nhello\r\n"), S("C\r\nabcdefghijkl\r\n"), S("0\r\nT: 1\r\n\r\n")
   ,S(GET), S(POST "content-length:0\r\n\r\n"), S(GET)}, 0, 0, 1}
 ,{"http1, chunk of a length that wraps", chanBlbChnHttp1Igr, {0, 0}
  ,{S(POST CHK "\r\nFFFFFFFD\r\n")}
  ,{S(POST CHK "\r\n")}, 0, 50000, 0}
 ,{"http1, and with a maximum", chanBlbChnHttp1Igr, {0, 0}
  ,{S(POST CHK "\r\nFFFFFFFD\r\n")}
  ,{S(POST CHK "\r\n")}, 1000, 50000, 0}
 ,{"http1, length that wraps", chanBlbChnHttp1Igr, {0, 0}
  ,{S(POST "Content-Length: 4294967295\r\n\r\n")}
  ,{{0, 0}}, 0, 50000, 0}
 ,{"http1, length past the maximum", chanBlbChnHttp1Igr, {0, 0}
  ,{S(POST "Content-Length: 101\r\n\r\n")}
  ,{{0, 0}}, 100, 101, 0}
 ,{"http1, length of the maximum", chanBlbChnHttp1Igr, {0, 0}
  ,{S(POST "Content-Length: 50\r\n\r\n")}
  ,{S(POST "Content-Length: 50\r\n\r\n"), S(Y50)}, 50, 50, 0}
 ,{"http1, a length, then chunked", chanBlbChnHttp1Igr, {0, 0}
  ,{S(GET POST "Content-Length: 5\r\n" CHK "\r\n" HELLO LAST)}
  ,{S(GET)}, 0, 0, 0}
 ,{"http1, chunked, then a length", chanBlbChnHttp1Igr, {0, 0}
  ,{S(GET POST CHK "Content-Length: 5\r\n\r\n" HELLO LAST)}
  ,{S(GET)}, 0, 0, 0}
 ,{"http1, a length of 0 and chunked, a read each", chanBlbChnHttp1Igr, {0, 0}
  ,{S(POST "Content-Length: 0\r\nX: " Y50), S("\r\n" CHK), S("\r\n" HELLO LAST)}
  ,{{0, 0}}, 0, 0, 0}
 ,{"http1, chunked in another header", chanBlbChnHttp1Igr, {0, 0}
  ,{S(POST "Transfer-Encoding: gzip\r\nX: chunked\r\n\r\n" GET)}
  ,{S(POST "Transfer-Encoding: gzip\r\nX: chunked\r\n\r\n"), S(GET)}, 0, 0, 0}
 ,{"http1, blob past the maximum", chanBlbChnHttp1Igr, S(GET Y300)
  ,{{0, 0}}
  ,{S(GET)}, 100, 0, 0}
 ,{"http1, and behind a body", chanBlbChnHttp1Igr, S(POST "Content-Length: 5\r\n\r\nhello" Y300)
  ,{{0, 0}}
  ,{S(POST "Content-Length: 5\r\n\r\n"), S("hello")}, 100, 0, 0}
 ,{"http1, and behind a chunk", chanBlbChnHttp1Igr, S(POST CHK "\r\n" HELLO Y300)
  ,{{0, 0}}
  ,{S(POST CHK "\r\n"), S(HELLO)}, 100, 0, 0}
};

static const char *Now;  /* case, for when it ends the test */
static unsigned int Live; /* allocations */
static pthread_mutex_t LiveM = PTHREAD_MUTEX_INITIALIZER;

static void
died(
  int s
){
  (void)s;
  write(1, "FAIL ", 5);
  write(1, Now, strlen(Now));
  write(1, ": outside its memory\n", 21);
  _exit(EXIT_FAILURE);
}

/* allocations that end, but for alignment, at a page that can not be touched */
struct mem {
  char *b;             /* mapped */
  unsigned long m;     /* and how much */
  unsigned long l;     /* asked */
  unsigned long pad;
};

static void
memFree(
  void *v
){
  struct mem *h;
  unsigned long i;

  if (!v)
    return;
  h = (struct mem *)v - 1;
  for (i = h->l; i & 7; ++i)
    if (*((unsigned char *)v + i) != 0xa5)
      died(0);
  pthread_mutex_lock(&LiveM);
  --Live;
  pthread_mutex_unlock(&LiveM);
  munmap(h->b, h->m);
}

static void *
memRealloc(
  void *v
 ,unsigned long l
){
  struct mem *h;
  char *b;
  unsigned long p;
  unsigned long n;
  unsigned long m;
  unsigned long i;

  p = sysconf(_SC_PAGESIZE);
  n = (l + 7) & ~7UL;
  m = (sizeof (*h) + n + p - 1) / p * p;
  if ((b = mmap(0, m + p, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0)) == MAP_FAILED)
    return (0);
  if (mprotect(b + m, p, PROT_NONE)) {
    munmap(b, m + p);
    return (0);
  }
  h = (struct mem *)(void *)(b + m - n) - 1;
  h->b = b;
  h->m = m + p;
  h->l = l;
  for (i = l; i & 7; ++i)
    *((unsigned char *)(h + 1) + i) = 0xa5;
  pthread_mutex_lock(&LiveM);
  ++Live;
  pthread_mutex_unlock(&LiveM);
  if (v) {
    i = ((struct mem *)v - 1)->l;
    memcpy(h + 1, v, i < l ? i : l);
    memFree(v);
  }
  return (h + 1);
}

/* the script */
struct inp {
  struct str r[4];
  unsigned int i;      /* read */
  unsigned int o;      /* and how much of it */
  unsigned int one;    /* an octet a read */
  unsigned int cancel; /* at the end: as if cancelled there, else no more input */
};

static unsigned int
inp(
  void *v
 ,void *b
 ,unsigned int l
){
#define V ((struct inp *)v)
  unsigned int n;

  while (V->i < sizeof (V->r) / sizeof (V->r[0]) && V->o == V->r[V->i].l) {
    ++V->i;
    V->o = 0;
  }
  if (V->i == sizeof (V->r) / sizeof (V->r[0])) {
    if (V->cancel)
      pthread_exit(0);
    return (0);
  }
  if ((n = V->r[V->i].l - V->o) > l)
    n = l;
  if (n && V->one)
    n = 1;
  memcpy(b, V->r[V->i].s + V->o, n);
  V->o += n;
  return (n);
#undef V
}

static void
fin(
  void *v
){
#define V ((struct chanBlbIgrCtx *)v)
  chanShut(V->chan);
  memFree(V->blb);
#undef V
}

/* what is to become of the framer */
enum end {
  endAll               /* takes its input, and so its items are all */
 ,endInp               /* what there is of its input: they are the first of them */
 ,endShut              /* the Channel is shut after some items */
 ,endCancel            /* or it is cancelled, waiting to Put */
};

/* 0 as it should be, else what was not */
static const char *
run(
  const struct cas *c
 ,struct inp *n
 ,const char *blb
 ,unsigned int blbL
 ,unsigned int max
 ,enum end e
 ,unsigned int stop
){
  const char *r;
  struct chanBlbIgrCtx x;
  chanBlb_t *m;
  pthread_t t;
  unsigned int i;

  r = 0;
  Live = 0;
  memset(&x, 0, sizeof (x));
  x.realloc = memRealloc;
  x.free = memFree;
  x.frmCtx = (void *)(unsigned long)max;
  x.inpCtx = n;
  x.inp = inp;
  x.fin = fin;
  if (!(x.chan = chanCreate(memFree, 0)))
    return ("chanCreate");
  if (blb) {
    if (!(x.blb = memRealloc(0, chanBlb_tSize(blbL)))) {
      chanClose(x.chan);
      return ("memory");
    }
    x.blb->l = blbL;
    memcpy(x.blb->b, blb, blbL);
  }
  if (pthread_create(&t, 0, (void *(*)(void *))c->f, &x)) {
    memFree(x.blb);
    chanClose(x.chan);
    return ("pthread_create");
  }
  for (i = 0; (e < endShut || i < stop) && chanOp(0, x.chan, (void **)&m, chanOpGet) == chanOsGet; ++i) {
    if (i >= sizeof (c->w) / sizeof (c->w[0]) || !c->w[i].s)
      r = "an item more";
    else if (m->l != c->w[i].l || memcmp(m->b, c->w[i].s, m->l))
      r = "not the item";
    memFree(m);
  }
  if (e >= endShut) {
    chanOp(0, x.chan, 0, chanOpGet); /* till it waits to Put, or has ended */
    if (e == endCancel)
      pthread_cancel(t);
    else
      chanShut(x.chan);
  }
  pthread_join(t, 0);
  chanClose(x.chan);
  if (!r && e == endAll && i < sizeof (c->w) / sizeof (c->w[0]) && c->w[i].s)
    r = "an item less";
  if (!r && Live)
    r = "it still holds memory";
  return (r);
}

int
main(
  void
){
  static char y[50000];
  const struct cas *c;
  const char *r;
  struct sigaction a;
  struct inp n;
  unsigned int fail;
  unsigned int runs;
  unsigned int k;
  unsigned int i;
  unsigned int j;

  chanInit((void *(*)(void *, unsigned long))realloc, free);
  memset(&a, 0, sizeof (a));
  a.sa_handler = died;
  sigaction(SIGSEGV, &a, 0);
  sigaction(SIGBUS, &a, 0);
  memset(y, 'y', sizeof (y));
  fail = 0;
  for (k = 0; k < sizeof (Cas) / sizeof (Cas[0]); ++k) {
    c = &Cas[k];
    Now = c->n;
    runs = 0;
    i = 0;
#define SCRIPT \
    memset(&n, 0, sizeof (n)); \
    ++runs
    SCRIPT;
    memcpy(n.r, c->r, sizeof (c->r));
    n.r[3].s = y;
    n.r[3].l = c->y;
    if ((r = run(c, &n, c->b.s, c->b.l, c->m, endAll, 0)))
      goto bad;
    if (c->a) for (j = 0; j < 2; ++j) { /* without a maximum, and with */
      for (i = 0; i <= c->r[0].l; ++i) {
        SCRIPT;
        n.r[0].s = c->r[0].s;
        n.r[0].l = i;
        n.r[1].s = c->r[0].s + i;
        n.r[1].l = c->r[0].l - i;
        if ((r = run(c, &n, 0, 0, j * 1000, endAll, 0)))
          goto bad;
        if (i) {
          SCRIPT;
          n.r[0].s = c->r[0].s + i;
          n.r[0].l = c->r[0].l - i;
          if ((r = run(c, &n, c->r[0].s, i, j * 1000, endAll, 0)))
            goto bad;
        }
        SCRIPT;
        n.r[0].s = c->r[0].s;
        n.r[0].l = i;
        if ((r = run(c, &n, 0, 0, j * 1000, endInp, 0)))
          goto bad;
        SCRIPT;
        n.r[0].s = c->r[0].s;
        n.r[0].l = i;
        n.one = 1;
        n.cancel = 1;
        if ((r = run(c, &n, 0, 0, j * 1000, i < c->r[0].l ? endInp : endAll, 0)))
          goto bad;
      }
      for (i = 0; c->w[i].s; ++i) {
        SCRIPT;
        n.r[0] = c->r[0];
        if ((r = run(c, &n, 0, 0, j * 1000, endShut, i)))
          goto bad;
        SCRIPT;
        n.r[0] = c->r[0];
        if ((r = run(c, &n, 0, 0, j * 1000, endCancel, i)))
          goto bad;
      }
    }
    printf("ok   %s", c->n);
    if (runs > 1)
      printf(", %u ways", runs);
    printf("\n");
    fflush(stdout);
    continue;
bad:
    ++fail;
    printf("FAIL %s: %s, run %u at %u\n", c->n, r, runs, i);
    fflush(stdout);
  }
  printf("%s\n", fail ? "FAILURES" : "all pass");
  return (fail ? EXIT_FAILURE : EXIT_SUCCESS);
}
