//
// Created by stas on 18.05.2026.
//

#ifndef QUAKEDB3_0_SETUPCACHES_H
#define QUAKEDB3_0_SETUPCACHES_H

#include <stdio.h>
#include <string.h>
#include "mainLoop.h"

/*
 * DbEnv — every cache / structure the database needs, in one place.
 *   dbEnvInit     — sets all of them up (empty, no tables)
 *   dbEnvAddTable — registers a data table in fsmCache, fsmMapAll and the vacuum queue
 *   dbEnvFree     — frees everything (flushes the xid recycler map to disk)
 *
 * mainLoop points to the structures inside DbEnv, so DbEnv must not be copied or moved after dbEnvInit.
 */
typedef struct {
    // ------------- data blocks -------------
    Buffors   buffors;
    FSMCache  fsmCache;
    FSMMapAll fsmMapAll;

    // ------------- transactions -------------
    MVCC       mvcc;
    MVCCBuffor mvccBuffor;
    char       mvccFilePath[512];   // statuses of old transactions (mvcc->filepath points here)

    struct xid32Recycler xidRecycler;
    FlatMapBuffered      xidMap;    // xid -> recycler counter

    // ------------- b-tree indexes -------------
    FSMMapBtree  fsmMapBtree;
    BtreeBuffors btreeBuffors;

    // ------------- vacuum -------------
    BqManager bq;

    // ------------- main loop (blocked operations) -------------
    MainLoop mainLoop;

    // ------------- rows of a query -------------
    // one for every query (dbRun): the main loop runs one query at a time and with a client
    // sql_fullScan leaves it empty after every run (rows sent at the end and when the query waits)
    ResultTuple result;
} DbEnv;

// returns 0 on success, -1 when something could not be set up
static inline int8_t dbEnvInit(DbEnv *env) {
    memset(env, 0, sizeof(DbEnv));

    //===================================
    initializeBuffors(&env->buffors, dataBufforSize);
    fsm_cache_init(&env->fsmCache);
    init_FSMMapAll(&env->fsmMapAll);
    //===================================
    snprintf(env->mvccFilePath, sizeof(env->mvccFilePath), "%s/mvccStatus.bin", pathToIndexOfRecycledTransactionFile);
    mvcc_init_with_file(&env->mvcc, env->mvccFilePath);
    mvcc_buffor_init(&env->mvccBuffor);

    char xidMapPath[512];
    snprintf(xidMapPath, sizeof(xidMapPath), "%s/xidRecycler.bin", pathToIndexOfRecycledTransactionFile);
    if (flatmap_init(&env->xidMap, xidMapPoolSize, xidMapPages, xidMapPath) != 0) {
        LOG_ERROR("dbEnvInit: cannot open xid recycler map %s", xidMapPath);
        return -1;
    }
    //===================================
    fsm_btree_init(&env->fsmMapBtree);
    initBtreeBuffors(&env->btreeBuffors, btreeBufforSize);
    //===================================
    bq_mgr_init(&env->bq, bqDefaultBuckets, 0);
    //===================================
    mainLoop_init(&env->mainLoop, &env->buffors, &env->fsmCache, &env->fsmMapAll,
                  &env->mvcc, &env->mvccBuffor);

    if (env->buffors.count == 0 || env->btreeBuffors.count == 0) {
        LOG_ERROR("dbEnvInit: cannot allocate buffors");
        return -1;
    }
    return 0;
}

// returns 0 on success, -1 when the vacuum queue has no room for the table
static inline int8_t dbEnvAddTable(DbEnv *env, int32_t tableId) {
    fsm_cache_set(&env->fsmCache, tableId);
    addTableToFSMMapAll(&env->fsmMapAll, tableId);
    return bq_mgr_add_table(&env->bq, tableId) == 0 ? 0 : -1;
}

static inline void dbEnvFree(DbEnv *env) {
    freeBuffor(&env->buffors);
    fsm_cache_free(&env->fsmCache);
    free_FSMMapAll(&env->fsmMapAll);

    flatmap_free(&env->xidMap);

    fsm_btree_free(&env->fsmMapBtree);
    free(env->btreeBuffors.buffors);

    bq_mgr_free(&env->bq);
}


/*
 * Global environment — dbInit / dbFree below and the functions in dbApi.h (dbBegin, dbSelect, dbAddTuple, ...)
 * take every cache from here, so they need no cache parameters. The transaction is the client's
 * (ClientInfo in quakeListener.h) and is passed to them; the query is the operation's (OperationInfo),
 * set in CurrentSqlExecutor (dbApi.h).
 */
static DbEnv dbEnv;

static inline int8_t dbInit(void) {
    return dbEnvInit(&dbEnv);
}

static inline void dbFree(void) {
    dbEnvFree(&dbEnv);
}



#endif //QUAKEDB3_0_SETUPCACHES_H