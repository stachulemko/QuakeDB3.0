//
// Created by stas on 01.12.2026.
//

#ifndef QUAKEDB3_0_QUAKEPROTOCOL_H
#define QUAKEDB3_0_QUAKEPROTOCOL_H

#include <stdint.h>
#include "../../core/memory-mgmt/memory-mgmt/all_var.h"

/*
 * One message from the client to the server. The client fills it (quakeClient.c — the functions of
 * quakeClient.h, named like dbApi.h) and sends it whole; the server reads it into the same struct,
 * checks every count, column and value before using them, and calls dbApi.
 * Both sides compile this header and must be 64-bit (x86-64 / ARM64), so the struct has the same bytes.
 * No pointers inside — the server never takes an address from the network.
 */

typedef enum {
    QUAKE_OP_BEGIN = 1,   // dbBegin
    QUAKE_OP_COMMIT,      // dbCommit
    QUAKE_OP_ROLLBACK,    // dbRollback
    QUAKE_OP_ADD_TUPLE,   // dbAddTuple
    QUAKE_OP_QUERY        // dbSelect / dbUpdate + dbFrom + dbWhere, sent by dbRun
} QuakeOp;

/* WHERE column op value — the fields of SqlCondition (sqlExecutor.h), which the client does not include */
typedef struct {
    int32_t column;
    AllVar  value;
    int8_t  op;       // SQL_EQ ... SQL_GE
    int16_t method;   // strings: 0 — length first, then lexicographic; other — lexicographic
} QuakeCondition;

typedef struct {
    int8_t  type;      // QuakeOp
    int32_t tableId;   // FROM, or the table of dbAddTuple
    union {
        struct {                                   // QUAKE_OP_QUERY
            int32_t        selCount;               // SELECT; 0: none
            int32_t        selColumns[MAX_COLUMNS];
            int32_t        condCount;              // WHERE
            QuakeCondition conditions[MAX_COLUMNS];
            int32_t        updCount;               // UPDATE; 0: none
            int32_t        updColumns[MAX_COLUMNS];
            AllVar         updValues[MAX_COLUMNS];
        } query;
        struct {                                   // QUAKE_OP_ADD_TUPLE
            int32_t count;                         // values in the row
            AllVar  values[MAX_COLUMNS];
            int32_t bitMapCount;
            int8_t  bitMap[MAX_COLUMNS];           // bit_map of dbAddTuple
        } tuple;

    };
} QueryMsg;


typedef struct{
    char *login;
    char *password;
}logInData;

#endif //QUAKEDB3_0_QUAKEPROTOCOL_H
