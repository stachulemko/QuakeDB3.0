//
// Created by stas on 27.11.2026.
//

#ifndef QUAKEDB3_0_DBAPI_H
#define QUAKEDB3_0_DBAPI_H

#include "../../core/bufforing-stm/bufforing-stm/setUpCaches.h"

/*
 * Functions for the user — the same as the functions of sqlExecutor.h (sql_setSelect, sql_addWhere, ...),
 * without the query: they all work on CurrentSqlExecutor. The transaction (txn) is the caller's — each
 * client has its own (ClientInfo.txn in quakeListener.h); the caches are in dbEnv (setUpCaches.h).
 * The checks are the ones in sqlExecutor.h.
 *
 *   dbInit();
 *   dbAddTable(20, (int8_t[]){ID_INT32, ID_STRING}, (int8_t[]){0, 0},
 *              (char[2][MAX_COL_NAME_LEN]){{"id"}, {"name"}});
 *
 *   Transaction txn = TXN_NONE;
 *   CurrentSqlExecutor = dbCreateQuery(NULL);       // the server: the query of the operation (OperationInfo)
 *
 *   dbBegin(&txn);
 *   dbAddTuple(&txn, 20, (AllVar[]){all_var_from_int32(1), all_var_from_string("Alice")}, 2, (int8_t[]){0, 0}, 2);
 *   dbCommit(&txn);
 *
 *   dbSelect((int32_t[]){0, 1}, 2);                 // SELECT id, name
 *   dbFrom(&txn, 20);                               // FROM 20
 *   dbWhere(0, all_var_from_int32(1), SQL_EQ, 1);   // WHERE id = 1
 *   dbRun();                                        // rows in dbEnv.result
 *
 *   dbQueryFree();
 *   dbFree();
 */

/*
 * The query the db* functions below work on — the user does not give it. Every operation has its own
 * (OperationInfo in quakeListener.h, created by dbCreateQuery); before running an operation the server
 * sets CurrentSqlExecutor to its query — one operation at a time. It must be set before dbSelect /
 * dbFrom / ... — they do not create it. The client keeps only its transaction (ClientInfo.txn).
 * static like dbEnv: a non-static variable defined in a header is a multiple-definition link error
 * as soon as two .c files include it.
 */
static SqlExecutor *CurrentSqlExecutor = NULL;

/*
 * CurrentSqlExecutor ready for the next part of the query. One that already ran (dbRun) and does not wait
 * for another transaction is cleared first — its rows are freed and a new query starts.
 */
static inline SqlExecutor *dbQuery(void) {
    SqlExecutor *q = CurrentSqlExecutor;
    if (q->result != NULL && q->action != ACTION_WAIT) {
        sql_clearResult(q);                      // before memset — it needs q->select to know whose rows to free
        memset(q, 0, SQL_EXECUTOR_QUERY_SIZE);   // only the query part — fsmMapBtree, ..., sessionInfo stay
    }
    return q;
}

/*
 * A new query (the server: one for every operation, OperationInfo); the session part of SqlExecutor is
 * set here and kept by every later query of this SqlExecutor. s: the client that gets the rows
 * (NULL — rows stay in result). Returns NULL when out of memory.
 */
static inline SqlExecutor *dbCreateQuery(SessionInfo *s) {
    SqlExecutor *q = (SqlExecutor *)calloc(1, sizeof(SqlExecutor));
    if (q == NULL) return NULL;
    q->fsmMapBtree  = &dbEnv.fsmMapBtree;    // indexes of the tables
    q->btreeBuffors = &dbEnv.btreeBuffors;
    q->bqMgr        = &dbEnv.bq;             // vacuum queue — UPDATE counts the dead versions
    q->sessionInfo  = s;
    return q;
}

/* ---------------------------------- transaction ---------------------------------- */

static inline void dbBegin(Transaction *txn) {
    beginTransaction(&dbEnv.mvcc, txn);
    getAndIcrementXid(&dbEnv.mvcc, &dbEnv.xidRecycler, &dbEnv.xidMap);   // registers the xid, the next BEGIN gets the next one
}

