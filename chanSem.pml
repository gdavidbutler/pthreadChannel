/*
 * Promela model of pthreadChannel chan.c
 * Copyright (C) 2026 G. David Butler <gdb@dbSystems.com>
 *
 * Generated with Claude Code (https://claude.ai/code)
 *
 * What a Channel means, and nothing of how: there is no lock, no signal and no wake here.
 *
 *  A thread gets in line at each Channel of its array, one after another, and goes when it can (GO).
 *
 * Nothing makes two threads name their Channels in the same order, so two can each be ahead of the other.
 *  So a chanAll in line holds nobody up.
 *
 * Checked at rest, when nothing more can happen:
 *  a thread that can go has gone, though it would be ahead of its turn, and
 *  the threads the scene names are done.
 * And always: no item is lost, made, or put where there is no room.
 *
 * The scenes, S from 1 to 16, are in chanScene.h
 *
 * Build and run:
 *   spin -DS=1 -a chanSem.pml
 *   cc -DSAFETY -O2 -o pan pan.c
 *   ./pan -E -m200000    # -E: a thread may rightly wait for ever, what is wrong is asserted
 *
 * Each of these takes a rule away, and fails:
 *   -DMUTANT_HOLD   S=9   a chanAll in line holds the others up: two that cross wait for each other
 *   -DMUTANT_SHUT   S=5   a shut is not told
 */
#define NT 4               /* threads */
#define NC 2               /* Channels */

mtype = { NOP, GET, PUT, MGET, MPUT, SHT };  /* MGET, MPUT, SHT: monitors, 0 for val */
mtype = { ONE, ALL };

byte cnt[NC];              /* items in the Store */
byte cap[NC];              /* and its size */
bool sht[NC];              /* is shut */
byte line[NC];             /* places taken in its line */

typedef arr { mtype f; mtype o[2]; byte c[2]; byte n[2]; bool all };
arr  a[NT];                /* what a thread asks for, its place in each line, 0: none; it is in them all */
byte put, got, began;      /* items */

/* u is in line at x for k; ahead of t's i-th */
#define INI(u,j,k,x)  (a[u].n[j] && a[u].o[j] == k && a[u].c[j] == x)
#define IN(u,k,x)     (INI(u,0,k,x) || INI(u,1,k,x))
#ifdef MUTANT_HOLD
#define HOLDS(u)      (true)
#else
#define HOLDS(u)      (a[u].f == ONE)
#endif
#define AHJ(u,j,t,i)  (INI(u,j,a[t].o[i],a[t].c[i]) && a[u].n[j] < a[t].n[i])
#define AHD(u,t,i)    (u != t && HOLDS(u) && (AHJ(u,0,t,i) || AHJ(u,1,t,i)))
#define FIRST(t,i)    (!(AHD(0,t,i) || AHD(1,t,i) || AHD(2,t,i) || AHD(3,t,i)))
#define WAITS(t,k,x)  ((t != 0 && IN(0,k,x)) || (t != 1 && IN(1,k,x)) || (t != 2 && IN(2,k,x)) || (t != 3 && IN(3,k,x)))

/* the Store can */
#define GIVES(x)      (cnt[x])
#define TAKES(x)      (cnt[x] < cap[x])
#define STORE(t,i)    ((a[t].o[i] == GET && GIVES(a[t].c[i])) || (a[t].o[i] == PUT && TAKES(a[t].c[i])))

/* and it is its turn: first in line, or both sides wait, or there is no more to come */
#define TURN(t,i)     (FIRST(t,i)\
 || (a[t].o[i] == GET && (sht[a[t].c[i]] || WAITS(t,PUT,a[t].c[i])))\
 || (a[t].o[i] == PUT && WAITS(t,GET,a[t].c[i])))
#define DOES(t,i)     (STORE(t,i) && TURN(t,i))

