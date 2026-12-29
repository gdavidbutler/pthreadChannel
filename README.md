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

When rates differ, a larger buffer reduces context switching. The producer can run ahead without blocking on every item. Store callbacks execute within the Put/Get caller's context, providing buffer semantics without a buffer thread (see [CSP Heritage](#csp-heritage)).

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

Two things differ from a Store in one process, and both come from not telling slow from gone:

* **An item can go with its process.** One that was given to a process is not given to another when that process is not heard from: it may have been gotten there, and gotten twice is worse here than not at all.
* **The end takes more than one.** `chanShut` in one process does not end the others' work, as any t of them may be the faulty ones. More than t must ask, and then the end comes when nothing is left to Get. A process the others had to end without keeps what it had not yet sent.

Items are `chanBlb_t`, not any pointer, since a pointer means nothing in another process.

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

The library defends against `pthread_cancel` with `pthread_cleanup_push` because it cannot know its callers' cancellation policy. Application code that controls its own policy -- squint never cancels; a process-monitored daemon exits on uncorrectable error rather than cancelling threads -- can omit `pthread_cleanup_push` and place chanShut/chanClose/free at the exit label directly. The rule is `pthread_cancel` reachability, not taste.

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

This is not a small caution. The waits in `chan.c` had three lost wakes while every model passed, because each simplified the wait in some way: a wake went to all the waiters, or a thread's places in the queues ended with its wait, or a wait that expired met no wake. `chanWake.pml` models the wait as the code has it, and fails with any one of the three put back. Two more things are outside all of them: whether the system runs the thread that holds a lock (one processor and a yield can starve it), and whether the C does what the model says. Those are for tests, on slow single processor hosts too, and for the [sanitizers](#runtime-verification).

Each model checks one aspect:

| Model | Purpose | Key Properties Verified |
|-------|---------|------------------------|
| `chan.pml` | General Channel operations | Safety, conservation, deadlock freedom |
| `chanOne.pml` | Select-style first-available | First-match semantics, exactly-one completion, blocking wait/wake |
| `chanAll.pml` | Atomic multi-Channel operations | All-or-nothing atomicity, lock ladder correctness, blocking wait/wake |
| `chanWake.pml` | Who a wake goes to, with the waiter queues as they are | No thread sleeps over an item it waits for |
| `chanStrFIFO.pml` | FIFO Store | FIFO ordering, conservation, capacity bounds |
| `chanStrFLSO.pml` | Self-tuning FIFO Store | FIFO ordering, size bounds, adaptation safety |
| `chanBlb.pml` | chanBlb bridge coordination | Shutdown ordering, finalClose timing, message conservation |

#### Running Verification

Requires SPIN (`spin` command) and a C compiler. Basic verification:

```bash
# Generate and compile verifier
spin -a chan.pml
cc -DSAFETY -o pan pan.c

# Run the default safety check (no unreachable states, no assertion failures)
./pan

# Check a named property
./pan -N conservation

# For liveness properties (with fairness), build without -DSAFETY
cc -o pan pan.c
./pan -a -f -N progress
```

Claim names differ per model -- `grep '^ltl' *.pml` lists them. Naming a
claim a model does not define fails with `cannot find claim`.

Run `./pan` with no `-N` at least once per model. Selecting a claim disables
invalid-end-state checking (`pan` says so: `invalid end states - (disabled by
never claim)`), and that check is what catches a thread left blocked at the
end of a run. A model can pass every named property and still wedge.

Each model supports test scenario selection via preprocessor defines:

```bash
# chanOne.pml scenarios
spin -a chanOne.pml                       # default: first-match test
spin -DTEST_COMPETE -a chanOne.pml        # competing threads
spin -DTEST_LADDER -a chanOne.pml         # two callers, identical operations
spin -DTEST_BLOCKING -a chanOne.pml       # callers that must wait, then supplied
spin -DTEST_BLOCKING_SHUT -a chanOne.pml  # ... shut instead of supplied

# chanAll.pml scenarios
spin -a chanAll.pml                      # default: competing threads, nothing waits
spin -DTEST_BLOCKING -a chanAll.pml      # a chanAll that must wait (nsTimeout == 0)
spin -DTEST_BLOCKING_TIMED -a chanAll.pml # ... whose wait may expire (nsTimeout > 0)
spin -DTEST_FAIRNESS -a chanAll.pml      # arrival order and its escape

# chanWake.pml scenarios
spin -a chanWake.pml                     # a place left behind where another waits
spin -DTEST_AGAIN -a chanWake.pml        # ... and its thread waits there again
spin -DTEST_EXPIRE -a chanWake.pml       # a wake as a wait expires
spin -DTEST_EXPIRE_ALL -a chanWake.pml   # a chanAll that expires ahead of a Get
```

