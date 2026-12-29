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

#include <pthread.h>
#include <string.h>
#include "chan.h"
#include "chanBlb.h"
#include "ac.h"
#include "chanStrBlbAcFLSO.h"

/*
 * Three FLSO rings lie between a Put at one process and a Get at another: the
 * putter's, the common one, and the getter's.
 *
 * The common ring is replicated: every seat holds it, and changes it only at
 * a delivered position (apply), from the delivered messages and the state
 * alone.  In hybrid a process asks for a number of items and the common ring
 * gives them at the delivery, into the asker's own ring.  In global the head
 * of the common ring is one process's at a time, its turn: it takes from the
 * head as its Gets come, says how many, and says when it is done.  That is
 * what keeps one order: chan.c gives a Get the head when the Get runs, so an
 * item cannot be promised to a process ahead of its Get while another process
 * can take the next.
 *
 * A launch takes what is at hand and never waits for more.
 *
 * chanStrFLSO judges its size an item at a time.  The chain moves many at
 * once, so what crosses it is judged once a launch and once a delivery.
 *
 * Changing the Channel's idea of the Store.  The Channel keeps the status the
 * Store last returned, and its wake function only adds to it.  Were it added to
 * while a thread is in the Store, the last item could be gotten between the
 * decision and the wake, and the next Get find nothing.  So:
 *  - with neither status set no thread can be in the Store: wake
 *  - else a door is open: the seat's own non-blocking Put or Get, known here
 *    by the address of its value, returns the status as it is, under the
 *    Channel's lock.  It takes an item only when asked to
 * A door is refused only while a thread waits that this side could serve: one
 * woken and on its way, which itself returns the status as it is.  Or one that
 * waits in chanAll for another Channel too: it is first and those behind it
 * wait, as on any Channel, and here that is the turn and the end too.
 *
 * One Put wakes one Get.  Items that arrive together do not, so while such a
 * backlog lasts (gm, pm) a Get that leaves items behind, with Gets waiting,
 * returns not CanGet, and the seat opens it again, waking the next.  Places
 * for Puts the same.  Places added where a Put could already go wake nobody,
 * and an arriving Put stands behind those waiting: the seat's Get wakes one.
 *
 * The end.  A process whose Channel is shut says so in a message.  At the
 * position by which more than t have, a correct one's application asked, and
 * from it no process takes a Put, while Gets go on.  Each says when it holds
 * nothing.  The end is the first position that leaves the common ring empty
 * and every process in its subset having said that: read from the chain, never
 * by one process of itself, as the first to be empty would end it over the
 * others' items.  There each shuts its Channel and calls acEnd.  A process
 * outside that subset is one of t, and what it held stays there, as a message
 * that has not landed stays with acEnd's caller: its own Gets have it, in
 * either mode, and closing the Channel the rest.  One in the subsets that will
 * not say it holds nothing keeps the end from coming, as it keeps a turn: that
 * is not known from slow, and is not guessed at.
 */

#define HDR 13                      /* flags, turn, taken, want: then the items, each a length and its octets */
#define FINAL 1                     /* the turn is over */
#define PUTS 2                      /* Puts are waiting */
#define HUNGRY 4                    /* a Get is waiting */
#define LEAVES 8                    /* what it wanted it wants no more */
#define SHUTS 16                    /* its Channel is shut */
#define EMPTY 32                    /* the end: it holds nothing */
#define NEITHER ((chanSs_t)4)       /* neither CanGet nor CanPut, and not a shutdown */

struct itm {
  struct itm *n;
  chanBlb_t *b;                     /* 0 once gotten here */
  unsigned long q;                  /* its place */
  unsigned int f;                   /* from */
};

struct msg {                        /* a position's, until it is whole */
  struct msg *n;
  unsigned int p;
  unsigned int j;
  unsigned int l;
  unsigned char b[1];
};

struct pos {                        /* a position folded, its messages not all here */
  struct pos *n;
  unsigned int p;
  unsigned int o;                   /* owed */
  unsigned char l;                  /* the chain's last */
  unsigned char k[AC_SEATS];        /* 0 absent, 1 present, 2 with a message */
};

struct peer {                       /* replicated */
  struct itm *d;                    /* in doubt: its to take when the chain went on without it */
  chanBlb_t *b;                     /* an item arriving */
  unsigned int bs;                  /* allocated */
  unsigned int bl;                  /* octets here */
  unsigned int ll;                  /* octets of its length here */
  unsigned int dt;                  /* the turn it was in, 0 none */
  unsigned int db;                  /* taken as last heard */
  unsigned int w;                   /* items wanted */
  unsigned int gv;                  /* items given it, hybrid */
  unsigned int c;                   /* of its items, those in the common ring or in doubt */
  unsigned char lb[4];
  unsigned char h;                  /* a Get waits there */
  unsigned char q;                  /* in the queue of those that want */
  unsigned char in;                 /* in the last position */
  unsigned char p;                  /* Puts waited there when last heard */
  unsigned char x;                  /* its Channel is shut */
  unsigned char o;                  /* it held nothing when last heard, and was given nothing since */
  unsigned char z;                  /* it sent an item no correct process could: its items are not looked at */
};

