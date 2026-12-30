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

#ifndef __CHAN_H__
#define __CHAN_H__

#include <stdarg.h>

/*
 * Channel Store
 */

/* Channel Store state */
typedef enum chanSs { /* bit map */
  chanSsCanPut = 1 /* not full */
 ,chanSsCanGet = 2 /* not empty */
 ,chanSsNone = 4   /* neither now: not zero, which is a shutdown */
} chanSs_t;

/* Channel Store deallocation
 * called during last (deallocating) chanClose
 *
 * takes:
 *  a pointer to a Store closure,
 *  the state the Channel had of it last
 */
typedef void
(*chanSd_t)(
  void *storeClosure
 ,chanSs_t state
);

/* Channel Store operation */
typedef enum chanSo {
  chanSoGet
 ,chanSoPut
 ,chanSoNop /* none: say the state. Only for a Store that uses its wake function */
} chanSo_t;

/* Channel Store wait */
typedef enum chanSw { /* bit map */
  chanSwNoGet = 1 /* no waiting Gets */
 ,chanSwNoPut = 2 /* no waiting Puts */
} chanSw_t;

/* Channel Store implementation
 * called to perform Store operation
 *
 * takes:
 *  a pointer to a Store closure,
 *  the operation the Channel wants to perform on the Store
 *  indication of waiting Gets and Puts: one woken, and on its way, is not waiting
 *   but with chanSoNop, that none is known to come: one on its way is, and one in a chanAll that could go but for another
 *   Channel is not, as what that one does is not known here
 *  and a value pointer (0 for chanSoNop)
 * Return the state of the Store as it relates to Get and Put.
 *  The Channel goes by it till the next call, so what changes it otherwise is followed by a call of the wake function.
 *  if zero, shutdown the channel: no operation follows, nor chanSoNop, so what the Store still holds is its own to free
 *
 * It is called with this Channel locked, and by chanAll with others locked too.
 *  So it must not use a Channel, this or any other, nor the wake function.
 *  A Store that needs a Channel has a thread of its own to use it.
 */
typedef chanSs_t
(*chanSi_t)(
  void *storeClosure
 ,chanSo_t oper
 ,chanSw_t wait
 ,void **val
);

/* Channel Store allocation
 * called to allocate a Channel Store
 *
 * receives:
 *  a realloc() like function (from chanCreate)
 *  a free() like function (from chanCreate)
 *  a Store item deallocation function (from chanCreate)
 *  a wake function
 *  a wake closure
 *
 * The wake function is for a Store that changes other than by its operations.
 *  It has the Channel, locked, ask the Store its state, with chanSoNop, and wake who now can go.
 *  So a state is never one the Store had before: it is what the Store says then.
 *  Till it is asked the Channel goes by the state before: a Get or a Put that this let can still come, and is to be served.
 *  A thread of the Store calls it, from the allocation call on till the deallocation call,
 *  and holds no lock then that the Store's implementation function takes.
 *  Called when the Channel is shut, it asks too, for the Gets of what is left.
 *
 * provides:
 *  a Store deallocation function or zero
 *  a Store implementation function
 *  a Store closure
 *
 * takes additioal specific arguments
 *
 * Return a Store state
 *  if zero, failed, and it has freed what it took: the deallocation function is not called
 */
typedef chanSs_t
(*chanSa_t)(
  void *(*realloc)(void *, unsigned long)
 ,void (*free)(void *)
 ,void (*dealloc)(void *)
 ,void (*wake)(void *)
 ,void *wakeClosure
 ,chanSd_t *deallocation
 ,chanSi_t *implementation
 ,void **storeClosure
 ,va_list
);

/*
 * Channel Init
 *
 * Must be called to provide thread safe realloc and free implementations
 *  They may be called with Channels locked: they must not use a Channel, nor be a cancellation point.
 *
 * A thread may be cancelled while it waits on a Channel.
 *  Its cancel type must be PTHREAD_CANCEL_DEFERRED, as every thread starts:
 *  it is each thread's own, so this can not set it, and asynchronous could end a thread that holds a Channel's lock.
 */
void
chanInit(
  void *(*realloc)(void *, unsigned long)
 ,void (*free)(void *)
);

