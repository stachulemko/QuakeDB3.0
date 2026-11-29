#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>
#include <stdlib.h>
#include <string.h>

#include "../bufforing-stm/mainLoop.h"

/*
 * Sending rows to the client: SqlExecutor.sessionInfo + sql_sendRows (sqlExecutor.h).
 *   - sessionInfo == NULL or no sql_sendRows: ignored — at most RESULT_SPACE rows stay in result, like before
 *   - with a client: every full result and the last batch are sent and result is empty after the scan,
 *     so a query is not limited to RESULT_SPACE rows; rows of an UPDATE are not sent
 * Table: (id INT, a INT, b INT), rows id = 1..count, a = id % 2, b = 0.
 */

#define SES_TABLE 9
#define COL_ID    0
#define COL_A     1
#define COL_B     2

#define MAX_BATCHES 64
#define MAX_ROWS    512

/*
 * The real SessionInfo is in connection-stm/connection-stm/quakeListener.h. The executor never looks
 * inside it — it only hands the pointer to sql_sendRows — so the test completes the type with what it records.
 */
struct SessionInfo {
    int32_t calls;                     /* how many times rows were sent */
    int32_t batchSizes[MAX_BATCHES];   /* rows in each call */
    int32_t ids[MAX_ROWS];             /* id of every sent row, in order */
    int32_t rowsSent;
};

static SessionInfo *lastSession = NULL;   /* session the last sql_sendRows call got */

static void record_rows(SessionInfo *s, ResultTuple *rows) {
    lastSession = s;
    if (s->calls < MAX_BATCHES) s->batchSizes[s->calls] = rows->tuple_count;
    s->calls++;
    for (int j = 0; j < rows->tuple_count; j++) {
        if (s->rowsSent < MAX_ROWS) s->ids[s->rowsSent] = rows->tuples[j]->dnb.data[0].val.i32;
        s->rowsSent++;
    }
}

/* =========================================================================
 * Infrastructure
 * ========================================================================= */

typedef struct {
    Buffors     buffors;
    FSMCache   *c;
    FSMMapAll   fsmMapAll;
    MVCC        mvcc;
    MVCCBuffor  mvccBuffor;
    MainLoop    ml;
} TestEnv;

/* one query: it must live until it stops waiting, like a client connection */
typedef struct {
    SqlExecutor se;
    ResultTuple result;
} Query;

static void env_setup(TestEnv *env) {
    memset(env, 0, sizeof(TestEnv));
    initializeBuffors(&env->buffors, 30);
    FSMCacheCreateC(&env->c);
    fsm_cache_set(env->c, SES_TABLE);
    init_FSMMapAll(&env->fsmMapAll);
    addTableToFSMMapAll(&env->fsmMapAll, SES_TABLE);
    mvcc_init(&env->mvcc);
    mvcc_buffor_init(&env->mvccBuffor);
    mainLoop_init(&env->ml, &env->buffors, env->c, &env->fsmMapAll, &env->mvcc, &env->mvccBuffor);
    sql_sendRows = record_rows;
    lastSession  = NULL;
}

static void env_teardown(TestEnv *env) {
    for (int i = 0; i < env->buffors.count; i++) {
        DataBuffor *b = &env->buffors.buffors[i];
        if (b->isUsed && b->universalBlock) {
            free(b->universalBlock->block);
            free(b->universalBlock->header);
            free(b->universalBlock);
        }
    }
    free(env->buffors.buffors);
    fsm_cache_free(env->c);
    free(env->c);
    free_FSMMapAll(&env->fsmMapAll);
    sql_sendRows = NULL;
}

static void env_begin(TestEnv *env, Transaction *txn) {
    beginTransaction(&env->mvcc, txn);
    incrementTxnCounter(&env->mvcc);
}

static int32_t env_endblock(TestEnv *env) {
    BlockCounterEntry *e = fsm_cache_get(env->c, SES_TABLE);
    return e ? e->maxBlock : 0;
}

/* rows id = 1..count, a = id % 2, b = 0, inserted and committed by one transaction */
static void env_load(TestEnv *env, int32_t count) {
    Transaction loader = {0};
    env_begin(env, &loader);
    for (int32_t id = 1; id <= count; id++) {
        AllVar vals[3] = {all_var_from_int32(id), all_var_from_int32(id % 2), all_var_from_int32(0)};
        int8_t bm[3]   = {0, 0, 0};
        addTupleToOtherFunction(&env->buffors, env->c, &env->fsmMapAll, SES_TABLE, vals, 3, bm, 3,
                                loader.xid, 0, 0, 0, 0, 0, -1, NULL, NULL, NULL);
    }
    commitTransaction(&env->mvcc, &loader);
}

