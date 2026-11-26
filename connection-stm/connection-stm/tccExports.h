#ifndef QUAKEDB3_0_TCCEXPORTS_H
#define QUAKEDB3_0_TCCEXPORTS_H

#include <libtcc.h>
#include <stdlib.h>
#include <string.h>
#include "session.h"

/*
 * Query code compiled at runtime by libtcc.
 *
 * The generated source defines   int8_t query(SessionInfo *s)   and can call only the functions in
 * QDB_EXPORTS. naglowek is put in front of it: declarations only — the implementations stay in the
 * server (tcc_add_symbol), so the generated code works on the same dbEnv. Including the engine headers
 * there would compile a second copy of them, with its own globals.
 *
 * Adding a function = one line in QDB_EXPORTS (the types it uses must be declared in naglowek).
 */

#define QDB_EXPORTS(X) \
    X(int8_t, sessionBegin,  (SessionInfo *s)) \
    X(int8_t, sessionCommit, (SessionInfo *s))

#define QDB_PROTOTYPE(ret, name, args) #ret " " #name #args ";\n"

static const char naglowek[] =
    "typedef signed char int8_t;\n"
    "typedef struct SessionInfo SessionInfo;\n"   // opaque — the generated code only passes the pointer on
    QDB_EXPORTS(QDB_PROTOTYPE);

#define TCC_QUERY_ENTRY "query"

typedef int8_t (*TccQueryFn)(SessionInfo *s);

/* a compiled query — fn is valid as long as state, tccQueryFree frees both */
typedef struct {
    TCCState  *state;
    TccQueryFn fn;
} TccQuery;

static inline void tccLogError(void *opaque, const char *msg) {
    (void)opaque;
    LOG_ERROR("tcc: %s\n", msg);
}

#define QDB_ADD_SYMBOL(ret, name, args) tcc_add_symbol(st, #name, (const void *)name);

static inline void tccRegisterExports(TCCState *st) {
    QDB_EXPORTS(QDB_ADD_SYMBOL)
    // with -nostdlib nothing comes from libc, but tcc itself calls these for struct copies and = {0}
    tcc_add_symbol(st, "memset",  (const void *)memset);
    tcc_add_symbol(st, "memmove", (const void *)memmove);
    tcc_add_symbol(st, "memcpy",  (const void *)memcpy);
}

/*
 * Compiles naglowek + src and looks up query(). They are compiled as one string: declarations from
 * a separate tcc_compile_string are not visible. Returns 0, -1 on a compile / link error (logged).
 * libtcc keeps global state while compiling — call it from one thread at a time.
 */
static inline int8_t tccQueryCompile(TccQuery *q, const char *src) {
    static const char lineReset[] = "#line 1\n";   // errors report the line in src, not in naglowek
    q->state = NULL;
    q->fn = NULL;

    size_t len = sizeof(naglowek) - 1 + sizeof(lineReset) - 1 + strlen(src) + 1;
    char *buf = (char *)malloc(len);
    if (buf == NULL) {
        LOG_ERROR("tccQueryCompile: out of memory\n");
        return -1;
    }
    snprintf(buf, len, "%s%s%s", naglowek, lineReset, src);

    TCCState *st = tcc_new();
    if (st == NULL) {
        LOG_ERROR("tccQueryCompile: tcc_new failed\n");
        free(buf);
        return -1;
    }
    tcc_set_error_func(st, NULL, tccLogError);
    tcc_set_options(st, "-nostdlib");   // no libc / libtcc1.a (libtcc-dev does not ship it): only QDB_EXPORTS
    tcc_set_output_type(st, TCC_OUTPUT_MEMORY);
    tccRegisterExports(st);

    int ok = tcc_compile_string(st, buf) == 0 && tcc_relocate(st, TCC_RELOCATE_AUTO) >= 0;
    free(buf);
    TccQueryFn fn = ok ? (TccQueryFn)tcc_get_symbol(st, TCC_QUERY_ENTRY) : NULL;
    if (fn == NULL) {
        if (ok) LOG_ERROR("tccQueryCompile: the generated code has no " TCC_QUERY_ENTRY "()\n");
        tcc_delete(st);
        return -1;
    }
    q->state = st;
    q->fn = fn;
    return 0;
}

static inline void tccQueryFree(TccQuery *q) {
    if (q->state != NULL) tcc_delete(q->state);
    q->state = NULL;
    q->fn = NULL;
}

#endif //QUAKEDB3_0_TCCEXPORTS_H