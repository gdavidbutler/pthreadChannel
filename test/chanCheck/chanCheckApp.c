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
 * chan.c itself, the threads that use it, and the judge: what a Channel means, said again without its lines or marks.
 *
 * Compiled with -fsanitize=thread for the calls it puts at each access to memory. chanCheck.c answers them,
 *  so the sanitizer itself is not linked. The Stores are included as they must be compiled so too.
 */

#include "pthread.h" /* first: glibc's own is kept out by it */
#include "chan.c"
#include <stdio.h>
#include "chanCheck.h"
#include "chanStrFIFO.c"
#include "chanStrFLSO.c"

/************************************** the threads **************************************/

/* chanCheck.c reads the statuses, so an entry that was not to be set must show it */
#define UNSET 77

static void wake(chan_t *);

void
appRun(
  int t
 ,int n
 ,const struct call *q
){
  chanArr_t a[MaxN];
  void *v[MaxN];
  int s[MaxN];
  long w;
  unsigned int r;
  int k;
  int i;

  for (k = 0; k < n; ++k, ++q) {
    if (q->f == 'x' || q->f == 'w') {
      ckBegin(t, k, 0);
      if (q->f == 'x')
        chanShut(ckChan(q->c[0]));
      else
        wake(ckChan(q->c[0]));
      ckEnd(t, k, 0, 0, 0);
      continue;
    }
    w = q->w == '~' ? 1000 : q->w == '-' ? -1 : 0;
    for (i = 0; i < MaxN; ++i) {
      a[i].c = 0;
      a[i].v = 0;
      a[i].x = 0;
      a[i].o = chanOpNop;
      *(int *)&a[i].s = UNSET;
      v[i] = 0;
    }
    for (i = 0; i < q->n; ++i) {
      a[i].c = ckChan(q->c[i]);
      a[i].o = q->o[i] == opS ? chanOpSht : q->o[i] == opG || q->o[i] == opGm ? chanOpGet : chanOpPut;
      if (q->o[i] == opP)
        v[i] = ckItem(t, k, i);
      if (q->o[i] == opG || q->o[i] == opP)
        a[i].v = &v[i];
    }
    ckBegin(t, k, 1);
    if (q->f == 'o')
      r = chanOne(w, q->n, a);
    else
      r = chanAll(w, q->n, a);
    for (i = 0; i < q->n; ++i)
      s[i] = *(int *)&a[i].s;
    ckEnd(t, k, r, s, v);
  }
}

/************************************** the Stores **************************************/

/* Z: shuts its Channel at its n-th operation */
struct strZ {
  void *q[2];
  void (*f)(void *);
  unsigned int h;
  unsigned int n;
  unsigned int z;
};

static void
strZd(
  void *c
 ,chanSs_t s
){
  ((struct strZ *)c)->f(c);
  (void)s;
}

static chanSs_t
strZi(
  void *c
 ,chanSo_t o
 ,chanSw_t w
 ,void **v
){
  struct strZ *z;

  z = c;
  if (o == chanSoPut) {
    z->q[(z->h + z->n) & 1] = *v;
    ++z->n;
  } else {
    *v = z->q[z->h];
    z->h ^= 1;
    --z->n;
  }
  if (!--z->z)
    return (0);
  return ((z->n ? chanSsCanGet : 0) | (z->n < 2 ? chanSsCanPut : 0));
  (void)w;
}

static chanSs_t
strZa(
  void *(*a)(void *, unsigned long)
 ,void (*f)(void *)
 ,void (*u)(void *)
 ,void (*w)(void *)
 ,void *x
 ,chanSd_t *d
 ,chanSi_t *i
 ,void **v
 ,va_list l
){
  struct strZ *z;

  if (!(z = a(0, sizeof (*z))))
    return (0);
  z->q[0] = z->q[1] = 0;
  z->f = f;
  z->h = z->n = 0;
  z->z = va_arg(l, unsigned int);
  *d = strZd;
  *i = strZi;
  *v = z;
  return (chanSsCanPut);
  (void)u;
  (void)w;
  (void)x;
}

/* V: a thread of its own opens and closes it at any time, whoever is in the Channel, and then calls its wake function.
 *    Of size 4 it ends itself at its 2nd operation, of 5 when asked after its 2nd wake, and is not to be called again
 */
