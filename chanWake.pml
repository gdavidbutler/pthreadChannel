/*
 * Promela model of pthreadChannel chan.c - who a wake goes to
 * Copyright (C) 2026 G. David Butler <gdb@dbSystems.com>
 *
 * Generated with Claude Code (https://claude.ai/code)
 *
 * The other models take waiting as given: a wake reaches every waiter, a
 * waiter's place ends with its wait, a wait that expires meets no wake.
 * chan.c does none of that, and its lost wakes were all there.  Here:
 *   - each Channel has a queue of waiting Gets, and a wake takes its head only
 *   - a thread waiting on several Channels has a place in each, and one woken by
 *     one of them leaves its other places behind
 *   - a wait can expire, and a wake can come between the expiry and the thread
 *     having its lock again
 *
 * What must hold: when nothing can move, no thread sleeps over an item it waits
 * for.  It is an assertion, checked by the default run.
 *
 * Scenarios, selected at spin time:
 *   (default)          a chanOne of A or B, then a Get of C; a Get of B
 *   -DTEST_AGAIN       the same, but the Get after is of B, where the thread may
 *                      still have its place
 *   -DTEST_EXPIRE      two Gets of A, one that may expire, and one Put
 *   -DTEST_EXPIRE_ALL  a chanAll of A and B that may expire; behind it a Get
 *                      of A, which has an item
 *
 * Each of these takes away what chan.c does for its scenario, and must fail it:
 *   -DMUTANT_STALE       WAKE does not ask whether the thread still waits for
 *                        this (waits() in chan.c)
 *   -DMUTANT_EXPIRE      an expired wait does not look for a signal that came
 *   -DMUTANT_EXPIRE_ALL  an expired chanAll does not wake those behind it
 *
 * Not modelled: the queue of waiting Puts (the same code as that of Gets), the 0-v
 * probes, shutdown, and the locks.  A step here is what chan.c does while it
 * holds every lock it needs, so nothing is said of the lock ladder, nor of
 * whether the system runs the thread that holds a lock.
 *
 * Build and run:
 *   spin [-DTEST_...] [-DMUTANT_...] -a chanWake.pml
 *   cc -DSAFETY -O2 -o pan pan.c
 *   ./pan
 */

#define NCHANS 3                  /* A, B and C, each of a single item */
#define NGETS  2
#define QLEN   4

#define A 1                       /* a Channel's bit, in what a thread asks for */
#define B 2
#define C 4
#define HAS(m, c) ((m) & (1 << (c)))

#ifdef MUTANT_STALE
#define WAITS(p, c) (true)
#else
#define WAITS(p, c) (HAS(asks[p], c))
#endif
#ifdef MUTANT_EXPIRE
#define UNSIGNALED(p) (true)
#else
#define UNSIGNALED(p) (signaled[p] == 0)
#endif
#ifdef MUTANT_EXPIRE_ALL
#define WAKES_BEHIND false
#else
#define WAKES_BEHIND true
#endif

bool item[NCHANS];
byte queue[NCHANS * QLEN];        /* thread numbers, head first */
byte queued[NCHANS];

byte asks[NGETS];                 /* what the thread's wait is for */
bool every[NGETS];                /* all of it (chanAll), or one (chanOne) */
bool sleeps[NGETS];
byte signaled[NGETS];             /* the Channels that did */

/* The inlines use the caller's i, k, p and found, and run in its atomic */

inline take_head(c) {
  p = queue[c * QLEN];
  k = 0;
  do
  :: k + 1 < queued[c] -> queue[c * QLEN + k] = queue[c * QLEN + k + 1]; k++
  :: else -> break
  od;
  queue[c * QLEN + k] = 0;
  queued[c]--
}

inline find(c) {
  found = false;
  k = 0;
  do
  :: k < queued[c] && queue[c * QLEN + k] == id -> found = true; break
  :: k < queued[c] && queue[c * QLEN + k] != id -> k++
  :: else -> break
  od
}

/* arriving: a place at the tail */
inline at_tail(c) {
  find(c);
  if
  :: found -> skip
  :: else -> queue[c * QLEN + queued[c]] = id; queued[c]++
  fi
}

/* waiting again, having been woken for nothing: at the head */
inline at_head(c) {
  find(c);
  if
  :: found -> skip
  :: else ->
     k = queued[c];
     do
     :: k > 0 -> queue[c * QLEN + k] = queue[c * QLEN + k - 1]; k--
     :: else -> break
     od;
     queue[c * QLEN] = id;
     queued[c]++
  fi
}

