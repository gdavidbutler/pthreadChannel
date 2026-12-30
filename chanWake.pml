/*
 * Promela model of pthreadChannel chan.c
 * Copyright (C) 2026 G. David Butler <gdb@dbSystems.com>
 *
 * Generated with Claude Code (https://claude.ai/code)
 *
 * How a Channel gives what chanSem.pml says it means: the same, but a thread sleeps until it is woken.
 *
 *  One rule, settle(), is run on a Channel whenever anything there has changed: tell() in chan.c.
 *  An event wakes all it is for. An item, or room for one, wakes the next in line only.
 *  A woken thread keeps its place until it has done what it came for, or leaves.
 *  One that wakes, looks and can not go is passed over where it could have, till it looks again.
 *
 * Checked as chanSem.pml is, so what it says of a wake is that none is missing.
 * It has no locks: a thread looks, goes and tells in one step, as chan.c does with its Channels locked.
 *  That chan.c does so, and its sleeps, are for test/chanCheck.
 *
 * The scenes, S from 1 to 16, are in chanScene.h
 *
 * Build and run:
 *   spin -DS=1 -a chanWake.pml
 *   cc -DSAFETY -O2 -o pan pan.c
 *   ./pan -E -m400000    # -E: a thread may rightly wait for ever, what is wrong is asserted
 * And with -DQUIT=0 to 3: that thread leaves in the midst of its wait, expired or cancelled
 *
 * Each of these takes a part of the rule away, and fails:
 *   -DMUTANT_SHUT   S=5    a shut wakes nobody
 *   -DMUTANT_LEAVE  S=1    a thread that leaves tells nobody, though it was woken (-DQUIT=0)
 *   -DMUTANT_PASS   S=14   one that could not go is not passed over
 */
#ifndef QUIT
#define QUIT 9             /* the thread that leaves, 9 none */
#endif
#define NT 4               /* threads */
#define NC 2               /* Channels */

mtype = { NOP, GET, PUT, MGET, MPUT, SHT };  /* MGET, MPUT, SHT: monitors, 0 for val */
mtype = { ONE, ALL };

byte cnt[NC];              /* items in the Store */
byte cap[NC];              /* and its size */
bool sht[NC];              /* is shut */
byte line[NC];             /* places taken in its line */

typedef arr { mtype f; mtype o[2]; byte c[2]; byte n[2]; bool all; bool up; byte mk[2] };
arr  a[NT];                /* what a thread asks for, its place in each line, 0: none; it is in them all; awake; and see WAIT */
byte put, got, began;      /* items */

/* u is in line at x for k; ahead of t's i-th */
#define INI(u,j,k,x)  (a[u].n[j] && a[u].o[j] == k && a[u].c[j] == x)
#define IN(u,k,x)     (INI(u,0,k,x) || INI(u,1,k,x))
#define HOLDS(u)      (a[u].f == ONE)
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
#define SHUTS(o,x)    (sht[x] && o != NOP && !(o == GET && cnt[x]))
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

/* a place is asleep, woken for an item (or room for one), woken for an event,
 * or asleep though it could go but for another Channel: and that one will wake it
 */
#define WAIT 0
#define ITEM 1
#define EVNT 2
#define PASS 3