The default `chanAll.pml` scenario resolves every operation in a single
pass, which is the `nsTimeout < 0` shape. The two blocking scenarios add
what that cannot reach: a Channel array that cannot be satisfied yet, so
the caller registers as a waiter on every Channel, releases the lock
ladder, waits, and scans again from scratch when woken.

#### Verification Results

**chan.pml** - General operations (166-1,496 states across scenarios):

| Property | Scenario | Result | Description |
|----------|----------|--------|-------------|
| safety (default run, no `-N`) | all | PASSED | No deadlock, no assertion failure |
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

`TEST_SHUT` is the only scenario in which a Channel is ever shut, so it is
what covers the shutdown branches.

**chanOne.pml** - Select-style operations (503-2,951 states, 45,457-94,251 blocking):

| Property | Scenario | Result | Description |
|----------|----------|--------|-------------|
| `exactly_one` | all | PASSED | Each chanOne completes 0 or 1 operations |
| `first_match` | all | PASSED | Returns first completable operation in array order |
| `first_match_ch2` | default | PASSED | Reaching the third entry means neither earlier one was ready |
| `progress` | default, compete | PASSED | Both threads complete (with fairness) |
| `ladder_both_done` | ladder | PASSED | Two callers complete at most one operation each |
| `ladder_progress` | ladder | PASSED | No deadlock from lock ladder |
| `blocked_progress` | blocking | PASSED | A waiting caller is woken and resolves (with fairness) |
| `blocked_never_times_out` | blocking | PASSED | An indefinite wait reports no timeout |
| `blocked_exactly_one` | blocking | PASSED | Waking decides nothing by itself |
| `shut_wakes_blocked` | blocking-shut | PASSED | Shutting a Channel releases a blocked Get, which reports Sht |

The blocking properties are checked by mutation: moving waiter registration
after the lock ladder is released breaks `blocked_progress` (the missed
wakeup), dropping Get-on-shutdown leaves a blocked Get waiting forever on a
shut Channel, and completing two operations in one call breaks
`exactly_one`.

Worth knowing when reading these: `TEST_LADDER` does **not** exercise the
lock ladder. Both of its callers resolve on the fast path, which takes one
lock at a time; the ladder is reached only when nothing is satisfiable. The
blocking scenarios are what cover it, with two callers inside the ladder at
once retrying on trylock failure.

**chanAll.pml** - Atomic multi-Channel operations (489-495 states default, 1,286-1,292 blocking, 2,561-2,613 timed):

| Property | Scenario | Result | Description |
|----------|----------|--------|-------------|
| `atomicity` | all | PASSED | A status claims a completed Get or Put only on a committed transaction, and a commit claims every operation asked for |
| `completion` | default | PASSED | Both threads eventually complete (with fairness) |
| `state_consistency` | default | PASSED | Channel states remain consistent |
| `blocked_completes` | blocking | PASSED | A waiting chanAll is eventually woken and finishes (with fairness) |
| `blocked_commits_all` | blocking | PASSED | Waiting never weakens all-or-none |
| `no_commit_on_partial_wake` | blocking | PASSED | One satisfiable Channel is never enough to commit |
| `timed_expiry_takes_nothing` | timed | PASSED | An expired wait performed nothing |

The blocking properties are checked by mutation rather than asserted: moving
waiter registration after the lock ladder is released breaks
`blocked_completes` (the missed wakeup), and committing on the strength of a
wake without scanning again breaks `no_commit_on_partial_wake`. The second
mutant passes `atomicity` and `blocked_commits_all` -- its statuses look
entirely consistent -- which is why the model counts the Puts that actually
landed rather than trusting the reported result.

`TEST_FAIRNESS` models the waiter queues properly -- ordered, and woken one
at a time from the front rather than broadcast -- which is what makes the
opportunistic completion above reachable. Two results fall out of it:

* Removing the opportunistic completion entirely leaves the Channel live.
  It is a throughput optimization, as described above, not a correctness
  requirement.
* What *is* load-bearing is that the arrival-order test is **not** re-applied
  after a thread is woken. A woken thread takes the item on Store state
  alone. Re-applying the test there deadlocks the Channel: the woken thread
  queues behind waiters that were not woken, and the item it was handed is
  never taken. Mutating that one condition is the difference between all
  waiters completing and none of them completing.

