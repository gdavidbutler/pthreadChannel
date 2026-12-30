/*
 * The pthreads that chanCheck gives to chan.c: every call that another thread could notice goes to chanCheck.c
 *
 * It must be found ahead of the system's pthread.h.
 */
#ifndef __CHANCHECK_PTHREAD_H__
#define __CHANCHECK_PTHREAD_H__
#ifdef __linux__
#define _BITS_PTHREADTYPES_COMMON_H 1 /* keep glibc from its own */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 199309L       /* struct timespec, if asked for strict C */
#endif
#endif
#include <time.h>

typedef struct {
  unsigned int k; /* kind, to know one that is not */
  int o;          /* owner, thread + 1 */
} pthread_mutex_t;

typedef struct {
  unsigned int k;
  int w;          /* waiter, thread + 1 */
} pthread_cond_t;

typedef struct {
  int k;
} pthread_condattr_t;

typedef struct {
  int k;
} pthread_mutexattr_t;

typedef int pthread_once_t;
typedef int pthread_key_t;

#define PTHREAD_ONCE_INIT 0
#define PTHREAD_CANCEL_DISABLE 1

int ckMutexInit(pthread_mutex_t *);
int ckMutexDestroy(pthread_mutex_t *);
int ckLock(pthread_mutex_t *);
int ckTrylock(pthread_mutex_t *);
int ckUnlock(pthread_mutex_t *);
int ckCondInit(pthread_cond_t *);
int ckCondDestroy(pthread_cond_t *);
int ckSignal(pthread_cond_t *);
int ckWait(pthread_cond_t *, pthread_mutex_t *, int);
int ckKey(pthread_key_t *, void (*)(void *));
void *ckGet(void);
int ckSet(const void *);
int ckClock(struct timespec *);
void ckPush(void (*)(void *), void *);
void ckPop(int);

#define pthread_mutex_init(m,a) ckMutexInit(m)
#define pthread_mutex_destroy ckMutexDestroy
#define pthread_mutex_lock ckLock
#define pthread_mutex_trylock ckTrylock
#define pthread_mutex_unlock ckUnlock
#define pthread_condattr_init(a) ((a)->k = 1, 0)
#define pthread_condattr_setclock(a,c) ((void)(a), 0)
#define pthread_condattr_destroy(a) ((void)((a)->k = 0))
#define pthread_cond_init(c,a) ((void)(a), ckCondInit(c))
#define pthread_cond_destroy ckCondDestroy
#define pthread_cond_signal ckSignal
#define pthread_cond_wait(c,m) ckWait(c, m, 0)
#define pthread_cond_timedwait(c,m,s) ((void)(s), ckWait(c, m, 1))
#define pthread_once(o,f) ((void)(o), (f)(), 0)
#define pthread_key_create ckKey
#define pthread_getspecific(k) ckGet()
#define pthread_setspecific(k,v) ckSet(v)
#define pthread_setcancelstate(n,o) (*(o) = 0)
#define pthread_cleanup_push(f,a) { ckPush(f, a);
#define pthread_cleanup_pop(x) ckPop(x); }
#undef clock_gettime
#define clock_gettime(k,s) ckClock(s)

#endif /* __CHANCHECK_PTHREAD_H__ */
