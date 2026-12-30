/*
 * pthreadChannel - an implementation of channels for pthreads
 * Copyright (C) 2016-2024 G. David Butler <gdb@dbSystems.com>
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

/*
 * Runs the real chan.c through every order its threads can take, and judges each end.
 *
 * A test sees the orders that happen, a model sees them all but is not the code. Here the code is compiled against
 * the pthread.h beside this file. Each thread has a stack of its own in one region of memory, and only one runs: till
 * its next lock, trylock, unlock of a Channel, sleep or allocation. There the region is saved, and each thread that
 * can go on is tried in turn from the same state. A state met before is not gone through again.
 *
 * What it says is of that scenario, not of all programs, and only that far. It does not see:
 *  what POSIX leaves to the system (it is the system), a cancel anywhere but in a wait,
 *  or two threads at once in what no lock guards but by comparing what their next steps touch (RACE).
 *
 * Reads scenarios, one a line: the Channels, a bar, the threads (see scenes.txt)
 *  a Channel: 0 the Store built in, 2 a FIFO of 2, L2 a FLSO that starts at 2, Z2 shuts at its 2nd operation,
 *    V0 to V3 opens and closes at each call of its wake,
 *    V4 does and shuts at its 2nd operation, V5 at its 2nd wake; then .1 has 1 item, s is shut
 *  a thread: calls joined by ;
 *  a call: o chanOne, a chanAll; ~ with a timeout, - that does not wait; then entries joined by ,
 *    or x0 chanShut of Channel 0, w0 the wake of the Store of Channel 0
 *  an entry: G Get, P Put, g and p monitors of demand for them, s a monitor of shut; and its Channel
 *
 * Options
 *  -c  each thread closes its Channels, the last one frees them
 *  -m  an allocation may fail, once
 *  -s  a wait may end though nobody signaled, once
 *  -x  a thread may be cancelled in a wait, once
 *  -l<n>  give up a scenario at n states: INCOMPLETE, which says nothing
 *  -r<n>  do not try all, walk n times at random: for what is too big; -S<n> other walks
 *  -v  show the steps that lead to a failure
 *
 * Ends with 0 if none is BAD.
 */

#include "pthread.h" /* first: glibc's own is kept out by it */
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "chanCheck.h"

#define HeapZ 16384 /* bytes */
#define StackZ 32768
#define BlockN 56   /* allocations at once */
#define PreN 5      /* items of a Channel before the threads: 4 and one for the judge */
#define ItemB 16    /* so many are not of a thread */
#define ItemN (ItemB + MaxT * MaxK * MaxN)
#define MainO 99    /* owner, when it is no thread */
#define StepN 3900  /* of a walk */

/* where a thread stands */
enum {
  atStart = 1
 ,atLock
 ,atTry
 ,atUnlock
 ,atSleep
 ,atAlloc
 ,atEnd
};

/* and how it can go on */
enum {
  goOn
 ,goTimeout
 ,goSpurious
 ,goFail
 ,goCancel
 ,goCnt
};
#define CANCELLED (-9)

/* what became of an item */
#define itPut 1
#define itGot 2
#define itNot 4 /* its Put was not done */

/* All that a step can change is in here, so a state is a copy of what is used of it */
struct state {
  struct {
    char *sp;
    void *at;          /* the mutex or condition it stands at */
    void *ts;          /* its thread specific */
    void (*hf)(void *);/* its cleanup handler */
    void *ha;
    int k;             /* where it stands */
    int r;             /* what the call it stands in will return */
    int q;             /* its call */
    int in;            /* 1 in chanOne or chanAll, 2 in a wait */
  } t[MaxT];
  void *c[MaxC];
  int blocks;
  int spurious;        /* have been */
  int failed;
  int cancelled;
  unsigned char ord[8];         /* order of arrival, of those that wait: 1 the first */
  unsigned char slept[8];
  unsigned char operated[8];
  unsigned char other[8][4];    /* sides that waited at a Channel when a thread locked it, a bit each */
  unsigned int bo[BlockN];      /* allocations, by offset */
  unsigned int bz[BlockN];
  unsigned char item[ItemN];
  unsigned char last[MaxT][MaxC][MaxT + 1]; /* got by a thread, from a Channel, of a thread: the last call */
};

static union {
  long align[(sizeof (struct state) + HeapZ + 64 + MaxT * StackZ) / sizeof (long) + 1];
  struct {
    struct state s;
    char heap[HeapZ];
    char gap[64];
    char stack[MaxT][StackZ];
  } r;
} Region;
#define S (&Region.r.s)
#define Heap (Region.r.heap)
#define TOP(t) ((char *)((unsigned long)(Region.r.stack[t] + StackZ) & ~63UL))

static char Why[1024];
static int Bad;
static void *MainSp;
static void (*KeyD)(void *);
static struct call Call[MaxT][MaxK];
static int CallN[MaxT];
static int KindC[MaxC];
static int SizeC[MaxC];
static int PreC[MaxC];
static int ShutC[MaxC];
static unsigned int HeapM; /* used, at most */
static int Me = -1;        /* the thread that runs */
static int Nt;
static int Nc;
static int OptC;
static int OptM;
static int OptS;
static int OptX;

static void
fail(
  const char *f
 ,...
){
  va_list l;

  if (Bad)
    return;
  Bad = 1;
  va_start(l, f);
  vsprintf(Why, f, l);
  va_end(l);
}

/************************************** from one stack to another **************************************/

void ckSwitch(void *save, void *to);

#ifdef __APPLE__
#define SWITCH ".text\n.p2align 4\n.globl _ckSwitch\n_ckSwitch:\n"
#else
#define SWITCH ".text\n.p2align 4\n.globl ckSwitch\nckSwitch:\n"
#endif

#if defined(__aarch64__)
__asm__(SWITCH
"sub sp,sp,#160\n"
"stp x19,x20,[sp]\n"
"stp x21,x22,[sp,#16]\n"
"stp x23,x24,[sp,#32]\n"
"stp x25,x26,[sp,#48]\n"
"stp x27,x28,[sp,#64]\n"
"stp x29,x30,[sp,#80]\n"
"stp d8,d9,[sp,#96]\n"
"stp d10,d11,[sp,#112]\n"
"stp d12,d13,[sp,#128]\n"
"stp d14,d15,[sp,#144]\n"
"mov x9,sp\n"
"str x9,[x0]\n"
"mov sp,x1\n"
"b 1f\n");
__asm__(
"1:\n"
"ldp x19,x20,[sp]\n"
"ldp x21,x22,[sp,#16]\n"
"ldp x23,x24,[sp,#32]\n"
"ldp x25,x26,[sp,#48]\n"
"ldp x27,x28,[sp,#64]\n"
"ldp x29,x30,[sp,#80]\n"
"ldp d8,d9,[sp,#96]\n"
"ldp d10,d11,[sp,#112]\n"
"ldp d12,d13,[sp,#128]\n"
"ldp d14,d15,[sp,#144]\n"
"add sp,sp,#160\n"
"ret\n");
#define FrameZ 160
#define FrameR 88
#elif defined(__x86_64__)
__asm__(SWITCH
"pushq %rbp\n"
"pushq %rbx\n"
"pushq %r12\n"
"pushq %r13\n"
"pushq %r14\n"
"pushq %r15\n"
"movq %rsp,(%rdi)\n"
"movq %rsi,%rsp\n"
"popq %r15\n"
"popq %r14\n"
"popq %r13\n"
"popq %r12\n"
"popq %rbx\n"
"popq %rbp\n"
"ret\n");
#define FrameZ 64
#define FrameR 48
#else
#error "write ckSwitch for this processor"
#endif

