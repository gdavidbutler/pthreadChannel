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

#include <pthread.h>
#include "chan.h"

static void *(*ChanA)(void *, unsigned long);
static void (*ChanF)(void *);

void
chanInit(
  void *(*a)(void *, unsigned long)
 ,void (*f)(void *)
){
  f(a(0,1)); /* force exception here and now */
  ChanA = a;
  ChanF = f;
}

/* a thread and its places in line, one for each of the array it waits on */
typedef struct cpr {
  struct plc *p;     /* places */
  unsigned int ps;   /* places size */
  unsigned int pt;   /* places in use */
  int u;             /* is up: woken, and yet to look */
  pthread_mutex_t m; /* to set u, by one that holds the lock of a Channel this is in line at */
  pthread_cond_t r;
} cpr_t;

/* a place in a line of a Channel, under the lock of that Channel */
struct plc {
  struct plc *n;     /* next to arrive */
  struct plc *b;     /* before */
  cpr_t *m;
  chan_t *c;         /* 0: not in line */
  unsigned char l;   /* which line */
  unsigned char a;   /* of a chanAll */
  unsigned char s;   /* below */
};

/* place states */
enum {
  plcWait            /* asleep */
 ,plcWoke            /* woken, and yet to look */
 ,plcPass            /* asleep: a chanAll that could go, but for another Channel, and that one will wake it */
};

/* lines */
enum {
  linGet
 ,linPut
 ,linGetE            /* monitors */
 ,linPutE
 ,linShtE
 ,linCnt
};

static void
dCpr(
  void *v
){
#define V ((cpr_t *)v)
  pthread_cond_destroy(&V->r);
  pthread_mutex_destroy(&V->m);
  ChanF(V->p);
  ChanF(v);
#undef V
}

static pthread_key_t Cpr;
static int CprE; /* no key */

static void
cCpr(
  void
){
  CprE = pthread_key_create(&Cpr, dCpr);
}

static cpr_t *
gCpr(
  void
){
  static pthread_once_t o = PTHREAD_ONCE_INIT;
  cpr_t *p;

  if (pthread_once(&o, cCpr) || CprE)
    return (0);
  if (!(p = pthread_getspecific(Cpr))) {
    pthread_condattr_t b;
    int i;

    if (!(p = ChanA(0, sizeof (*p))))
      return (0);
    if (pthread_mutex_init(&p->m, 0)) {
      ChanF(p);
      return (0);
    }
    if (!(i = pthread_condattr_init(&b))) {
#ifdef HAVE_CONDATTR_SETCLOCK
      if (!(i = pthread_condattr_setclock(&b, CLOCK_MONOTONIC)))
#endif
        i = pthread_cond_init(&p->r, &b);
      pthread_condattr_destroy(&b);
    }
    if (i) {
      pthread_mutex_destroy(&p->m);
      ChanF(p);
      return (0);
    }
    p->p = 0;
    p->ps = p->pt = 0;
    p->u = 0;
    if (pthread_setspecific(Cpr, p)) {
      dCpr(p);
      return (0);
    }
  }
  return (p);
}

/* chan */
struct chan {
  chanSi_t i;              /* store implementation function */
  chanSd_t d;              /* store deallocation function */
  void (*s)(void*);        /* if no store implementation/deallocation, item deallocation function */
  void *v;                 /* if store implementation, store context else value */
  struct plc *h[linCnt];   /* lines, by arrival: heads */
  struct plc *e[linCnt];   /* and ends */
  unsigned int c;          /* open count */
  unsigned int l;          /* is shutdown */
  chanSs_t t;              /* store status */
  pthread_mutex_t m;
};

/*
 * What a Channel means, in can(): may "me" (0: not in line), here, now
 *  0: not go, 1: operate, 2: go for an event
 *
 * A Get or a Put waits in line: it is for the first there, unless the opposite waits too, then enough is flowing.
 * Nothing makes two threads name their Channels in the same order: were a chanAll to hold up those behind it,
 * two could each be ahead of the other.  So it holds nobody up.
 * A monitor waits for a state: a Put waits and there is no room, or a Get waits and there is no item.
 */
