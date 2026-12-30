/*
 * chanCheck.c, the search, and chanCheckApp.c, chan.c and the threads that use it, are compiled apart:
 * only the second is instrumented, and only the second can see inside a Channel.
 */
#ifndef __CHANCHECK_H__
#define __CHANCHECK_H__

#define MaxT 5 /* threads */
#define MaxC 3 /* Channels */
#define MaxN 3 /* entries in a call */
#define MaxK 4 /* calls in a thread */

/* the operations, in the order of the letters "GPgps" and of the lines in chan.c */
enum {
  opG    /* Get */
 ,opP    /* Put */
 ,opGm   /* monitor of Get demand */
 ,opPm   /* monitor of Put demand */
 ,opS    /* monitor of shut */
};

/* one call of a thread */
struct call {
  int n;        /* entries */
  int o[MaxN];
  int c[MaxN];
  char f;       /* o chanOne, a chanAll, x chanShut, w a Store's wake */
  char w;       /* 0 waits, ~ with a timeout, - does not wait */
};

/* what the judge is told of a thread */
struct told {
  const struct call *q;
  void *p;      /* its thread specific */
  int s;        /* is asleep in q */
};

/* chanCheck.c, for chanCheckApp.c */
void *ckChan(int c);
void *ckItem(int t, int k, int n);
void ckBegin(int t, int k, int isOp);
void ckEnd(int t, int k, unsigned int r, const int *s, void **v);
void ckStore(void *v, int put);
void ckTold(void *v, int nop, int noGet, int noPut);
void ckWrong(const char *);

/* chanCheckApp.c, for chanCheck.c */
void appInit(void *(*)(void *, unsigned long), void (*)(void *));
void appRun(int t, int n, const struct call *k);
void *appCreate(int kind, int size);
void appOpen(void *);
void appShut(void *);
void appClose(void *);
int appPut(void *, void *);
int appIsMutex(void *c, void *m);
int appIsStore(void *c, void *v);
void *appMutex(void *p);
int appLines(void *c);
int appInLine(void *c, int put, void *m);
int appJudge(const struct told *, int nt, void **c, int nc, char *msg);
int appProbe(void *c, void *item, void **got);
int appLeft(void *c, void **items, int max);

#endif /* __CHANCHECK_H__ */
