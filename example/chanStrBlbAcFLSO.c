/*
 * pthreadChannel - an implementation of channels for pthreads
 * Copyright (C) 2026 G. David Butler <gdb@dbSystems.com>
 *
 * This file is part of pthreadChannel
 *
 * pthreadChannel is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License as published
 * by the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * pthreadChannel is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/* Generated with Claude Code (https://claude.ai/code) */

/*
 * One Channel in n processes: Str/chanStrBlbAcFLSO.h over agreementChain, each
 * process a seat on UDP.
 *
 * The threads are the point.  A putter Puts and a getter Gets, chanOp and
 * nothing else: neither knows that the other may be in another process, on
 * another host.  What the application adds to make it so is all in one thread of
 * each process, the seat's, and in how the processes are started.
 *
 * What it demonstrates:
 *
 *  The seat's loop: acWork, then chanStrBlbAcFLSOdo, and again while that says
 *  so; a datagram a socket to acInput; and a wait for a datagram, for the Store's kick,
 *  for room in a socket that refused one, or for the time acWork gave.
 *
 *  The end.  It takes a chanShut at more than t processes, so t of them cannot
 *  end the others' work.  Here a process that only Puts shuts its Channel once its
 *  Puts are done, and one that Gets never does: its Gets take what is left and
 *  the end shuts it.  So more than t processes must only Put, or -w is refused.
 *  A process that has learned that so many shut takes no more Puts: one waits, and
 *  the end refuses it, its item the putter's own again.
 *
 *  What a process keeps.  One the others ended without may have items that never
 *  left it, and the Store gives them to the function chanCreate was given to free
 *  an item.  Here that says so before it frees.
 *
 *  Who holds what: every thread its own chanOpen, the loop's own closed only
 *  after acFree.  No thread is joined: the process ends with its last.
 *
 * What it deliberately avoids:
 *
 *  A lock, a flag or a count shared by the application's threads.
 *
 *  A timeout.  A process that is gone is not told from one that is slow: the
 *  others go on without it, up to t of them, and nothing here says which it is.
 *
 *  TCP.  It keeps an order of its own beneath the seats, and one lost segment
 *  holds back all that follows it.  Here a datagram waits for no other: what is
 *  lost the agreement sends again.  Where the network leaves no choice, as Tor,
 *  which carries no UDP, or a NAT that only one side can open a connection
 *  through, agreementChain's example/acTCP.c has the transport.  The Store has none
 *  of its own, so it would not change.
 *
 *  A second address for a seat, a thread to read its sockets, and more than a
 *  line on what the network did.  agreementChain's example/acUDP.c, which this is
 *  cut from, has them.
 *
 * The operator deals: it makes the secrets and the genesis, starts each seat on
 * a pair of pipes, gives it its part, and says nothing after the go.  With -o a
 * seat can be started elsewhere by a command, its standard input and output the
 * pipes.  The command must be a secure channel, as ssh is, since the secrets
 * cross it, and one that says nothing of its own.  At the end each seat says what
 * its threads Put and got and what it kept, and the operator checks that every
 * item Put was gotten once or kept: its exit status says so.  What a seat that is
 * gone had is not known, so then it cannot.  That takes one program that every
 * process answers to, which is what makes it an example; an application's own
 * check is its own.
 *
 * A configuration (-o) has a line each, # beginning a comment but in exec's:
 *
 *   bind S host:port                      what seat S listens on, no host for any
 *   reach S host:port [from F[,F...]]     where the others, or those, send to it:
 *                                         of a name's addresses, the first, and
 *                                         of two lines for one, the later
 *   exec S command                        starts it, the rest of the line sh's;
 *                                         it runs this program with -l
 *
 * Usage, -A to -s as agreementChain's acSize prints them on its "declare:" line:
 *
 *   chanStrBlbAcFLSO -A ticks [-W bits_per_s] [-L ms] [-S ms[/ms]] [-D pct]
 *       [-B ms] [-d bytes] [-R bytes] [-I entries] [-s exp]
 *       [-g] [-x max] [-b octets] [-w putters,items,getters]...
 *       [-p baseport | -o configuration] N t
 *   chanStrBlbAcFLSO -l
 *
 *   -g  global: one FIFO, every item through the chain (default hybrid)
 *   -x  the most a ring grows to (default 8)
 *   -b  an item's octets, 12 at the least (default 64)
 *   -w  a seat's threads, the first seat 0's, the last given also the rest's:
 *       putters, the items each Puts, getters (default t + 1 seats of 1,20,0,
 *       the rest 0,0,1)
 *
 * Size for (-u) the longest message.  With a putter or two a process that is a
 * full ring and a little more, 13 + (max + 2) * (4 + octets), 693 at the
 * defaults.  Where more wait to Put, the ring fills again as a message takes from
 * it, and in hybrid mode one can carry all that the others want:
 * 13 + (N * (max + 1) + 1) * (4 + octets).  In a Bourne shell, with
 * agreementChain's acSize:
 *
 *   ./chanStrBlbAcFLSO $(../agreementChain/acSize -W 25000000 -u 693 4 1 |
 *     sed -n 's/^declare: //p')
 *
 * The seats are quiet some time after the last item: each stays to carry any that
 * is behind to the same end (agreementChain's README, "The end").  A seat that is
 * killed is one of t, and the end still comes where, of those left, more than t
 * only Put and one Gets.  To lose any t takes 2t + 1 that only Put and t + 1 that
 * Get, one seat more than 3t + 1.  The operator is not needed once it has given
 * the go, so a seat started elsewhere is its host's to stop.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/types.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <netinet/in.h>
#include <netdb.h>
#include "chan.h"
#include "chanBlb.h"
#include "rmd128.h"
#include "sha256.h"
#include "ac.h"
#include "chanStrBlbAcFLSO.h"

static void *rmd128Alloc(void) { return (malloc(rmd128tsize())); }
static void *sha256Alloc(void) { return (malloc(sha256tsize())); }

static const struct acHash Sign = {
  "rmd128", rmd128Alloc, rmd128tsize, (void (*)(void *))rmd128init
, (void (*)(void *, const unsigned char *, unsigned int))rmd128update
, (void (*)(void *, unsigned char *))rmd128final, rmd128ktsize
, (void (*)(void *, const unsigned char *, unsigned int))rmd128kinit
, (void (*)(const void *, const unsigned char *, unsigned int, unsigned char *))rmd128khmac, rmd128hkdf, RMD128_SZ, 4 };
static const struct acHash Commit = {                     /* and the kdf */
  "sha256", sha256Alloc, sha256tsize, (void (*)(void *))sha256init