struct strV {
  void *q[2];
  void (*f)(void *);
  void (*w)(void *);
  void *x;
  int e;          /* operations, or if k times asked, till it ends itself, 0 not, -1 it has */
  int k;          /* it ends when asked: 1 and its wakes so far, or 0 */
  int g;          /* last asked, no Get was to come */
  int p;          /* nor Put */
  unsigned int o; /* open for, a chanSs_t */
  unsigned int s; /* the step it is at */
  unsigned int h;
  unsigned int n;
  pthread_mutex_t m;
};

/* for those that come, one for whom it was open is served */
#define STATEV(Z) (((Z)->n ? chanSsCanGet : 0) | ((Z)->n < 2 ? chanSsCanPut : 0)) & (Z)->o

static void
strVd(
  void *c
 ,chanSs_t s
){
  struct strV *z;
  unsigned int t;

  z = c;
  t = STATEV(z);
  if (s != (z->e < 0 ? 0 : t ? t : chanSsNone))
    ckWrong("STATE: a Channel ended without the state of its Store");
  pthread_mutex_destroy(&z->m);
  z->f(c);
}

static chanSs_t
strVi(
  void *c
 ,chanSo_t o
 ,chanSw_t w
 ,void **v
){
  struct strV *z;
  unsigned int s;

  z = c;
  pthread_mutex_lock(&z->m);
  if (z->e < 0)
    ckWrong("STATE: a Store was called after it ended itself");
  if (o == chanSoPut) {
    z->q[(z->h + z->n) & 1] = *v;
    ++z->n;
  } else if (o == chanSoGet) {
    *v = z->q[z->h];
    z->h ^= 1;
    --z->n;
  }
  if (o == chanSoNop) {
    z->g = (w & chanSwNoGet) != 0;
    z->p = (w & chanSwNoPut) != 0;
  }
  if ((z->k != 0) == (o == chanSoNop) && z->e > 0 && !--z->e)
    z->e = -1;
  s = STATEV(z);
  if (z->e < 0)
    s = 0;
  else if (!s)
    s = chanSsNone;
  pthread_mutex_unlock(&z->m);
  return (s);
}

static chanSs_t
strVa(
  void *(*a)(void *, unsigned long)
 ,void (*f)(void *)
 ,void (*u)(void *)
 ,void (*w)(void *)
 ,void *x
 ,chanSd_t *d
 ,chanSi_t *i
 ,void **v
 ,va_list l
){
  struct strV *z;

  if (!(z = a(0, sizeof (*z))))
    return (0);
  z->q[0] = z->q[1] = 0;
  z->f = f;
  z->w = w;
  z->x = x;
  z->g = z->p = 0;
  z->h = z->n = 0;
  z->s = va_arg(l, unsigned int);
  z->k = z->s == 5;
  z->e = z->s == 4 ? 2 : 0;
  z->o = chanSsCanGet | chanSsCanPut;
  if (pthread_mutex_init(&z->m, 0)) {
    f(z);
    return (0);
  }
  *d = strVd;
  *i = strVi;
  *v = z;
  w(x); /* what it returns is then older than what it says when asked */
  return (chanSsNone);
  (void)u;
}

static void
wake(
  chan_t *c
){
  static const unsigned int o[] = {
    chanSsCanGet | chanSsCanPut
   ,0
   ,chanSsCanPut
   ,chanSsCanGet
  };
  struct strV *z;

  z = c->v;
  pthread_mutex_lock(&z->m);
  z->o = o[++z->s % (sizeof (o) / sizeof (o[0]))];
  if (z->k && ++z->k == 3)
    z->e = 1;
  pthread_mutex_unlock(&z->m);
  z->w(z->x);
}

/* chanCheck.c is told of each operation on a Store */
static chanSi_t HookI[4];

#define HOOK(N) \
static chanSs_t \
hook##N( \
  void *c \
 ,chanSo_t o \
 ,chanSw_t w \
 ,void **v \
){ \
  ckTold(c, o == chanSoNop, (w & chanSwNoGet) != 0, (w & chanSwNoPut) != 0); \
  if (o != chanSoNop) \
    ckStore(c, o == chanSoPut); \
  return (HookI[N](c, o, w, v)); \
}
HOOK(0)
HOOK(1)
HOOK(2)
HOOK(3)
#undef HOOK