struct ctx {
  void *(*a)(void *, unsigned long);
  void (*f)(void *);
  void (*d)(void *);
  int (*w)(void *, chanSs_t);
  void *x;
  void (*k)(void *);
  void *kx;
  chan_t *c;
  struct ac *ac;
  void **r;                         /* this process's ring */
  unsigned char *ra;                /* by place: it arrived by the chain */
  unsigned char *fb;                /* the message proposed, until it lands */
  struct itm *ob;                   /* the item leaving */
  struct itm *sn;                   /* those that left, until they land */
  struct itm **snt;
  void *mv;                         /* the seat's own operations */
  struct peer *e;
  struct msg *mh;
  struct pos *ph;
  struct itm *q;                    /* the common ring and what is past its size */
  struct itm **qt;
  struct itm *bk;                   /* global: given back, waiting for the turn to change */
  struct itm *cu;                   /* global: the next to be gotten here */
  unsigned long qs;                 /* the last place given */
  unsigned long ap;                 /* positions applied */
  pthread_mutex_t m;
  pthread_cond_t v;
  unsigned int mx;
  unsigned int ml;                  /* the longest item */
  unsigned int rm;                  /* places in r */
  unsigned int rh;
  unsigned int rn;
  unsigned int s;                   /* this process's ring size: it holds one more */
  unsigned int cs;                  /* the common ring's, the same */
  unsigned int gs;                  /* global: the size asked for with a turn, the same */
  unsigned int qn;
  unsigned int bn;
  unsigned int wq[AC_SEATS];
  unsigned int wn;
  unsigned int n;
  unsigned int tt;                  /* t */
  unsigned int me;
  unsigned int mm;                  /* the longest message */
  unsigned int fl;                  /* the message proposed's length, 0 none */
  unsigned int oo;                  /* of the item leaving, octets gone, its length's 4 first */
  unsigned int tn;                  /* the last turn given */
  unsigned int th;                  /* whose, n none */
  unsigned int tb;                  /* taken as last heard */
  unsigned int tw;                  /* may be taken past that */
  unsigned int mt;                  /* this process's last turn */
  unsigned int tk;                  /* taken in it */
  unsigned int lg;                  /* Gets here since the last delivery */
  unsigned int pa;                  /* positions an item has waited in this turn */
  unsigned int ch;                  /* positions to wait */
  chanSs_t t;                       /* the status the Channel has */
  unsigned char g;                  /* global */
  unsigned char dr;                 /* the seat's Get takes the item */
  unsigned char cl;                 /* this turn is closing */
  unsigned char gm;
  unsigned char pm;
  unsigned char kd;                 /* kicked */
  unsigned char ar;                 /* the waiting thread is to wait */
  unsigned char wk;                 /* a Put woke a Get here, which has not come: an item is its */
  unsigned char av;                 /* a launch is asked for.  The seat's thread's alone */
  unsigned char fp;                 /* the last position had items over */
  unsigned char fs;                 /* the same, or Puts wait elsewhere as each was last heard */
  unsigned char fg;                 /* the last position gave items to another, or another wants some */
  unsigned char fd;                 /* the ring was last fed by the chain */
  unsigned char sh;
  unsigned char nd;                 /* more than t are shut: no more Puts */
  unsigned char ed;                 /* the end */
  unsigned char st;
};

#define C ((struct ctx *)c)

/* is there an item for a Get, a place for a Put */
#define GETS(C) (C->g && !C->ed ? C->th == C->me && !C->cl && C->cu && C->tk - C->tb < C->tw : C->rn != 0)
#define PUTSOK(C) (!C->nd && C->rn <= C->s)

static void
chanStrBlbAcFLSOd(
  void *c
 ,chanSs_t s
){
  struct itm *i;
  struct msg *m;
  struct pos *p;
  unsigned int j;

  if (!c)
    return;
  while (C->rn) {
    C->d(C->r[C->rh]);
    if (++C->rh == C->rm)
      C->rh = 0;
    --C->rn;
  }
  if ((i = C->ob)) {
    i->n = C->sn;
    C->sn = i;
  }
  while ((i = C->sn)) {
    C->sn = i->n;
    C->d(i->b);
    C->f(i);
  }
  for (j = 0; C->e && j < C->n; ++j) {
    while ((i = C->e[j].d)) {
      C->e[j].d = i->n;
      C->f(i->b);
      C->f(i);
    }
    C->f(C->e[j].b);
  }
  while ((i = C->q)) {
    C->q = i->n;
    C->f(i->b);
    C->f(i);
  }
  while ((i = C->bk)) {
    C->bk = i->n;
    C->f(i->b);
    C->f(i);
  }
  while ((m = C->mh)) {
    C->mh = m->n;
    C->f(m);
  }
  while ((p = C->ph)) {
    C->ph = p->n;
    C->f(p);
  }
  pthread_cond_destroy(&C->v);
  pthread_mutex_destroy(&C->m);
  C->f(C->fb);
  C->f(C->e);
  C->f(C->ra);
  C->f(C->r);
  C->f(c);
  (void)s;
}