static int
can(
  chan_t *c
 ,chanArr_t *a
 ,struct plc *p
){
  struct plc *q;
  int g;

  if (a->o == chanOpSht)
    return (c->l ? 2 : 0);
  g = a->o == chanOpGet;
  if (c->l)
    return (g && a->v && c->t & chanSsCanGet ? 1 : 2);
  if (!a->v) {
    if (c->t & (g ? chanSsCanPut : chanSsCanGet) || !(q = c->h[g ? linPut : linGet]))
      return (0);
    if (p) /* not for its own */
      for (; q && q->m == p->m; q = q->n);
    return (q ? 2 : 0);
  }
  if (!(c->t & (g ? chanSsCanGet : chanSsCanPut)))
    return (0);
  for (q = c->h[g ? linGet : linPut]; q && q != p && q->a; q = q->n);
  if (!q || q == p)
    return (1);
  q = c->h[g ? linPut : linGet];
  if (p)
    for (; q && q->m == p->m; q = q->n);
  return (q != 0);
}

/*
 * How a Channel delivers that, in tell(): whenever anything here has changed, those that now can go are woken
 *
 * An event is for all that monitor it.
 * An item, or room for one, is for the next only, so there is no thundering herd:
 * but one that looked and could not go, for another Channel, is passed by.
 * A thread woken keeps its place until it goes or leaves, and tells again when it does, or when it can not go.
 */
static void
tell(
  chan_t *c
){
  struct plc *p;
  struct plc *q;
  unsigned int i;
  enum {
    no
   ,one
   ,all
  } s;

  for (i = 0; i < linCnt; ++i) if ((p = c->h[i])) {
    q = 0;
    s = no;
    switch (i) {

    case linGet:
      s = c->t & chanSsCanGet ? one : c->l ? all : no;
      break;

    case linPut:
      s = c->l ? all : c->t & chanSsCanPut ? one : no;
      break;

    case linGetE:
      s = c->l || (!(c->t & chanSsCanPut) && (q = c->h[linPut])) ? all : no;
      break;

    case linPutE:
      s = c->l || (!(c->t & chanSsCanGet) && (q = c->h[linGet])) ? all : no;
      break;

    case linShtE:
      s = c->l ? all : no;
      break;
    }
    if (!s)
      continue;
    for (; p; p = p->n) {
      if (s == one) {
        if (p->s == plcPass)
          continue;
        if (p->s != plcWait)
          break;
      } else if (p->s == plcWoke)
        continue;
      else if (q) { /* not for its own */
        struct plc *o;

        for (o = q; o && o->m == p->m; o = o->n);
        if (!o)
          continue;
      }
      p->s = plcWoke;
      pthread_mutex_lock(&p->m->m);
      if (!p->m->u) {
        p->m->u = 1;
        pthread_cond_signal(&p->m->r);
      }
      pthread_mutex_unlock(&p->m->m);
      if (s == one)
        break;
    }
  }
}

/* get in line */
static void
join(
  chan_t *c
 ,struct plc *p
 ,unsigned int i
){
  p->c = c;
  p->l = i;
  p->n = 0;
  if ((p->b = c->e[i]))
    p->b->n = p;
  else
    c->h[i] = p;
  c->e[i] = p;
}

/* and out */
static void
part(
  struct plc *p
){
  if (p->n)
    p->n->b = p->b;
  else
    p->c->e[p->l] = p->b;
  if (p->b)
    p->b->n = p->n;
  else
    p->c->h[p->l] = p->n;
  p->c = 0;
}

/* a wait that expired or was cancelled: "me" leaves every line, and tells
 * It may have been woken: then those behind it have only this to go by.
 * No other lock is held while that of a Channel is waited for.
 */
static void
quit(
  void *v
){
#define V ((cpr_t *)v)
  struct plc *p;
  chan_t *c;

  for (p = V->p; p < V->p + V->pt; ++p) if ((c = p->c)) {
    pthread_mutex_lock(&c->m);
    part(p);
    tell(c);
    pthread_mutex_unlock(&c->m);
  }
#undef V
}

/* cancelled in the wait: its mutex is held again */
static void
dead(
  void *v
){
#define V ((cpr_t *)v)
  pthread_mutex_unlock(&V->m);
  quit(v);
#undef V
}

