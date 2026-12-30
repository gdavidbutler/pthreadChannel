## pthreadChannel

Yet another implementation of a "Channel" construct for POSIX threads (pthreads).

### Why Channels?

Parallel programming with shared memory is notoriously difficult. The standard approach, protecting shared data with mutexes and coordinating threads with condition variables, requires reasoning about all possible interleavings of concurrent execution.

The problems are well-known:
* **Deadlocks** from inconsistent lock ordering across code paths
* **Race conditions** from forgetting to lock, locking the wrong thing, or locking at the wrong granularity
* **Missed wakeups** from condition variable signal/wait races
* **Priority inversion**, **lock convoys**, and other subtle performance pathologies

Worse, these bugs are non-deterministic. Code that passes extensive testing can fail in production under different timing. A bug may manifest once per million runs, or only on certain hardware.

Channels offer a different model: instead of protecting shared data with locks, **transfer ownership of data through Channels**. A Put deposits, a Get takes -- there is no sender, no receiver, no direction. A Channel is a shared Store that any number of pthreads can put into and get from. The synchronization is encapsulated within the Channel operations themselves. User code contains no mutexes, no condition variables and no barriers.

This library provides:
* **chanOp** - blocking Put or Get on a single Channel
* **chanOne** - wait for the first available operation across multiple Channels (like select)
* **chanAll** - perform all operations atomically across multiple Channels or none.
  Reach for chanAll only when atomicity is actually required (one Get cannot proceed
  without another Get also succeeding, etc.); most multi-Channel patterns are cleaner
  as a chanOne loop. See squint's `CHAN_ALL` macro and `-DUSE_CHAN_ALL=0` build,
  which substitutes a chanOne form throughout and is empirically more robust under
  stress than the chanAll form it replaces.

These primitives compose safely. Two correct Channel-based components, when connected, remain correct. This is not true of lock-based code, where combining two independently correct modules can introduce deadlocks neither had alone.

The cost is discipline: data must flow through Channels rather than be shared. But this discipline is enforced by the API, not by programmer vigilance. The result is parallel code that humans can reason about, review, and maintain.

#### CSP Heritage