/* the thread stops here, for the search to choose who goes on */
static void
stop(
  int k
 ,void *at
){
  S->t[Me].k = k;
  S->t[Me].at = at;
  ckSwitch(&S->t[Me].sp, MainSp);
}

/************************************** allocation **************************************/

/* what is allocated in a step is not known to any other thread in it */
static unsigned int NewO[16];
static unsigned int NewZ[16];
static unsigned int NewN;

static int
block(
  void *v
){
  unsigned int o;
  int i;

  o = (char *)v - Heap;
  for (i = 0; i < S->blocks; ++i)
    if (S->bo[i] == o)
      return (i);
  return (-1);
}

static void
memFree(
  void *v
){
  int i;

  if (!v)
    return;
  if ((i = block(v)) < 0) {
    fail("FREE: T%d frees what is not allocated", Me);
    return;
  }
  memset(Heap + S->bo[i], 0, S->bz[i]);
  for (--S->blocks; i < S->blocks; ++i) {
    S->bo[i] = S->bo[i + 1];
    S->bz[i] = S->bz[i + 1];
  }
  S->bo[i] = S->bz[i] = 0;
}

static void *
memRealloc(
  void *v
 ,unsigned long z
){
  unsigned int n;
  unsigned int o;
  int i;
  int j;

  if (OptM && Me >= 0) {
    stop(atAlloc, 0);
    if (S->t[Me].r) {
      S->t[Me].r = 0;
      return (0);
    }
  }
  n = (z + 7) & ~7UL;
  o = 0;
  for (i = 0; i < S->blocks; ++i) {
    if (S->bo[i] >= o + n + 8)
      break;
    o = S->bo[i] + S->bz[i] + 8;
  }
  if (o + n + 8 > HeapZ || S->blocks == BlockN) {
    fail("the heap of chanCheck is too small");
    return (0);
  }
  for (j = S->blocks++; j > i; --j) {
    S->bo[j] = S->bo[j - 1];
    S->bz[j] = S->bz[j - 1];
  }
  S->bo[i] = o;
  S->bz[i] = n;
  if (NewN < sizeof (NewO) / sizeof (NewO[0])) {
    NewO[NewN] = o;
    NewZ[NewN++] = n;
  }
  if (HeapM < o + n)
    HeapM = o + n;
  memset(Heap + o, 0xA5, n);
  if (v) {
    if ((i = block(v)) < 0) {
      fail("FREE: T%d reallocates what is not allocated", Me);
      return (Heap + o);
    }
    memcpy(Heap + o, v, S->bz[i] < z ? S->bz[i] : z);
    memFree(v);
  }
  return (Heap + o);
}

/************************************** every access to memory **************************************/

/* From one state each thread that can takes a step. If the steps of two touch the same memory, one to write,
 * nothing keeps them from doing so at once: unless both stand at the same mutex, as then one is after the other.
 */
static struct {
  unsigned int n; /* the state */
  unsigned char r;
  unsigned char w;
} Touched[sizeof (Region) / 4];
static unsigned int StateN;
static void *At[MaxT];
static int Watch;
static int RaceT = -1;
static int RaceO;
static int RaceZ;

static void
touch(
  const void *v
 ,unsigned long n
 ,int w
){
  unsigned long o;
  unsigned long b;
  unsigned int h;
  unsigned int i;
  int t;

  if (!Watch || (o = (const char *)v - (const char *)&Region) >= sizeof (Region))
    return;
  RaceZ = 0;
  if ((const char *)v >= Heap && (const char *)v < Heap + HeapZ) {
    h = (const char *)v - Heap;
    for (i = 0; i < (unsigned int)S->blocks && (h < S->bo[i] || h + n > S->bo[i] + S->bz[i]); ++i);
    if (i == (unsigned int)S->blocks) {
      fail("FREE: T%d touches what is not allocated", Me);
      return;
    }
    b = i;
    for (i = 0; i < NewN; ++i)
      if (h >= NewO[i] && h < NewO[i] + NewZ[i])
        return;
    i = b;
  } else {
    h = 0;
    i = BlockN;
  }
  for (b = 0; b < n; b += 4) {
    unsigned long x;

    x = (o + b) / 4;
    if (Touched[x].n != StateN) {
      Touched[x].n = StateN;
      Touched[x].r = Touched[x].w = 0;
    }
    if (w)
      Touched[x].w |= 1 << Me;
    else
      Touched[x].r |= 1 << Me;
    for (t = 0; t < Nt; ++t)
      if (t != Me && (Touched[x].w >> t & 1 || (w && Touched[x].r >> t & 1)) && !(At[t] && At[t] == At[Me])) {
        RaceT = t;
        RaceO = i < BlockN ? (int)(h - S->bo[i]) : -1;
        RaceZ = i < BlockN ? (int)S->bz[i] : 0;
      }
  }
}

/* what -fsanitize=thread calls */
#define TSAN(N) \
void __tsan_read##N(void *); \
void __tsan_write##N(void *); \
void __tsan_unaligned_read##N(void *); \
void __tsan_unaligned_write##N(void *); \
void __tsan_read##N(void *v) { touch(v, N, 0); } \
void __tsan_write##N(void *v) { touch(v, N, 1); } \
void __tsan_unaligned_read##N(void *v) { touch(v, N, 0); } \
void __tsan_unaligned_write##N(void *v) { touch(v, N, 1); }
TSAN(1)
TSAN(2)
TSAN(4)
TSAN(8)
TSAN(16)
#undef TSAN
void __tsan_init(void);
void __tsan_func_entry(void *);
void __tsan_func_exit(void);
void __tsan_read_range(void *, unsigned long);
void __tsan_write_range(void *, unsigned long);
void *__tsan_memset(void *, int, unsigned long);
void *__tsan_memcpy(void *, const void *, unsigned long);
void *__tsan_memmove(void *, const void *, unsigned long);
void __tsan_init(void) { }
void __tsan_func_entry(void *v) { (void)v; }
void __tsan_func_exit(void) { }
void __tsan_read_range(void *v, unsigned long n) { touch(v, n, 0); }
void __tsan_write_range(void *v, unsigned long n) { touch(v, n, 1); }
void *__tsan_memset(void *v, int c, unsigned long n) { touch(v, n, 1); return (memset(v, c, n)); }
void *__tsan_memcpy(void *d, const void *s, unsigned long n) { touch(d, n, 1); touch(s, n, 0); return (memcpy(d, s, n)); }
void *__tsan_memmove(void *d, const void *s, unsigned long n) { touch(d, n, 1); touch(s, n, 0); return (memmove(d, s, n)); }

