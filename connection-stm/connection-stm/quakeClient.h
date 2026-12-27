//
// Created by stas on 01.12.2026.
//

#ifndef QUAKEDB3_0_QUAKECLIENT_H
#define QUAKEDB3_0_QUAKECLIENT_H

/*
 * What a line typed in the quakeClient terminal can call: the functions of dbApi.h with the same names,
 * without the transaction — the server keeps it for the connection (ClientInfo.txn).
 * libtcc compiles every line against this header (quakeClient.c), so an unknown function or a wrong
 * argument type is a compile error and nothing is sent. The functions only fill the message
 * (quakeProtocol.h): dbSelect / dbFrom / dbWhere / dbUpdate build a query and dbRun sends it;
 * dbBegin, dbCommit, dbRollback and dbAddTuple are sent at once.
 *
 *   quake> dbBegin();
 *   quake> dbAddTuple(20, (AllVar[]){all_var_from_int32(1), all_var_from_string("Alice")}, 2, (int8_t[]){0, 0}, 2);
 *   quake> dbSelect((int32_t[]){0, 1}, 2); dbFrom(20); dbWhere(0, all_var_from_int32(1), SQL_EQ, 1); dbRun();
 *   quake> dbCommit();
 *
 * A query can span lines — it is sent by dbRun. A wrong call (e.g. count > MAX_COLUMNS) prints why;
 * a wrong part of a query makes dbRun drop the whole query.
 */

#include <stdint.h>
#include "../../core/memory-mgmt/memory-mgmt/all_var.h"   // AllVar, all_var_from_int32 / _int64 / _string
#include "../../core/memory-mgmt/memory-mgmt/log.h"   // LOG
#include "cryptography/hash.h"
/* WHERE operators — the same values as in sqlExecutor.h */
#ifndef SQL_EQ
#define SQL_EQ  0
#define SQL_NEQ 1
#define SQL_LT  2
#define SQL_GT  3
#define SQL_LE  4
#define SQL_GE  5
#endif

void dbBegin(void);
void dbCommit(void);
void dbRollback(void);

// bit_map: one int8_t per column (bit_map_count of them), as in dbAddTuple of dbApi.h
void dbAddTuple(int32_t tableId, AllVar *val, int32_t dataCount, int8_t *bit_map, int32_t bit_map_count);

void dbSelect(int32_t columns[], int32_t count);
void dbWhere(int32_t column, AllVar value, int8_t op, int16_t method);
void dbUpdate(int32_t columns[], AllVar values[], int32_t count);
void dbFrom(int32_t tableId);

// sends the query; 0, -1 when it is not sent (no FROM, no SELECT / UPDATE, or a wrong part)
int8_t dbRun(void);

void logIn(char *login, char *password);   // sends the login data to the server; 0, -1 when it is not sent

#endif //QUAKEDB3_0_QUAKECLIENT_H