void *
appCreate(
  int k
 ,int n
){
  static const chanSi_t h[] = {hook0, hook1, hook2, hook3};
  chan_t *c;
  int i;

  if (k == 'V') {
    i = 3;
    c = chanCreate(0, strVa, n);
  } else if (k == 'L') {
    i = 0;
    c = chanCreate(0, chanStrFLSOa, 3, n);
  } else if (k == 'Z') {
    i = 1;
    c = chanCreate(0, strZa, n);
  } else if (n) {
    i = 2;
    c = chanCreate(0, chanStrFIFOa, n);
  } else
    return (chanCreate(0, 0));
  if (c) {
    HookI[i] = c->i;
    c->i = h[i];
  }
  return (c);
}

void
appInit(
  void *(*a)(void *, unsigned long)
 ,void (*f)(void *)
){
  chanInit(a, f);
}

void
appOpen(
  void *c
){
  chanOpen(c);
}

void
appShut(
  void *c
){
  chanShut(c);
}

void
appClose(
  void *c
){
  chanClose(c);
}

int
appPut(
  void *c
 ,void *v
){
  return (chanOp(-1, c, &v, chanOpPut) == chanOsPut);
}

/************************************** the judge **************************************/

int
appIsMutex(
  void *c
 ,void *m
){
  return (c && m == &((chan_t *)c)->m);
}

int
appIsStore(
  void *c
 ,void *v
){
  return (((chan_t *)c)->v == v);
}

void *
appMutex(
  void *p
){
  return (&((cpr_t *)p)->m);
}

/* 1 a Get is in line, 2 a Put, 4 is shut */
int
appInLine(
  void *c
 ,int put
 ,void *m
){
  struct plc *q;

  for (q = ((chan_t *)c)->h[put ? linPut : linGet]; q && q->m != m; q = q->n);
  return (q != 0);
}

int
appLines(
  void *v
){
  chan_t *c;

  c = v;
  return ((c->h[linGet] ? 1 : 0) | (c->h[linPut] ? 2 : 0) | (c->l ? 4 : 0));
}

/* does another wait there, by what it asked for */
static int
waits(
  const struct told *t
 ,int nt
 ,int me
 ,int c
 ,int o
){
  int i;
  int j;

  for (i = 0; i < nt; ++i) if (i != me && t[i].s)
    for (j = 0; j < t[i].q->n; ++j)
      if (t[i].q->c[j] == c && t[i].q->o[j] == o)
        return (1);
  return (0);
}

/* nothing moves: is every sleeper rightly asleep, and in line, once, where it should be?
 * From what the threads asked for and what the Stores say, never from the marks in the lines.
 */
int
appJudge(
  const struct told *t
 ,int nt
 ,void **v
 ,int nc
 ,char *msg
){
  static const char l[] = "GPgps";
  chan_t *c;
  struct plc *p;
  struct plc *b;
  int event;
  int some;
  int every;
  int n;
  int want;
  int i;
  int j;
  int k;

  for (k = 0; k < nc; ++k) if (!(c = v[k])->t && !c->l) {
    sprintf(msg, "STATE: the Store of Channel %d ended itself, and it is not shut", k);
    return (1);
  }
  for (i = 0; i < nt; ++i) if (t[i].s) {
    event = some = 0;
    every = 1;
    for (j = 0; j < t[i].q->n; ++j) {
      c = v[t[i].q->c[j]];
      k = t[i].q->o[j];
      if (c->l) {
        if (k == opG && c->t & chanSsCanGet)
          some = 1;
        else
          event = 1;
        continue;
      }
      if ((k == opG && c->t & chanSsCanGet) || (k == opP && c->t & chanSsCanPut))
        some = 1;
      else if (k != opS)
        every = 0;
      if ((k == opGm && !(c->t & chanSsCanPut) && waits(t, nt, i, t[i].q->c[j], opP))
       || (k == opPm && !(c->t & chanSsCanGet) && waits(t, nt, i, t[i].q->c[j], opG)))
        event = 1;
    }
    if (event || (t[i].q->f == 'a' ? every : some)) {
      sprintf(msg, "LOSTWAKE: T%d asleep in %s though it can go%s", i
       ,t[i].q->f == 'a' ? "chanAll" : "chanOne", event ? " for an event" : "");
      return (1);
    }
  }
  for (k = 0; k < nc; ++k) for (j = 0; j < linCnt; ++j) {
    c = v[k];
    b = 0;
    n = 0;
    for (p = c->h[j]; p; b = p, p = p->n) {
      ++n;
      if (p->b != b || p->c != c || p->l != j) {
        sprintf(msg, "LINE: broken at %c%d", l[j], k);
        return (1);
      }
    }
    if (c->e[j] != b) {
      sprintf(msg, "LINE: wrong end at %c%d", l[j], k);
      return (1);
    }
    want = 0;
    for (i = 0; i < nt; ++i) if (t[i].s) {
      int x;

      for (x = 0; x < t[i].q->n; ++x) if (t[i].q->c[x] == k && t[i].q->o[x] == j) {
        ++want;
        for (p = c->h[j]; p && p->m != t[i].p; p = p->n);
        if (!p) {
          sprintf(msg, "PLACE: T%d asleep but not in line at %c%d", i, l[j], k);
          return (1);
        }
      }
    }
    if (n != want) {
      sprintf(msg, "PLACE: %d in line at %c%d, %d asleep", n, l[j], k, want);
      return (1);
    }
  }
  return (0);
}

