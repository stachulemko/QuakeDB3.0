//
// Created by stas on 01.12.2026.
//

/*
 * quakeClient — the terminal of QuakeDB. Every typed line is C calling the functions of quakeClient.h
 * (the names of dbApi.h). libtcc compiles the line in memory: an unknown function or a wrong argument
 * type is a compile error and nothing is sent. A line that compiles runs here, on the user's computer —
 * its calls only fill QueryMsg (quakeProtocol.h), and only that goes to the server, which checks it
 * itself: it cannot know that a message came from a compiled line.
 *
 * Needs libtcc: sudo apt install libtcc-dev tcc (the CMake target quakeClient is built only when found).
 * The lines include quakeClient.h at run time from QUAKE_CLIENT_DIR (set by CMake).
 */

#include <stdio.h>
#include <string.h>
#include <libtcc.h>
#include "quakeClient.h"
#include "quakeProtocol.h"

#ifndef QUAKE_CLIENT_DIR
#define QUAKE_CLIENT_DIR "connection-stm/connection-stm"
#endif

#define QUAKE_LINE_MAX 4096

static QueryMsg msg;          // the query built by dbSelect / dbFrom / dbWhere / dbUpdate, sent by dbRun
static int8_t   msgHasFrom;   // dbFrom was called — tableId 0 is a valid table, so tableId cannot tell
static int8_t   msgBroken;    // a part of the query was wrong — dbRun drops the whole query

/* ---------------------------------- sending ---------------------------------- */
-
static void printValue(const AllVar *v) {
    switch (v->type) {
        case ID_INT32:  printf("%d", v->val.i32);                break;
        case ID_INT64:  printf("%lld", (long long)v->val.i64);   break;
        case ID_STRING: printf("'%s'", v->val.str);              break;
        default:        printf("?");                             break;
    }
}

// there is no server connection yet — prints what would be sent (later: the whole struct in one send)
static void quakeSend(const QueryMsg *m) {
    static const char *opNames[] = {"=", "!=", "<", ">", "<=", ">="};
    printf("  -> ");
    switch (m->type) {
        case QUAKE_OP_BEGIN:    printf("BEGIN");    break;
        case QUAKE_OP_COMMIT:   printf("COMMIT");   break;
        case QUAKE_OP_ROLLBACK: printf("ROLLBACK"); break;
        case QUAKE_OP_ADD_TUPLE:
            printf("ADD_TUPLE table %d:", m->tableId);
            for (int i = 0; i < m->tuple.count; i++) {
                printf(" ");
                printValue(&m->tuple.values[i]);
            }
            break;
        case QUAKE_OP_QUERY:
            printf("QUERY FROM %d", m->tableId);
            if (m->query.selCount > 0) {
                printf(" SELECT");
                for (int i = 0; i < m->query.selCount; i++) printf(" %d", m->query.selColumns[i]);
            }
            for (int i = 0; i < m->query.updCount; i++) {
                printf(i == 0 ? " UPDATE [%d]=" : ", [%d]=", m->query.updColumns[i]);
                printValue(&m->query.updValues[i]);
            }
            for (int i = 0; i < m->query.condCount; i++) {
                const QuakeCondition *c = &m->query.conditions[i];
                printf(i == 0 ? " WHERE [%d] %s " : " AND [%d] %s ", c->column,
                       c->op >= SQL_EQ && c->op <= SQL_GE ? opNames[c->op] : "?");
                printValue(&c->value);
            }
            break;
        default: printf("?"); break;
    }
    printf("   (%zu bytes, no server yet)\n", sizeof *m);
}

static void sendOnly(int8_t type) {
    QueryMsg m;
    memset(&m, 0, sizeof m);
    m.type = type;
    quakeSend(&m);
}

// a wrong part of the query — printed now, the query is dropped by dbRun
static void queryError(const char *function, const char *why) {
    printf("  %s: %s\n", function, why);
    msgBroken = 1;
}

/* ---------------------------------- the functions of quakeClient.h ---------------------------------- */

