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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include "chan.h"
#include "chanStrFIFO.h"
#include "chanBlb.h"
#include "chanBlbTrnFd.h"
#include "chanBlbChnVlq.h"

static void *
outT(
 void *v
){
  chanBlb_t *m;

  pthread_cleanup_push((void(*)(void*))chanClose, v);
  while (chanOp(0, v, (void **)&m, chanOpGet) == chanOsGet) {
    unsigned int l;
    int i;

    for (l = 0; l < m->l && (i = write(1, m->b + l, m->l - l)) > 0; l += i);
    free(m);
  }
  pthread_cleanup_pop(1); /* chanClose(v) */
  return (0);
}

int
main(
  void
){
  chanBlb_t *m;
  chan_t *c[2];
  void *ctx;
  int p[2];
  pthread_t t;
  int i;

  chanInit((void *(*)(void *, unsigned long))realloc, free);
  if (!(c[0] = chanCreate(free, chanStrFIFOa, 16))) {
    perror("chanCreate");
    return (1);
  }
  if (!(c[1] = chanCreate(free, chanStrFIFOa, 16))) {
    perror("chanCreate");
    chanClose(c[0]);
    return (1);
  }
  if (pipe(p)) {
    perror("pipe");
    chanClose(c[1]);
    chanClose(c[0]);
    return (1);
  }
  if (!(ctx = chanBlbTrnFdCtx((void *(*)(void *, unsigned long))realloc, free))) {
    perror("chanBlbTrnFdCtx");
    close(p[1]);
    close(p[0]);
    chanClose(c[1]);
    chanClose(c[0]);
    return (1);
  }
  if (!chanBlb((void *(*)(void *, unsigned long))realloc, free
      ,c[1], chanBlbTrnFdOutputCtx(ctx, p[1]), chanBlbTrnFdOutput, chanBlbTrnFdOutputClose, 0, chanBlbChnVlqEgr
      ,c[0], chanBlbTrnFdInputCtx(ctx, p[0]), chanBlbTrnFdInput, chanBlbTrnFdInputClose, (void *)65536, chanBlbChnVlqIgr, 0
      ,ctx, chanBlbTrnFdFinalClose
      ,0)) {
    perror("chanPipe");
    /* contexts are destroyed by chanBlb, even on failure */
    chanClose(c[1]);
    chanClose(c[0]);
    return (1);
  }
  chanOpen(c[0]);
  if (pthread_create(&t, 0, outT, c[0])) {
    perror("pthread_create");
    chanClose(c[0]);
    chanShut(c[1]);
    chanShut(c[0]);
    chanClose(c[1]);
    chanClose(c[0]);
    return (1);
  }
  while ((m = malloc(chanBlb_tSize(BUFSIZ)))
   && (i = read(0, m->b, BUFSIZ)) > 0) {
    void *t;

    m->l = i;
    if ((t = realloc(m, chanBlb_tSize(m->l))))
      m = t;
    if (chanOp(0, c[1], (void **)&m, chanOpPut) != chanOsPut) {
      perror("chanOpPut");
      chanShut(c[1]);
      chanShut(c[0]);
      chanClose(c[1]);
      chanClose(c[0]);
      return (1);
    }
  }
  free(m);
  chanShut(c[1]);
  chanClose(c[1]);
  pthread_join(t, 0);
  chanClose(c[0]);
  /* contexts are destroyed by chanBlb, even on success */
  return (0);
}