/************************************** pthread.h **************************************/

#define MUTEX 0x4d4d4d4d
#define COND 0x43434343

/* a thread begins to wait, or no longer does */
static void
arrive(
  int t
 ,int in
){
  int i;
  int n;

  if (S->ord[t])
    for (i = 0; i < Nt; ++i)
      if (S->ord[i] > S->ord[t])
        --S->ord[i];
  S->ord[t] = 0;
  if (in) {
    n = 1;
    for (i = 0; i < Nt; ++i)
      if (S->ord[i])
        ++n;
    S->ord[t] = n;
  }
}

static int
isMutex(
  pthread_mutex_t *m
){
  int i;

  if (m->k != MUTEX) {
    fail("MUTEX: T%d uses what is not one, or no longer", Me);
    return (0);
  }
  if (Me >= 0 && S->t[Me].in && S->operated[Me] && m->o != Me + 1)
    for (i = 0; i < Nc; ++i)
      if (appIsMutex(S->c[i], m))
        fail("TOUCH: T%d locks Channel %d after it operated: its last user may have closed it", Me, i);
  return (1);
}

/* it has a lock: if of a Channel, who waits there */
static void
locked(
  pthread_mutex_t *m
){
  const struct call *q;
  int w;
  int x;
  int i;
  int j;

  w = Watch;
  Watch = 0;
  for (x = 0; x < Nc; ++x) if (appIsMutex(S->c[x], m)) {
    S->other[Me][x] = 0;
    for (i = 0; i < Nt; ++i) if (i != Me && S->ord[i]) {
      q = &Call[i][S->t[i].q];
      for (j = 0; j < q->n; ++j)
        if (q->c[j] == x && (q->o[j] == opG || q->o[j] == opP) && appLines(S->c[x]) & 1 << q->o[j])
          S->other[Me][x] |= 1 << q->o[j];
    }
  }
  Watch = w;
}

int
ckMutexInit(
  pthread_mutex_t *m
){
  m->k = MUTEX;
  m->o = 0;
  return (0);
}

int
ckMutexDestroy(
  pthread_mutex_t *m
){
  if (m->k != MUTEX)
    fail("MUTEX: T%d destroys what is not one", Me);
  else if (m->o)
    fail("MUTEX: T%d destroys one that is held", Me);
  m->k = 0;
  return (0);
}

int
ckLock(
  pthread_mutex_t *m
){
  if (!isMutex(m))
    return (0);
  if (Me < 0) {
    if (m->o)
      fail("a lock is held though no thread runs");
    m->o = MainO;
    return (0);
  }
  if (m->o == Me + 1) {
    fail("MUTEX: T%d locks what it holds", Me);
    return (0);
  }
  stop(atLock, m);
  locked(m);
  /* its own, before its first sleep: all its places are taken */
  if (S->t[Me].in && !S->slept[Me] && S->t[Me].ts && (void *)m == appMutex(S->t[Me].ts))
    arrive(Me, 1);
  return (0);
}

int
ckTrylock(
  pthread_mutex_t *m
){
  if (!isMutex(m))
    return (0);
  if (Me < 0) {
    m->o = MainO;
    return (0);
  }
  stop(atTry, m);
  if (!S->t[Me].r)
    locked(m);
  return (S->t[Me].r);
}

int
ckUnlock(
  pthread_mutex_t *m
){
  int i;

  if (!isMutex(m))
    return (0);
  if (m->o != (Me < 0 ? MainO : Me + 1)) {
    fail("MUTEX: T%d unlocks what it does not hold", Me);
    return (0);
  }
  if (Me >= 0)
    for (i = 0; i < Nc; ++i)
      if (appIsMutex(S->c[i], m)) {
        stop(atUnlock, m);
        return (0);
      }
  m->o = 0;
  return (0);
}

int
ckCondInit(
  pthread_cond_t *c
){
  c->k = COND;
  c->w = 0;
  return (0);
}

int
ckCondDestroy(
  pthread_cond_t *c
){
  if (c->k != COND)
    fail("COND: T%d destroys what is not one", Me);
  else if (c->w)
    fail("COND: T%d destroys one that is waited on", Me);
  c->k = 0;
  return (0);
}

int
ckSignal(
  pthread_cond_t *c
){
  int t;

  if (c->k != COND)
    fail("COND: T%d signals what is not one, or no longer", Me);
  else if (c->w) {
    t = c->w - 1;
    c->w = 0;
    S->t[t].k = atLock;
    S->t[t].r = 0;
    S->t[t].at = appMutex(S->t[t].ts);
  }
  return (0);
}

static void ended(void);

int
ckWait(
  pthread_cond_t *c
 ,pthread_mutex_t *m
 ,int timed
){
  const struct call *q;
  void (*f)(void *);
  int i;

  if (c->k != COND)
    fail("COND: T%d waits on what is not one", Me);
  if (m->o != Me + 1)
    fail("COND: T%d waits without the mutex", Me);
  if (c->w)
    fail("COND: T%d is the second to wait", Me);
  S->slept[Me] = 1;
  c->w = Me + 1;
  m->o = 0;
  S->t[Me].r = timed;
  S->t[Me].in |= 2;
  stop(atSleep, c);
  S->t[Me].in &= ~2;
  if (S->t[Me].r == CANCELLED) {
    if ((f = S->t[Me].hf)) {
      S->t[Me].hf = 0;
      f(S->t[Me].ha);
      S->t[Me].ha = 0;
    }
    q = &Call[Me][S->t[Me].q];
    for (i = 0; i < q->n; ++i)
      if (q->o[i] == opP)
        S->item[ItemB + (Me * MaxK + S->t[Me].q) * MaxN + i] |= itNot;
    ended();
  }
  return (S->t[Me].r);
}

int
ckKey(
  pthread_key_t *k
 ,void (*f)(void *)
){
  *k = 1;
  KeyD = f;
  return (0);
}

void *
ckGet(
  void
){
  /* the judge makes calls that do not wait, so needs none */
  return (Me < 0 ? 0 : S->t[Me].ts);
}

int
ckSet(
  const void *v
){
  memcpy(&S->t[Me].ts, &v, sizeof (v));
  return (0);
}

int
ckClock(
  struct timespec *s
){
  s->tv_sec = 5;
  s->tv_nsec = 0;
  return (0);
}

void
ckPush(
  void (*f)(void *)
 ,void *a
){
  S->t[Me].hf = f;
  S->t[Me].ha = a;
}

