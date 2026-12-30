/*
 * What the threads do in chanSem.pml and chanWake.pml, a scene chosen with -DS=
 *
 * G(t,x) thread t Gets from Channel x, P(t,x) Puts; DG(t,x), DP(t,x) wait for the demand of one
 * call(t,ONE or ALL,o,x,p,y) chanOne or chanAll of o on x and p on y
 *
 * MUST: at rest, with nothing left that can go, these threads are done
 */
#if S == 1                 /* Gets and Puts in a Store of one */
#define MUST (fin[0] && fin[1] && fin[2] && fin[3])
#define BEGIN cap[0] = 1; cap[1] = 1;
#define T0 G(0,0); G(0,0)
#define T1 G(1,0)
#define T2 P(2,0); P(2,0)
#define T3 P(3,0)
#elif S == 2               /* chanAlls that cross: each has what the other needs first */
#define MUST (fin[0] && fin[1] && fin[2] && fin[3])
#define BEGIN cap[0] = 1; cap[1] = 1; cnt[0] = 1; began = 1;
#define T0 call(0,ALL,GET,0,PUT,1)
#define T1 call(1,ALL,GET,1,PUT,0)
#define T2 call(2,ALL,GET,0,PUT,1)
#define T3 call(3,ALL,GET,1,PUT,0)
#elif S == 3               /* two producers that Put only when wanted, two Gets */
#define MUST (fin[0] && fin[1])
#define BEGIN cap[0] = 1; cap[1] = 1;
#define T0 G(0,0)
#define T1 G(1,0)
#define T2 DP(2,0); P(2,0)
#define T3 DP(3,0); P(3,0)
#elif S == 4               /* a program that watches 0 to supply 1: it may wait for ever, and rightly */
#define MUST (true)
#define BEGIN cap[0] = 1; cap[1] = 1;
#define T0 call(0,ALL,GET,0,GET,1)
#define T1 skip
#define T2 DP(2,0); P(2,1)
#define T3 DP(3,0); P(3,0)
#elif S == 5               /* a shut: Gets have what is left, Puts and monitors are told */
#define MUST (fin[0] && fin[1] && fin[2] && fin[3])
#define BEGIN cap[0] = 1; cap[1] = 1; cnt[0] = 1; began = 1;
#define T0 G(0,0); assert(r == 0 || r == 5)
#define T1 P(1,0)
#define T2 call(2,ALL,MGET,0,SHT,0)
#define T3 SHUT(0)
#elif S == 6               /* the first two told of one Get do nothing about it: a third does */
#define MUST (fin[0])
#define BEGIN cap[0] = 1; cap[1] = 1;
#define T0 G(0,0)
#define T1 DP(1,0)
#define T2 DP(2,0)
#define T3 DP(3,0); P(3,0)
#elif S == 7               /* a chanAll waits for 1 with an item for it in 0; is 0 wanted? */
#define MUST (fin[0])
#define BEGIN cap[0] = 1; cap[1] = 1; cnt[0] = 1; began = 1;
#define T0 call(0,ALL,GET,0,GET,1)
#define T1 DP(1,1); P(1,1)
#define T2 skip
#define T3 skip
#elif S == 8               /* a chanAll first at 0 waits for 1: the one behind it would Put there, after its own Get at 0 */
#define MUST (fin[0] && fin[1])
#define BEGIN cap[0] = 2; cap[1] = 1; cnt[0] = 2; began = 2;
#define T0 call(0,ALL,GET,0,GET,1)
#define T1 G(1,0); P(1,1)
#define T2 skip
#define T3 skip
#elif S == 9               /* chanAlls that name the same two Channels in opposite order, items for both */
#define MUST (fin[0] && fin[1])
#define BEGIN cap[0] = 2; cap[1] = 2; cnt[0] = 2; cnt[1] = 2; began = 4;
#define T0 call(0,ALL,GET,0,GET,1)
#define T1 call(1,ALL,GET,1,GET,0)
#define T2 skip
#define T3 skip
#elif S == 10              /* the same, with a Get in each line and the items arriving */
#define MUST (fin[0] && fin[1])
#define BEGIN cap[0] = 2; cap[1] = 2;
#define T0 call(0,ALL,GET,0,GET,1)
#define T1 call(1,ALL,GET,1,GET,0)
#define T2 call(2,ALL,PUT,0,PUT,1)
#define T3 P(3,0); P(3,1)
#elif S == 11              /* a chanAll and two Gets that take from either, with enough for whichever they take */
#define MUST (fin[0] && fin[1] && fin[2])
#define BEGIN cap[0] = 3; cap[1] = 3;
#define T0 call(0,ALL,GET,0,GET,1)
#define T1 call(1,ONE,GET,1,GET,0)
#define T2 call(2,ONE,GET,0,GET,1)
#define T3 P(3,0); P(3,1); P(3,1); P(3,0); P(3,0); P(3,1)
#elif S == 12              /* a consumer that Gets only when a Put waits, on a full Store */
#define MUST (fin[0] && fin[1])
#define BEGIN cap[0] = 1; cap[1] = 1;
#define T0 P(0,0); P(0,0)
#define T1 DG(1,0); G(1,0)
#define T2 skip
#define T3 skip
#elif S == 13              /* a chanAll waits for 1, with an item at 0: 0 is shut, and another takes that item */
#define MUST (fin[0] && fin[2])
#define BEGIN cap[0] = 1; cap[1] = 1; cnt[0] = 1; began = 1;
#define T0 call(0,ALL,GET,0,GET,1)
#define T1 SHUT(0)
#define T2 G(2,0)
#define T3 skip
#elif S == 14              /* chanAlls behind one that cannot go, and items for them */
#define MUST (fin[1] && fin[2])
#define BEGIN cap[0] = 2; cap[1] = 2;
#define T0 call(0,ALL,GET,0,MGET,1)
#define T1 call(1,ALL,GET,0,PUT,1)
#define T2 call(2,ALL,GET,0,PUT,1)
#define T3 P(3,0); P(3,0); P(3,0)
#elif S == 15              /* one first at 0 leaves for the shut of 1, with an item at 0 for the next */
#define MUST (true)
#define BEGIN cap[0] = 1; cap[1] = 1;
#define T0 call(0,ONE,GET,0,SHT,1)
#define T1 G(1,0)
#define T2 P(2,0)
#define T3 SHUT(1)
#elif S == 16              /* one first at both has an item from 0, with an item at 1 for the next */
#define MUST (true)
#define BEGIN cap[0] = 1; cap[1] = 1;
#define T0 call(0,ONE,GET,0,GET,1)
#define T1 G(1,1)
#define T2 P(2,1)
#define T3 P(3,0)
#endif
bool fin[NT];
proctype t0() { byte u, r, p, i, j, j2; mtype k; T0; fin[0] = 1 }
proctype t1() { byte u, r, p, i, j, j2; mtype k; T1; fin[1] = 1 }
proctype t2() { byte u, r, p, i, j, j2; mtype k; T2; fin[2] = 1 }
proctype t3() { byte u, r, p, i, j, j2; mtype k; T3; fin[3] = 1 }
init {
  atomic { BEGIN run t0(); run t1(); run t2(); run t3() }
  timeout ->
  assert(!CAN(0) && !CAN(1) && !CAN(2) && !CAN(3)); /* a thread that can go, goes */
#if !defined(QUIT) || QUIT == 9
  assert(MUST)
#endif
}