// after COMMIT / ROLLBACK there is no transaction — SELECT reads a snapshot of the newest xid again
static inline void dbCommit(Transaction *txn) {
    commitTransaction(&dbEnv.mvcc, txn);
    *txn = TXN_NONE;
}

static inline void dbRollback(Transaction *txn) {
    abortTransaction(&dbEnv.mvcc, txn);
    *txn = TXN_NONE;
}

/* ---------------------------------- tables and rows ---------------------------------- */

// addTable + the table's vacuum queue; returns 0, -1 when the vacuum queue has no room for the table
static inline int8_t dbAddTable(int32_t tableId, int8_t types[MAX_COLUMNS], int8_t allowNull[MAX_COLUMNS],
                                char colNames[MAX_COLUMNS][MAX_COL_NAME_LEN]) {
    addTable(&dbEnv.fsmMapAll, &dbEnv.buffors, &dbEnv.fsmCache, &dbEnv.mvcc, tableId, types, allowNull, colNames);
    return bq_mgr_add_table(&dbEnv.bq, tableId) == 0 ? 0 : -1;
}

static inline void dbAddTuple(Transaction *txn, int32_t tableId, AllVar *val, int32_t dataCount,
                              int8_t *bit_map, int32_t bit_map_count) {
    sql_addTuple(dbQuery(), tableId, val, &dbEnv.buffors, &dbEnv.fsmCache, &dbEnv.fsmMapAll,
                 txn, dataCount, bit_map, bit_map_count);
}

/* ---------------------------------- query ---------------------------------- */

static inline void dbSelect(int32_t columns[], int32_t count) {
    sql_setSelect(dbQuery(), columns, count);
}

static inline void dbWhere(int32_t column, AllVar value, int8_t op, int16_t method) {
    sql_addWhere(dbQuery(), column, value, op, method);
}

static inline void dbUpdate(int32_t columns[], AllVar values[], int32_t count) {
    sql_setUpdate(dbQuery(), columns, values, count);
}

// FROM tableId — the blocks the table has now (a table that does not exist has none); the query runs in txn
static inline void dbFrom(Transaction *txn, int32_t tableId) {
    BlockCounterEntry *table = fsm_cache_get(&dbEnv.fsmCache, tableId);
    sql_setFrom(dbQuery(), tableId, table != NULL ? table->maxBlock : 0, txn);
}

// runs CurrentSqlExecutor (mainLoop_execute -> sql_fullScan); the rows go to dbEnv.result
static inline Action dbRun(void) {
    SqlExecutor *q = CurrentSqlExecutor;
    if (q == NULL) {   // the server did not set it — like a query without FROM, it has no transaction
        LOG_ERROR("dbRun: no query, set CurrentSqlExecutor first\n");
        return ACTION_ERROR_NO_TRANSACTION;
    }
    sql_clearResult(q);              // rows of an earlier run of this query
    q->result = &dbEnv.result;       // also marks the query as run — the next dbSelect / dbFrom / ... start a new one
    return mainLoop_execute(&dbEnv.mainLoop, q, q->result);
}

// frees CurrentSqlExecutor with its rows and sets it to NULL — set it again before the next dbSelect / dbFrom / ...
// (the server: when the operation's query finished — not while it waits (ACTION_WAIT): mainLoop_tick resumes it)
static inline void dbQueryFree(void) {
    if (CurrentSqlExecutor == NULL) return;
    removeFromTabOfBlockedTransaction(CurrentSqlExecutor, &dbEnv.mainLoop.blocked);   // mainLoop_tick must not resume freed memory
    sql_clearResult(CurrentSqlExecutor);   // its rows — dbEnv.result itself stays
    free(CurrentSqlExecutor);
    CurrentSqlExecutor = NULL;
}

#endif //QUAKEDB3_0_DBAPI_H