, (void (*)(void *, const unsigned char *, unsigned int))sha256update
, (void (*)(void *, unsigned char *))sha256final, sha256ktsize
, (void (*)(void *, const unsigned char *, unsigned int))sha256kinit
, (void (*)(const void *, const unsigned char *, unsigned int, unsigned char *))sha256khmac, sha256hkdf, SHA256_SZ, 5 };

#define USEC(ts) ((unsigned long)(ts).tv_sec * 1000000UL + (ts).tv_nsec / 1000)
#define PUT32(p, v) ((p)[0] = (v) >> 24 & 0xff, (p)[1] = (v) >> 16 & 0xff, (p)[2] = (v) >> 8 & 0xff, (p)[3] = (v) & 0xff)
#define GET32(p) ((unsigned long)(p)[0] << 24 | (unsigned long)(p)[1] << 16 | (unsigned long)(p)[2] << 8 | (p)[3])

/* the deal's words down the link, 4 bytes each: the operator and its seats run
 * one build, and the mark says so */
#define MARK 0x46534f31UL
enum word {
  wN, wT, wW, wL, wS, wSr, wD, wB, wd, wRh, wRl, wA, wI, ws     /* acPar's */
 ,wGlobal, wMax, wOctets, wPutters, wItems, wGetters            /* the Store's, the threads' */
 ,wSelf, wMark
 ,wCnt
};

#define ITEM 12                         /* an item begins: the seat, the putter, its count there */
#define BINDS 8                         /* sockets a seat's address may come to */

/* One seat a process, so what its callbacks need is here: their context is the
 * Store's own */
static struct sockaddr_storage *To;     /* [seat] */
static socklen_t *ToLen;                /* [seat] */
static int Out4 = -1;                   /* the sending sockets, by family */
static int Out6 = -1;
static int Blocked;                     /* that would not take a datagram: 1 Out4, 2 Out6 */
static unsigned long Lost;              /* datagrams the host would not send */
static void (*Chain)(void *, const struct acChain *); /* the Store's report of a link */
static unsigned int Self;
static unsigned int Outside;            /* the links to the end whose subsets left this seat out */
static int Over;                        /* the end is here */
static int Up;                          /* the link to the operator, one thread's at a time */
static int Wake[2];                     /* the Store's kick, to the seat's thread */

/* the Store has something for the chain: called with the Channel locked, so it
 * only wakes the seat's thread.  A full pipe wakes it as it is */
static void
kick(
  void *v
){
  int e;

  (void)v;
  e = errno;                            /* a Put or a Get may be the caller */
  if (write(Wake[1], "", 1) < 0)
    errno = e;
}

/* a link, on its way to the Store: where the subset has not this seat, the others
 * went on without it */
static void
chain(
  void *v
 ,const struct acChain *l
){
  if (!Over && !(l->subset[Self >> 3] & 1 << (Self & 7)))
    ++Outside;
  Chain(v, l);
}

/* a datagram to a seat.  One the socket will not take now is said again (0);
 * any other refusal is the network's loss, which the seat's sweeps make good */
static int
sendTo(
  void *v
 ,unsigned char dest
 ,const unsigned char *b
 ,unsigned int l
){
  int f;

  (void)v;
  f = To[dest].ss_family == AF_INET6 ? Out6 : Out4;
  if (sendto(f, b, l, 0, (struct sockaddr *)&To[dest], ToLen[dest]) >= 0)
    return (1);
  if (errno == EAGAIN || errno == EWOULDBLOCK) {
    Blocked |= f == Out6 ? 2 : 1;
    return (0);
  }
  ++Lost;
  return (1);
}

static void
randomBytes(
  void *v
 ,unsigned char *b
 ,unsigned int l
){
  (void)v;
  arc4random_buf(b, l);
}

/* exactly l bytes from or to a link, 0 on its end */
static int
readAll(
  int fd
 ,void *v
 ,unsigned long l
){
  unsigned char *b;
  long n;

  for (b = v; l; b += n, l -= n)
    if ((n = read(fd, b, l)) <= 0)
      return (0);
  return (1);
}

static int
writeAll(
  int fd
 ,const void *v
 ,unsigned long l
){
  const unsigned char *b;
  long n;

  for (b = v; l; b += n, l -= n)
    if ((n = write(fd, b, l)) <= 0)
      return (0);
  return (1);
}

/* key material zeroed, a store the compiler may not drop */
static void
wipe(
  void *v
 ,unsigned long l
){
  volatile unsigned char *b;

  for (b = v; l--; )
    *b++ = 0;
}