/* SELECT id [WHERE whereCol = whereVal] (whereCol < 0: all rows), rows go to session (may be NULL) */
static Action env_selectIds(TestEnv *env, Query *q, Transaction *txn, int32_t whereCol, int32_t whereVal,
                            SessionInfo *session) {
    memset(q, 0, sizeof(Query));
    q->se.transaction = txn;
    q->se.tableId     = SES_TABLE;
    q->se.endBlock    = env_endblock(env);
    q->se.sessionInfo = session;
    if (whereCol >= 0) sql_addWhere(&q->se, whereCol, all_var_from_int32(whereVal), SQL_EQ, 1);
    int32_t cols[] = {COL_ID};
    sql_setSelect(&q->se, cols, 1);
    return mainLoop_execute(&env->ml, &q->se, &q->result);
}

/* UPDATE SET col = val WHERE whereCol op whereVal, rows go to session (may be NULL) */
static Action env_update(TestEnv *env, Query *q, Transaction *txn, int32_t whereCol, int8_t op,
                         int32_t whereVal, int32_t col, int32_t val, SessionInfo *session) {
    memset(q, 0, sizeof(Query));
    q->se.transaction = txn;
    q->se.tableId     = SES_TABLE;
    q->se.endBlock    = env_endblock(env);
    q->se.sessionInfo = session;
    sql_addWhere(&q->se, whereCol, all_var_from_int32(whereVal), op, 1);
    int32_t cols[] = {col};
    AllVar  vals[] = {all_var_from_int32(val)};
    sql_setUpdate(&q->se, cols, vals, 1);
    return mainLoop_execute(&env->ml, &q->se, &q->result);
}

static void free_rows(ResultTuple *r) {
    for (int i = 0; i < r->tuple_count; i++) free(r->tuples[i]);
    r->tuple_count = 0;
}

/* how many times the row with this id was sent */
static int32_t sent_times(SessionInfo *s, int32_t id) {
    int32_t n = 0;
    for (int i = 0; i < s->rowsSent && i < MAX_ROWS; i++) {
        if (s->ids[i] == id) n++;
    }
    return n;
}

/* every call sent 1..RESULT_SPACE rows */
static void assert_batches_in_range(SessionInfo *s) {
    for (int i = 0; i < s->calls && i < MAX_BATCHES; i++) {
        assert_true(s->batchSizes[i] > 0);
        assert_true(s->batchSizes[i] <= RESULT_SPACE);
    }
}

/* by a new transaction: every row 1..count has b == val, each sent exactly once */
static void assert_all_rows_have_b(TestEnv *env, int32_t count, int32_t val) {
    Transaction t = {0};
    Query q;
    SessionInfo s = {0};
    env_begin(env, &t);
    assert_int_equal(env_selectIds(env, &q, &t, COL_B, val, &s), ACTION_PROCEED);
    assert_int_equal(s.rowsSent, count);
    for (int32_t id = 1; id <= count; id++) assert_int_equal(sent_times(&s, id), 1);
    commitTransaction(&env->mvcc, &t);
}

/* =========================================================================
 * sessionInfo == NULL / no sql_sendRows — ignored, behaviour as before
 * ========================================================================= */

/* no session: the scan stops at RESULT_SPACE rows, sql_sendRows is never called */
static void test_noSession_keepsAtMostResultSpaceRows(void **state) {
    (void)state;
    TestEnv env;
    env_setup(&env);
    env_load(&env, 2 * RESULT_SPACE + 5);

    Transaction t = {0};
    Query q;
    env_begin(&env, &t);
    assert_int_equal(env_selectIds(&env, &q, &t, -1, 0, NULL), ACTION_PROCEED);
    assert_int_equal(q.result.tuple_count, RESULT_SPACE);
    for (int i = 0; i < q.result.tuple_count; i++)
        assert_int_equal(q.result.tuples[i]->dnb.data[0].val.i32, i + 1);
    assert_true(lastSession == NULL);
    free_rows(&q.result);
    commitTransaction(&env.mvcc, &t);

    env_teardown(&env);
}

/* a session but no sql_sendRows (server not set up): nothing to send with — like no session */
static void test_sessionWithoutSendRows_keepsAtMostResultSpaceRows(void **state) {
    (void)state;
    TestEnv env;
    env_setup(&env);
    env_load(&env, 2 * RESULT_SPACE + 5);
    sql_sendRows = NULL;

    Transaction t = {0};
    Query q;
    SessionInfo s = {0};
    env_begin(&env, &t);
    assert_int_equal(env_selectIds(&env, &q, &t, -1, 0, &s), ACTION_PROCEED);
    assert_int_equal(q.result.tuple_count, RESULT_SPACE);
    assert_int_equal(s.calls, 0);
    free_rows(&q.result);
    commitTransaction(&env.mvcc, &t);

    env_teardown(&env);
}