/* WAKE: places are taken from the head till one is a thread's that waits */
inline wake(c, me) {
  do
  :: queued[c] > 0 && item[c] ->
     take_head(c);
     if
     :: p != me && sleeps[p] && WAITS(p, c) ->
        signaled[p] = signaled[p] | (1 << c);
        break
     :: else -> skip
     fi
  :: else -> break
  od
}

/* can it go on?  Arriving, it is behind those that wait; woken, it is not */
inline scan(arriving) {
  got = NCHANS;
  go = all;
  i = 0;
  do
  :: i < NCHANS && HAS(ask, i) ->
     if
     :: item[i] && (!arriving || queued[i] == 0) ->
        if
        :: got == NCHANS -> got = i
        :: else -> skip
        fi
     :: else -> go = false
     fi;
     i++
  :: i < NCHANS && !HAS(ask, i) -> i++
  :: else -> break
  od;
  if
  :: !all -> go = got < NCHANS
  :: else -> skip
  fi
}

inline take_items() {
  i = 0;
  do
  :: i < NCHANS ->
     if
     :: HAS(ask, i) && (all || i == got) -> item[i] = false
     :: else -> skip
     fi;
     i++
  :: else -> break
  od
}

inline wake_each(m, me) {
  i = 0;
  do
  :: i < NCHANS ->
     if
     :: HAS(m, i) -> wake(i, me)
     :: else -> skip
     fi;
     i++
  :: else -> break
  od
}

proctype get(byte id; byte ask; bool all; bool timed; byte next) {
  byte i, k, p, got;
  bool found, go, expired;

again:
  atomic {
    scan(true);
    if
    :: go -> take_items()
    :: else ->
       i = 0;
       do
       :: i < NCHANS ->
          if
          :: HAS(ask, i) -> at_tail(i)
          :: else -> skip
          fi;
          i++
       :: else -> break
       od;
       asks[id] = ask;
       every[id] = all;
       signaled[id] = 0;
       sleeps[id] = true
    fi
  }
  do
  :: go -> break
  :: else ->
end_sleeping:
     if
     :: signaled[id] != 0 -> skip
     :: timed -> expired = true
     fi;
     /* between these two a wake can come */
     atomic {
       sleeps[id] = false;
       if
       :: expired && UNSIGNALED(id) ->
          if
          :: all && WAKES_BEHIND -> wake_each(ask, NGETS)
          :: else -> skip
          fi;
          go = true
       :: else ->
          expired = false;
          scan(false);
          if
          :: go ->
             take_items();
             wake_each(signaled[id], id)      /* of others, not needed here */
          :: else ->
             i = 0;
             do
             :: i < NCHANS ->
                if
                :: HAS(ask, i) -> at_head(i)
                :: else -> skip
                fi;
                i++
             :: else -> break
             od;
             signaled[id] = 0;
             sleeps[id] = true
          fi
       fi
     }
  od;
  if
  :: next != 0 -> ask = next; next = 0; goto again
  :: else -> skip
  fi
}

proctype put(byte c) {
  byte k, p;

end_full:
  atomic {
    !item[c];
    item[c] = true;
    wake(c, NGETS)
  }
}

/* t sleeps, no signal on its way, and what it waits for is there */
#define THERE(t, c)   (HAS(asks[t], c) && item[c])
#define MISSING(t, c) (HAS(asks[t], c) && !item[c])
#define SLEEPS_OVER(t) (sleeps[t] && signaled[t] == 0 && \
 ((every[t] && !MISSING(t, 0) && !MISSING(t, 1) && !MISSING(t, 2)) || \
  (!every[t] && (THERE(t, 0) || THERE(t, 1) || THERE(t, 2)))))

active proctype judge() {
  timeout -> assert(!SLEEPS_OVER(0) && !SLEEPS_OVER(1))
}

init {
  atomic {
#ifdef TEST_EXPIRE_ALL
    run get(0, A | B, true, true, 0);
    run get(1, A, false, false, 0);
    run put(0)
#else
#ifdef TEST_EXPIRE
    run get(0, A, false, true, 0);
    run get(1, A, false, false, 0);
    run put(0)
#else
#ifdef TEST_AGAIN
    run get(0, A | B, false, false, B);
    run put(1);
#else
    run get(0, A | B, false, false, C);
#endif
    run get(1, B, false, false, 0);
    run put(0);
    run put(1)
#endif
#endif
  }
}