void
ckPop(
  int x
){
  void (*f)(void *);

  f = S->t[Me].hf;
  S->t[Me].hf = 0;
  if (x)
    f(S->t[Me].ha);
  S->t[Me].ha = 0;
}

/************************************** what the threads do, and are told **************************************/

void *
ckChan(
  int c
){
  return (S->c[c]);
}

/* the value of a Put says which one it is */
void *
ckItem(
  int t
 ,int k
 ,int n
){
  return ((void *)(long)(ItemB + (t * MaxK + k) * MaxN + n + 1));
}

void
ckBegin(
  int t
 ,int k
 ,int isOp
){
  arrive(t, 0);
  S->slept[t] = S->operated[t] = 0;
  S->t[t].q = k;
  S->t[t].in = isOp;
}

static void
got(
  int t
 ,int c
 ,void *v
){
  const struct call *q;
  long i;
  int k;
  int n;

  i = (long)v - 1;
  if (i < 0 || i >= ItemN) {
    fail("ITEM: T%d got what nobody put", t);
    return;
  }
  if (S->item[i] & itGot) {
    fail("ITEM: T%d got what was gotten", t);
    return;
  }
  if (S->item[i] & itNot)
    fail("ITEM: T%d got what was not put, its Put was told", t);
  S->item[i] |= itGot;
  if (i < ItemB) {
    k = MaxT;
    n = i + 1;
    if (i / PreN != c)
      fail("ITEM: T%d got from Channel %d what is of another", t, c);
  } else {
    i -= ItemB;
    k = i / (MaxK * MaxN);
    n = i / MaxN % MaxK + 1;
    q = &Call[k][n - 1];
    if (q->c[i % MaxN] != c)
      fail("ITEM: T%d got from Channel %d what is of another", t, c);
  }
  if (S->last[t][c][k] >= n)
    fail("ORDER: T%d got from Channel %d what T%d put earlier than the one before", t, c, k);
  S->last[t][c][k] = n;
}

/* chanOs_t */
enum {
  osNop
 ,osSht
 ,osGet
 ,osPut
 ,osTmo
 ,osUnset = 77
};

/* chanAl_t */
enum {
  alErr
 ,alEvt
 ,alOp
 ,alTmo
};

void
ckEnd(
  int t
 ,int k
 ,unsigned int r
 ,const int *s
 ,void **v
){
  const struct call *q;
  unsigned char *m;
  int r1;
  int event;
  int i;
  int o;

  if (s) for (i = 0; i < Call[t][k].n; ++i) /* a monitor says another waits */
    if ((Call[t][k].o[i] == opGm && s[i] == osGet) || (Call[t][k].o[i] == opPm && s[i] == osPut)) {
      for (o = 0; o < Nt; ++o) if (o != t)
        for (event = 0; event <= S->t[o].q && event < CallN[o]; ++event)
          for (r1 = 0; r1 < Call[o][event].n; ++r1)
            if (Call[o][event].c[r1] == Call[t][k].c[i] && Call[o][event].o[r1] == (Call[t][k].o[i] == opGm ? opP : opG))
              goto waits;
      fail("STATUS: T%d is told another waits at Channel %d, and none did", t, Call[t][k].c[i]);
waits:;
    }
  S->t[t].in = 0;
  arrive(t, 0);
  S->slept[t] = 0;
  if (!s)
    return;
  q = &Call[t][k];
  m = &S->item[ItemB + (t * MaxK + k) * MaxN];
  if (OptM && !r) { /* an allocation failed: nothing was done */
    for (i = 0; i < q->n; ++i)
      if (q->o[i] == opP)
        m[i] |= itNot;
    return;
  }
  if (q->f == 'o') {
    if (r < 1 || r > (unsigned int)q->n) {
      fail("STATUS: T%d chanOne returned %u", t, r);
      return;
    }
    for (i = 0; i < q->n; ++i) {
      o = q->o[i];
      if (o == opP && !(i == (int)r - 1 && s[i] == osPut))
        m[i] |= itNot;
      if (o == opG && v[i] && !(i == (int)r - 1 && s[i] == osGet))
        fail("STATUS: T%d chanOne got, and does not say so", t);
      if (i != (int)r - 1) {
        if (s[i] != osUnset)
          fail("STATUS: T%d chanOne set the status of another entry", t);
      } else if (s[i] == osTmo) {
        if (i || !q->w)
          fail("STATUS: T%d chanOne timeout that can not be", t);
      } else if (s[i] == osGet && o == opG)
        got(t, q->c[i], v[i]);
      else if (s[i] == osPut && o == opP)
        m[i] |= itPut;
      else if (s[i] != osSht && !(s[i] == osGet && o == opGm) && !(s[i] == osPut && o == opPm))
        fail("STATUS: T%d chanOne status %d for a %c", t, s[i], "GPgps"[o]);
    }
    return;
  }
  event = 0;
  for (i = 0; i < q->n; ++i) {
    o = q->o[i];
    if (r == alOp) {
      if (s[i] != (o == opG ? osGet : o == opP ? osPut : osNop))
        fail("STATUS: T%d chanAll operated, status %d for a %c", t, s[i], "GPgps"[o]);
      if (o == opG)
        got(t, q->c[i], v[i]);
      else if (o == opP)
        m[i] |= itPut;
      continue;
    }
    if (o == opP)
      m[i] |= itNot;
    if (o == opG && v[i])
      fail("STATUS: T%d chanAll operated on some", t);
    if (r == alTmo) {
      if (!q->w)
        fail("STATUS: T%d chanAll timeout that can not be", t);
      if (s[i] != osUnset)
        fail("STATUS: T%d chanAll timeout set a status", t);
    } else if (r != alEvt)
      fail("STATUS: T%d chanAll returned %u", t, r);
    else if (s[i] == osSht || (o == opGm && s[i] == osGet) || (o == opPm && s[i] == osPut))
      event = 1;
    else if (s[i] != osNop)
      fail("STATUS: T%d chanAll event, status %d for a %c", t, s[i], "GPgps"[o]);
  }
  if (r == alEvt && !event)
    fail("STATUS: T%d chanAll event, and none is there", t);
}

/* an operation on a Store: it must not pass one that waits there and came first, but when both sides wait */
void
ckStore(
  void *v
 ,int put
){
  const struct call *q;
  int w;
  int x;
  int i;
  int j;

  if (Me < 0 || !S->t[Me].in)
    return;
  S->operated[Me] = 1;
  w = Watch;
  Watch = 0;
  for (x = 0; x < Nc && !appIsStore(S->c[x], v); ++x);
  if (x < Nc && !(appLines(S->c[x]) & 4) && !(S->other[Me][x] & 1 << !put))
    for (i = 0; i < Nt; ++i)
      if (i != Me && S->ord[i] && appInLine(S->c[x], put, S->t[i].ts) && (!S->ord[Me] || S->ord[i] < S->ord[Me])) {
        q = &Call[i][S->t[i].q];
        for (j = 0; j < q->n; ++j)
          if (q->f == 'o' && q->c[j] == x && q->o[j] == (put ? opP : opG))
            fail("OVERTAKE: T%d operates on Channel %d past T%d, in line there and earlier", Me, x, i);
      }
  Watch = w;
}