static chanSs_t
chanStrBlbAcFLSOi(
  void *c
 ,chanSo_t o
 ,chanSw_t w
 ,void **v
){
  unsigned int s;
  int k;

  if (!c)
    return (0);
  pthread_mutex_lock(&C->m);
  k = 0;
  if (v == &C->mv) {
    *v = 0;
    if (o == chanSoGet && C->dr) {
      *v = C->r[C->rh];
      if (++C->rh == C->rm)
        C->rh = 0;
      --C->rn;
    }
  } else if (o == chanSoPut && (*(chanBlb_t **)v)->l > C->ml) {
    /* the application's error, which a Store cannot refuse: shut, not lost in silence */
    C->d(*v);
    C->t = 0;
    if (!C->kd) {
      C->kd = 1;
      C->k(C->kx);
    }
    pthread_mutex_unlock(&C->m);
    return (0);
  } else if (o == chanSoPut) {
    if (!C->g && !C->rn && (w & chanSwNoGet) && !C->fg && C->s)
      --C->s;
    s = C->rh + C->rn;
    if (s >= C->rm)
      s -= C->rm;
    C->r[s] = *v;
    C->ra[s] = 0;
    ++C->rn;
    C->fd = 0;
    if (!C->g && !(C->t & chanSsCanGet) && !(w & chanSwNoGet))
      C->wk = 1;
    if (!C->g && C->rn > C->s && !(w & chanSwNoGet) && C->s < C->mx)
      ++C->s;
    k = 1;
  } else {
    ++C->lg;
    C->wk = 0;
    if (C->g && !C->ed) {
      *v = C->cu->b;
      C->cu->b = 0;
      C->cu = C->cu->n;
      ++C->tk;
      C->pa = 0;
      C->ch = 1;
      k = 1;
    } else {
      if (C->rn > C->s && !(w & chanSwNoPut) && C->s < C->mx)
        ++C->s;
      *v = C->r[C->rh];
      if (++C->rh == C->rm)
        C->rh = 0;
      --C->rn;
      if (!C->rn && (w & chanSwNoPut) && !C->fs && C->s)
        --C->s;
      k = C->fd || (C->nd && !C->rn) || (!C->rn && !(w & chanSwNoGet) && !(C->e && C->e[C->me].q && C->e[C->me].h));
    }
  }
  s = 0;
  if (GETS(C)) {
    if (o == chanSoGet && C->gm && !C->ed && !(w & chanSwNoGet))
      k = 1;
    else
      s |= chanSsCanGet;
    if (w & chanSwNoGet)
      C->gm = 0;
  } else
    C->gm = 0;
  if (PUTSOK(C)) {
    if (o == chanSoPut && C->pm && !(w & chanSwNoPut))
      k = 1;
    else
      s |= chanSsCanPut;
    if (w & chanSwNoPut)
      C->pm = 0;
  } else
    C->pm = 0;
  C->t = s ? (chanSs_t)s : NEITHER;
  if (k && !C->kd) {
    C->kd = 1;
    C->k(C->kx);
  }
  pthread_mutex_unlock(&C->m);
  return (s ? (chanSs_t)s : NEITHER);
}

/* wait for the Channel to be shut, and say so */
static void *
shutter(
  void *c
){
  chan_t *h;
  chanOs_t s;

  h = C->c;
  s = chanOp(0, h, 0, chanOpSht);
  pthread_mutex_lock(&C->m);
  if (s == chanOsSht)               /* else no memory to wait with: chanStrBlbAcFLSOdo finds it */
    C->sh = 1;
  pthread_cond_signal(&C->v);
  if (!C->kd) {
    C->kd = 1;
    C->k(C->kx);
  }
  pthread_mutex_unlock(&C->m);
  chanClose(h);
  return (0);
}

/* wait for a Get to wait, and say so */
static void *
waiter(
  void *c
){
  chan_t *h;
  chanOs_t s;

  h = C->c;
  for (;;) {
    pthread_mutex_lock(&C->m);
    while (!C->ar && !C->sh)
      pthread_cond_wait(&C->v, &C->m);
    s = C->sh ? chanOsSht : chanOsNop;
    pthread_mutex_unlock(&C->m);
    if (s == chanOsSht)
      break;
    s = chanOp(0, h, 0, chanOpPut);
    pthread_mutex_lock(&C->m);
    C->ar = 0;
    if (s == chanOsSht)
      C->sh = 1;
    if (s != chanOsNop && !C->kd) { /* no memory to wait with: again when chanStrBlbAcFLSOdo says */
      C->kd = 1;
      C->k(C->kx);
    }
    pthread_mutex_unlock(&C->m);
  }
  chanClose(h);
  return (0);
}