void dbBegin(void)    { sendOnly(QUAKE_OP_BEGIN); }
void dbCommit(void)   { sendOnly(QUAKE_OP_COMMIT); }
void dbRollback(void) { sendOnly(QUAKE_OP_ROLLBACK); }

void dbAddTuple(int32_t tableId, AllVar *val, int32_t dataCount, int8_t *bit_map, int32_t bit_map_count) {
    if (val == NULL || dataCount < 1 || dataCount > MAX_COLUMNS) {
        printf("  dbAddTuple: dataCount must be 1..%d values, not sent\n", MAX_COLUMNS);
        return;
    }
    if (bit_map_count < 0 || bit_map_count > MAX_COLUMNS || (bit_map_count > 0 && bit_map == NULL)) {
        printf("  dbAddTuple: bit_map_count must be 0..%d, not sent\n", MAX_COLUMNS);
        return;
    }
    QueryMsg m;
    memset(&m, 0, sizeof m);
    m.type = QUAKE_OP_ADD_TUPLE;
    m.tableId = tableId;
    m.tuple.count = dataCount;
    memcpy(m.tuple.values, val, (size_t)dataCount * sizeof(AllVar));
    m.tuple.bitMapCount = bit_map_count;
    if (bit_map_count > 0) memcpy(m.tuple.bitMap, bit_map, (size_t)bit_map_count);
    quakeSend(&m);
}

void dbSelect(int32_t columns[], int32_t count) {
    if (columns == NULL || count < 1 || count > MAX_COLUMNS) {
        queryError("dbSelect", "count must be 1..MAX_COLUMNS");
        return;
    }
    msg.query.selCount = count;
    memcpy(msg.query.selColumns, columns, (size_t)count * sizeof(int32_t));
}

void dbWhere(int32_t column, AllVar value, int8_t op, int16_t method) {
    if (msg.query.condCount == MAX_COLUMNS) {
        queryError("dbWhere", "more than MAX_COLUMNS conditions");
        return;
    }
    QuakeCondition *c = &msg.query.conditions[msg.query.condCount++];
    c->column = column;
    c->value  = value;
    c->op     = op;
    c->method = method;
}

void dbUpdate(int32_t columns[], AllVar values[], int32_t count) {
    if (columns == NULL || values == NULL || count < 1 || count > MAX_COLUMNS) {
        queryError("dbUpdate", "count must be 1..MAX_COLUMNS");
        return;
    }
    msg.query.updCount = count;
    memcpy(msg.query.updColumns, columns, (size_t)count * sizeof(int32_t));
    memcpy(msg.query.updValues, values, (size_t)count * sizeof(AllVar));
}

void dbFrom(int32_t tableId) {
    msg.tableId = tableId;
    msgHasFrom = 1;
}

int8_t dbRun(void) {
    int8_t ok = 0;
    if (msgBroken)                                                printf("  dbRun: a part of the query was wrong, not sent\n");
    else if (!msgHasFrom)                                         printf("  dbRun: no dbFrom, not sent\n");
    else if (msg.query.selCount == 0 && msg.query.updCount == 0)  printf("  dbRun: no dbSelect / dbUpdate, not sent\n");
    else ok = 1;

    if (ok) {
        msg.type = QUAKE_OP_QUERY;
        quakeSend(&msg);
    }
    memset(&msg, 0, sizeof msg);   // the next query starts empty — also after a wrong one
    msgHasFrom = 0;
    msgBroken = 0;
    return ok ? 0 : -1;
}

/* ---------------------------------- the terminal ---------------------------------- */

// the only functions a line can call — the ones declared in quakeClient.h
static const struct { const char *name; const void *address; } lineFunctions[] = {
    {"dbBegin", dbBegin},       {"dbCommit", dbCommit},   {"dbRollback", dbRollback},
    {"dbAddTuple", dbAddTuple}, {"dbSelect", dbSelect},   {"dbWhere", dbWhere},
    {"dbUpdate", dbUpdate},     {"dbFrom", dbFrom},       {"dbRun", dbRun},
    {"all_var_from_int32", all_var_from_int32},
    {"all_var_from_int64", all_var_from_int64},
    {"all_var_from_string", all_var_from_string},
};