/* =========================================================================
 * SELECT with a session
 * ========================================================================= */

/* two full batches during the scan and the last 5 rows at the end; result is empty afterwards */
static void test_session_sendsAllRowsInBatches(void **state) {
    (void)state;
    TestEnv env;
    env_setup(&env);
    int32_t count = 2 * RESULT_SPACE + 5;
    env_load(&env, count);

    Transaction t = {0};
    Query q;
    SessionInfo s = {0};
    env_begin(&env, &t);
    assert_int_equal(env_selectIds(&env, &q, &t, -1, 0, &s), ACTION_PROCEED);

    assert_int_equal(s.calls, 3);
    assert_int_equal(s.batchSizes[0], RESULT_SPACE);
    assert_int_equal(s.batchSizes[1], RESULT_SPACE);
    assert_int_equal(s.batchSizes[2], 5);
    assert_int_equal(s.rowsSent, count);
    for (int32_t id = 1; id <= count; id++) assert_int_equal(s.ids[id - 1], id);   /* in order, each once */
    assert_int_equal(q.result.tuple_count, 0);
    assert_true(lastSession == &s);              /* sql_sendRows got the query's session */
    assert_true(q.se.sessionInfo == &s);
    commitTransaction(&env.mvcc, &t);

    env_teardown(&env);
}

/* exactly RESULT_SPACE rows: one batch, nothing left for the end */
static void test_session_exactlyResultSpaceRows_oneBatch(void **state) {
    (void)state;
    TestEnv env;
    env_setup(&env);
    env_load(&env, RESULT_SPACE);

    Transaction t = {0};
    Query q;
    SessionInfo s = {0};
    env_begin(&env, &t);
    assert_int_equal(env_selectIds(&env, &q, &t, -1, 0, &s), ACTION_PROCEED);

    assert_int_equal(s.calls, 1);
    assert_int_equal(s.batchSizes[0], RESULT_SPACE);
    assert_int_equal(s.rowsSent, RESULT_SPACE);
    assert_int_equal(q.result.tuple_count, 0);
    commitTransaction(&env.mvcc, &t);

    env_teardown(&env);
}

/* fewer rows than RESULT_SPACE: sent once, at the end of the scan */
static void test_session_fewRows_sentAtEnd(void **state) {
    (void)state;
    TestEnv env;
    env_setup(&env);
    env_load(&env, 3);

    Transaction t = {0};
    Query q;
    SessionInfo s = {0};
    env_begin(&env, &t);
    assert_int_equal(env_selectIds(&env, &q, &t, -1, 0, &s), ACTION_PROCEED);

    assert_int_equal(s.calls, 1);
    assert_int_equal(s.batchSizes[0], 3);
    for (int32_t id = 1; id <= 3; id++) assert_int_equal(sent_times(&s, id), 1);
    assert_int_equal(q.result.tuple_count, 0);
    commitTransaction(&env.mvcc, &t);

    env_teardown(&env);
}

/* nothing matches: sql_sendRows is not called */
static void test_session_noMatchingRows_sendsNothing(void **state) {
    (void)state;
    TestEnv env;
    env_setup(&env);
    env_load(&env, 5);

    Transaction t = {0};
    Query q;
    SessionInfo s = {0};
    env_begin(&env, &t);
    assert_int_equal(env_selectIds(&env, &q, &t, COL_A, 7, &s), ACTION_PROCEED);

    assert_int_equal(s.calls, 0);
    assert_true(lastSession == NULL);
    assert_int_equal(q.result.tuple_count, 0);
    commitTransaction(&env.mvcc, &t);

    env_teardown(&env);
}

/* the result fills up in different blocks: every matching row is sent exactly once, no other row */
static void test_session_whereAcrossBlocks_sendsEveryMatchOnce(void **state) {
    (void)state;
    TestEnv env;
    env_setup(&env);
    env_load(&env, 200);
    assert_true(env_endblock(&env) >= 2);        /* the rows really are in several blocks */

    Transaction t = {0};
    Query q;
    SessionInfo s = {0};
    env_begin(&env, &t);
    assert_int_equal(env_selectIds(&env, &q, &t, COL_A, 1, &s), ACTION_PROCEED);   /* odd ids */

    assert_int_equal(s.rowsSent, 100);
    assert_int_equal(s.calls, (100 + RESULT_SPACE - 1) / RESULT_SPACE);
    assert_batches_in_range(&s);
    for (int32_t id = 1; id <= 200; id++) assert_int_equal(sent_times(&s, id), id % 2);
    assert_int_equal(q.result.tuple_count, 0);
    commitTransaction(&env.mvcc, &t);

    env_teardown(&env);
}

