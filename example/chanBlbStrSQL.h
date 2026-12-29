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

#ifndef __CHANBLBSTRSQL_H__
#define __CHANBLBSTRSQL_H__

/*
 * A Store kept in a SQLite database: its items outlive the process.
 *
 * One Channel at a time has the database, by design, and another's chanCreate
 * fails while it does (locking_mode=EXCLUSIVE).  SQLite does not tell a process
 * that another changed the file, so there would be nothing to call wake.
 *
 * The path may be a URI where SQLite is compiled with SQLITE_USE_URI=1.  With
 * agreementChain's example/sqlite-vfs-ac linked in, one can name a database that
 * every host has a copy of.  It is still one Channel's at a time, on any of them.
 *
 * Where SQLite fails (a full disk, a lock lost) the Store shuts the Channel.  The
 * operation it was in still returns as done: a Get's value is then 0, its item
 * left in the database, and a Put's item was given to dequeue and is most likely
 * not there, but where the COMMIT failed that is not certain.
 */
chanSs_t
chanBlbStrSQLa(
  void *(*realloc)(void *, unsigned long)
 ,void (*free)(void *)
 ,void (*dequeue)(void *) 
 ,int (*wake)(void *, chanSs_t)
 ,void *wakeClosure
 ,chanSd_t *deallocation
 ,chanSi_t *implementation
 ,void **storeClosure
 ,va_list list
/*  void *(*allocBlb)(unsigned long) */
/*  const char *path */
/*  unsigned int journal_mode */
/*  unsigned int synchronous */
/*  unsigned int size */
);

#endif /* __CHANBLBSTRSQL_H__ */