/* What the operator is told: a length, then a letter, two numbers and items.
 *  p  a putter's number, and how many it Put
 *  g  a getter's number, how many it got, and what each was
 *  q  the seat is quiet: how many links to the end went on without it
 *  k  an item it kept
 * The letters of one Channel come from every thread and the tally alone writes
 * them.  What was kept is known when the last chanClose is done, the tally's too,
 * so nothing is being written then */
#define DONE 9

static int
tell(
  const chanBlb_t *b
){
  unsigned char l[4];

  PUT32(l, b->l);
  return (writeAll(Up, l, 4) && writeAll(Up, b->b, b->l));
}

/* the Store's to free: the end came without them */
static void
kept(
  void *v
){
  chanBlb_t *b;
  chanBlb_t *k;

  b = v;
  if ((k = malloc(chanBlb_tSize(DONE + ITEM)))) {
    k->l = DONE + ITEM;
    memset(k->b, 0, DONE);
    k->b[0] = 'k';
    if (b->l < ITEM)                    /* a faulty process's */
      memset(k->b + DONE, 0xff, ITEM);
    else
      memcpy(k->b + DONE, b->b, ITEM);
    tell(k);
    free(k);
  }
  free(b);
}

/* a thread of the application's */
struct thr {
  chan_t *c;                            /* the Channel in n processes */
  chan_t *d;                            /* who is done, in this one */
  unsigned int self;
  unsigned int i;
  unsigned int items;
  unsigned int octets;
};

static void *
putter(
  void *v
){
  struct thr *t;
  chanBlb_t *b;
  unsigned int k;
  unsigned int l;

  t = v;
  for (k = 0; k < t->items; ++k) {
    if (!(b = malloc(chanBlb_tSize(t->octets))))
      break;
    b->l = t->octets;
    PUT32(b->b, t->self);
    PUT32(b->b + 4, t->i);
    PUT32(b->b + 8, k);
    for (l = ITEM; l < b->l; ++l)
      b->b[l] = (l + k) & 0xff;
    if (chanOp(0, t->c, (void **)&b, chanOpPut) != chanOsPut) {
      free(b);                          /* refused: it is still this thread's */
      break;
    }
  }
  chanClose(t->c);
  if (!(b = malloc(chanBlb_tSize(DONE)))) {
    perror("putter");
    exit(1);
  }
  b->l = DONE;
  b->b[0] = 'p';
  PUT32(b->b + 1, t->i);
  PUT32(b->b + 5, k);
  chanOp(0, t->d, (void **)&b, chanOpPut);
  chanClose(t->d);
  free(t);
  return (0);
}

static void *
getter(
  void *v
){
  struct thr *t;
  chanBlb_t *b;
  chanBlb_t *r;
  void *w;
  unsigned int k;
  unsigned int l;
  unsigned int m;

  t = v;
  for (r = 0, k = m = 0; ; ++k) {
    if (k == m) {
      m = m ? m * 2 : 64;
      if (!(w = realloc(r, chanBlb_tSize(DONE + m * ITEM)))) {
        perror("getter");
        exit(1);
      }
      r = w;
    }
    if (chanOp(0, t->c, (void **)&b, chanOpGet) != chanOsGet)
      break;                            /* the end, and nothing is left for a Get */
    /* what another process Put is what it says: it may be a faulty one's */
    for (l = ITEM; l < b->l && b->b[l] == ((l + GET32(b->b + 8)) & 0xff); ++l)
      ;
    if (b->l == t->octets && l == b->l) {
      memcpy(r->b + DONE + k * ITEM, b->b, ITEM);
      fprintf(stderr, "seat %u getter %u: seat %lu putter %lu item %lu\n", t->self, t->i, GET32(b->b), GET32(b->b + 4), GET32(b->b + 8));
    } else {
      memset(r->b + DONE + k * ITEM, 0xff, ITEM);
      fprintf(stderr, "seat %u getter %u: an item not as any is Put\n", t->self, t->i);
    }
    free(b);
  }
  chanClose(t->c);
  r->l = DONE + k * ITEM;
  r->b[0] = 'g';
  PUT32(r->b + 1, t->i);
  PUT32(r->b + 5, k);
  chanOp(0, t->d, (void **)&r, chanOpPut);
  chanClose(t->d);
  free(t);
  return (0);
}

/* hears every putter, getter and the seat's own thread out, and where this process
 * only Puts, asks for the end when they are done.  Only then does it tell the
 * operator, which hears one seat out at a time: the end must not wait for that */
struct tally {
  chan_t *c;
  chan_t *d;
  unsigned int putters;
  unsigned int getters;
};

static void *
tally(
  void *v
){
  struct tally *t;
  chanBlb_t **b;
  unsigned int p;
  unsigned int k;
  unsigned int n;

  t = v;
  n = t->putters + t->getters + 1;
  if (!(b = malloc(n * sizeof (*b)))) {
    perror("tally");
    exit(1);
  }
  for (p = k = 0; k < n && chanOp(0, t->d, (void **)&b[k], chanOpGet) == chanOsGet; ++k)
    if (b[k]->b[0] == 'p' && ++p == t->putters && !t->getters)
      chanShut(t->c);
  for (n = k, k = 0; k < n; ++k) {
    tell(b[k]);                         /* an operator that is gone is not told */
    free(b[k]);
  }
  free(b);
  chanClose(t->c);
  chanClose(t->d);
  free(t);
  return (0);
}