/* what a Store is told of who waits: one asleep does, and none does where none has asked.
 * Of one between, awake and not yet gone, either may be said.
 * Asked only for its state it is told who is to come: a chanAll may wait for another Channel */
void
ckTold(
  void *v
 ,int nop
 ,int noGet
 ,int noPut
){
  const struct call *q;
  int none;
  int any;
  int w;
  int x;
  int o;
  int i;
  int j;

  if (Me < 0)
    return;
  w = Watch;
  Watch = 0;
  for (x = 0; x < Nc && !appIsStore(S->c[x], v); ++x);
  if (x < Nc) for (o = opG; o <= opP; ++o) {
    none = o == opG ? noGet : noPut;
    any = 0;
    for (i = 0; i < Nt; ++i) if (i != Me && S->ord[i]) {
      q = &Call[i][S->t[i].q];
      for (j = 0; j < q->n; ++j) if (q->c[j] == x && q->o[j] == o) {
        any = 1;
        if (none && !(nop && q->f == 'a') && S->t[i].k == atSleep && ((pthread_cond_t *)S->t[i].at)->w)
          fail("TOLD: the Store of Channel %d, that none waits, and T%d does", x, i);
      }
    }
    if (!any && !none)
      fail("TOLD: the Store of Channel %d, that one waits, and none does", x);
  }
  Watch = w;
}

void
ckWrong(
  const char *s
){
  fail("%s", s);
}

static void
ended(
  void
){
  void *v;
  int i;

  arrive(Me, 0);
  S->slept[Me] = 0;
  S->t[Me].in = 0;
  if (OptC)
    for (i = 0; i < Nc; ++i)
      appClose(S->c[i]);
  S->t[Me].q = MaxK;
  if ((v = S->t[Me].ts)) {
    KeyD(v);
    S->t[Me].ts = 0;
  }
  memset(S->last[Me], 0, sizeof (S->last[Me]));
  stop(atEnd, 0);
  abort();
}

static void
thread(
  void
){
  appRun(Me, CallN[Me], Call[Me]);
  ended();
}

/************************************** a step **************************************/

/* can it go on, so */
static int
can(
  int t
 ,int a
){
  switch (S->t[t].k) {

  case atStart:
  case atTry:
  case atUnlock:
    return (a == goOn);

  case atLock:
    return (!((pthread_mutex_t *)S->t[t].at)->o
     && (a == goOn || (a == goCancel && OptX && !S->cancelled && S->t[t].in & 2)));

  case atSleep:
    return ((a == goTimeout && S->t[t].r == 1)
     || (a == goSpurious && OptS && !S->spurious)
     || (a == goCancel && OptX && !S->cancelled));

  case atAlloc:
    return (a == goOn || (a == goFail && !S->failed));

  }
  return (0);
}

static void
step(
  int t
 ,int a
){
  pthread_mutex_t *m;

  m = S->t[t].at;
  switch (S->t[t].k) {

  case atSleep: /* awake, but it needs the mutex */
    ((pthread_cond_t *)S->t[t].at)->w = 0;
    S->t[t].k = atLock;
    S->t[t].at = appMutex(S->t[t].ts);
    if (a == goTimeout)
      S->t[t].r = ETIMEDOUT;
    else if (a == goSpurious) {
      S->t[t].r = 0;
      S->spurious = 1;
    } else {
      S->t[t].r = CANCELLED;
      S->cancelled = 1;
    }
    return;

  case atLock:
    m->o = t + 1;
    if (a == goCancel) {
      S->t[t].r = CANCELLED;
      S->cancelled = 1;
    }
    break;

  case atTry:
    if (m->o)
      S->t[t].r = EBUSY;
    else {
      S->t[t].r = 0;
      m->o = t + 1;
    }
    break;

  case atUnlock:
    m->o = 0;
    break;

  case atAlloc:
    S->t[t].r = a == goFail;
    if (a == goFail)
      S->failed = 1;
    break;
  }
  Me = t;
  NewN = 0;
  Watch = 1;
  ckSwitch(&MainSp, S->t[t].sp);
  Watch = 0;
  Me = -1;
}

/* before the steps from a state */
static void
from(
  void
){
  int t;

  for (t = 0; t < Nt; ++t)
    At[t] = S->t[t].k == atLock || S->t[t].k == atTry || S->t[t].k == atUnlock ? S->t[t].at : 0;
  ++StateN;
  RaceT = -1;
}

static void
show(
  int t
 ,int a
 ,char *b
){
  static const char *k[] = {"", "starts", "locks", "tries", "unlocks", "sleeps", "allocates", "wakes a Store", "ended"};
  static const char *g[] = {"", " till its timeout", ", and wakes for nothing", ", and that fails", ", and is cancelled"};
  int i;

  b += sprintf(b, "T%d %s", t, k[S->t[t].k]);
  if (S->t[t].k == atLock || S->t[t].k == atTry || S->t[t].k == atUnlock) {
    for (i = 0; i < Nc; ++i)
      if (appIsMutex(S->c[i], S->t[t].at))
        b += sprintf(b, " Channel %d", i);
    for (i = 0; i < Nt; ++i)
      if (S->t[i].ts && S->t[t].at == appMutex(S->t[i].ts))
        b += sprintf(b, " the mutex of T%d", i);
    if (S->t[t].k == atTry && ((pthread_mutex_t *)S->t[t].at)->o)
      b += sprintf(b, ", refused");
  }
  sprintf(b, "%s", g[a]);
}