/* the wait itself, the only place in here a thread can be cancelled: 0 woken */
static int
rest(
  cpr_t *m
 ,const struct timespec *s
){
  int i;

  i = 0;
  pthread_cleanup_push(dead, m);
  while (!m->u && !i)
    if (s)
      i = pthread_cond_timedwait(&m->r, &m->m, s);
    else
      i = pthread_cond_wait(&m->r, &m->m);
  pthread_cleanup_pop(0);
  i = !m->u;
  pthread_mutex_unlock(&m->m);
  return (i);
}

/* a Store operation, and what follows from it
 * It is told if Gets or Puts wait, but not of those woken and on their way.
 * Asked, it is told if any is to come: those on their way are, and not those that could go but for another Channel.
 * No Store is left half way by a cancel, here, in chanCreate and in chanClose.
 */
static void
oper(
  chan_t *c
 ,chanSo_t o
 ,void **v
){
  struct plc *g;
  struct plc *p;
  int x;

  if (c->i) {
    for (g = c->h[linGet]; g && g->s == (o == chanSoNop ? plcPass : plcWoke); g = g->n);
    for (p = c->h[linPut]; p && p->s == (o == chanSoNop ? plcPass : plcWoke); p = p->n);
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &x);
    c->t = c->i(c->v, o, (g ? 0 : chanSwNoGet) | (p ? 0 : chanSwNoPut), v);
    pthread_setcancelstate(x, &x);
  } else if (o == chanSoGet) {
    *v = c->v;
    c->t = chanSsCanPut;
  } else {
    c->v = *v;
    c->t = chanSsCanGet;
  }
  if (!c->t)
    c->l = 1;
}

/* Store callback: it has changed, so ask it.  Not one that ended itself, returning zero */
static void
chanWake(
  void *v
){
  chan_t *c;

  if (!(c = v))
    return;
  pthread_mutex_lock(&c->m);
  if (!c->i)
    c->t = chanSsNone; /* not yet there: chanCreate asks */
  else if (c->t) {
    oper(c, chanSoNop, 0);
    tell(c);
  }
  pthread_mutex_unlock(&c->m);
}

chan_t *
chanCreate(
  void (*s)(void*)
 ,chanSa_t a
 ,...
){
  chan_t *c;
  unsigned int i;

  if (!ChanA || !ChanF || !(c = ChanA(0, sizeof (*c))))
    return (0);
  if (pthread_mutex_init(&c->m, 0)) {
    ChanF(c);
    return (0);
  }
  for (i = 0; i < linCnt; ++i)
    c->h[i] = c->e[i] = 0;
  c->c = 0;
  c->l = 0;
  c->t = 0;
  c->i = 0;
  c->d = 0;
  c->s = s;
  if (a) {
    chanSs_t t;
    chanSd_t d;
    chanSi_t n;
    void *v;
    va_list l;
    int x;

    d = 0;
    n = 0;
    v = 0;
    va_start(l, a);
    pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &x);
    t = a(ChanA, ChanF, c->s, chanWake, c, &d, &n, &v, l);
    pthread_setcancelstate(x, &x);
    va_end(l);
    if (!t || !n) {
      pthread_mutex_destroy(&c->m);
      ChanF(c);
      return (0);
    }
    pthread_mutex_lock(&c->m);
    c->d = d;
    c->i = n;
    c->v = v;
    if (c->t) /* woken already: that may be newer */
      oper(c, chanSoNop, 0);
    else
      c->t = t;
    pthread_mutex_unlock(&c->m);
  } else
    c->t = chanSsCanPut;
  return (c);
}

chan_t *
chanOpen(
  chan_t *c
){
  if (!c)
    return (c);
  pthread_mutex_lock(&c->m);
  ++c->c;
  pthread_mutex_unlock(&c->m);
  return (c);
}

void
chanShut(
  chan_t *c
){
  if (!c)
    return;
  pthread_mutex_lock(&c->m);
  if (!c->l) {
    c->l = 1;
    tell(c);
  }
  pthread_mutex_unlock(&c->m);
}