static void printCompileError(void *opaque, const char *text) {
    (void)opaque;
    printf("  %s\n", text);
}

typedef void (*QuakeLine)(void);

/*
 * The check of a typed line: libtcc compiles it as the body of a function, against quakeClient.h.
 * The line does not pass when:
 *   - its syntax is wrong (a missing ';' or ')', a typo)
 *   - it calls a function quakeClient.h does not declare (-Werror: an implicit declaration is an error)
 *   - an argument has a wrong type, or there are too many / too few (e.g. dbFrom("users"))
 *   - it calls a function outside lineFunctions (tcc_relocate: undefined symbol)
 * The compiler prints why (printCompileError). Returns the compiled line, NULL when it did not pass —
 * then it does not run and nothing is sent. *state: tcc_delete it after the line ran.
 * Values (e.g. count > MAX_COLUMNS) the compiler cannot see — the db* functions above check them.
 */



void sendlogInData(logInData &data){
    /* Send the login data to the server */
}


static QuakeLine checkLine(const char *line, TCCState **state) {
    char source[QUAKE_LINE_MAX + 128];
    snprintf(source, sizeof source,
             "#include \"quakeClient.h\"\nvoid quakeLine(void) {\n#line 1 \"query\"\n%s\n}\n", line);

    TCCState *s = tcc_new();
    *state = s;
    if (s == NULL) {
        printf("  libtcc: out of memory\n");
        return NULL;
    }
#ifdef QUAKE_TCC_LIB_PATH
    tcc_set_lib_path(s, QUAKE_TCC_LIB_PATH);   // tcc not installed in the system: its libtcc1.a and include/
#endif
    tcc_set_error_func(s, NULL, printCompileError);
    tcc_set_options(s, "-Wall -Werror");       // a warning (e.g. a pointer passed as int32_t) stops the line too
    tcc_add_include_path(s, QUAKE_CLIENT_DIR);
    tcc_set_output_type(s, TCC_OUTPUT_MEMORY);

    if (tcc_compile_string(s, source) != 0) return NULL;        // syntax, function names, argument types
    for (size_t i = 0; i < sizeof lineFunctions / sizeof lineFunctions[0]; i++) {
        tcc_add_symbol(s, lineFunctions[i].name, lineFunctions[i].address);
    }
    if (tcc_relocate(s, TCC_RELOCATE_AUTO) != 0) return NULL;   // a function outside lineFunctions
    return (QuakeLine)tcc_get_symbol(s, "quakeLine");
}

void logIn(char *login, char *password){
    if(login == NULL || password == NULL){
        LOG_ERROR("logIn: login and password cannot be NULL\n");
        return;
    }
    logInData data;
    data.login = login;
    data.password = password;
}

/*
int main(void) {
    char line[QUAKE_LINE_MAX];
    printf("quakeClient — type C calls of quakeClient.h (dbSelect, dbFrom, ...), Ctrl+D ends\n");
    while (printf("quake> "), fflush(stdout), fgets(line, sizeof line, stdin) != NULL) {
        if (strchr(line, '\n') == NULL && !feof(stdin)) {   // longer than the buffer — drop all of it
            int ch;
            while ((ch = getchar()) != '\n' && ch != EOF) {}
            printf("  line longer than %d characters, not run\n", QUAKE_LINE_MAX - 1);
            continue;
        }
        if (line[strspn(line, " \t\r\n")] == '\0') continue;   // empty line

        TCCState *s;
        QuakeLine quakeLine = checkLine(line, &s);
        if (quakeLine != NULL) quakeLine();   // only a line that passed checkLine runs
        if (s != NULL) tcc_delete(s);
    }
    printf("\n");
    return 0;
}
    */