/* every position whole here, in order.  Locked.  Return 0 where this seat could not */
static int
apply(
  void *c
){
  struct pos *p;
  struct msg *m;
  struct msg **mp;
  struct itm *i;
  struct itm **ip;
  struct peer *e;
  const unsigned char *b;
  void *v;
  unsigned int j;
  unsigned int k;
  unsigned int l;
  unsigned int q0;                  /* in the common ring before */
  unsigned int ta;                  /* gotten from it */
  unsigned int pu;                  /* put to it */
  unsigned int pw;                  /* Puts wait somewhere */
  unsigned int po;                  /* elsewhere */
  unsigned int go;                  /* given to this process */
  int gr;                           /* the common ring grows */

  while ((p = C->ph) && !p->o) {
    if (C->ed)
      goto over;                    /* past the end nothing lands */
    q0 = C->qn;
    ta = pu = pw = go = 0;
    for (j = 0; j < C->n; ++j)
      C->e[j].in = p->k[j] != 0;
    if (C->th < C->n && !C->e[C->th].in) {
      /* gone on without: what it may have taken is in doubt till it says */
      e = &C->e[C->th];
      e->dt = C->tn;
      e->db = C->tb;
      for (ip = &C->q, k = 0; *ip && k < C->tw; ip = &(*ip)->n, ++k);
      if (k) {
        e->d = C->q;
        C->q = *ip;
        *ip = 0;
        if (!C->q)
          C->qt = &C->q;
        C->qn -= k;
      }
      if (C->th == C->me)
        C->cl = 1;
      C->th = C->n;
    }
    for (j = 0; j < C->n; ++j) if (p->k[j] == 2) {
      for (mp = &C->mh; (m = *mp) && (m->p != p->p || m->j != j); mp = &m->n);
      if (!m)
        continue;                   /* agreed, and no message of it anywhere */
      *mp = m->n;
      if (m->l < HDR) {
        C->f(m);
        continue;
      }
      b = m->b;
      e = &C->e[j];
      e->p = (b[0] & PUTS) != 0;
      l = (unsigned int)b[5] << 24 | (unsigned int)b[6] << 16 | (unsigned int)b[7] << 8 | b[8];
      e->o = b[0] & EMPTY && (C->g || l == e->gv); /* said before it was given its last, it is not so */
      if (b[0] & SHUTS)
        e->x = 1;
      if (C->g) {
        k = (unsigned int)b[1] << 24 | (unsigned int)b[2] << 16 | (unsigned int)b[3] << 8 | b[4];
        if (j == C->th && k == C->tn) {
          l -= C->tb;
          if (l > C->tw || l > C->qn)
            l = 0;
          C->tb += l;
          ta += l;
          for (; l; --l) {
            i = C->q;
            if (!(C->q = i->n))
              C->qt = &C->q;
            --C->qn;
            --C->e[i->f].c;
            C->f(i->b);
            C->f(i);
          }
          if (b[0] & FINAL) {
            C->th = C->n;
            if (j == C->me)
              C->cl = 0;
          }
        } else if (e->dt && k == e->dt) {
          for (l -= e->db, k = 0, i = e->d; i; i = i->n)
            ++k;
          if (l > k)
            l = 0;
          e->db += l;
          for (; l; --l) {
            i = e->d;
            e->d = i->n;
            --C->e[i->f].c;
            C->f(i->b);
            C->f(i);
          }
          if (b[0] & FINAL) {
            /* the rest go back to their places, but not under the
             * process whose turn it is: what it says it took is counted
             * from the head */
            for (ip = &C->bk; (i = e->d); ip = &i->n) {
              while (*ip && (*ip)->q < i->q)
                ip = &(*ip)->n;
              e->d = i->n;
              i->n = *ip;
              *ip = i;
              ++C->bn;
            }
            e->dt = 0;
            if (j == C->me)
              C->cl = 0;
          }
        }
      }
      k = (unsigned int)b[9] << 24 | (unsigned int)b[10] << 16 | (unsigned int)b[11] << 8 | b[12];
      if (k > C->mx + 1)
        k = C->mx + 1;
      e->h = (b[0] & HUNGRY) != 0;
      if (b[0] & LEAVES && e->q) {
        for (l = 0; C->wq[l] != j; ++l);
        --C->wn;
        memmove(&C->wq[l], &C->wq[l + 1], (C->wn - l) * sizeof (C->wq[0]));
        e->q = 0;
        e->w = 0;
      }
      if (k) {
        if (C->g && j == C->th) {
          if (k > C->tw)
            C->tw = k;
        } else {
          e->w = k;
          if (!e->q) {
            e->q = 1;
            C->wq[C->wn++] = j;
          }
        }
      }
      for (b += HDR, l = e->z ? 0 : m->l - HDR; l; ) {
        if (e->ll < sizeof (e->lb)) {
          e->lb[e->ll++] = *b++;
          --l;
          if (e->ll < sizeof (e->lb))
            continue;
          e->bl = e->bs = 0;
        }
        k = (unsigned int)e->lb[0] << 24 | (unsigned int)e->lb[1] << 16 | (unsigned int)e->lb[2] << 8 | e->lb[3];
        if (k > C->ml) {
          e->z = 1;                 /* and where the next begins is not known */
          C->f(e->b);
          e->b = 0;
          break;
        }
        k -= e->bl;
        if (k > l)
          k = l;
        if (!e->b || k > e->bs - e->bl) {
          unsigned int w;           /* its length */

          /* as its octets come, never on the word of its length */
          w = (unsigned int)e->lb[0] << 24 | (unsigned int)e->lb[1] << 16 | (unsigned int)e->lb[2] << 8 | e->lb[3];
          e->bs = e->bs > w / 2 ? w : e->bl + k > e->bs * 2 ? e->bl + k : e->bs * 2;
          if (!(v = C->a(e->b, chanBlb_tSize(e->bs)))) {
            C->f(m);
            return (0);
          }
          e->b = v;
        }
        memcpy(e->b->b + e->bl, b, k);
        e->bl += k;
        b += k;
        l -= k;
        k = (unsigned int)e->lb[0] << 24 | (unsigned int)e->lb[1] << 16 | (unsigned int)e->lb[2] << 8 | e->lb[3];
        if (e->bl < k)
          continue;
        e->b->l = k;
        e->ll = 0;
        if (j == C->me && (i = C->sn)) {
          if (!(C->sn = i->n))
            C->snt = &C->sn;
          C->f(i->b);
          C->f(i);
        }
        if (e->c >= (C->n + 4) * (C->mx + 1)) {
          C->f(e->b);               /* no correct seat has so many */
          e->b = 0;
          continue;
        }
        if (!(i = C->a(0, sizeof (*i)))) {
          C->f(m);
          return (0);
        }
        i->n = 0;
        i->b = e->b;
        i->q = ++C->qs;
        i->f = j;
        e->b = 0;
        ++e->c;
        *C->qt = i;
        C->qt = &i->n;
        ++C->qn;
        ++pu;
      }
      C->f(m);
    }
    for (po = j = 0; j < C->n; ++j)
      if (C->e[j].in && C->e[j].p) {
        pw = 1;
        if (j != C->me)
          po = 1;
      }
    /* the common ring's size, before the Gets */
    gr = q0 > C->cs && pw && ta;
    if (pu && C->qn > C->cs && !q0 && (C->wn || C->th < C->n))
      gr = 1;
    if (pu && !q0 && !C->wn && C->th == C->n && C->cs)
      --C->cs;
    if (C->g) {
      if (C->th == C->n) {
        for (ip = &C->q; (i = C->bk); ip = &i->n) {
          while (*ip && (*ip)->q < i->q)
            ip = &(*ip)->n;
          C->bk = i->n;
          if (!(i->n = *ip))
            C->qt = &i->n;
          *ip = i;
          ++C->qn;
          --C->bn;
        }
        for (l = 0; l < C->wn; ++l) {
          e = &C->e[C->wq[l]];
          if (!e->in || e->dt)
            continue;
          C->th = C->wq[l];
          --C->wn;
          memmove(&C->wq[l], &C->wq[l + 1], (C->wn - l) * sizeof (C->wq[0]));
          e->q = 0;
          C->tw = e->w;
          e->w = 0;
          C->tb = 0;
          if (!++C->tn)
            ++C->tn;
          if (C->th == C->me) {
            C->mt = C->tn;
            C->tk = 0;
            C->pa = 0;
          }
          break;
        }
      }
      if (C->th == C->me && !C->cl) {
        for (C->cu = C->q; C->cu && !C->cu->b; C->cu = C->cu->n);
        C->gm = 1;
      }
    } else {
      /* one each in turn, to those the position heard */
      C->fg = 0;
      for (l = 0; C->q && l < C->wn; ) {
        j = C->wq[l];
        e = &C->e[j];
        if (!e->in) {
          ++l;
          continue;
        }
        if (C->qn > C->cs && pw)
          gr = 1;
        i = C->q;
        if (!(C->q = i->n))
          C->qt = &C->q;
        --C->qn;
        --C->e[i->f].c;
        ++ta;
        ++e->gv;
        e->o = 0;
        if (j == C->me) {           /* there is room: see chanStrBlbAcFLSOa */
          k = C->rh + C->rn;
          if (k >= C->rm)
            k -= C->rm;
          C->r[k] = i->b;
          C->ra[k] = 1;
          ++C->rn;
          C->fd = 1;
          C->gm = 1;
          ++go;
        } else {
          C->fg = 1;
          C->f(i->b);
        }
        C->f(i);
        --C->wn;
        memmove(&C->wq[l], &C->wq[l + 1], (C->wn - l) * sizeof (C->wq[0]));
        if (--e->w)
          C->wq[C->wn++] = j;
        else
          e->q = 0;
      }
    }
    for (j = 0; j < C->wn; ++j)
      if (C->wq[j] != C->me && C->e[C->wq[j]].in)
        C->fg = 1;
    if (gr && C->cs < C->mx)
      ++C->cs;
    if (ta && !C->qn && !pw && C->cs)
      --C->cs;
    if ((C->fp = C->qn != 0))
      po = 1;
    C->fs = po;
    if (go) {
      if (C->rn > go && C->s)
        --C->s;                     /* some of the last are still here */
      else if (C->rn == go && C->fs && C->s < C->mx) {
        ++C->s;
        C->pm = 1;
      }
    }
    if (!C->nd) {
      for (j = k = 0; j < C->n; ++j)
        k += C->e[j].x;
      C->nd = k > C->tt;
    }
    if (C->nd && !C->qn && !C->bn) {
      for (j = 0; j < C->n && (!C->e[j].in || (C->e[j].o && !C->e[j].dt)); ++j);
      if (j == C->n)
        C->ed = 1;
    }
    if (p->l)
      C->ed = 1;                    /* or however else it came */
    if (C->ed) {
      C->nd = 1;
      /* what this process still held, and none will hear of, is for its own
       * Gets: what it had not taken when gone on without, or of its turn if
       * the end came some other way, then its items that did not land, then its
       * ring.  One place more: the Channel can still have CanPut, and a thread
       * waiting for this lock with it */
      if ((i = C->ob)) {
        i->n = 0;
        *C->snt = i;
        C->ob = 0;
      }
      e = &C->e[C->me];
      for (k = C->rn + 1, i = e->d; i; i = i->n)
        k += i->b != 0;
      for (l = 0, i = C->q; C->th == C->me && i && l < C->tw; i = i->n, ++l)
        k += i->b != 0;
      for (i = C->sn; i; i = i->n)
        ++k;
      if (k > C->rn + 1) {
        void **r;
        unsigned char *ra;

        if (!(r = C->a(0, k * sizeof (*r)))) {
          C->ed = 0;                /* a Get still has what the status says it can */
          return (0);
        }
        if (!(ra = C->a(0, k))) {
          C->f(r);
          C->ed = 0;
          return (0);
        }
        memset(ra, 0, k);
        for (l = 0, i = e->d; i; i = i->n)
          if (i->b) {
            r[l++] = i->b;
            i->b = 0;
          }
        if (C->th == C->me)
          for (j = 0, i = C->q; i && j < C->tw; i = i->n, ++j)
            if (i->b) {
              r[l++] = i->b;
              i->b = 0;
            }
        while ((i = C->sn)) {
          C->sn = i->n;
          r[l++] = i->b;
          C->f(i);
        }
        for (; C->rn; --C->rn) {
          r[l++] = C->r[C->rh];
          if (++C->rh == C->rm)
            C->rh = 0;
        }
        C->f(C->r);
        C->f(C->ra);
        C->r = r;
        C->ra = ra;
        C->rm = k;
        C->rn = k - 1;
        C->rh = 0;
      }
      C->snt = &C->sn;
      C->cu = 0;
      acEnd(C->ac);
    }
    C->lg = 0;
    C->wk = 0;
    if (C->th == C->me && C->cu && C->t & chanSsCanGet && C->pa < C->ch)
      ++C->pa;
over:
    ++C->ap;
    for (mp = &C->mh; (m = *mp); )  /* the rotations and noops */
      if (m->p == p->p) {
        *mp = m->n;
        C->f(m);
      } else
        mp = &m->n;
    C->ph = p->n;
    C->f(p);
  }
  return (1);
}

