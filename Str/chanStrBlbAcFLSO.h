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

#ifndef __CHANSTRBLBACFLSO_H__
#define __CHANSTRBLBACFLSO_H__

/*
 * A Channel Store whose Channel is one of n, one in each of n processes,
 * joined by an agreementChain.  Items are chanBlb_t, one allocation each of
 * the realloc given to chanInit.  An item Put at any process is gotten once,
 * at any process.
 *
 * Every process is given the same mode, the same max and the same longest item.
 *
 * chanStrBlbAcFLSOhybrid
 *  Each process has an FLSO ring of its own and there is another in common.
 *  A Put is gotten in its own process where a Get is there for it, without
 *  the chain.  Each ring is FIFO; the Channels together are not.
 *
 * chanStrBlbAcFLSOglobal
 *  Every item crosses the chain, and every Get, at whatever process, takes
 *  the oldest item of one FIFO.  A process's Puts keep their order in it.  The
 *  Puts of different processes are ordered by the chain: a Put returns when
 *  this process has the item, before the chain has placed it.
 *  One exception: where the chain has gone on without a process while items
 *  were its to take, those it did not take go back to their place when it is
 *  heard again, and later ones may have been gotten meanwhile.
 *
 * In either mode an item a process was given and did not report is not given
 * to another: were it dead, it may have been gotten there.
 *
 * All of this is among correct processes.  Every process has every item that
 * crosses the chain, so a faulty one can hand its own Gets what it reports it
 * did not take: no two correct processes get the same item.
 *
 * A Get that does not wait finds what is here already.  Only one that waits
 * asks the chain for items, and in hybrid mode the process then asks ahead while
 * its Gets, waiting or not, take them.  In global mode nothing is asked ahead: a
 * process whose Gets never wait is given nothing.
 *
 * A thread in chanAll for this Channel and another holds nobody up, as on any
 * Channel: not those behind it, nor another process.  Where the other Channel is
 * not ready, the item or the turn it asked for passes on, and it asks again.  So
 * with such Gets, and no others, in two processes, an item goes between them and
 * the chain does not go idle.
 *
 * A monitor for a Get (chanOpPut, with no value) is told of one that waits in its
 * own process, and not of one in another.  So a Put made only on demand serves
 * the Gets beside it: where the Gets are elsewhere, Put without asking.
 *
 * Every ring starts at size zero, room for one item, and adjusts between that
 * and max as chanStrFLSO does.
 *
 * chanShut asks for the end, as acEnd does, and like it takes more than t
 * processes: t of them may be faulty, so fewer are not known to be a correct
 * one's application asking.  The one shut takes no more part: its Puts are
 * refused, it asks for nothing, and what it holds goes on to the others.  Once
 * more than t are, each process stops taking Puts as it learns it, and Gets go
 * on until nothing is left.  Then every Channel is shut and the chain ends.
 * With nobody to Get what is left, the end waits, and where a process holds it
 * in a ring of its own the chain does not go idle meanwhile: the others cannot
 * tell that one from one gone but by another position.  More than t need be
 * shut, not all, and one whose Gets take what is left is best shut by the end.
 * A process outside the position that ends it keeps what had not landed: its
 * own Gets have it, but where its Channel was already shut, and chanClose the
 * rest.  A process that only leaves does not shut: it stops, one of t.
 *
 * What a process has is its own to keep.  A turn, and the end, wait for any
 * that stays in the chain's subsets: slow is not known from faulty.  Outside
 * one, it is gone on without.  A Get that asked and then gave up is waited for
 * too, for some positions, when its process is given the turn.
 *
 * An item longer than the longest is no correct process's, and that process's
 * items are not looked at again.  A longer one Put here is the application's
 * error: it is given to dequeue, this Channel is shut at once, Gets and all,
 * and the other items here go on to the others.
 *
 * The caller owns the agreementChain seat and the thread that runs it:
 *  chanCreate(dealloc, chanStrBlbAcFLSOa, mode, max, longest,
 *   kick, kickContext, &seat)
 *  acInit with the callbacks chanStrBlbAcFLSOcb fills, the caller's own send
 *   and random beside them
 *  chanStrBlbAcFLSOgo, then acDeal and acGo
 *  its loop: acWork, then chanStrBlbAcFLSOdo, and again while that says so,
 *   until acWork says the chain is done
 *  acFree, and only then the loop's own chanClose: the seat is freed with the
 *   Channel, so the loop holds a reference (chanOpen) as any thread does
 * The Store calls acEnd, and the application does not: that could end the chain
 * over items in the common ring.  kick can be called until the Channel is freed.
 */

typedef enum chanStrBlbAcFLSOm {
  chanStrBlbAcFLSOhybrid
 ,chanStrBlbAcFLSOglobal
} chanStrBlbAcFLSOm_t;

chanSs_t
chanStrBlbAcFLSOa(
  void *(*realloc)(void *, unsigned long)
 ,void (*free)(void *)
 ,void (*dequeue)(void *)       /* 0: free.  As kick: for an item too long */
 ,void (*wake)(void *)
 ,void *wakeContext
 ,chanSd_t *deallocation
 ,chanSi_t *implementation
 ,void **storeContext
 ,va_list list
/* chanStrBlbAcFLSOm_t mode */
/* unsigned int max */
/* unsigned int longest, octets */
/* void (*kick)(void *) have the caller's loop call chanStrBlbAcFLSOdo: it may
 *  be called with the Channel locked, so it must not wait nor use the Channel */
/* void *kickContext */
/* void **seat, for the calls below */
);

/* fill ctx, chain, message, released and propose */
void
chanStrBlbAcFLSOcb(
  void *seat
 ,struct acCb *callbacks
);

/* after acInit, before acGo: opens the Channel and starts three threads,
 * that wait for Gets, for Puts and for its shutdown.  Return 0 on failure: then shut and close
 * the Channel */
int
chanStrBlbAcFLSOgo(
  void *seat
 ,chan_t *chan
 ,struct ac *ac
);

/* after every acWork, on its thread */
#define chanStrBlbAcFLSOwork 1 /* call acWork before waiting */
#define chanStrBlbAcFLSOend 2  /* the end: the Channel is shut */
#define chanStrBlbAcFLSOstop 4 /* this seat could not do as the others did (memory) and has stopped */
unsigned int
chanStrBlbAcFLSOdo(
  void *seat
);

#endif /* __CHANSTRBLBACFLSO_H__ */