/* the one address of a host:port, or every one to bind.  Return 0 on failure */
static struct addrinfo *
resolve(
  char *s
 ,int passive
){
  struct addrinfo h;
  struct addrinfo *a;
  char *p;

  if (!(p = strrchr(s, ':')) || !p[1])
    return (0);
  *p = 0;
  memset(&h, 0, sizeof (h));
  h.ai_socktype = SOCK_DGRAM;
  h.ai_protocol = IPPROTO_UDP;
  h.ai_flags = passive ? AI_PASSIVE : 0;
  a = 0;
  if (*s == '[' && p[-1] == ']') {
    p[-1] = 0;
    ++s;
  }
  if (getaddrinfo(*s ? s : 0, p + 1, &h, &a))
    return (0);
  return (a);
}

/* A seat: its deal from the link, its threads, and the loop.  A failure returns,
 * and ends the process and its memory with it; a seat that is done ends its thread,
 * and the last thread the process */
static int
seat(
  int up
 ,int down
){
  struct acPar par;
  struct acCb cb;
  struct acCounters n;
  struct ac *ac;
  struct addrinfo *a;
  struct addrinfo *ai;
  struct timespec ts;
  struct timeval tv;
  struct tally *ta;
  struct thr *th;
  chanBlb_t *q;
  chan_t *c;                            /* the Channel in n processes */
  chan_t *d;                            /* who is done */
  void *s;                              /* its Store */
  unsigned char *b;
  char *z;
  fd_set r;
  fd_set w;
  pthread_t p;
  unsigned char deal[4 * wCnt];
  unsigned char row[1 + AC_PSK + AC_HASH_MAX + 4];
  unsigned long x[wCnt];
  long wait;
  long l;
  int in[BINDS];
  int ins;
  int m;
  int i;
  int k;
  unsigned int g;                       /* chanStrBlbAcFLSOdo's word */
  unsigned int j;

  Up = up;
  if (!readAll(down, deal, sizeof (deal)))
    return (1);
  for (i = 0; i < wCnt; ++i)
    x[i] = GET32(deal + 4 * i);
  if (x[wMark] != MARK) {
    fprintf(stderr, "a seat: its deal is another build's\n");
    return (1);
  }
  memset(&par, 0, sizeof (par));
  par.commit = par.kdf = &Commit;
  par.sign = &Sign;
  par.n = x[wN];
  par.t = x[wT];
  par.self = x[wSelf];
  par.bwLimit = x[wW];
  par.delayMs = x[wL];
  par.hostMs = x[wS];
  par.rowHostMs = x[wSr];
  par.lossPct = x[wD];
  par.burstMs = x[wB];
  par.dgramMax = x[wd];
  par.retention = x[wRh] << 16 << 16 | x[wRl];
  if (par.retention >> 16 >> 16 != x[wRh]) {
    fprintf(stderr, "seat %lu: -R is more than a long here holds\n", x[wSelf]);
    return (1);
  }
  par.abandon = x[wA];
  par.igrTable = x[wI];
  par.mlsS = x[ws];

  /* the Channel first: its Store has the callbacks acInit is given */
  chanInit((void *(*)(void *, unsigned long))realloc, free);
  if (pipe(Wake)
   || fcntl(Wake[0], F_SETFL, O_NONBLOCK) < 0
   || fcntl(Wake[1], F_SETFL, O_NONBLOCK) < 0) {
    perror("pipe");
    return (1);
  }
  if (!(c = chanCreate(kept, chanStrBlbAcFLSOa, x[wGlobal] ? chanStrBlbAcFLSOglobal : chanStrBlbAcFLSOhybrid
                      ,(unsigned int)x[wMax], (unsigned int)x[wOctets], kick, (void *)0, &s))
   || !(d = chanCreate(free, 0))) {
    fprintf(stderr, "seat %u: no Channel\n", par.self);
    return (1);
  }
  memset(&cb, 0, sizeof (cb));
  chanStrBlbAcFLSOcb(s, &cb);
  Self = par.self;
  Chain = cb.chain;
  cb.chain = chain;
  cb.send = sendTo;
  cb.random = randomBytes;
  if (!(ac = acInit(&par, &cb)) || !chanStrBlbAcFLSOgo(s, c, ac)) {
    fprintf(stderr, "seat %u: the deal makes no seat here, or no memory\n", par.self);
    return (1);
  }

  /* the mark and its key up; every seat's row and address down, its own the one it
   * binds, then the genesis */
  if (!writeAll(up, deal + 4 * wMark, 4)
   || !writeAll(up, acPub(ac), acPar(ac)->signSz)
   || !(To = calloc(par.n, sizeof (*To)))
   || !(ToLen = calloc(par.n, sizeof (*ToLen)))
   || !(b = malloc(acPar(ac)->dgramMax + 1)))
    return (1);
  for (ins = 0, j = 0; j < par.n; ++j) {
    if (!readAll(down, row, 1 + AC_PSK + acPar(ac)->signSz + 4))
      return (1);
    l = GET32(row + 1 + AC_PSK + acPar(ac)->signSz);
    if (l < 0 || l > 4096 || !(z = malloc(l + 1)) || !readAll(down, z, l))
      return (1);
    z[l] = 0;
    if (row[0] != par.self && acDeal(ac, row[0], row + 1, row + 1 + AC_PSK)) {
      fprintf(stderr, "seat %u: seat %u's row refused\n", par.self, row[0]);
      return (1);
    }
    if (!(ai = resolve(z, row[0] == par.self))) {
      fprintf(stderr, "seat %u: no address for seat %u\n", par.self, row[0]);
      return (1);
    }
    for (a = ai; a; a = a->ai_next) {
      if (a->ai_family != AF_INET && a->ai_family != AF_INET6)
        continue;
      if (row[0] == par.self) {
        if (ins == BINDS || (i = socket(a->ai_family, SOCK_DGRAM, IPPROTO_UDP)) < 0)
          continue;
        k = 1;
        if (a->ai_family == AF_INET6)
          setsockopt(i, IPPROTO_IPV6, IPV6_V6ONLY, &k, sizeof (k));
        if (bind(i, a->ai_addr, a->ai_addrlen) || fcntl(i, F_SETFL, O_NONBLOCK) < 0 || i >= FD_SETSIZE) {
          perror("bind");
          return (1);
        }
        /* what arrives while the seat is in a call waits here: the most the
         * host gives, by halves */
        for (k = 1 << 28; k > 1 << 12 && setsockopt(i, SOL_SOCKET, SO_RCVBUF, &k, sizeof (k)); k /= 2)
          ;
        in[ins++] = i;
      } else {
        int *o;

        o = a->ai_family == AF_INET6 ? &Out6 : &Out4;
        if (*o < 0) {
          if ((*o = socket(a->ai_family, SOCK_DGRAM, IPPROTO_UDP)) < 0)
            continue;
          if (fcntl(*o, F_SETFL, O_NONBLOCK) < 0 || *o >= FD_SETSIZE) {
            perror("socket");
            return (1);
          }
        }
        memcpy(&To[row[0]], a->ai_addr, a->ai_addrlen);
        ToLen[row[0]] = a->ai_addrlen;
        break;
      }
    }
    if (row[0] == par.self ? !ins : !ToLen[row[0]]) {
      fprintf(stderr, "seat %u: no socket for seat %u's address\n", par.self, row[0]);
      return (1);
    }
    freeaddrinfo(ai);
    free(z);
  }
  wipe(row, sizeof (row));

  /* bound: ready up, and the go down once every seat is, the genesis with it */
  if (!writeAll(up, "r", 1) || !readAll(down, row, acPar(ac)->commitSz))
    return (1);
  clock_gettime(CLOCK_MONOTONIC, &ts);
  if (acGo(ac, row, USEC(ts)))
    return (1);

  /* the application */
  if (!(ta = malloc(sizeof (*ta))))
    return (1);
  ta->c = chanOpen(c);
  ta->d = chanOpen(d);
  ta->putters = x[wPutters];
  ta->getters = x[wGetters];
  if (pthread_create(&p, 0, tally, ta))
    return (1);
  pthread_detach(p);
  for (j = 0; j < x[wPutters] + x[wGetters]; ++j) {
    if (!(th = malloc(sizeof (*th))))
      return (1);
    th->c = chanOpen(c);
    th->d = chanOpen(d);
    th->self = par.self;
    th->i = j < x[wPutters] ? j : j - x[wPutters];
    th->items = x[wItems];
    th->octets = x[wOctets];
    if (pthread_create(&p, 0, j < x[wPutters] ? putter : getter, th))
      return (1);
    pthread_detach(p);
  }

  /* the seat: until the chain has ended and it has carried any behind there */
  for (; ; ) {
    clock_gettime(CLOCK_MONOTONIC, &ts);
    Blocked = 0;
    wait = acWork(ac, USEC(ts));
    g = chanStrBlbAcFLSOdo(s);
    if (g & chanStrBlbAcFLSOstop) {
      fprintf(stderr, "seat %u: no memory to go on as the others did\n", par.self);
      return (1);
    }
    if (g & chanStrBlbAcFLSOend && !Over) {
      Over = 1;
      fprintf(stderr, "seat %u: the end\n", par.self);
    }
    if (wait == -1)
      break;
    if (g & chanStrBlbAcFLSOwork)
      continue;
    /* one datagram a socket, then acWork: what acInput has to say waits for it */
    for (k = i = 0; i < ins; ++i)
      if ((l = recvfrom(in[i], b, acPar(ac)->dgramMax + 1, 0, 0, 0)) >= 0) {
        clock_gettime(CLOCK_MONOTONIC, &ts);
        acInput(ac, b, l, USEC(ts));
        k = 1;
      }
    if (k)
      continue;
    FD_ZERO(&r);
    FD_ZERO(&w);
    FD_SET(Wake[0], &r);
    m = Wake[0];
    for (i = 0; i < ins; ++i) {
      FD_SET(in[i], &r);
      if (in[i] > m)
        m = in[i];
    }
    if (Blocked & 1) {
      FD_SET(Out4, &w);
      if (Out4 > m)
        m = Out4;
    }
    if (Blocked & 2) {
      FD_SET(Out6, &w);
      if (Out6 > m)
        m = Out6;
    }
    if (Blocked)
      wait = acPar(ac)->tickMs < 1000 ? acPar(ac)->tickMs * 1000L : 1000000L;
    if (wait > 1000000L)
      wait = 1000000L;
    tv.tv_sec = wait / 1000000L;
    tv.tv_usec = wait % 1000000L;
    if (select(m + 1, &r, &w, 0, &tv) > 0 && FD_ISSET(Wake[0], &r))
      while (read(Wake[0], b, acPar(ac)->dgramMax) > 0)
        ;
  }
  acCounters(ac, &n);
  fprintf(stderr, "seat %u: quiet; trains lost %u, passes past their tick %u, sends the host refused %lu, links without it %u\n"
         ,par.self, n.loss, n.passLong, Lost, Outside);
  acFree(ac);
  free(b);
  free(To);
  free(ToLen);
  if (!(q = malloc(chanBlb_tSize(DONE))))
    return (1);
  q->l = DONE;
  memset(q->b, 0, DONE);
  q->b[0] = 'q';
  PUT32(q->b + 5, Outside);
  chanOp(0, d, (void **)&q, chanOpPut);
  chanClose(d);
  chanClose(c);
  /* a tool that keeps a thread of its own, as the thread sanitizer does, keeps the
   * process too, and the operator waits for its end: kill it once it has said it is
   * quiet */
  pthread_exit(0);
}