This library draws from [Communicating Sequential Processes](https://en.wikipedia.org/wiki/Communicating_sequential_processes) (CSP), where concurrent processes communicate through Channels rather than sharing memory. In classic CSP, implemented in machine or assembler language using jump instructions, a rendezvous (Get and Put block until the other arrives) works well. When buffering is needed (queue, stack, etc.), it is implemented as another CSP.

But modern CSPs (coroutines, functions with local variables and recursion) have higher context switch costs. Modern processors (call/return instructions, etc.) make this acceptable. However, a pthread context switch requires operating system support and the cost is prohibitively high for simple operations like buffering.

This implementation therefore uses **callbacks instead of processes** where a trivial thread would otherwise be required:
* [Store](#Store) callbacks provide buffering without a buffer thread
* [Blob](#Blob) bridges a Channel to byte-oriented external software via callbacks that frame and do byte-I/O inline

The Channel semantics remain, but the implementation avoids threads that would do nothing but shuffle data.

### Channel

This library provides a [Channel](https://en.wikipedia.org/wiki/Channel_(programming)) style programming environment in C.
A Channel is an anonymous, pthread coordinating, [Store](#Store) of pointer (void *) sized items.

* Channels facilitate pthread based [SMP](https://en.wikipedia.org/wiki/Symmetric_multiprocessing).
(For integration with byte-oriented external software, see [Blob](#Blob).)
* Channels, by default, can store a single item.
(For more, see [Store](#Store).)
* Any number of pthreads can Put/Get on a Channel.
  * Awareness of Channel demand is supported: an operation can test whether a counterpart is already waiting, without itself committing to block. This enables [lazy evaluation](https://en.wikipedia.org/wiki/Lazy_evaluation) -- a producer skips expensive work when no consumer is asking for it. See [squint](#Examples), whose recursive multiply only spawns sub-agents when its output is demanded; the lazy-evaluation pattern is critical to making that algorithm terminate.
* A pthread can Put/Get on any number of Channels.
  * Including either one, or all of an array of operations. chanAll is all-or-none across a set of operations, which may mix Puts and Gets on different Channels -- a transaction, not a delivery pattern. In the special case where every operation is a Put of one value, that transaction is an atomic broadcast, but within a process: the order is observed rather than produced, because the lock ladder is the single serialization point. Producing that order across address spaces is a different problem; [chanStrBlbAcFLSO](#chanstrblbacflso----one-store-many-processes) is a Store that does, in its global mode.
* The canonical Channel use case is a transfer of a pointer to heap.
  * Putting pthread:
    ````C
    m = malloc(...);
    initialize(m);
    chanOp(chan, &m, chanOpPut);
    ````
  * Getting pthread:
    ````C
    chanOp(chan, &m, chanOpGet);
    use(m);
    free(m);
    ````
* A chan_t is itself a pointer, and Channels carry pointers -- so Channels can be put through other Channels. Worth pausing on: chan_t lifetime is **not** malloc/free. It follows POSIX file-descriptor semantics for an *anonymous* object -- chanCreate is like `creat`+`unlink` (the object exists only as long as some reference is open), chanOpen is like `dup` (add a reference to an existing object -- there is no name to look up), chanClose is like `close` (drop a reference; the last one reclaims the object). The reference returned by chanCreate is immediately usable; a bare chanCreate followed by chanClose is valid. chanOpen exists for *additional* references beyond the creator's. A thread that wants to keep its own reference past handing the Channel off must chanOpen first, and the Channel is freed only when every reference has been chanClosed. Once that discipline is clear, Channels can be wired into any topology -- request/response (RPC) is one application:

````
     Requester                                      Responder
         |                                              |
         |  1. chanOpen(responseChan)                   |
         |                                              |
         |  2. Put responseChan    +-------------+      |
         +------------------------>| serviceChan |------+ 3. Get responseChan
         |                         +-------------+      |
         |                                              |
         |                         +-------------+      |
         +<------------------------| responseChan|<-----+ 4. Put response
         |  5. Get response        +-------------+      |
         |                                              |
         |                                              | 6. chanClose(responseChan)
         v                                              v    (delegated ownership)
````

  The discipline shows in two places: the requester chanOpens the response Channel before passing it (otherwise the responder's chanClose could free the Channel before the requester's Get completes), and the responder chanCloses after Put -- ownership of that reference was delegated through the Channel itself.

  * requesting pthread:
    ````C
    chanOpen(responseChan);
    chanOp(serviceChan, &responseChan, chanOpPut);
    chanOp(responseChan, &response, chanOpGet);
    ````
  * responding pthread:
    ````C
    chanOp(serviceChan, &responseChan, chanOpGet);
    chanOp(responseChan, &response, chanOpPut);
    chanClose(responseChan);
    ````
* Pthreads are serviced fairly, avoiding thundering herd:
  * Waiters queue in order; when an item is available, only the next waiter is woken, not all of them.
  * A new arrival goes to the end of the line if others are already waiting.
  * Monitors wait for a state, not for an item, so when it comes all of them are woken.
  * A chanAll waits in line but holds nobody up. Nothing orders the Channels in an array, so two chanAlls that made each other wait could deadlock. The price is that a chanAll can be passed for as long as others keep its Channels from being ready together.

  However, when both Puts and Gets are waiting, an arriving thread completes opportunistically:
  * If Gets are waiting and Puts are also waiting, a new Get takes an item immediately (a waiting Put is about to fill the Store anyway).
  * If Puts are waiting and Gets are also waiting, a new Put deposits immediately (a waiting Get is about to drain the Store anyway).

  This avoids an unnecessary context switch. In effect, the Channel switches from interrupt-style (wait for signal) to polling-style (proceed immediately) under load.

#### Channel Lifecycle

````
                         chanCreate
                             |
                             v
                    +-----------------+
                    |     Channel     |  openCnt = 0
                    +--------+--------+
                             |
         +-------------------+-------------------+
         |                                       |
         v                                       v
    Give away                               Share (retain reference)
    (pass as-is)                            (chanOpen before pass)
         |                                       |
         |                                       v
         |                               +---------------+
         |                               |  openCnt > 0  |
         |                               +-------+-------+
         |                                       |
         |                    +------------------+
         |                    |                  |
         |               chanClose          chanClose
         |              (openCnt--)         (openCnt--)
         |                    |                  |
         |                    +------+-----------+
         |                           |
         |                           | when openCnt -> 0
         |                           |
         v                           v
    +-------------------------------------+
    |  chanClose when openCnt == 0        |
    |            Deallocates              |
    +-------------------------------------+


            Orthogonal: chanShut
   +-------------------------------------+
   |  Before:  Put/Get block as needed   |
   |  After:   Put fails, Get nonblocking|
   +-------------------------------------+
````

Find the API in chan.h.

### Store

By default, a Channel can hold a single item. A Put into an empty Channel succeeds immediately; the putter only blocks when attempting a second Put before a Get drains the first. This minimizes latency when producer and consumer rates are balanced.

When rates differ, a larger buffer reduces context switching. The producer can run ahead without blocking on every item. Store callbacks execute within the Put/Get caller's context, providing buffer semantics without a buffer thread (see [CSP Heritage](#csp-heritage)). They run with the Channel locked, so a Store operation uses no Channel: it would wait where nobody can reach it. A Store that needs one gives that work to a thread of its own.

A Channel goes by the state its Store returned from the last operation: whether there is an item to get, and room to put one. That is enough for a Store that changes only by its operations. One that something else changes too (another process, say) has a wake function to call when that happens. It says nothing of what changed: the Channel, locked, asks the Store for its state, as it stands then. A state handed over instead could be old by the time it arrived, an item in it already gotten.

```
  Default (single item):        With FIFO Store:

  Put --> [1] <-- Get           Put --> [1][2][3]... <-- Get
           |                            +----------+
     (second Put blocks              (Puts succeed until
      until Get drains)                 Store is full)
```

A bounded Store is what makes **backpressure** work, and backpressure is how Channel-based agents replace traditional rate-matching machinery. When a Store fills, putters block; that block propagates back through the agent topology, slowing upstream producers without explicit flow control, polling, or shared flags. The preallocated maximum size of these Store implementations is what fixes the blocking point -- without it, an unbounded queue would absorb pressure that should reach producers.

A Store can be provided on a chanCreate call. The trade-off is latency versus throughput: larger Stores reduce context switching but delay the moment backpressure reaches producers.
(See [queueing theory](https://en.wikipedia.org/wiki/Queueing_theory).)

A maximum sized Channel FIFO Store preserves item order -- first put, first got. Use it when items represent a stream that must stay sequenced. (See [pipeproxy](#Examples).)

Find the API in Str/chanStrFIFO.h.

A maximum sized, latency sensitive, Channel FIFO Store (FLSO) implementation is provided.
When a context is created, a maximum and initial size are specified; the Store starts at initial size.

**Problem**: Fixed-size buffers force a choice between low latency (small buffer) and high throughput (large buffer). Under variable load, neither choice is optimal. Small buffers can thrash under load. Large buffers can add latency.

**Solution**: Dynamically adjust buffer size based on observed pressure.

**Inspiration**: Consider a sushi cooler in a supermarket. Sushi must be fresh (low latency). The cooler observes producers (staff available to make sushi) and consumers (customers in line for sushi) and adjusts the amount of sushi it can hold. FLSO applies this principle to Store sizing.

The adjustment rules, executed within Put/Get operations:
* Before a Put, if the Store is empty and there are no waiting Gets, the size is decremented.
* After a Put, if the Store is full and there are waiting Gets, the size is incremented.
* Before a Get, if the Store is full and there are waiting Puts, the size is incremented.
* After a Get, if the Store is empty and there are no waiting Puts, the size is decremented.

This achieves self-tuning latency/throughput balance without external configuration or monitoring.

Find the API in Str/chanStrFLSO.h.

A maximum sized Channel LIFO Store -- a stack -- is also provided. There is no production use case for it: stack ordering rarely matches what an agent topology wants. It exists to make the framing concrete. A Channel/Store is not a send/receive pipe; it is a Store that pthreads put into and get from, and the ordering policy is the Store's choice. LIFO is a valid Store; stack ordering is a valid policy; the put/get model accommodates it without strain.

Find the API in Str/chanStrLIFO.h.

#### chanStrBlbAcFLSO -- one Store, many processes

The Stores above end where the process does. An agent cannot see what is on the other side of a Channel, so nothing in an agent should care whether that is a thread beside it or one on another host. This Store makes it so: each of n processes has a Channel, and an item Put at any of them is gotten once, at any of them. The agents are not changed, only the wiring.

What is hard is not carrying the item. It is that a process that is slow and one that is gone look the same from every other, so no process can decide by itself who has an item, whose turn it is, or that the work is over. A Store kept by one of them stops with that one. So it is kept by all of them, on [agreementChain](https://github.com/gdavidbutler/agreementChain): every process is given the same messages in the same order and decides the same from them. Up to t of the n (n > 3t) can be slow, gone or lying, and the rest go on.

That has a cost, and it is latency: an item that crosses takes rounds of messages among all n where a local one takes a lock. Two modes, chosen when the Store is created, the same at every process, say when to pay it:

* **Hybrid** -- each process has an FLSO ring of its own, and there is one more in common. While the Gets in a process keep up with its Puts, nothing leaves it; the common ring carries only the imbalance. This is the one for throughput. (Where some processes only Put and the others only Get, all of it is imbalance, and crosses.) Each ring is FIFO; the Channels together are not.
* **Global** -- one FIFO. Every item crosses, even to a Get waiting beside the Put. This is for when the order of the whole matters more than the time.

Both have a bounded Store's **backpressure**, and it reaches across: with no Get anywhere to take the items, Puts block everywhere. The rings start with room for one item, as latency is what is dear here, and grow only while there is pressure to.

Demand stays local. A thread that monitors for a waiting Get, to Put only then, sees those of its own process: another's are known only as the chain delivers them, and by then may be gone. So [lazy evaluation](#channel) works within a process and not across.

Two more things differ from a Store in one process, and both come from not telling slow from gone:

* **An item can go with its process.** One that was given to a process is not given to another when that process is not heard from: it may have been gotten there, and gotten twice is worse here than not at all.
* **The end takes more than one.** `chanShut` in one process does not end the others' work, as any t of them may be the faulty ones. More than t must ask, and then the end comes when nothing is left to Get. A process the others had to end without keeps what it had not yet sent.

Items are `chanBlb_t`, not any pointer, since a pointer means nothing in another process.

What it takes for more than a Store to cross is under [One shape, me and them](#one-shape-me-and-them).

Find the API in Str/chanStrBlbAcFLSO.h. (See [chanStrBlbAcFLSO](#Examples).)

### Agent Discipline

The library provides primitives; the discipline of using them is where the leverage comes from. An agent is a thread that operates on Channels and nothing else. Get from zero or more Channels, do work, Put to zero or more Channels. It does NOT know where its get items originate, where its put items go, how deep any Store is, or how it fits in the program's topology. The launcher wires agents together with Channels, and the wiring IS the program; multiple paths become parallel execution.

This narrowness is what makes Channel-based code compose. A correct agent stays correct when wired into a new topology because it cannot see the topology.

#### Three-part anatomy

Every agent has three parts:

* **Context struct** -- holds the Channels the agent operates on, plus configuration. Set by the launcher once, before `pthread_create`.
* **Thread function** -- the main loop. On any chanOp returning anything other than success, chanClose every Channel the agent holds, free the context, return. Whether it also chanShuts is a property of the topology, not of the exit. Shutting is how a cascade is *started*, so the agents that shut are the ones entitled to decide a region is finished: squint's agents shut because each of its Channels has a single authoritative party, while floydWarshall's workers close without shutting -- their work Channel has competing consumers, and one worker shutting it on the way out would collapse the pool.
* **Launcher function** -- allocates the context, chanOpens every Channel the agent will use, creates the thread, detaches it. Never joins.

See `conS` / `multS` / `addS` in [squint](#Examples). Reading any one shows the pattern.

A thread cancelled while it waits on a Channel strands nobody: chan.c pushes a handler of its own around that wait, which takes the thread out of every line it is in and passes on a wake it was given. That needs nothing of the caller, but for one thing: cancellation must stay deferred, as every thread starts, since an asynchronous one could end a thread that holds a Channel's lock. What the application holds is still the application's: where `pthread_cancel` can reach an agent, `pthread_cleanup_push` what frees its items and does its chanShut and chanClose. Application code that controls its own policy -- squint never cancels; a process-monitored daemon exits on uncorrectable error rather than cancelling threads -- can omit it and place chanShut/chanClose/free at the exit label directly. The rule is `pthread_cancel` reachability, not taste.

This relies on what POSIX says of a cancelled `pthread_cond_wait`, and Linux keeps to it. macOS has a bug there: rarely, a cancel that races a signal leaves the thread asleep for good, in a program without Channels too. Nothing here works around that.

#### Shutdown is a cascade

There is no quit message, no done Channel, no `pthread_cancel`, no `pthread_join`. Shutdown propagates through chanShut and reference counting:

1. Some agent decides a part of the topology is finished and chanShuts a Channel.
2. The next chanOp on that Channel -- by any agent -- returns `chanOsSht`.
3. That agent breaks its main loop, runs its exit path (chanShut and chanClose every Channel it holds, free its context, return), and the thread terminates.
4. Each chanClose drops a reference. Upstream and downstream agents see their own Channels return `chanOsSht` in turn and cascade through the same exit.
5. The last chanClose on each Channel deallocates it.

squint's `printS` chanShuts after 12 coefficients. That single call tears down dozens of dynamically-spawned recursive agents. The cascade IS the protocol.

#### Anti-patterns

Reaching for any of these means the Channel model is not being used as intended:

* **Writing to another agent's state.** If agent A needs agent B's config or key material updated, A puts an update through a Channel; B gets it and updates its own local state. Channels are cheap. Direct memory writes -- even "atomic" ones -- are shared mutable state.
* **A "done" Channel for signalling termination.** The refcount cascade already handles this. A separate Channel means the refcounting is wrong.
* **Polling Channels.** chanOp in a loop to "drain" before every operation is shared-memory flag work with extra steps. Block in chanOp; let the Channel start and stop you.
* **Mutexes, condition variables, semaphores, atomic flags.** Channels encapsulate all synchronization. If a design requires explicit synchronization, the agent decomposition is wrong.

Find this discipline applied throughout `example/`. squint.c is the canonical case.

### One shape, me and them

[chanStrBlbAcFLSO](#chanstrblbacflso----one-store-many-processes) changes the wiring and not the agents. That is worth having for more than a Store, and it does not come by itself: a topology has to be carved so that what works among threads still works when some of them are in other processes, or on other hosts.

What differs first is where order comes from. Threads have a lock to meet at. Whoever holds it will let it go, so an order is there to be **observed**, and nothing has to be agreed. That is why chanAll can be all or none, and why an [agreementChain](https://github.com/gdavidbutler/agreementChain) inside one process would add nothing. Processes have no such place. One that is slow and one that is gone look the same, so order has to be **produced**, by all of them, and none may be waited on by name. That is why chanAll does not reach across. The lock is synchronous, the chain is asynchronous, and they do the same job:

| In a process | Across processes |
|---|---|
| the locks chanAll holds at once | a position, the link being agreed |
| chanAll commits | the link |
| one agent Puts a copy to each of n Channels | each of the n is given the same message |
| the Channel an item came from | the seat that said it |
| the k-th item of a stream | the k-th in the chain's order, or of one seat's in it |
| the launcher | the operator who deals the seats |
| a reference to a Channel | the secret a pair of seats is dealt |

What differs next is what a false answer means. Take computation that must be right though some of what computes it is not: a core that fails, memory with no error correction, a host that has been taken over. The way to know is to have the work done more than once and compare. Who is being compared is the whole of it:

* **A thread is me.** Its memory is my memory, and my process has one voice whichever thread is behind it. If a thread is false then I am, and nothing in me can say how far it went, since whatever would say so is in the same memory. But I can do to myself what I can do to no one else, which is stop.
* **A seat is them.** I cannot reach into another process, see why it was wrong, or tell its silence from slowness. All I can do is count what they say, believe what more than t of them say alike, and go on.

So inside, the shape is to **notice**:

````
         +--> worker --+
  in ----+             +---- alike? ----> out, or abort()
         +--> worker --+
````

This is the shape of squint's `mulS_`: Get, Put copies to sub-agents, Get what they make of them, combine, Put. Every part is needed, as there. A part that is slow makes me slow, one that hangs makes me silent, and none is written off. There is no majority to find, because no answer is wanted from a process that disagrees with itself. So t + 1 workers are enough to notice t false ones, and two notice one.

And across, the shape is to **count**:

````
  in --> chain --> me, as above --> chain --> count --> out      (in each process)
````

`count` Gets from a Channel for each process and Puts an answer once more than t are alike. There is one in each process, every correct one deciding alike, and whoever is to believe an answer reads the one in its own. What joins these agents to the chain is the thread that runs the process's seat. It Gets what its own process answers and proposes it, again if a link leaves it out, and it Puts each message the chain delivers to the Channel it belongs on, by the seat that said it. That Put never blocks: a speaker whose Channel is full has lost its place and is not heard again, or one that answers far ahead would stop all the others.

The two fit together at `abort()`. It turns a voice that may be false into silence, and silence is what the others already carry, as one of t. It does not let n > 3t be any less: I may have answered falsely before I noticed, or have two workers wrong alike and never notice. Then it is for them to count me out.

For the wiring to be the same in both:

* **A copy each, never a shared pointer.** With one item shared, one bad bit is every worker's, and they are wrong alike. Across processes a pointer means nothing anyway.
* **A Channel for each speaker.** A Channel is anonymous, so on a shared one a faulty speaker could answer twice and be counted twice. This is also why `count` is an agent and not a Store: a Store cannot know who Put.
* **An answer's name is its place in the stream.** The k-th out answers the k-th in, as in squint, with no request number and no response Channel, which could not cross. So every item is answered once, in order.
* **The same items give the same answer.** A worker can keep state, since all are given one order. It cannot use a clock, a random number or anything else that is not the same for all.

And two that are only for them:

* **Different is false. Silent is not.** `count` waits for no one in particular, never with chanAll: it goes on at t + 1 alike, and a late answer is compared when it comes, for as far back as `count` keeps what it settled.
* **One's shut is that one's.** In squint, and in me, any Channel shut ends the whole. Among them it ends one, and the whole ends when more than t have.

A process that is gone is not replaced in the chain it was in. There is one fewer to lose, and the chain goes on. To have t to lose again, end it and deal the next, at the first one lost, without waiting for another: past t, nothing more is agreed. The state goes across as an item. The last answer to a stream is the state it left, and `count` settles it like any other. Each process that has it proposes it in the next chain, and what more than t propose alike is the first item there, so a process that comes back with nothing is not given one voice's word for it. (A state too large to be an item can go beside a hash that is one.) New secrets keep the old chain's voices out of the new.

Whether to stop is the application's call. With only the one process, to stop is for everything to stop. The other choice is to outvote itself: a `count` and 2t + 1 workers in the process, enough that t + 1 true ones are left to be alike (n > 3t is what the chain needs, not `count`), and when one is lost, a new stream to new workers on new Channels, where a worker of the old one has nowhere to Put. That carries it past a wrong answer, a flipped bit say, by trusting that whatever was wrong touched nothing else, `count` among it. It is worth having. It is not Byzantine fault tolerance. What copies the items to the workers then has to go on without one that takes nothing, and has to be patient first: one that is only behind is correct, and to write it off is to have one fewer to lose.

None of this can tell when more than t are false alike, and one fault in a program is in every copy of it, here and there. What is Put to `in` is still the word of whoever Put it: all are given the same item, not a true one.

No example here does this yet. It was tried to find out whether the shape holds. A process of two workers, one lying or answering twice, stopped itself with no wrong answer given; with both lying alike it did not notice. As one of four seats, all in one process on agreementChain's `acfake`, which stands in for a chain and is not one, it was carried by the others each way, with its seat freed where `abort()` would be, and where it was not one the items came from. One process outvoting itself was right with up to t of its workers lying, answering twice, hanging or shut, and wrong or without an answer with more than t lying. The same `count` was in both.

### Blob

Channel-based agents are confident inside a program. They become useful only when they integrate with software outside the program: another process via a pipe or socket pair, a network peer, a SQL database, a third-party library with its own I/O loop. Every one of those interfaces is byte-oriented. The `Blb/` subdirectory bridges Channels (which carry `void *`) to byte-oriented external software.

Integration is hard enough to need substantial library support: framing variable-length messages on a stream, owning operating-system resources across the lifetime of a bridge, propagating failure back into Channel state so agents see it, handling half-duplex and full-duplex shapes, packing fragments for lossy transports. `Blb/` is twice the size of `chan.[hc]` because integration is the size of the problem.

#### chanBlb -- the bridge agent

A `chanBlb_t` is a length-prefixed octet buffer: the canonical shape for a Channel item destined for or arriving from an external byte interface. `chanBlb()` spawns a bridge -- up to two threads -- that moves `chanBlb_t *` items between a Channel and application-supplied byte-I/O callbacks. The shape is not obvious from the code:

````
                              chanBlb Instance
    +------------------------------------------------------------------+
    |                                                                  |
    |     Egress Thread                         Ingress Thread         |
    |    +-------------+                       +-------------+         |
    |    |  chanOpGet  |                       |  chanOpPut  |         |
    |    |   egress    |                       |   ingress   |         |
    |    |   chan_t    |                       |   chan_t    |         |
    |    +------+------+                       +------^------+         |
    |           |                                     |                |
    |           v                                     |                |
    |    +-------------+                       +-------------+         |
    |    |     Chn     |  Optional Framer      |     Chn     |         |
    |    |   Framer    |  (Netstring, HTTP,    |   Framer    |         |
    |    |  Callback   |   FastCGI, etc.)      |  Callback   |         |
    |    +------+------+                       +------+------+         |
    |           |                                     |                |
    |           v                                     |                |
    |    +=============+                       +=============+         |
    |    |     Trn     |                       |     Trn     |         |
    |    |  output()   |                       |   input()   |         |
    |    +======+======+                       +======+======+         |
    |           |                                     |                |
    +-----------+-------------------------------------+----------------+
                |                                     |
                |              Trn Context            |
                |   +-------------------------------+ |
                |   |  Simple: FdStream             | |
                |   |    write(fd)    read(fd)      | |
                |   |                               | |
                |   |  Complex: KCP                 | |
                |   |  +-------------------------+  | |
                |   |  |   KCP Protocol State    |  | |
                |   |  |  +-------------------+  |  | |
                |   |  |  |  poll Thread      |  |  | |
                |   |  |  |  UDP recv/send    |  |  | |
                |   |  |  |  ikcp_update      |  |  | |
                |   |  |  +-------------------+  |  | |
                |   |  +-------------------------+  | |
                |   +-------------------------------+ |
                |                                     |
                v           Transport Layer           |
           ===============================================
                          (pipe, socket, etc.)
````

Two threads, not one and not four. One pthread can't simultaneously wait in `pthread_cond_wait` (Channel side) and `poll`/`select` (transport side), so each direction needs its own. Beyond those two, the framer (Chn) and transport (Trn) callbacks let that thread pair do wire framing and byte-I/O inline -- no separate framer thread, no separate buffer-shuffler thread. That's the discipline that keeps integration cheap.

#### Chn -- wire framing for streams

Stream transports don't preserve message boundaries; the bridge needs to know how to chop a byte stream into `chanBlb_t` items. A Chn framer fully replaces the thread body for its direction. Built-in framers cover [Variable-Length-Quantity](https://en.wikipedia.org/wiki/Variable-length_quantity) prefixing, [Netstring](https://en.wikipedia.org/wiki/Netstring), [FastCGI](https://en.wikipedia.org/wiki/FastCGI), [NETCONF](https://en.wikipedia.org/wiki/NETCONF) 1.0 and 1.1, and [HTTP/1.x](https://en.wikipedia.org/wiki/Hypertext_Transfer_Protocol). Custom framers plug in through the same interface.

#### Trn -- byte-I/O surfaces

Trn callbacks present a byte-oriented external resource to the bridge. Built-in implementations cover full-duplex stream fds (TCP sockets, stream socketpairs), half-duplex fds (pipes, bound datagram sockets), unbound datagram sockets with dual-stack IPv4/IPv6, and [KCP](https://github.com/skywind3000/kcp)-over-UDP. Application Trn implementations plug in through the same interface.

#### chanBlbStrSQL -- substrate integration

When "outside the program" is persistent storage rather than another process or a network, the integration shape is a Store with an external substrate. `chanBlbStrSQL` is an example Store whose substrate is SQLite -- items survive process restart. It is one Channel's at a time by design: SQLite does not tell one process that another changed the file, so nothing could wake a waiting Get, and to poll for it would be worse. For threads in several processes there is [chanStrBlbAcFLSO](#chanstrblbacflso----one-store-many-processes). Where what is wanted is one Channel whose items are on several hosts, it runs unchanged on a database of [agreementChain](https://github.com/gdavidbutler/agreementChain)'s `example/sqlite-vfs-ac`, still one Channel's at a time, and slowly, since there every call SQLite makes on the file is an agreement. The `chanBlb*` prefix marks Stores whose application contract assumes their items are `chanBlb_t`-shaped.

Parameter contracts, ownership discipline, and configuration details are in the headers (`Blb/chanBlb.h`, `Blb/chanBlbChn*.h`, `Blb/chanBlbTrn*.h`).

### Examples

The examples below look unrelated -- a power-series calculator, a parallel
shortest-paths solver, socket proxies, a chat client. They are one idea in
several disguises. Each is the [Agent Discipline](#agent-discipline) above --
three-part agents, ownership-transferring Channels, a `main()` that is pure
wiring, shutdown by cascade -- differing only in the *topology* that wiring
describes:

* **Algorithmic / dynamic** (`squint`): the Channel graph is the math
  expression itself, grown and collapsed at run time by demand and recursion.
  There is no fixed set of agents to point at.
* **Master / worker** (`floydWarshall`): a fixed worker pool; collecting N
  results to match N dispatches *is* the barrier -- there is no barrier
  primitive.
* **Service / integration** (`sockproxy`, `datagramchat`, `pipeproxy`):
  byte-oriented I/O bridged to Channel agents through [Blob](#blob);
  bounded-Store backpressure stands in for explicit flow control.

A correct agent stays correct in any of these topologies because it cannot
see the topology. That is the takeaway worth more than any single example:
the shape composes, so the examples are not five tricks to learn but one
discipline applied five times.

* sockproxy
  * Modeled on tcpproxy.c from [libtask](https://swtch.com/libtask/).
Connects two chanBlbs back-to-back, with Channels reversed.
  * Supports both stream sockets (using chanBlbTrnFdStream) and bound datagram sockets (using chanBlbTrnFd).
  * Sockproxy needs numeric values for socket type (-T, -t) and family type (-F, -f).
  * The options protocol type (-P, -p), service type (-S, -s) and host name (-H, -h) can be symbolic (see getaddrinfo).
  * Upper case options are for the "server" side, lower case options are for the "client" side.
  * For most BSD compatible socket libraries, SOCK_STREAM is 1, SOCK_DGRAM is 2, and AF_INET is 2.
  * For example, to listen (because of the server SOCK_STREAM socket type) for connections on any IPv4 stream socket on service 2222 and connect them to any IPv4 stream socket on service ssh at host localhost (letting the system choose the protocol):
    1. ./sockproxy -T 1 -F 2 -S 2222 -t 1 -f 2 -h localhost -s ssh &
    1. ssh -p 2222 user@localhost
* datagramchat
  * Broadcast chat demonstrating chanBlbTrnFdDatagram with unbound datagram sockets.
  * Each instance binds to a local port and broadcasts messages to configured peers.
  * Received messages display as [host:port]: message.
  * When stdin closes, sends a leave notification to all peers.
  * Example with three instances:
    1. ./datagramchat -l 5001 127.0.0.1:5002 127.0.0.1:5003
    1. ./datagramchat -l 5002 127.0.0.1:5001 127.0.0.1:5003
    1. ./datagramchat -l 5003 127.0.0.1:5001 127.0.0.1:5002
* pipeproxy
  * Copy stdin to stdout through chanBlb pipe file descriptors using a FIFO Store and preserving read boundaries using VLQ framing.
* chanBlbStrSQL
  * Example Store whose substrate is SQLite -- items survive process restart.
* chanStrBlbAcFLSO
  * One Channel in several processes, over UDP: threads that only Put and Get, not knowing which of them share a process.
  * What is shown is the thread each process adds, that runs its seat of the agreementChain, and how such a program ends when no process may end it alone.
  * It starts its processes on this host, or on others by a command such as ssh. Its head comment has how to size and run it.
  * It is built by name, not by default, as it needs agreementChain and what that needs beside this directory.
* chanBlbTrnKcp
  * Demonstrate a [KCP](https://github.com/skywind3000/kcp) UDP transport integration.
* squint
  * Implementation of [M. Douglas McIlroy's "Squinting at Power Series"](https://swtch.com/~rsc/thread/squint.pdf).
* floydWarshall
  * Use a Channel coordinating dynamic thread pool to parallelize the [Floyd-Warshall](https://en.wikipedia.org/wiki/Floyd-Warshall_algorithm) all shortest paths algorithm using [blocking](https://github.com/moorejs/APSP-in-parallel) techniques extended to optionally save all equal next hops.

### Formal Verification with SPIN

[SPIN](http://spinroot.com/) is a model checker for concurrent systems: it explores every interleaving of a model, where a test sees only the ones that happen. What it verifies is the model. The models here are written by hand from the code, so a pass says nothing about what a model leaves out.

This is not a small caution. The waits in `chan.c` once had lost wakes while every model of them passed, because each simplified the wait in some way. So what a Channel means is a model of its own, `chanSem.pml`, with no lock, signal or wake in it, small enough to be judged by reading. `chanWake.pml` adds who is woken and when, and must come to the same. What neither can say, whether the C does what the model does, is for [chanCheck](#running-the-code-through-every-order), which runs `chan.c` itself. And what no exploring can say, how a system treats its threads, is for tests, on slow single processor hosts too, and for the [sanitizers](#runtime-verification).

Each model checks one aspect:

| Model | Purpose | Key Properties Verified |
|-------|---------|------------------------|
| `chan.pml` | General Channel operations | Safety, conservation, deadlock freedom |
| `chanSem.pml` | What a Channel means: lines, turns, monitors, shut, one of many and all of many | A thread that can go goes, all-or-none, conservation |
| `chanWake.pml` | The same, by threads that sleep until woken | No wake is missing, also when a thread expires or is cancelled |
| `chanStrFIFO.pml` | FIFO Store | FIFO ordering, conservation, capacity bounds |
| `chanStrFLSO.pml` | Self-tuning FIFO Store | FIFO ordering, size bounds, adaptation safety |
| `chanBlb.pml` | chanBlb bridge coordination | Shutdown ordering, finalClose timing, message conservation |

#### Running Verification

Requires SPIN (`spin` command) and a C compiler. Basic verification:

```bash
# Generate and compile verifier
spin -a chan.pml
cc -DSAFETY -o pan pan.c

# Check for a thread left waiting, and for assertion failures
cc -DSAFETY -DNOCLAIM -o pann pan.c
./pann

# Check a named property
./pan -N conservation

# For liveness properties (with fairness), build without -DSAFETY
cc -DNFAIR=3 -o pan pan.c
./pan -a -f -N progress
```

Claim names differ per model -- `grep '^ltl' *.pml` lists them. Naming a
claim a model does not define fails with `cannot find claim`.

Run each model without a claim (`-DNOCLAIM`) at least once. Checking a claim
disables invalid-end-state checking (`pan` says so: `invalid end states -
(disabled by never claim)`), and that check is what catches a thread left
blocked at the end of a run. A model can pass every named property and still
wedge. Leaving out `-N` is not enough: where a model has claims, `pan` then
checks the first.

Each model supports test scenario selection via preprocessor defines:

```bash
# chanSem.pml and chanWake.pml scenes, 1 to 16: chanScene.h
spin -DS=1 -a chanSem.pml
spin -DS=1 -a chanWake.pml            # nobody leaves
spin -DS=1 -DQUIT=0 -a chanWake.pml   # thread 0 (to 3) expires or is cancelled
```

These two are run with `./pan -E -m400000`. There a thread may rightly wait for ever, so a state in which nothing moves is no fault by itself, and each asserts at rest what must be so.

#### Verification Results

**chan.pml** - General operations (166-1,496 states across scenarios):

| Property | Scenario | Result | Description |
|----------|----------|--------|-------------|
| safety (`-DNOCLAIM`) | default, shut | PASSED | No deadlock, no assertion failure |
| `conservation` | all | PASSED | A Get requires a prior Put |
| `progress` | default | PASSED | Every operation the workers set out to do completes |
| `termination` | default | PASSED | Both workers finish (with fairness) |

`chan.pml` also carries scenario defines:

```bash
spin -a chan.pml                 # default: two workers, Put then Get
spin -DTEST_ONE -a chan.pml      # a producer and one chan_one call
spin -DTEST_ALL -a chan.pml      # a producer and one chan_all call
spin -DTEST_SHUT -a chan.pml     # producer, consumer and shutter
```

`TEST_SHUT` is the only one of these in which a Channel is ever shut, so it is
what covers the shutdown branches. `TEST_ONE` and `TEST_ALL` stop at an invalid
end state without a claim, as they should: the one call returns, and the
producer is left Putting to a full Channel with no one to Get.

**chanSem.pml** - What a Channel means (151-9,491 states across 16 scenes) and
**chanWake.pml** - who is woken (125-184,138 states, each scene with nobody and with each of four threads leaving):

| At rest | Description |
|---------|-------------|
| no thread that can go is waiting | Whoever is ahead of it: a turn that never comes is a fault too |
| the threads a scene names are done | What the scene is about, such as two chanAlls that name the same Channels in opposite order |

Always: a Get finds an item, a Put finds room, and items put are items gotten or still there.

Each of these takes away a rule, and a scene then fails:

| Define | Model | Scene | What is taken away |
|--------|-------|-------|--------------------|
| `MUTANT_HOLD` | `chanSem.pml` | 9 | A chanAll in line holds nobody up: two that cross would wait for each other |
| `MUTANT_SHUT` | both | 5 | A shut is told to all it is for |
| `MUTANT_LEAVE` | `chanWake.pml` | 1, `-DQUIT=0` | A thread that leaves passes on the wake it was given |
| `MUTANT_PASS` | `chanWake.pml` | 14 | A wake passes over a chanAll that has looked and could not go |

**chanStrFIFO.pml** - Fixed-size FIFO Store (1,226-1,250 states):

| Property | Result | Description |
|----------|--------|-------------|
| `fifo_order` | PASSED | Items retrieved in order stored |
| `conservation` | PASSED | No items lost or duplicated |
| `bounds` | PASSED | Count never exceeds Store size |
| `complete_transfer` | PASSED | Every item is transferred |
| `progress` | PASSED | Producer/consumer complete (with fairness) |

**chanStrFLSO.pml** - Self-tuning FIFO Store (156,822-166,902 states):

| Property | Result | Description |
|----------|--------|-------------|
| `fifo_order` | PASSED | FIFO ordering preserved despite resizing |
| `size_bounds` | PASSED | Size stays within min/max bounds |
| `conservation` | PASSED | No items lost during resize |
| `adapts_safely` | PASSED | Resizing respects bounds (not independent of `size_bounds`) |
| `complete_transfer` | PASSED | Every item is transferred |
| `progress` | PASSED | Producer/consumer complete (with fairness) |

Both Store models state `complete_transfer` as a liveness claim. Written as
an implication guarded by the producer's and consumer's done flags it cannot
fail, because those flags are only set once the counts already hold -- a
producer mutated to emit one item fewer left the old form satisfied.

**chanBlb.pml** - chanBlb bridge coordination (4,453-10,591 states):

| Property | Result | Description |
|----------|--------|-------------|
| `final_close` | PASSED | finalClose is eventually called |
| `channels_shut` | PASSED | Both Channels eventually shut |
| `threads_exit` | PASSED | Both threads eventually exit |
| `egress_conserve` | PASSED | No messages duplicated on egress path |
| `ingress_conserve` | PASSED | No messages duplicated on ingress path |
| `final_after_shut` | PASSED | finalClose only called after Channels shut |
| `final_after_exit` | PASSED | finalClose only called after both threads are gone |

`final_after_exit` is the ordering that protects the Trn context: finalClose
tears it down, so it must not run while either thread could still touch it.
`monFin` cancels a thread that overran the poll window and then joins it --
the join is unconditional, because cancelling only makes a thread stop while
joining is what makes it gone. Removing the join breaks this property and
nothing else.

The two `conserve` properties bound duplication, not loss: they say a
receiver never counts more than the sender sent. Neither asserts that
everything sent is eventually received, which a shutdown may legitimately
cut short.

Within what they model, the models verify that chanAll's all-or-nothing semantics hold under concurrent interference, that no thread sleeps though it can go, that the Store implementations maintain FIFO ordering and data integrity, and that chanBlb properly coordinates shutdown and cleanup across egress/ingress threads. That the lock ladder (wait for a lock only while holding none, try the others, start over with the one refused) does not deadlock is not in them. That is for the code itself, next.

#### Running the Code Through Every Order

A model leaves out what its author did not think of. `test/chanCheck` leaves the model out: it compiles `chan.c`, as it is, against a `pthread.h` of its own, and from each state lets every thread that can go on do so, at each lock, trylock, unlock, sleep, wake, timeout and allocation. So it meets the orders no test would, and an end that is wrong comes with the steps that led there.

```bash
make chanCheck
./chanCheck -l400000 < test/chanCheck/scenes.txt         # give up a scenario at so many states
./chanCheck -l400000 -x -c < test/chanCheck/scenes.txt   # and any one wait may be cancelled
echo '0 0 | a:G0,G1 a:G1,G0 o:P0 o:P1' | ./chanCheck -v  # one of your own
```

It judges each end by what the threads asked for, not by what `chan.c` keeps: each that sleeps must be right to, no item may be lost, gotten twice or out of order, nobody may be passed by one who came later but where that is [meant](#channel), a Store must be told rightly who waits, and once all is shut every thread must end and all memory be free. On the way it finds deadlocks, states with no end, use of what is freed, and two threads that touch the same memory with nothing between them.

What it does not show: a scenario is a few threads making a few calls, INCOMPLETE says nothing, and the system it stands in for is POSIX as written. It builds for x86-64 and arm64.

#### Runtime Verification

The implementation passes runtime verification with sanitizers:

```bash
# ThreadSanitizer - detects data races
cc -fsanitize=thread -g -O1 -o squint example/squint.c chan.c -I. -lpthread
./squint 10   # No warnings (on Linux)

# AddressSanitizer - detects memory errors
cc -fsanitize=address -g -O1 -o squint example/squint.c chan.c -I. -lpthread
./squint 10   # No warnings

# Memory leak check (macOS)
leaks --atExit -- ./squint 10
```

#### Static Analysis

Clang static analyzer reports nothing:

```bash
clang --analyze chan.c
```

#### Implementation Invariants

The following invariants are maintained by the implementation:

| Invariant | Description | Enforcement |
|-----------|-------------|-------------|
| **Lock ladder** | No thread waits for a Channel's lock while it holds another's | `chanAll`, `chanOne` try the others, and start over with the one that refused |
| **Atomic all-or-none** | `chanAll` completes all operations or none | Single atomic section after lock acquisition |
| **First-match** | `chanOne` returns first satisfiable operation | Sequential scan in array order |
| **Waiter fairness** | Waiters serviced in arrival order, a `chanAll` holding nobody up | A line per operation type |
| **No lost wake** | A thread that can go is awake | Every change to a Channel ends in `tell()`, under the same lock |
| **Reference counting** | Channel deallocated when openCnt reaches 0 | `chanOpen`/`chanClose` balance |
| **Shutdown semantics** | After `chanShut`: Put fails, Get drains | Checked before operations, under the lock |
| **Store conservation** | Items neither created nor destroyed | Store callbacks maintain item count |
| **FIFO ordering** | Items retrieved in order stored | Circular buffer with head/tail pointers |

#### Informal Verification with squint

Testing parallel code is as hard as writing it, bugs hide in rare interleavings. To validate this implementation the [squint](#Examples) example implements [McIlroy's "Squinting at Power Series"](https://swtch.com/~rsc/thread/squint.pdf), a deliberately pathological parallel algorithm. It spawns threads dynamically, uses demand Channels to prevent thread explosion, and performs atomic multi-Channel operations throughout. Execution order is completely unpredictable, varying with core count, load, and scheduler decisions. Yet after all the chaos (threads creating, exiting, Channels opening, shutting, closing) the program must produce the correct coefficients of the tangent power series. It does. This is evidence, not proof, that the lock ladder prevents deadlocks and that chanAll's all-or-nothing semantics hold under pressure: a run shows only the interleavings it met, and squint was correct all the while `chan.c` had the faults [above](#formal-verification-with-spin).

### Building

Use "make" or review the file "Makefile" to build.