void
chanClose(
  chan_t *c
){
  chanSs_t t;
  int x;

  if (!c)
    return;
  pthread_mutex_lock(&c->m);
  if (c->c) {
    --c->c;
    pthread_mutex_unlock(&c->m);
    return;
  }
  t = c->t; /* a thread of the Store may still wake it, until its deallocation */
  pthread_mutex_unlock(&c->m);
  pthread_setcancelstate(PTHREAD_CANCEL_DISABLE, &x);
  if (c->i) {
    if (c->d)
      c->d(c->v, t);
  } else if (c->s && t & chanSsCanGet)
    c->s(c->v);
  pthread_mutex_destroy(&c->m);
  ChanF(c);
  pthread_setcancelstate(x, &x);
}

unsigned int
chanOpenCnt(
  chan_t *c
){
  unsigned int r;

  if (!c)
    return (0);
  pthread_mutex_lock(&c->m);
  r = c->c;
  pthread_mutex_unlock(&c->m);
  return (r);
}

chanOs_t
chanOp(
  long w
 ,chan_t *c
 ,void **v
 ,chanOp_t o
){
  chanArr_t p[1];

  p[0].c = c;
  p[0].v = v;
  p[0].o = o;
  if (chanOne(w, sizeof (p) / sizeof (p[0]), p))
    return p[0].s;
  return chanOsNop;
}

/* the entries that name a Channel to operate on */
#define EACH(I) for (I = 0; I < t; ++I) if ((a + I)->o != chanOpNop && (c = (a + I)->c))

/* does an earlier entry name the same Channel? */
static int
same(
  chanArr_t *a
 ,unsigned int i
){
  chan_t *c;

  c = (a + i)->c;
  while (i--)
    if ((a + i)->c == c && (a + i)->o != chanOpNop)
      return (1);
  return (0);
}

/* the Channels, each once */
#define ONCE(I) EACH(I) if (!same(a, I))

/* lock them all: holding some, wait for none */
#define LOCK do {\
  chan_t *d;\
  for (d = 0;;) {\
    if (d)\
      pthread_mutex_lock(&d->m); /* the one that refused: a yield need not let its holder run */\
    k = t;\
    ONCE(i) if (c != d) {\
      if (!d) {\
        pthread_mutex_lock(&c->m);\
        d = c;\
      } else if (pthread_mutex_trylock(&c->m)) {\
        k = i;\
        break;\
      }\
    }\
    if (k == t)\
      break;\
    pthread_mutex_unlock(&d->m);\
    ONCE(i) if (i < k && c != d)\
      pthread_mutex_unlock(&c->m);\
    d = (a + k)->c;\
  }\
} while (0)

/* all are locked and "me" can not go: get in line, the first time, tell, and unlock
 * While all are locked no other can set u.  Its mutex is held from before the first is unlocked until rest().
 */
#define WAIT(A) do {\
  if (!m) {\
    if (w > 0) {\
      static const long nsps = 1000000000L;\
\
      if (\
        CLOCK\
      )\
        goto error;\
      s.tv_sec += w / nsps;\
      s.tv_nsec += w % nsps;\
      if (s.tv_nsec >= nsps) {\
        ++s.tv_sec;\
        s.tv_nsec -= nsps;\
      }\
    }\
    if (!(m = gCpr()))\
      goto error;\
    if (t > m->ps) {\
      struct plc *p;\
\
      if (!(p = ChanA(m->p, t * sizeof (*m->p))))\
        goto error;\
      m->p = p;\
      m->ps = t;\
    }\
    m->pt = t;\
    for (i = 0; i < t; ++i)\
      (m->p + i)->c = 0;\
    EACH(i) {\
      (m->p + i)->m = m;\
      (m->p + i)->a = A;\
      join(c, m->p + i, (a + i)->o == chanOpSht ? linShtE\
       : (a + i)->o == chanOpGet ? (a + i)->v ? linGet : linGetE\
       : (a + i)->v ? linPut : linPutE);\
    }\
  }\
  EACH(i)\
    (m->p + i)->s = can(c, a + i, m->p + i) ? plcPass : plcWait;\
  m->u = 0;\
  ONCE(i)\
    tell(c);\
  pthread_mutex_lock(&m->m);\
  ONCE(i)\
    pthread_mutex_unlock(&c->m);\
} while (0)