int
main(
  int argc
 ,char **argv
){
  struct acPar par;
  unsigned char deal[4 * wCnt];
  unsigned char genesis[AC_HASH_MAX];
  unsigned char row[1 + AC_PSK + AC_HASH_MAX + 4];
  unsigned char *psk;                   /* [n * n]: a pair's secret, at both its places */
  unsigned char *pub;                   /* [n] */
  char **bindTo;                        /* [n] */
  char **reach;                         /* [from * n + to] */
  char **exec;                          /* [n]: 0, forked here */
  char *file;
  char *q;
  int *up;
  int *down;
  pid_t *pid;
  unsigned int (*load)[3];              /* [n]: putters, items, getters */
  unsigned int (*did)[2];               /* [n * putters]: what each Put, and at got its first item's place */
  unsigned char *got;                   /* an item each: 1 gotten, 2 kept */
  unsigned char *quiet;                 /* [n]: it said it was */
  unsigned int *outside;                /* [n]: the links that went on without it */
  unsigned int *last;                   /* [n * putters]: to one getter, one past the last item of each */
  unsigned long items;
  unsigned long dups;
  unsigned long strays;
  unsigned long gots;
  unsigned long puts;
  unsigned long order;
  unsigned long keeps;
  unsigned int loads;
  unsigned int port;
  unsigned int max;
  unsigned int octets;
  unsigned int most;                    /* the most putters a seat has */
  unsigned int n;
  unsigned int i;
  unsigned int j;
  unsigned int k;
  int global;
  int gone;                             /* a seat is */
  int loose;                            /* the order may not be one: see below */
  int o;

  memset(&par, 0, sizeof (par));
  par.commit = par.kdf = &Commit;
  par.sign = &Sign;
  par.bwLimit = 2500000;
  par.dgramMax = 1232;
  par.mlsS = 8;
  port = 42000;
  max = 8;
  octets = 64;
  global = 0;
  file = 0;
  load = 0;
  loads = 0;
  signal(SIGPIPE, SIG_IGN);             /* a link's end is read, never a signal */
  while ((o = getopt(argc, argv, "A:W:L:S:D:B:d:R:I:s:gx:b:w:p:o:l")) != -1)
    switch (o) {
    case 'A': par.abandon = atoi(optarg); break;
    case 'W': par.bwLimit = strtoul(optarg, 0, 10); break;
    case 'L': par.delayMs = atoi(optarg); break;
    case 'S':
      par.hostMs = atoi(optarg);
      par.rowHostMs = (q = strchr(optarg, '/')) ? atoi(q + 1) : 0;
      break;
    case 'D': par.lossPct = atoi(optarg); break;
    case 'B': par.burstMs = atoi(optarg); break;
    case 'd': par.dgramMax = atoi(optarg); break;
    case 'R': par.retention = strtoul(optarg, 0, 10); break;
    case 'I': par.igrTable = atoi(optarg); break;
    case 's': par.mlsS = atoi(optarg); break;
    case 'g': global = 1; break;
    case 'x': max = atoi(optarg); break;
    case 'b':
      if ((octets = atoi(optarg)) < ITEM)
        goto usage;
      break;
    case 'w':
      if (!(load = realloc(load, (loads + 1) * sizeof (*load)))
       || sscanf(optarg, "%u,%u,%u", &load[loads][0], &load[loads][1], &load[loads][2]) != 3)
        goto usage;
      ++loads;
      break;
    case 'p':
      if (!(port = atoi(optarg)) || port > 65535)
        goto usage;
      break;
    case 'o': file = optarg; break;
    case 'l':
      if (argc != 2)
        goto usage;
      return (seat(1, 0));
    default:
      goto usage;
    }
  if (argc - optind != 2)
    goto usage;
  n = par.n = atoi(argv[optind]);
  par.t = atoi(argv[optind + 1]);
  if (acDerive(&par)) {
    fprintf(stderr, "no seat of these: see agreementChain's acSize\n");
    return (1);
  }

  if (!(psk = calloc(n * n, AC_PSK))
   || !(pub = calloc(n, AC_HASH_MAX))
   || !(bindTo = calloc(n, sizeof (*bindTo)))
   || !(reach = calloc(n * n, sizeof (*reach)))
   || !(exec = calloc(n, sizeof (*exec)))
   || !(up = malloc(n * sizeof (*up)))
   || !(down = malloc(n * sizeof (*down)))
   || !(pid = malloc(n * sizeof (*pid)))
   || !(load = realloc(load, (n > loads ? n : loads) * sizeof (*load))))
    goto memory;
  if (!loads)
    for (; loads < n; ++loads) {
      load[loads][0] = loads <= par.t;
      load[loads][1] = loads <= par.t ? 20 : 0;
      load[loads][2] = loads > par.t;
    }
  for (; loads < n; ++loads)
    memcpy(load[loads], load[loads - 1], sizeof (*load));
  for (most = i = j = k = 0; i < n; ++i) {
    if (load[i][0] > most)
      most = load[i][0];
    j += load[i][0] && !load[i][2];
    k += load[i][2];
  }
  if (j <= par.t || !k) {
    fprintf(stderr, "-w: more than t seats must only Put, as they ask for the end, and one must Get\n");
    return (1);
  }

  /* where each seat is: on the loopback, or as the configuration says */
  if (!file && port + n > 65536)
    goto usage;
  if (!file)
    for (i = 0; i < n; ++i) {
      if (!(bindTo[i] = malloc(sizeof ("127.0.0.1:4294967295"))))
        goto memory;
      sprintf(bindTo[i], "127.0.0.1:%u", port + i);
      for (j = 0; j < n; ++j)
        reach[j * n + i] = bindTo[i];
    }
  else {
    FILE *f;
    char line[4096];
    char word[8];
    char addr[1024];
    char by[8];
    char from[1024];
    char more[2];
    char *p;
    int at;

    if (!(f = fopen(file, "r"))) {
      perror(file);
      return (1);
    }
    while (fgets(line, sizeof (line), f)) {
      line[strcspn(line, "\r\n")] = 0;
      if (sscanf(line, " exec %u %n", &i, &at) == 1 && i < n && line[at]) {
        if (!(exec[i] = malloc(strlen(line + at) + 1)))
          goto memory;
        strcpy(exec[i], line + at);
        continue;
      }
      line[strcspn(line, "#")] = 0;
      if ((o = sscanf(line, "%7s %u %1023s %7s %1023s %1s", word, &i, addr, by, from, more)) <= 0)
        continue;
      if (i >= n || (strcmp(word, "bind") ? strcmp(word, "reach") || (o != 3 && (o != 5 || strcmp(by, "from"))) : o != 3)
       || !(q = malloc(strlen(addr) + 1))) {
refused:
        fprintf(stderr, "%s: %s: not bind S host:port, reach S host:port [from F,...] or exec S command\n", file, line);
        return (1);
      }
      strcpy(q, addr);
      if (*word == 'b')
        bindTo[i] = q;
      else if (o == 3)
        for (j = 0; j < n; ++j)
          reach[j * n + i] = q;
      else
        for (p = from; ; ++p) {
          char *z;

          j = strtoul(p, &z, 10);
          if (z == p || (*z && *z != ',') || j >= n)
            goto refused;
          reach[j * n + i] = q;
          if (!*(p = z))
            break;
        }
    }
    fclose(f);
    for (i = 0; i < n; ++i)
      for (j = 0; j < n; ++j)
        if (!bindTo[i] || (i != j && !reach[j * n + i])) {
          fprintf(stderr, "%s: seat %u binds nothing, or seat %u does not reach it\n", file, i, j);
          return (1);
        }
  }

  /* every seat on a pair of pipes, forked here or its command's */
  for (i = 0; i < n; ++i) {
    int u[2];
    int d[2];

    if (pipe(u) || pipe(d) || (pid[i] = fork()) < 0) {
      perror("fork");
      return (1);
    }
    if (!pid[i]) {
      close(u[0]);
      close(d[1]);
      for (j = 0; j < i; ++j) {
        close(up[j]);
        close(down[j]);
      }
      if (!exec[i])
        exit(seat(u[1], d[0]));
      if (dup2(d[0], 0) < 0 || dup2(u[1], 1) < 0)
        _exit(127);
      close(u[1]);
      close(d[0]);
      signal(SIGPIPE, SIG_DFL);
      execl("/bin/sh", "sh", "-c", exec[i], (char *)0);
      _exit(127);
    }
    close(u[1]);
    close(d[0]);
    up[i] = u[0];
    down[i] = d[1];
  }

  /* the deal, made once the seats are: one forked here holds no row but its own */
  memset(deal, 0, sizeof (deal));
  PUT32(deal + 4 * wN, par.n);
  PUT32(deal + 4 * wT, par.t);
  PUT32(deal + 4 * wW, par.bwLimit);
  PUT32(deal + 4 * wL, par.delayMs);
  PUT32(deal + 4 * wS, par.hostMs);
  PUT32(deal + 4 * wSr, par.rowHostMs);
  PUT32(deal + 4 * wD, par.lossPct);
  PUT32(deal + 4 * wB, par.burstMs);
  PUT32(deal + 4 * wd, par.dgramMax);
  PUT32(deal + 4 * wRh, par.retention >> 16 >> 16);
  PUT32(deal + 4 * wRl, par.retention);
  PUT32(deal + 4 * wA, par.abandon);
  PUT32(deal + 4 * wI, par.igrTable);
  PUT32(deal + 4 * ws, par.mlsS);
  PUT32(deal + 4 * wGlobal, global);
  PUT32(deal + 4 * wMax, max);
  PUT32(deal + 4 * wOctets, octets);
  PUT32(deal + 4 * wMark, MARK);
  for (i = 0; i < n; ++i) {
    PUT32(deal + 4 * wPutters, load[i][0]);
    PUT32(deal + 4 * wItems, load[i][1]);
    PUT32(deal + 4 * wGetters, load[i][2]);
    PUT32(deal + 4 * wSelf, i);
    if (!writeAll(down[i], deal, sizeof (deal)))
      goto link;
    for (j = i + 1; j < n; ++j) {
      arc4random_buf(psk + (i * n + j) * AC_PSK, AC_PSK);
      memcpy(psk + (j * n + i) * AC_PSK, psk + (i * n + j) * AC_PSK, AC_PSK);
    }
  }
  for (i = 0; i < n; ++i)
    if (!readAll(up[i], row, 4) || GET32(row) != MARK || !readAll(up[i], pub + i * AC_HASH_MAX, par.signSz))
      goto link;
  for (i = 0; i < n; ++i)
    for (j = 0; j < n; ++j) {
      q = i == j ? bindTo[i] : reach[i * n + j];
      row[0] = j;
      memcpy(row + 1, psk + (i * n + j) * AC_PSK, AC_PSK);
      memcpy(row + 1 + AC_PSK, pub + j * AC_HASH_MAX, par.signSz);
      PUT32(row + 1 + AC_PSK + par.signSz, strlen(q));
      if (!writeAll(down[i], row, 1 + AC_PSK + par.signSz + 4) || !writeAll(down[i], q, strlen(q)))
        goto link;
    }
  wipe(row, sizeof (row));
  wipe(psk, (unsigned long)n * n * AC_PSK);
  for (i = 0; i < n; ++i)
    if (!readAll(up[i], row, 1) || *row != 'r')
      goto link;
  arc4random_buf(genesis, par.commitSz);
  /* from the first of these there are seats that have the go, so one that is gone
   * is one of t */
  for (i = 0; i < n; ++i)
    writeAll(down[i], genesis, par.commitSz);

  /* what each seat's threads did and what it kept, to its link's end */
  if (!(did = calloc((unsigned long)n * most, sizeof (*did)))
   || !(last = calloc((unsigned long)n * most, sizeof (*last)))
   || !(quiet = calloc(n, 1))
   || !(outside = calloc(n, sizeof (*outside))))
    goto memory;
  for (items = 0, i = 0; i < n; ++i)
    for (j = 0; j < load[i][0]; ++j) {
      did[i * most + j][1] = items;
      items += load[i][1];
    }
  if (!(got = calloc(items + 1, 1)))
    goto memory;
  dups = strays = gots = puts = order = keeps = 0;
  for (i = 0; i < n; ++i) {
    unsigned char *b;
    unsigned char l[4];
    unsigned long w;

    while (readAll(up[i], l, 4)) {
      if ((w = GET32(l)) < DONE || !(b = malloc(w)) || !readAll(up[i], b, w))
        break;
      j = GET32(b + 1);
      k = GET32(b + 5);
      if (*b == 'p' && j < load[i][0] && k <= load[i][1]) {
        did[i * most + j][0] = k;
        puts += k;
      } else if (*b == 'q') {
        quiet[i] = 1;
        outside[i] = k;
      } else if (*b == 'g' || *b == 'k') {
        k = (w - DONE) / ITEM;
        if (*b == 'g')
          gots += k;
        else {
          keeps += k;
          if (!outside[i])              /* never gone on without, so not at the end: nothing is its to keep */
            strays += k;
        }
        memset(last, 0, (unsigned long)n * most * sizeof (*last));
        for (j = 0; j < k; ++j) {
          unsigned long f;
          unsigned long p;
          unsigned long m;

          f = GET32(b + DONE + j * ITEM);
          p = GET32(b + DONE + j * ITEM + 4);
          m = GET32(b + DONE + j * ITEM + 8);
          if (f >= n || p >= load[f][0] || m >= load[f][1] || (*b == 'k' && f != i)) {
            ++strays;
            continue;
          }
          if (got[did[f * most + p][1] + m])
            ++dups;
          got[did[f * most + p][1] + m] = *b == 'g' ? 1 : 2;
          if (*b == 'g' && m < last[f * most + p])
            ++order;
          last[f * most + p] = m + 1;
        }
      }
      free(b);
    }
  }
  /* A seat gone had what is not known: what it Put, and of the others' what it
   * got.  And in global mode a getter has each putter's items in their order, but
   * where a process that Gets was gone on without: what it had not taken went
   * back.  Which items those were is not told here, so one such excuses all */
  for (gone = loose = 0, i = 0; i < n; ++i) {
    int st;

    close(up[i]);

    if (!quiet[i]) {
      fprintf(stderr, "seat %u: its link ended before it was quiet\n", i);
      gone = 1;
    }
    if (load[i][2] && (!quiet[i] || outside[i]))
      loose = 1;
    while ((o = waitpid(pid[i], &st, 0)) < 0 && errno == EINTR)
      ;
    if (quiet[i] && (o < 0 || !WIFEXITED(st) || WEXITSTATUS(st))) {
      fprintf(stderr, "seat %u was quiet, and then failed\n", i);
      gone = 1;
    }
  }
  for (items = 0, i = 0; i < n; ++i)
    for (j = 0; j < load[i][0]; ++j)
      for (k = 0; k < load[i][1]; ++k)
        if (!got[did[i * most + j][1] + k]) {
          if (k < did[i * most + j][0])
            ++items;                    /* Put, and neither */
        } else if (quiet[i] && k >= did[i * most + j][0])
          ++strays;                     /* either, and its Put was refused */
  printf("%lu Put, %lu gotten, %lu kept, %lu unaccounted for, %lu twice, %lu not as Put", puts, gots, keeps, items, dups, strays);
  if (global)
    printf(", %lu after a later one%s", order, order && loose ? " as may be" : "");
  printf("%s\n", gone ? "; a seat is not heard from, and what it had is not known" : "");
  return (gone || items || dups || strays || (global && order && !loose));

link:
  wipe(row, sizeof (row));
  wipe(psk, (unsigned long)n * n * AC_PSK);
  fprintf(stderr, "seat %u: its link ended, or said what no seat does, before the go\n", i);
  return (1);
memory:
  fprintf(stderr, "no memory\n");
  return (1);
usage:
  fprintf(stderr, "usage: chanStrBlbAcFLSO -A ticks [-W bits_per_s] [-L ms] [-S ms[/ms]] [-D pct] [-B ms] [-d bytes] [-R bytes]"
                  " [-I entries] [-s exp]\n"
                  "         [-g] [-x max] [-b octets] [-w putters,items,getters]... [-p baseport | -o configuration] N t\n"
                  "       chanStrBlbAcFLSO -l\n");
  return (1);
}