/*
 * Channel
 */
typedef struct chan chan_t;

/*
 * A Store can be provided at Channel allocation.
 *  If none is provided, a Channel stores a single item.
 *  This works best (providing low latency) when threads work more and talk less.
 *
 * When allocating the Channel, supply:
 *  a Store item deallocation function (0 if none)
 *  a Store allocation function (0 if none)
 *  additional allocation parameters
 *
 * Return 0 on error (memory allocation)
 * Returned Channel is Open.
 */
chan_t *
chanCreate(
  void (*dealloc)(void *)
 ,chanSa_t allocation
 ,...
);

/* Channel (re)Open, to keep a Channel from being deallocated till chanClose */
/* Calling with 0 is a harmless no-op */
/* Return chn as a convience to allow: chanDup = chanOpen(chan) */
chan_t *
chanOpen(
  chan_t *chn
);

/* Channel shutdown */
/* then chanOpPut returns chanOsSht and chanOpGet is non-blocking */
/* Calling with 0 is a harmless no-op */
void
chanShut(
  chan_t *chn
);

/* Channel close, on last close, deallocate */
/* calling with 0 is a harmless no-op */
void
chanClose(
  chan_t *chn
);

/* Channel number of chanOpen not yet chanClose (chanClose at zero deallocates) */
unsigned int
chanOpenCnt(
  chan_t *chn
);

/* Channel operation */
typedef enum chanOp {
  chanOpNop = 0 /* no operation, skip */
 ,chanOpSht     /* monitor for Shutdown */
 ,chanOpGet     /* Get or Get demand (queued Puts on full store) */
 ,chanOpPut     /* Put or Put demand (queued Gets on empty store) */
} chanOp_t;

/* Channel operation status */
typedef enum chanOs {
  chanOsNop = 0 /* None of the below */
 ,chanOsSht     /* Shutdown */
 ,chanOsGet     /* Get */
 ,chanOsPut     /* Put */
 ,chanOsTmo     /* Timeout */
} chanOs_t;

/*
 * Operate on a Channel based on nsTimeout:
 *  >0 timeout in nanoseconds
 *   0 block
 *  -1 non-blocking
 * val is where to get/put an item or 0 for monitor
 */
chanOs_t
chanOp(
  long nsTimeout
 ,chan_t *chan
 ,void **val
 ,chanOp_t op
);

/* Channel array */
typedef struct chanArr {
  chan_t *c;  /* channel to operate on, 0 == chanOpNop */
  void **v;   /* where to get/put or 0 for monitor */
  void *x;    /* application closure - not used by channels */
  chanOp_t o;
  chanOs_t s;
} chanArr_t;

/*
 * Operate on one (first capable) Channel of a Channel array based on nsTimeout:
 *  >0 timeout in nanoseconds
 *   0 block
 *  -1 non-blocking
 * Return 0 on error (memory allocation failure or no operable entry).
 * Otherwise the offset into the list is one less than the return value.
 * A timeout is not an error, it is reported on the first operable entry.
 */
unsigned int
chanOne(
  long nsTimeout
 ,unsigned int count
 ,chanArr_t *array
);

/* chanAll status */
typedef enum chanAl {
  chanAlErr = 0 /* memory allocation failure or no operable entry */
 ,chanAlEvt     /* Event - check chanOs_t */
 ,chanAlOp      /* Operation - check chanOs_t */
 ,chanAlTmo     /* timeout, nothing was operated */
} chanAl_t;

/*
 * Operate on all Channels of a Channel array based on nsTimeout:
 *  >0 timeout in nanoseconds
 *   0 block
 *  -1 non-blocking
 * All entries are operated or none are, at every nsTimeout.
 *  Name a Channel for one Get or one Put at the most: each is found able to go before any does, and one can end that of the next.
 * A chanOpSht entry is not waited for: chanAlEvt if its Channel is shut, else it takes no part.
 *  To wait for a shutdown, monitor it with chanOne.
 * Only chanAlEvt and chanAlOp set chanOs_t, the others operate nothing.
 */
chanAl_t
chanAll(
  long nsTimeout
 ,unsigned int count
 ,chanArr_t *array
);

#endif /* __CHAN_H__ */