static void
failed(
  void *c
){
  C->st = 1;
  acQuiet(C->ac);
}

static void
cbChain(
  void *c
 ,const struct acChain *h
){
  struct pos *p;
  struct pos **pp;
  struct msg *m;
  unsigned int j;

  pthread_mutex_lock(&C->m);
  if (C->st)
    goto exit;
  C->av = 0;
  if (!(p = C->a(0, sizeof (*p))))
    goto fail;
  memset(p, 0, sizeof (*p));
  p->p = h->position;
  p->l = h->end;
  for (j = 0; j < C->n; ++j)
    if (h->subset[j / 8] >> j % 8 & 1) {
      p->k[j] = h->kind[j] == AC_PAYLOAD ? 2 : 1;
      if (j != C->me)
        ++p->o;
    }
  for (m = C->mh; m; m = m->n)
    if (m->p == p->p)
      --p->o;
  if (p->k[C->me] == 2) {
    /* one message at a time is proposed: this is it */
    if (!(m = C->a(0, sizeof (*m) + C->fl))) {
      C->f(p);
      goto fail;
    }
    m->p = p->p;
    m->j = C->me;
    m->l = C->fl;
    memcpy(m->b, C->fb, C->fl);
    m->n = C->mh;
    C->mh = m;
    C->fl = 0;
  }
  for (pp = &C->ph; *pp; pp = &(*pp)->n);
  *pp = p;
  if (!apply(c)) {
fail:
    failed(c);
  }
exit:
  pthread_mutex_unlock(&C->m);
}