inline settle(x) {
  /* an event is for all */
  u = 0; j2 = 0;
  do
  :: u < NT ->
    if
    :: a[u].c[j2] == x && a[u].n[j2] && a[u].mk[j2] != EVNT && EVT(u,j2) -> a[u].mk[j2] = EVNT; a[u].up = 1
    :: else
    fi;
    if :: j2 == 0 -> j2 = 1 :: else -> j2 = 0; u++ fi
  :: else -> break
  od;
  /* an item, or room for one, is for the next that has not looked in vain */
  k = GET;
  do
  :: p = 1;
    do
    :: p <= line[x] ->
      u = 0;
      do
      :: u < NT && !(INI(u,0,k,x) && a[u].n[0] == p) && !(INI(u,1,k,x) && a[u].n[1] == p) -> u++
      :: else -> break
      od;
      if
      :: u == NT -> p++
      :: u < NT ->
        i = (INI(u,0,k,x) && a[u].n[0] == p -> 0 : 1);
        if
        :: !STORE(u,i) -> break
        :: STORE(u,i) && a[u].mk[i] == WAIT -> a[u].mk[i] = ITEM; a[u].up = 1; break
        :: STORE(u,i) && (a[u].mk[i] == ITEM || a[u].mk[i] == EVNT) -> break
#ifdef MUTANT_PASS
        :: STORE(u,i) && a[u].mk[i] == PASS -> break
#else
        :: STORE(u,i) && a[u].mk[i] == PASS -> assert(a[u].f == ALL); p++
#endif
        fi
      fi
    :: else -> break
    od;
    if :: k == GET -> k = PUT :: else -> break fi
  od;
  k = NOP; u = 0; p = 0; i = 0
}

/* r: 0 or 1 the operation done, 2 all done, 3 an event, 4 neither yet, 5 it left */
inline decide(t) {
  if
  :: t == QUIT -> r = 5         /* it expired, or was cancelled, awake or not */
  :: a[t].up ->
    if
    :: EVT(t,0) || EVT(t,1) -> r = 3
    :: else ->
      if
      :: !GO(t) -> looked(t)
      :: else ->
        if
        :: a[t].f == ALL -> r = 2
        :: a[t].f == ONE && DOES(t,0) -> r = 0
        :: a[t].f == ONE && !DOES(t,0) -> r = 1
        fi
      fi
    fi
  fi
}
inline looked(t) {
  if :: DOES(t,0) -> a[t].mk[0] = PASS :: else -> a[t].mk[0] = WAIT fi;
  if :: DOES(t,1) -> a[t].mk[1] = PASS :: else -> a[t].mk[1] = WAIT fi
}
#ifdef MUTANT_LEAVE
#define TOLD && r != 5
#else
#define TOLD
#endif
inline finish(t) {
  a[t].up = 0;
  if :: r == 0 || r == 2 -> operate(t,0) :: else fi;
  if :: r == 1 || r == 2 -> operate(t,1) :: else fi;
  if :: r != 4 -> a[t].all = 0; j = 0; do :: j < 2 -> leave(t,j); j++ :: else -> break od :: else fi;
  j = 0;
  do
  :: j < 2 -> if :: a[t].o[j] != NOP TOLD -> settle(a[t].c[j]) :: else fi; j++
  :: else -> break
  od;
  j = 0;
  assert(put + began == got + cnt[0] + cnt[1])
}
inline ask(t,F,O0,C0,O1,C1) {
  a[t].f = F; a[t].o[0] = O0; a[t].c[0] = C0; a[t].o[1] = O1; a[t].c[1] = C1;
  join(t,0); join(t,1); a[t].all = 1; a[t].up = 1; a[t].mk[0] = WAIT; a[t].mk[1] = WAIT
}
inline call(t,F,O0,C0,O1,C1) {
  r = 4;
  do
  :: atomic {
      r == 4 && (!a[t].all || a[t].up || t == QUIT) ->
      if :: !a[t].all -> ask(t,F,O0,C0,O1,C1) :: else fi;
      decide(t);
      finish(t)
    }
  :: r != 4 -> break
  od
}
#define G(t,x)  call(t,ONE,GET,x,NOP,0)
#define P(t,x)  call(t,ONE,PUT,x,NOP,0)
#define DP(t,x) call(t,ONE,MPUT,x,NOP,0)   /* wait for a Get to wait */
#define DG(t,x) call(t,ONE,MGET,x,NOP,0)
#ifdef MUTANT_SHUT
#define SHUT(x) atomic { sht[x] = 1 }
#else
#define SHUT(x) atomic { sht[x] = 1; settle(x) }
#endif
#include "chanScene.h"