/* a scenario from its line: 0 it is not one */
static int
parse(
  const char *p
){
  static const char l[] = "GPgps";
  struct call *q;
  char *e;
  const char *o;

  for (Nc = 0; *p && *p != '|'; ++Nc) {
    if (Nc == MaxC)
      return (0);
    KindC[Nc] = *p == 'L' || *p == 'Z' || *p == 'V' ? *p++ : 0;
    PreC[Nc] = ShutC[Nc] = 0;
    if (*p < '0' || *p > '9')
      return (0);
    SizeC[Nc] = strtol(p, &e, 10);
    p = e;
    if (*p == '.') {
      PreC[Nc] = strtol(p + 1, &e, 10);
      p = e;
    }
    if (*p == 's') {
      ShutC[Nc] = 1;
      ++p;
    }
    if (PreC[Nc] >= PreN || *p != ' ')
      return (0);
    for (; *p == ' '; ++p);
  }
  if (!Nc || *p != '|')
    return (0);
  for (++p; *p == ' '; ++p);
  for (Nt = 0; *p; ++Nt) {
    if (Nt == MaxT)
      return (0);
    for (CallN[Nt] = 0;; ++p) {
      if (CallN[Nt] == MaxK)
        return (0);
      q = &Call[Nt][CallN[Nt]++];
      memset(q, 0, sizeof (*q));
      q->f = *p++;
      if (q->f == 'x' || q->f == 'w') {
        if (*p < '0' || *p >= '0' + Nc || (q->f == 'w' && KindC[*p - '0'] != 'V'))
          return (0);
        q->c[0] = *p++ - '0';
      } else if (q->f == 'o' || q->f == 'a') {
        if (*p == '~' || *p == '-')
          q->w = *p++;
        if (*p++ != ':')
          return (0);
        for (;; ++p) {
          if (q->n == MaxN || !*p || !(o = strchr(l, *p)))
            return (0);
          q->o[q->n] = o - l;
          ++p;
          if (*p < '0' || *p >= '0' + Nc)
            return (0);
          q->c[q->n++] = *p++ - '0';
          if (*p != ',')
            break;
        }
      } else
        return (0);
      if (*p != ';')
        break;
    }
    if (*p && *p != ' ')
      return (0);
    for (; *p == ' '; ++p);
  }
  return (Nt != 0);
}

/* the start of a scenario: each thread stands at its first stop */
static void
begin(
  void
){
  int i;
  int j;

  memset(S, 0, sizeof (*S));
  memset(Heap, 0, HeapZ);
  HeapM = 0;
  for (i = 0; i < Nc; ++i) {
    if (!(S->c[i] = appCreate(KindC[i], SizeC[i]))) {
      fail("Channel %d is not created", i);
      return;
    }
    for (j = 0; j < PreC[i]; ++j)
      if (appPut(S->c[i], (void *)(long)(i * PreN + j + 1)))
        S->item[i * PreN + j] = itPut;
      else
        fail("Channel %d has no room for its items", i);
    if (ShutC[i])
      appShut(S->c[i]);
    if (OptC)
      for (j = 1; j < Nt; ++j)
        appOpen(S->c[i]);
  }
  for (i = 0; i < Nt; ++i) {
    memset(Region.r.stack[i], 0, StackZ);
    S->t[i].sp = TOP(i) - FrameZ;
    *(void (**)(void))(S->t[i].sp + FrameR) = thread;
    S->t[i].k = atStart;
  }
  for (i = 0; i < Nt; ++i) {
    from();
    step(i, goOn);
  }
}

/* No thread can go on, but by a timeout or worse. Then
 *  each that sleeps must be right to, each Channel must serve one who comes now, and
 *  once all are shut each thread must end, each item be accounted for and all memory be free.
 */
static void
judge(
  void
){
  struct told o[MaxT];
  char b[1024];
  void *v[MaxC > 8 ? MaxC : 8];
  void *g;
  long x;
  int asleep;
  int l;
  int n;
  int i;
  int t;

  asleep = 0;
  memset(o, 0, sizeof (o));
  for (t = 0; t < Nt; ++t) {
    if (S->t[t].k == atEnd)
      continue;
    if (S->t[t].k == atSleep) {
      asleep = 1;
      o[t].s = 1;
      o[t].q = &Call[t][S->t[t].q];
      o[t].p = S->t[t].ts;
      continue;
    }
    l = 0;
    for (i = 0; i < Nt; ++i) if (S->t[i].k != atEnd) {
      *b = 0;
      show(i, goOn, b + l + 2);
      b[l] = l ? ',' : ' ';
      b[l + 1] = ' ';
      l += 2 + strlen(b + l + 2);
      if (S->t[i].k == atLock)
        l += sprintf(b + l, ", held by T%d", ((pthread_mutex_t *)S->t[i].at)->o - 1);
    }
    b[0] = ' ';
    fail("DEADLOCK:%s", b);
    return;
  }
  for (i = 0; i < Nc; ++i)
    v[i] = S->c[i];
  if (asleep && appJudge(o, Nt, v, Nc, b)) {
    fail("%s", b);
    return;
  }
  if (!OptC) for (i = 0; i < Nc; ++i) {
    x = i * PreN + PreN;
    if ((n = appProbe(S->c[i], (void *)x, &g))) {
      fail(n == 5 ? "PROBE: at rest the Store of Channel %d is told wrong of who is to come" : n == 4 ? "PROBE: at rest Channel %d does not have the state of its Store" : n == 3 ? "PROBE: at rest a monitor of Channel %d is told wrong"
       : n == 1 ? "PROBE: at rest a Get of Channel %d is not served" : "PROBE: at rest a Put of Channel %d is not served", i);
      return;
    }
    if (g == (void *)x)
      S->item[x - 1] = itPut;
    else if (g) {
      x = (long)g - 1;
      if (x < 0 || x >= ItemN || S->item[x] & itGot) {
        fail("ITEM: Channel %d gives what was gotten", i);
        return;
      }
      S->item[x] |= itGot;
    }
  }
  if (!OptC || asleep) {
    for (i = 0; i < Nc; ++i)
      appShut(S->c[i]);
    for (n = 0; n < 20000; ++n) {
      for (t = 0; t < Nt && !can(t, goOn); ++t);
      if (t == Nt)
        break;
      for (; can(t, goOn) && n < 20000; ++n) {
        from();
        step(t, goOn);
        if (Bad)
          return;
      }
    }
    for (t = 0; t < Nt; ++t)
      if (S->t[t].k != atEnd) {
        fail("AFTERSHUT: T%d does not end once all is shut", t);
        return;
      }
  }
  if (!OptC) {
    for (i = 0; i < Nc; ++i) {
      n = appLeft(S->c[i], v, sizeof (v) / sizeof (v[0]));
      while (n--) {
        x = (long)v[n] - 1;
        if (x < 0 || x >= ItemN || S->item[x] & itGot) {
          fail("ITEM: Channel %d holds what was gotten", i);
          return;
        }
        if (S->item[x] & itNot)
          fail("ITEM: Channel %d holds what was not put, its Put was told", i);
        S->item[x] |= itGot;
      }
      appClose(S->c[i]);
      if (Bad)
        return;
    }
    for (i = 0; i < ItemN; ++i) {
      n = i < ItemB ? i / PreN : Call[(i - ItemB) / (MaxK * MaxN)][(i - ItemB) / MaxN % MaxK].c[(i - ItemB) % MaxN];
      if ((S->item[i] & (itPut | itGot)) == itPut && KindC[n] != 'Z' && !(KindC[n] == 'V' && SizeC[n] > 3)) {
        fail("ITEM: one put on Channel %d is lost", n);
        return;
      }
      if (S->item[i] == itGot) {
        fail("ITEM: one is gotten, and its Put was not told");
        return;
      }
    }
  }
  if (S->blocks && !S->failed)
    fail("LEAK: %d allocations are not freed", S->blocks);
}

/************************************** the search **************************************/

struct saved {
  unsigned int i; /* the state */
  unsigned int h; /* of its heap */
  char d[1];
};