static void
cbMessage(
  void *c
 ,const struct acMessage *h
){
  struct pos *p;
  struct msg *m;
  unsigned int l;

  pthread_mutex_lock(&C->m);
  if (C->st)
    goto exit;
  /* no message, or a rotation or noop: kept as heard, of no length */
  l = h->verdict == AC_PASS && h->kind == AC_PAYLOAD ? h->len : 0;
  if (!(m = C->a(0, sizeof (*m) + l)))
    goto fail;
  m->p = h->position;
  m->j = h->member;
  if ((m->l = l))
    memcpy(m->b, h->msg, l);
  m->n = C->mh;
  C->mh = m;
  for (p = C->ph; p && p->p != m->p; p = p->n);
  if (p)
    --p->o;
  if (!apply(c)) {
fail:
    failed(c);
  }
exit:
  pthread_mutex_unlock(&C->m);
}

static void
cbReleased(
  void *c
 ,unsigned int p
 ,unsigned int t
){
  (void)c;
  (void)p;
  (void)t;
}

/*
 * The message of a launch, or with mb 0 whether there is a reason for one.
 * It is made of what is at hand then.  One is proposed until it lands, the
 * same octets each time.
 */
static unsigned int
cbPropose(
  void *c
 ,unsigned char *mb
 ,unsigned int mm
){
  unsigned int d;                   /* wanted elsewhere */
  unsigned int hd;                  /* of that, by Gets waiting with nothing on the way */
  unsigned int rm;                  /* room in the common ring */
  unsigned int ot;                  /* others wait their turn */
  unsigned int wa;                  /* wanted here */
  unsigned int f;
  unsigned int k;
  unsigned int l;
  unsigned int n;
  int gw;                           /* a Get waits here */
  int pw;                           /* a Put waits here */
  int lf;                           /* the launch leaves some it could not take: a Put it woke may have come since */
  chanOs_t s;

  gw = chanOp(-1, C->c, 0, chanOpPut) == chanOsPut;
  pw = chanOp(-1, C->c, 0, chanOpGet) == chanOsGet;
  pthread_mutex_lock(&C->m);
  l = 0;
  if (C->st || C->ed)
    goto exit;
  if (C->fl) {
    l = C->fl;
    if (mb)
      memcpy(mb, C->fb, l);
    goto exit;
  }
  for (d = hd = ot = k = 0; k < C->n; ++k)
    if (k != C->me && C->e[k].in && C->e[k].q) {
      ++ot;
      d += C->e[k].w;
      hd += C->e[k].h;
    }
  if (C->fp)
    hd = 0;
  rm = C->cs + 1 > C->qn + C->bn ? C->cs + 1 - C->qn - C->bn : 0;
  if (!rm && !C->e[C->me].c)
    rm = 1;                         /* always one of each process's: none can keep the others' out */
  f = pw ? PUTS : 0;
  wa = 0;
  if (C->g) {
    if (C->th == C->me && !C->cl) {
      n = C->cu && C->tk - C->tb < C->tw; /* there is one to get */
      k = C->tk && C->tk - C->tb >= C->tw && gw && C->qn > C->tw; /* a larger share would have been gotten */
      /* others wait: done once nothing is left to get, or nobody here
       * waits to, or one said to wait has not come */
      if (C->sh || ((ot || C->bn) && (n ? (C->tk && !gw) || C->pa >= C->ch : C->tk || !gw || C->bn))) {
        if (!mb) {
          l = 1;
          goto exit;
        }
        if (n && !C->tk && C->ch < 1U << 8)
          C->ch *= 2;               /* a Get may be on its way, for how long is not known: wait longer next */
        if (n && C->gs)
          --C->gs;
        else if (k && C->gs < C->mx)
          ++C->gs;
        C->cl = 1;
      } else {
        if (k && C->gs < C->mx) {
          if (mb)
            ++C->gs;
          wa = C->gs + 1;
        }
        if (n && (ot || C->bn))
          l = 1;                    /* others wait: the next position is how long a Get here may still take */
      }
    }
    if (C->cl) {
      if (C->t & chanSsCanGet) {
        C->dr = 0;
        pthread_mutex_unlock(&C->m);
        chanOp(-1, C->c, &C->mv, chanOpGet);
        pthread_mutex_lock(&C->m);
      }
      if (!(C->t & chanSsCanGet))
        f |= FINAL;
    }
    if (gw && !C->sh && !wa && !C->e[C->me].q && (C->th != C->me || C->cl) && (!C->cl || f & FINAL))
      wa = C->gs + 1;
    if (f & FINAL || wa || (C->th == C->me && C->tk != C->tb)
     || (C->e[C->me].q && C->qn + C->bn)) /* missed when they were given, or another has them: be heard, and hear */
      l = 1;
    d = 0;
  } else {
    n = C->rn;
    if (!C->e[C->me].q && !C->sh) {
      if (gw && !n)
        wa = C->s + 1;
      else if (C->fd && n <= C->s && !C->nd)
        wa = C->s + 1 - n;
    }
    if (gw)
      f |= HUNGRY;
    if (wa || (C->e[C->me].q && (C->qn || (gw && !n && !(C->e[C->me].h && C->e[C->me].in)))))
      l = 1;                        /* the last: none elsewhere knows a Get waits, or that this process is there */
    if (C->sh || (pw && !gw && n > C->s && rm)) {
      /* a Put waits, and the common ring has room.  A want made for a Get that
       * another Put served would only bring the items back.  Gets came since
       * the last delivery: see if they do till the next */
      if (C->e[C->me].q) {
        f |= LEAVES;
        l = 1;
      } else if (!C->sh && C->lg)
        l = 1;
    }
  }
  if (C->g && C->sh && C->e[C->me].q) {
    f |= LEAVES;
    l = 1;
  }
  if (C->sh) {
    f |= SHUTS;
    if (!C->e[C->me].x)
      l = 1;
  }
  /* the end, but for what each says: this holds nothing, and says so.  Then what
   * is waited for is a word from another, or a position without that one, and
   * only another position has either.  With some in common it is a Get */
  if (C->nd && !C->rn && !C->ob && (C->sh || !(C->t & chanSsCanPut)) && !(C->qn + C->bn))
    l = 1;
  if (!mb) {
    if (C->ob)
      l = 1;
    else if (C->rn) {
      if (C->g)
        l |= rm != 0;
      else if (C->sh)
        l |= d || rm;
      else if (C->t & chanSsCanGet)
        l |= C->ra[C->rh] ? hd != 0 : d || /* a woken Get's too: till the next delivery */
          (C->rn > C->s && !C->lg && !C->e[C->me].q && rm);
    }
    goto exit;
  }
  k = l;
  l = HDR;
  if (mm > C->mm)
    mm = C->mm;
  for (lf = 0, n = 0; ; ) {
    if (!C->ob) {
      struct itm *i;
      if (!C->rn)
        break;
      if (l >= mm) {
        lf = 1;
        break;
      }
      if (C->g) {
        if (n >= rm) {
          lf = 1;
          break;
        }
        if (!(i = C->a(0, sizeof (*i)))) {
          lf = 1;                   /* no memory: later */
          break;
        }
        i->b = C->r[C->rh];
        if (++C->rh == C->rm)
          C->rh = 0;
        --C->rn;
        C->pm = 1;
      } else {
        if (!C->sh && C->rn <= C->wk)
          break;
        if (C->sh ? n >= d + rm : C->ra[C->rh] ? n >= hd
         : n >= d && (C->rn <= C->s || C->lg || C->e[C->me].q || n >= d + rm)) {
          lf = !C->ra[C->rh];
          break;
        }
        if (!(i = C->a(0, sizeof (*i)))) {
          lf = 1;                   /* no memory: later */
          break;
        }
        if (C->sh && !(C->t & chanSsCanGet)) {
          i->b = C->r[C->rh];       /* shut, and no Get can come */
          if (++C->rh == C->rm)
            C->rh = 0;
          --C->rn;
        } else {
          C->dr = 1;
          C->mv = 0;
          pthread_mutex_unlock(&C->m);
          s = chanOp(-1, C->c, &C->mv, chanOpGet);
          pthread_mutex_lock(&C->m);
          C->dr = 0;
          if (s != chanOsGet) {
            C->f(i);
            break;                  /* a Get here is ahead */
          }
          i->b = C->mv;
        }
      }
      i->n = 0;
      C->ob = i;
      C->oo = 0;
      ++n;
    }
    if (l >= mm)
      break;
    for (; C->oo < 4 && l < mm; ++C->oo)
      C->fb[l++] = C->ob->b->l >> 8 * (3 - C->oo);
    if (C->oo >= 4) {
      k = C->ob->b->l - (C->oo - 4);
      if (k > mm - l)
        k = mm - l;
      memcpy(C->fb + l, C->ob->b->b + (C->oo - 4), k);
      l += k;
      C->oo += k;
      if (C->oo - 4 == C->ob->b->l) {
        *C->snt = C->ob;            /* it may yet not land */
        C->snt = &C->ob->n;
        C->ob = 0;
      }
    }
    k = 1;
  }
  if (!k) {
    l = 0;
    goto exit;
  }
  if (n) {
    if (lf) {
      if (C->s)
        --C->s;                     /* more than a launch takes */
    } else if (pw) {
      if (C->s < C->mx)
        ++C->s;
      C->pm = 1;
    } else if (C->g && C->s)
      --C->s;
  }
  if (C->nd && !C->rn && !C->ob && (C->sh || !(C->t & chanSsCanPut)))
    f |= EMPTY;
  k = C->mt;
  C->fb[0] = f;
  C->fb[1] = k >> 24;
  C->fb[2] = k >> 16;
  C->fb[3] = k >> 8;
  C->fb[4] = k;
  k = C->g ? C->tk : C->e[C->me].gv;
  C->fb[5] = k >> 24;
  C->fb[6] = k >> 16;
  C->fb[7] = k >> 8;
  C->fb[8] = k;
  C->fb[9] = wa >> 24;
  C->fb[10] = wa >> 16;
  C->fb[11] = wa >> 8;
  C->fb[12] = wa;
  C->fl = l;
  memcpy(mb, C->fb, l);
exit:
  pthread_mutex_unlock(&C->m);
  return (l);
}