#ifdef HAVE_CONDATTR_SETCLOCK
#define CLOCK clock_gettime(CLOCK_MONOTONIC, &s)
#else
#define CLOCK clock_gettime(CLOCK_REALTIME, &s)
#endif

unsigned int
chanOne(
  long w
 ,unsigned int t
 ,chanArr_t *a
){
  chan_t *c;
  cpr_t *m;
  unsigned int i;
  unsigned int j;
  unsigned int k;
  int r;
  struct timespec s;

  if (!t || !a)
    return (0);
  m = 0;
  j = 0;
  EACH(i) { /* most often one can go: then the others need not be locked */
    if (!j)
      j = i + 1;
    pthread_mutex_lock(&c->m);
    if ((r = can(c, a + i, 0)))
      goto go;
    pthread_mutex_unlock(&c->m);
  }
  if (!j)
    return (0);
  for (;;) {
    LOCK;
    r = 0;
    EACH(i)
      if ((r = can(c, a + i, m ? m->p + i : 0)))
        break;
    if (r) {
      /* leave every line, and let the others go, before the Store is called: it is not to wait for its own */
      if (m) EACH(k)
        part(m->p + k);
      ONCE(k) if (c != (a + i)->c) {
        if (m)
          tell(c);
        pthread_mutex_unlock(&c->m);
      }
      c = (a + i)->c;
      break;
    }
    if (w < 0) {
      ONCE(i)
        pthread_mutex_unlock(&c->m);
      goto expire;
    }
    WAIT(0);
    if (rest(m, w > 0 ? &s : 0)) {
      quit(m);
expire:
      (a + (j - 1))->s = chanOsTmo;
      return (j);
    }
  }
go:
  if (r == 1) {
    oper(c, (a + i)->o == chanOpGet ? chanSoGet : chanSoPut, (a + i)->v);
    (a + i)->s = (a + i)->o == chanOpGet ? chanOsGet : chanOsPut;
  } else
    (a + i)->s = c->l ? chanOsSht : (a + i)->o == chanOpGet ? chanOsGet : chanOsPut;
  tell(c);
  pthread_mutex_unlock(&c->m);
  return (i + 1);
error:
  ONCE(i)
    pthread_mutex_unlock(&c->m);
  return (0);
}

chanAl_t
chanAll(
  long w
 ,unsigned int t
 ,chanArr_t *a
){
  chan_t *c;
  cpr_t *m;
  unsigned int i;
  unsigned int j;
  unsigned int k;
  int r;
  struct timespec s;

  if (!t || !a)
    return (chanAlErr);
  j = 0;
  EACH(i)
    j = 1;
  if (!j)
    return (chanAlErr);
  m = 0;
  for (;;) {
    LOCK;
    j = 0;
    EACH(i) {
      r = can(c, a + i, m ? m->p + i : 0);
      if (r == 2)
        j |= 2;
      else if (!r && (a + i)->o != chanOpSht)
        j |= 1;
    }
    if (j != 1)
      break;
    if (w < 0) {
      ONCE(i)
        pthread_mutex_unlock(&c->m);
      return (chanAlTmo);
    }
    WAIT(1);
    if (rest(m, w > 0 ? &s : 0)) {
      quit(m);
      return (chanAlTmo);
    }
  }
  EACH(i) { /* what each is told, before any changes */
    (a + i)->s = chanOsNop;
    if (!j) {
      if ((a + i)->o != chanOpSht)
        (a + i)->s = (a + i)->o == chanOpGet ? chanOsGet : chanOsPut;
    } else if (can(c, a + i, m ? m->p + i : 0) == 2)
      (a + i)->s = c->l ? chanOsSht : (a + i)->o == chanOpGet ? chanOsGet : chanOsPut;
  }
  if (m) EACH(i)
    part(m->p + i);
  if (!j) EACH(i)
    if ((a + i)->o != chanOpSht)
      oper(c, (a + i)->o == chanOpGet ? chanSoGet : chanSoPut, (a + i)->v);
  ONCE(i) {
    tell(c);
    pthread_mutex_unlock(&c->m);
  }
  return (j ? chanAlEvt : chanAlOp);
error:
  ONCE(i)
    pthread_mutex_unlock(&c->m);
  return (chanAlErr);
}