The other blocking scenarios still wake as a set, so they say nothing about
arrival order; only `TEST_FAIRNESS` does.

**chanWake.pml** - Who a wake goes to (188-2,034 states across scenarios):

Its one property is an assertion, so it is checked by the default run (no
`-N`): when nothing can move, no thread sleeps over an item it waits for. It
PASSED in every scenario. Each of these defines takes away what `chan.c` does
for one of them, and that one then fails:

| Define | Fails | What is taken away |
|--------|-------|--------------------|
| `MUTANT_STALE` | default | A wake passes over a thread that no longer waits for this Channel, to the next |
| `MUTANT_EXPIRE` | `TEST_EXPIRE` | An expired wait first looks for a signal that came meanwhile |
| `MUTANT_EXPIRE_ALL` | `TEST_EXPIRE_ALL` | An expired `chanAll` wakes those that waited behind it |

The trace of a failure is the lost wake, step by step
(`spin -DMUTANT_STALE -t -p chanWake.pml`, after `./pan` has failed). It was
written after those faults were found by other means: it shows what a model has
to have in it to find them, not that a model did.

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

Within what they model, the models verify that the lock ladder pattern (acquire locks in ascending order, retry on trylock failure) prevents deadlocks, that chanAll's all-or-nothing semantics hold under concurrent interference, that the Store implementations maintain FIFO ordering and data integrity, and that chanBlb properly coordinates shutdown and cleanup across egress/ingress threads.

#### Runtime Verification

The implementation passes runtime verification with sanitizers:

```bash
# ThreadSanitizer - detects data races
cc -fsanitize=thread -g -O1 -o squint example/squint.c chan.c -I. -lpthread
./squint 10   # No warnings

# AddressSanitizer - detects memory errors
cc -fsanitize=address -g -O1 -o squint example/squint.c chan.c -I. -lpthread
./squint 10   # No warnings

# Memory leak check (macOS)
leaks --atExit -- ./squint 10
```

#### Static Analysis

Clang static analyzer reports no true positives:

```bash
clang --analyze chan.c
```

The analyzer reports potential NULL dereference warnings in the `WAKE` macro. These are **false positives** because the analyzer cannot prove the invariant that waiter queue flags accurately reflect queue contents (when the "not empty" flag is set, a valid waiter pointer exists).

#### Implementation Invariants

The following invariants are maintained by the implementation:

| Invariant | Description | Enforcement |
|-----------|-------------|-------------|
| **Lock ladder** | Locks acquired in ascending Channel address order | `chanAll`, `chanOne` retry on trylock failure |
| **Atomic all-or-none** | `chanAll` completes all operations or none | Single atomic section after lock acquisition |
| **First-match** | `chanOne` returns first satisfiable operation | Sequential scan in array order |
| **Waiter fairness** | Waiters serviced in arrival order | FIFO waiter queues per operation type |
| **Queue/flag consistency** | Empty flags match queue state | Flag set when head==tail, cleared on enqueue |
| **Reference counting** | Channel deallocated when openCnt reaches 0 | `chanOpen`/`chanClose` balance |
| **Shutdown semantics** | After `chanShut`: Put fails, Get drains | `chanSu` flag checked before operations |
| **Store conservation** | Items neither created nor destroyed | Store callbacks maintain item count |
| **FIFO ordering** | Items retrieved in order stored | Circular buffer with head/tail pointers |

#### Informal Verification with squint

Testing parallel code is as hard as writing it, bugs hide in rare interleavings. To validate this implementation the [squint](#Examples) example implements [McIlroy's "Squinting at Power Series"](https://swtch.com/~rsc/thread/squint.pdf), a deliberately pathological parallel algorithm. It spawns threads dynamically, uses demand Channels to prevent thread explosion, and performs atomic multi-Channel operations throughout. Execution order is completely unpredictable, varying with core count, load, and scheduler decisions. Yet after all the chaos (threads creating, exiting, Channels opening, shutting, closing) the program must produce the correct coefficients of the tangent power series. It does. This is evidence, not proof, that the lock ladder (acquire ascending, release descending) prevents deadlocks and that chanAll's all-or-nothing semantics hold under pressure: a run shows only the interleavings it met, and squint was correct all the while `chan.c` had the lost wakes [above](#formal-verification-with-spin).

### Building

Use "make" or review the file "Makefile" to build.