void
chanStrBlbAcFLSOcb(
  void *c
 ,struct acCb *b
){
  b->ctx = c;
  b->chain = cbChain;
  b->message = cbMessage;
  b->released = cbReleased;
  b->propose = cbPropose;
}

int
chanStrBlbAcFLSOgo(
  void *c
 ,chan_t *h
 ,struct ac *ac
){
  const struct acPar *p;
  pthread_t t;

  if (!c || !h || !ac || !(p = acPar(ac)) || p->msgMax <= HDR)
    return (0);
  C->n = C->th = p->n;
  C->tt = p->t;
  C->me = p->self;
  C->mm = p->msgMax;
  if (!(C->fb = C->a(0, C->mm)) || !(C->e = C->a(0, C->n * sizeof (*C->e))))
    return (0);
  memset(C->e, 0, C->n * sizeof (*C->e));
  C->ac = ac;
  C->c = h;
  C->kd = 1;                        /* none until chanStrBlbAcFLSOdo is first called */
  chanOpen(h);
  if (pthread_create(&t, 0, shutter, c)) {
    chanClose(h);
    return (0);
  }
  pthread_detach(t);
  chanOpen(h);
  if (pthread_create(&t, 0, waiter, c)) {
    chanShut(h);                    /* the other leaves */
    chanClose(h);
    return (0);
  }
  pthread_detach(t);
  return (1);
}