static struct saved *
save(
  unsigned int i
){
  struct saved *v;
  char *d;
  unsigned long n;
  int t;

  n = sizeof (*S) + HeapM;
  for (t = 0; t < Nt; ++t)
    n += TOP(t) - S->t[t].sp;
  if (!(v = malloc(sizeof (*v) + n))) {
    fprintf(stderr, "chanCheck: no memory, see -l\n");
    exit(2);
  }
  v->i = i;
  v->h = HeapM;
  d = v->d;
  memcpy(d, S, sizeof (*S));
  d += sizeof (*S);
  memcpy(d, Heap, HeapM);
  d += HeapM;
  for (t = 0; t < Nt; ++t) {
    n = TOP(t) - S->t[t].sp;
    memcpy(d, S->t[t].sp, n);
    d += n;
  }
  return (v);
}

static void
restore(
  const struct saved *v
){
  const char *d;
  unsigned long n;
  int t;

  d = v->d;
  memcpy(S, d, sizeof (*S));
  d += sizeof (*S);
  memcpy(Heap, d, v->h);
  if (HeapM > v->h)
    memset(Heap + v->h, 0, HeapM - v->h);
  d += v->h;
  for (t = 0; t < Nt; ++t) {
    n = TOP(t) - S->t[t].sp;
    memcpy(S->t[t].sp, d, n);
    d += n;
  }
}

/* A state is known by 128 bits of hash. Two that share them would be taken for one: not expected in 2^60 states. */
struct hash {
  unsigned long a;
  unsigned long b;
};

static void
hash(
  struct hash *h
 ,const void *v
 ,unsigned long n
){
  const unsigned long *p;

  for (p = v, n /= sizeof (*p); n--; ++p) {
    h->a = (h->a ^ *p) * 0x9E3779B97F4A7C15UL;
    h->a ^= h->a >> 29;
    h->b = (h->b + *p) * 0xC2B2AE3D27D4EB4FUL;
    h->b ^= h->b >> 31;
  }
}

static struct hash *Tab; /* power of two, open, at most half full */
static unsigned int *TabI;
static unsigned int TabZ;
static unsigned int TabN;

/* the number of the state: TabN - 1 it is new */
static unsigned int
lookup(
  int *isNew
){
  struct hash h;
  struct hash *o;
  unsigned int *n;
  unsigned int i;
  unsigned int j;
  unsigned int z;
  int t;

  h.a = 1;
  h.b = 2;
  hash(&h, S, sizeof (*S));
  if (S->blocks)
    hash(&h, Heap, S->bo[S->blocks - 1] + S->bz[S->blocks - 1]);
  for (t = 0; t < Nt; ++t)
    hash(&h, S->t[t].sp, TOP(t) - S->t[t].sp);
  h.a ^= h.b;
  h.a ^= h.a >> 32;
  h.a *= 0xD6E8FEB86659FD93UL;
  h.a ^= h.a >> 32;
  if (!h.a)
    h.a = 1;
  if (TabN * 2 >= TabZ) {
    o = Tab;
    n = TabI;
    z = TabZ;
    TabZ = z ? z * 2 : 4096;
    if (!(Tab = calloc(TabZ, sizeof (*Tab))) || !(TabI = malloc(TabZ * sizeof (*TabI)))) {
      fprintf(stderr, "chanCheck: no memory, see -l\n");
      exit(2);
    }
    for (j = 0; j < z; ++j) if (o[j].a) {
      for (i = o[j].a & (TabZ - 1); Tab[i].a; i = (i + 1) & (TabZ - 1));
      Tab[i] = o[j];
      TabI[i] = n[j];
    }
    free(o);
    free(n);
  }
  for (i = h.a & (TabZ - 1); Tab[i].a; i = (i + 1) & (TabZ - 1))
    if (Tab[i].a == h.a && Tab[i].b == h.b) {
      *isNew = 0;
      return (TabI[i]);
    }
  Tab[i] = h;
  TabI[i] = TabN;
  *isNew = 1;
  return (TabN++);
}

static unsigned long Seed;

static unsigned int
rnd(
  unsigned int n
){
  Seed ^= Seed << 13;
  Seed ^= Seed >> 7;
  Seed ^= Seed << 17;
  return ((Seed >> 20) % n);
}

#define GROW(P,N,Z) \
  if ((N) >= (Z)) { \
    (Z) = (Z) ? (Z) * 2 : 4096; \
    if (!((P) = realloc((P), (unsigned long)(Z) * sizeof (*(P))))) { \
      fprintf(stderr, "chanCheck: no memory, see -l\n"); \
      exit(2); \
    } \
  }