/* SELECT without BEGIN (snapshot of the newest xid) is sent the same way */
static void test_session_selectWithoutTransaction_sendsAllRows(void **state) {
    (void)state;
    TestEnv env;
    env_setup(&env);
    int32_t count = 2 * RESULT_SPACE + 5;
    env_load(&env, count);

    Transaction other = {0};                     /* snapshot = xid of this one, newer than the loader */
    env_begin(&env, &other);
    commitTransaction(&env.mvcc, &other);

    Transaction none = {.xid = TXN_NONE_XID};
    Query q;
    SessionInfo s = {0};
    assert_int_equal(env_selectIds(&env, &q, &none, -1, 0, &s), ACTION_PROCEED);

    assert_int_equal(s.rowsSent, count);
    for (int32_t id = 1; id <= count; id++) assert_int_equal(sent_times(&s, id), 1);
    assert_batches_in_range(&s);
    assert_int_equal(q.result.tuple_count, 0);
    assert_true(q.se.transaction == &none);      /* the local snapshot is not left behind */

    env_teardown(&env);
}

/* =========================================================================
 * UPDATE with a session
 * ========================================================================= */

/* UPDATE is not stopped at RESULT_SPACE rows any more; its rows are not sent to the client */
static void test_session_update_updatesAllRows(void **state) {
    (void)state;
    TestEnv env;
    env_setup(&env);
    int32_t count = 2 * RESULT_SPACE + 5;
    env_load(&env, count);

    Transaction u = {0};
    Query q;
    SessionInfo s = {0};
    env_begin(&env, &u);
    /* UPDATE ... SET b = 200 WHERE id >= 1 — all rows */
    assert_int_equal(env_update(&env, &q, &u, COL_ID, SQL_GE, 1, COL_B, 200, &s), ACTION_PROCEED);
    assert_int_equal(s.calls, 0);
    assert_int_equal(q.result.tuple_count, 0);
    commitTransaction(&env.mvcc, &u);

    assert_all_rows_have_b(&env, count, 200);
    env_teardown(&env);
}

/* UPDATE that waits in the middle: the rows before the wait are flushed (result is empty while it waits), the resumed scan
 * goes past RESULT_SPACE rows and every row is updated exactly once */
static void test_session_updateWaitsAndResumes_updatesAllRows(void **state) {
    (void)state;
    TestEnv env;
    env_setup(&env);
    int32_t count = 2 * RESULT_SPACE + 5;
    env_load(&env, count);

    Transaction b = {0}, a = {0};
    Query qa, qb;
    SessionInfo s = {0};
    env_begin(&env, &b);
    env_begin(&env, &a);
    assert_int_equal(env_update(&env, &qa, &a, COL_ID, SQL_EQ, 13, COL_A, 100, NULL), ACTION_PROCEED);

    /* UPDATE ... SET b = 200 WHERE id >= 1 — waits for a at row 13 */
    assert_int_equal(env_update(&env, &qb, &b, COL_ID, SQL_GE, 1, COL_B, 200, &s), ACTION_WAIT);
    assert_int_equal(qb.se.posInBlock, 12);
    assert_int_equal(qb.result.tuple_count, 0);   /* rows 1..12 done — full batches and the rest flushed at the wait */

    abortTransaction(&env.mvcc, &a);
    assert_int_equal(mainLoop_tick(&env.ml), 0);
    assert_int_equal(qb.se.action, ACTION_PROCEED);
    assert_true(qb.se.sessionInfo == &s);        /* the session came back with the resumed query */
    assert_int_equal(qb.result.tuple_count, 0);
    assert_int_equal(s.calls, 0);
    commitTransaction(&env.mvcc, &b);

    assert_all_rows_have_b(&env, count, 200);
    env_teardown(&env);
}

/* =========================================================================
 * Main
 * ========================================================================= */

int main(void) {
    const struct CMUnitTest tests[] = {
        /* no session */
        cmocka_unit_test(test_noSession_keepsAtMostResultSpaceRows),
        cmocka_unit_test(test_sessionWithoutSendRows_keepsAtMostResultSpaceRows),
        /* SELECT */
        cmocka_unit_test(test_session_sendsAllRowsInBatches),
        cmocka_unit_test(test_session_exactlyResultSpaceRows_oneBatch),
        cmocka_unit_test(test_session_fewRows_sentAtEnd),
        cmocka_unit_test(test_session_noMatchingRows_sendsNothing),
        cmocka_unit_test(test_session_whereAcrossBlocks_sendsEveryMatchOnce),
        cmocka_unit_test(test_session_selectWithoutTransaction_sendsAllRows),
        /* UPDATE */
        cmocka_unit_test(test_session_update_updatesAllRows),
        cmocka_unit_test(test_session_updateWaitsAndResumes_updatesAllRows),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}