unsigned int
chanStrBlbAcFLSOdo(
  void *c
){
  chanOs_t s;
  unsigned int g;
  unsigned int p;
  unsigned int r;
  int w;
  int x;                            /* no more Puts */

  r = 0;
  w = chanOp(-1, C->c, 0, chanOpGet) == chanOsGet;
  pthread_mutex_lock(&C->m);
  C->kd = 0;
  if (C->st) {
    C->sh = 1;
    pthread_cond_signal(&C->v);
    pthread_mutex_unlock(&C->m);
    chanShut(C->c);
    return (chanStrBlbAcFLSOstop);
  }
  g = !C->sh && GETS(C) && !(C->t & chanSsCanGet);
  p = !C->sh && PUTSOK(C) && (!(C->t & chanSsCanPut) || (C->pm && w && C->t & chanSsCanGet));
  x = !C->sh && C->nd && C->t & chanSsCanPut;
  s = chanOsNop;
  if (g || p || x) {
    if (C->t == NEITHER) {
      C->t = (chanSs_t)((g ? chanSsCanGet : 0) | (p ? chanSsCanPut : 0));
      g = C->t;
      pthread_mutex_unlock(&C->m);
      if (C->w(C->x, (chanSs_t)g)) {
        s = chanOsSht;
        pthread_mutex_lock(&C->m);
        C->t = NEITHER;             /* the Channel did not take it */
        pthread_mutex_unlock(&C->m);
      }
    } else {
      C->dr = 0;
      pthread_mutex_unlock(&C->m);
      s = chanOp(-1, C->c, &C->mv, g || x ? chanOpPut : chanOpGet);
    }
  } else
    pthread_mutex_unlock(&C->m);
  if (s != chanOsSht)
    s = chanOp(-1, C->c, 0, chanOpPut);
  pthread_mutex_lock(&C->m);
  if (s == chanOsSht)
    C->sh = 1;
  if (C->sh || (s != chanOsPut && !C->ar)) {
    C->ar = 1;
    pthread_cond_signal(&C->v);
  }
  /* the end: Gets still have what the Store has for them, so that is opened first */
  if (C->ed && (C->sh || !GETS(C) || C->t & chanSsCanGet)) {
    r |= chanStrBlbAcFLSOend;
    x = !C->sh;
  } else
    x = 0;
  pthread_mutex_unlock(&C->m);
  if (x)
    chanShut(C->c);
  /* asked once, it stands until the position it opens folds.  With one in hand
   * nothing can be done until that folds, and this is called again after the
   * acWork that folds it: to go round until then takes the processor from the
   * others */
  if (!C->av && cbPropose(c, 0, 0) && !acAvailable(C->ac)) {
    C->av = 1;
    r |= chanStrBlbAcFLSOwork;
  }
  return (r);
}

chanSs_t
chanStrBlbAcFLSOa(
  void *(*a)(void *, unsigned long)
 ,void (*f)(void *)
 ,void (*u)(void *)
 ,int (*w)(void *, chanSs_t)
 ,void *x
 ,chanSd_t *d
 ,chanSi_t *i
 ,void **v
 ,va_list l
){
  struct ctx *c;
  void (*k)(void *);
  void *kx;
  void **o;
  chanStrBlbAcFLSOm_t g;
  unsigned int m;
  unsigned int n;

  if (!v)
    return (0);
  *v = 0;
  g = va_arg(l, chanStrBlbAcFLSOm_t);
  m = va_arg(l, unsigned int);
  n = va_arg(l, unsigned int);
  k = va_arg(l, void (*)(void *));
  kx = va_arg(l, void *);
  o = va_arg(l, void **);
  if (!a || !f || !w || !k || !o || m > 0xffff || n > 0x7fffffff)
    return (0);
  if (!(c = a(0, sizeof (*c))))
    return (0);
  memset(c, 0, sizeof (*c));
  /* this process's Puts to max + 1, and the items of one want still coming
   * when the next was made, max + 1 each */
  c->rm = 4 * (m + 1);
  if (!(c->r = a(0, c->rm * sizeof (*c->r)))
   || !(c->ra = a(0, c->rm))
   || pthread_mutex_init(&c->m, 0)) {
    f(c->ra);
    f(c->r);
    f(c);
    return (0);
  }
  if (pthread_cond_init(&c->v, 0)) {
    pthread_mutex_destroy(&c->m);
    f(c->ra);
    f(c->r);
    f(c);
    return (0);
  }
  c->a = a;
  c->f = f;
  c->d = u ? u : f;                 /* each is one allocation */
  c->w = w;
  c->x = x;
  c->k = k;
  c->kx = kx;
  c->g = g == chanStrBlbAcFLSOglobal;
  c->mx = m;
  c->ml = n;
  c->ch = 1;
  c->qt = &c->q;
  c->snt = &c->sn;
  c->t = chanSsCanPut;
  *d = chanStrBlbAcFLSOd;
  *i = chanStrBlbAcFLSOi;
  *v = c;
  *o = c;
  return (chanSsCanPut);
}