int
main(
  int argc
 ,char *argv[]
){
  struct how { /* from which state, by which step, is a state first met */
    unsigned int f;
    unsigned char t;
    unsigned char a;
    unsigned char e; /* is an end */
  };
  struct edge {
    unsigned int f;
    unsigned int t;
  };
  static struct {
    unsigned char t;
    unsigned char a;
  } path[StepN];
  char line[512];
  char b[256];
  struct saved **stack;
  struct saved *v;
  struct how *how;
  struct edge *edge;
  unsigned int *head;
  unsigned int *next;
  unsigned int *queue;
  unsigned char *seen;
  unsigned long total;
  unsigned long seed;
  unsigned int stackN;
  unsigned int stackZ;
  unsigned int howZ;
  unsigned int edgeN;
  unsigned int edgeZ;
  unsigned int limit;
  unsigned int walks;
  unsigned int scenes;
  unsigned int bads;
  unsigned int incompletes;
  unsigned int i;
  unsigned int j;
  unsigned int k;
  unsigned int n;
  int verbose;
  int isNew;
  int fresh;
  int any;
  int t;
  int a;

  limit = 2000000;
  walks = 0;
  seed = 0;
  verbose = 0;
  for (t = 1; t < argc; ++t) switch (argv[t][0] == '-' ? argv[t][1] : 0) {
  case 'c': OptC = 1; break;
  case 'm': OptM = 1; break;
  case 's': OptS = 1; break;
  case 'x': OptX = 1; break;
  case 'l': limit = strtoul(argv[t] + 2, 0, 10); break;
  case 'r': walks = strtoul(argv[t] + 2, 0, 10); break;
  case 'S': seed = strtoul(argv[t] + 2, 0, 10); break;
  case 'v': verbose = 1; break;
  default:
    fprintf(stderr, "Usage: %s [-c] [-m] [-s] [-x] [-l<states>] [-r<walks> [-S<seed>]] [-v] < scenarios\n", argv[0]);
    return (2);
  }
  stack = 0;
  how = 0;
  edge = 0;
  stackZ = howZ = edgeZ = 0;
  total = 0;
  scenes = bads = incompletes = 0;
  appInit(memRealloc, memFree);
  while (fgets(line, sizeof (line), stdin)) {
    line[strcspn(line, "\r\n")] = 0;
    if (!*line || *line == '#')
      continue;
    ++scenes;
    Bad = 0;
    if (!parse(line)) {
      printf("BAD %s :: not a scenario\n", line);
      ++bads;
      continue;
    }

    if (walks) { /* at random: some stay with a thread, some give each a rank and change it now and then */
      int rank[MaxT];
      unsigned int change[12];
      unsigned int changes;
      unsigned int stay;
      unsigned int rare;
      int last;

      Seed = 1469598103934665603UL + seed;
      for (i = 0; line[i]; ++i)
        Seed = (Seed ^ (unsigned char)line[i]) * 1099511628211UL;
      if (!Seed)
        Seed = 1;
      n = 0;
      for (k = 0; k < walks && !Bad; ++k) {
        stay = rnd(4);
        rare = rnd(3) ? 40 : 4;
        for (t = 0; t < MaxT; ++t)
          rank[t] = k & 2 ? 100000 - t * 100 : (int)rnd(100000);
        changes = 2 + rnd(10);
        j = 60 + rnd(400);
        for (i = 0; i < changes; ++i)
          change[i] = rnd(j);
        last = -1;
        begin();
        for (n = 0; !Bad; ++n) {
          struct {
            int t;
            int a;
          } c[MaxT * goCnt];

          if (n == StepN) {
            fail("LONG: %u steps and no end", n);
            break;
          }
          from();
          any = 0;
          j = 0;
          for (t = 0; t < Nt; ++t) for (a = 0; a < goCnt; ++a) if (can(t, a)) {
            if (a == goOn)
              any = 1;
            if (a == goOn || !rnd(rare)) {
              c[j].t = t;
              c[j++].a = a;
            }
          }
          if (!any && (!j || rnd(2))) {
            judge();
            break;
          }
          if (k & 1) {
            for (i = 0; i < changes; ++i)
              if (change[i] == n && last >= 0)
                rank[last] = -(int)i - 1;
            for (i = 0, isNew = 1; isNew < (int)j; ++isNew)
              if (rank[c[isNew].t] > rank[c[i].t] || (c[isNew].t == c[i].t && rnd(2)))
                i = isNew;
          } else if (stay && last >= 0 && rnd(stay * 3) && can(last, goOn))
            for (i = 0; c[i].t != last || c[i].a != goOn; ++i);
          else
            i = rnd(j);
          last = path[n].t = c[i].t;
          path[n].a = c[i].a;
          ++total;
          step(c[i].t, c[i].a);
        }
      }
      if (Bad) {
        ++bads;
        printf("BAD %s :: %s [walk %u]\n", line, Why, k);
        if (verbose) {
          Bad = 0;
          begin();
          for (i = 0; i < n + (n < StepN && path[n].t < Nt); ++i) {
            if (!can(path[i].t, path[i].a))
              break;
            show(path[i].t, path[i].a, b);
            printf("  %s\n", b);
            from();
            step(path[i].t, path[i].a);
          }
        }
      }
      continue;
    }

    free(Tab);
    free(TabI);
    Tab = 0;
    TabI = 0;
    TabZ = TabN = 0;
    stackN = edgeN = 0;
    n = 0;          /* the state a failure is met from, and the step */
    t = -1;
    a = 0;
    begin();
    GROW(how, 0, howZ)
    memset(how, 0, sizeof (*how));
    if (!Bad) {
      lookup(&isNew);
      GROW(stack, 0, stackZ)
      stack[stackN++] = save(0);
    }
    while (stackN && !Bad && TabN < limit) {
      v = stack[--stackN];
      n = v->i;
      restore(v);
      fresh = 1;
      any = 0;
      from();
      for (t = 0; t < Nt; ++t) for (a = 0; a < goCnt; ++a) {
        if (!fresh) {
          restore(v);
          fresh = 1;
        }
        if (!can(t, a))
          continue;
        if (a == goOn)
          any = 1;
        fresh = 0;
        step(t, a);
        if (RaceT >= 0)
          fail("RACE: T%d and T%d, at %d in an allocation of %d", t, RaceT, RaceO, RaceZ);
        if (Bad)
          goto done;
        i = lookup(&isNew);
        GROW(edge, edgeN, edgeZ)
        edge[edgeN].f = n;
        edge[edgeN++].t = i;
        if (isNew) {
          GROW(how, i, howZ)
          how[i].f = n;
          how[i].t = t;
          how[i].a = a;
          how[i].e = 0;
          GROW(stack, stackN, stackZ)
          stack[stackN++] = save(i);
        }
      }
      t = -1;
      if (!any) {
        if (!fresh)
          restore(v);
        how[n].e = 1;
        judge();
      }
done:
      free(v);
    }
    total += TabN;
    if (!Bad && stackN) {
      ++incompletes;
      printf("INCOMPLETE %s [%u states]\n", line, TabN);
    } else if (!Bad) { /* can an end be reached from each state? back from the ends */
      if (!(head = calloc(TabN, sizeof (*head)))
       || !(next = malloc((edgeN + 1) * sizeof (*next)))
       || !(queue = malloc(TabN * sizeof (*queue)))
       || !(seen = calloc(TabN, 1))) {
        fprintf(stderr, "chanCheck: no memory, see -l\n");
        return (2);
      }
      for (i = 0; i < edgeN; ++i) {
        next[i] = head[edge[i].t];
        head[edge[i].t] = i + 1;
      }
      k = 0;
      for (i = 0; i < TabN; ++i) if (how[i].e) {
        seen[i] = 1;
        queue[k++] = i;
      }
      for (i = 0; i < k; ++i)
        for (j = head[queue[i]]; j; j = next[j - 1])
          if (!seen[edge[j - 1].f]) {
            seen[edge[j - 1].f] = 1;
            queue[k++] = edge[j - 1].f;
          }
      if (k != TabN) {
        for (n = 0; seen[n]; ++n);
        fail("LIVELOCK: %u of %u states have no end", TabN - k, TabN);
      }
      free(head);
      free(next);
      free(queue);
      free(seen);
    }
    if (Bad) {
      ++bads;
      printf("BAD %s :: %s [%u states]\n", line, Why, TabN);
      if (verbose && TabN) {
        if (!(queue = malloc(TabN * sizeof (*queue))))
          return (2);
        for (k = 0, i = n; i; i = how[i].f)
          queue[k++] = i;
        Bad = 0;
        begin();
        while (k--) {
          i = queue[k];
          show(how[i].t, how[i].a, b);
          printf("  %s\n", b);
          from();
          step(how[i].t, how[i].a);
        }
        if (t >= 0) {
          show(t, a, b);
          printf("  %s, and fails\n", b);
        }
        free(queue);
      }
    }
    while (stackN)
      free(stack[--stackN]);
  }
  printf("%u scenarios, %u bad, %u incomplete, %lu states\n", scenes, bads, incompletes, total);
  return (bads != 0);
}