/* a monitor: Puts in line and the Store is full, Gets in line and it is empty */
#define DEMAND(t,o,x) ((o == MGET && cnt[x] == cap[x] && WAITS(t,PUT,x)) || (o == MPUT && cnt[x] == 0 && WAITS(t,GET,x)))
/* a shut: to all but a Get of what is left */
#ifdef MUTANT_SHUT
#define SHUTS(o,x)    (false)
#else
#define SHUTS(o,x)    (sht[x] && o != NOP && !(o == GET && cnt[x]))
#endif
#define EVT(t,i)      (SHUTS(a[t].o[i],a[t].c[i]) || DEMAND(t,a[t].o[i],a[t].c[i]))

/* a chanAll does not wait for a shut, it only hears of one */
#define QUIET(t,i)    (a[t].o[i] == NOP || a[t].o[i] == SHT)

/* a thread goes when */
#define GO(t) (a[t].all && (EVT(t,0) || EVT(t,1)\
 || (a[t].f == ONE && (DOES(t,0) || DOES(t,1)))\
 || (a[t].f == ALL && DOES(t,0) && (QUIET(t,1) || DOES(t,1)))))
/* the same, whoever is ahead: at rest, nobody may be left so */
#define CAN(t) (a[t].all && (EVT(t,0) || EVT(t,1)\
 || (a[t].f == ONE && (STORE(t,0) || STORE(t,1)))\
 || (a[t].f == ALL && STORE(t,0) && (QUIET(t,1) || STORE(t,1)))))

inline join(t,i) {
  if :: a[t].o[i] != NOP -> line[a[t].c[i]]++; a[t].n[i] = line[a[t].c[i]] :: else fi
}

inline leave(t,i) {
  if
  :: a[t].n[i] ->
    u = 0;
    do
    :: u < NT ->
      if :: a[u].c[0] == a[t].c[i] && a[u].n[0] > a[t].n[i] -> a[u].n[0] = a[u].n[0] - 1 :: else fi;
      if :: a[u].c[1] == a[t].c[i] && a[u].n[1] > a[t].n[i] -> a[u].n[1] = a[u].n[1] - 1 :: else fi;
      u++
    :: else -> break
    od;
    u = 0; line[a[t].c[i]]--; a[t].n[i] = 0
  :: else
  fi
}

inline operate(t,i) {
  if
  :: a[t].o[i] == GET -> assert(cnt[a[t].c[i]] > 0); cnt[a[t].c[i]]--; got++
  :: a[t].o[i] == PUT -> assert(cnt[a[t].c[i]] < cap[a[t].c[i]] && !sht[a[t].c[i]]); cnt[a[t].c[i]]++; put++
  :: else
  fi
}

/* r: 0 or 1 the operation done, 2 all done, 3 an event */
inline call(t,F,O0,C0,O1,C1) {
  atomic { a[t].f = F; a[t].o[0] = O0; a[t].c[0] = C0; a[t].o[1] = O1; a[t].c[1] = C1; join(t,0) }
  atomic { join(t,1); a[t].all = 1 }
  atomic {
    GO(t) ->
    if
    :: EVT(t,0) || EVT(t,1) -> r = 3
    :: else ->
      if
      :: a[t].f == ALL -> operate(t,0); operate(t,1); r = 2
      :: a[t].f == ONE && DOES(t,0) -> operate(t,0); r = 0
      :: a[t].f == ONE && !DOES(t,0) -> operate(t,1); r = 1
      fi
    fi;
    a[t].all = 0; leave(t,0); leave(t,1);
    assert(put + began == got + cnt[0] + cnt[1])
  }
}
#define G(t,x)  call(t,ONE,GET,x,NOP,0)
#define P(t,x)  call(t,ONE,PUT,x,NOP,0)
#define DP(t,x) call(t,ONE,MPUT,x,NOP,0)   /* wait for a Get to wait */
#define DG(t,x) call(t,ONE,MGET,x,NOP,0)
#define SHUT(x) atomic { sht[x] = 1 }
#include "chanScene.h"