/* nothing moves: is one who comes now served? 1 a Get is not, 2 a Put, 3 a monitor is told wrong
 * 4 the Channel does not have the state its Store has, 5 nor is told rightly of who is to come
 */
int
appProbe(
  void *w
 ,void *item
 ,void **got
){
  chan_t *c;
  struct plc *q;
  void *v;
  int g;
  int p;

  c = w;
  *got = 0;
  if (c->i == hook3 && c->t) {
    if (c->t != c->i(c->v, chanSoNop, 0, 0))
      return (4);
    ((struct strV *)c->v)->w(c);
    /* with an item, none that is to come sleeps.  Without, one not in a chanAll is to come */
    for (q = c->h[linGet]; q && q->a; q = q->n);
    if (((struct strV *)c->v)->g ? q && !(c->t & chanSsCanGet) : !c->h[linGet] || c->t & chanSsCanGet)
      return (5);
    for (q = c->h[linPut]; q && q->a; q = q->n);
    if (((struct strV *)c->v)->p ? q && !(c->t & chanSsCanPut) : !c->h[linPut] || c->t & chanSsCanPut)
      return (5);
  }
  g = c->h[linGet] != 0;
  p = c->h[linPut] != 0;
  if (c->l) {
    if (chanOp(-1, c, 0, chanOpGet) != chanOsSht
     || chanOp(-1, c, 0, chanOpPut) != chanOsSht
     || chanOp(-1, c, 0, chanOpSht) != chanOsSht)
      return (3);
    if (!(c->t & chanSsCanGet))
      return (0);
  } else if ((chanOp(-1, c, 0, chanOpGet) == chanOsGet) != (p && !(c->t & chanSsCanPut))
   || (chanOp(-1, c, 0, chanOpPut) == chanOsPut) != (g && !(c->t & chanSsCanGet))
   || chanOp(-1, c, 0, chanOpSht) != chanOsTmo)
    return (3);
  if (c->t & chanSsCanGet) {
    if (chanOp(-1, c, &v, chanOpGet) != chanOsGet)
      return (1);
    *got = v;
  } else if (c->t & chanSsCanPut) {
    if (chanOp(-1, c, &item, chanOpPut) != chanOsPut)
      return (2);
    *got = item;
  }
  return (0);
}

/* empty the Store, past the Channel */
int
appLeft(
  void *w
 ,void **v
 ,int m
){
  chan_t *c;
  int n;

  c = w;
  if (c->i == hook3 && c->t) {
    ((struct strV *)c->v)->o = chanSsCanGet | chanSsCanPut;
    c->t = c->i(c->v, chanSoNop, 0, 0);
  }
  for (n = 0; c->t & chanSsCanGet && n < m; ++n)
    if (c->i)
      c->t = c->i(c->v, chanSoGet, chanSwNoGet | chanSwNoPut, v + n);
    else {
      v[n] = c->v;
      c->t = chanSsCanPut;
    }
  return (n);
}
