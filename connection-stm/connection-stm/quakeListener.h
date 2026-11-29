//
// Created by stas on 17.11.2026.
//

#ifndef QUAKEDB3_0_QUAKELISTENER_H
#define QUAKEDB3_0_QUAKELISTENER_H

#include "log.h"
#include "../../memory-mgmt/memory-mgmt/all_var.h"
#include "../../bufforing-stm/bufforing-stm/transaction.h"
#include "../../memory-mgmt/memory-mgmt/all_var.h"
#include "../../bufforing-stm/bufforing-stm/setUpCaches.h"
#include "session.h"   // SessionInfo, sessionBegin / sessionCommit


typedef struct {
    SqlExecutor *query;  // the client's query; NULL when it has none; query->action == ACTION_WAIT -> blocked
    Transaction txn;     // TXN_NONE until BEGIN (set in connectUser) — C has no default values in a struct
    uint32_t ipAdress;
    double start;        // kiedy zaczęła się transakcja
    double limit;
} ClientInfo;

typedef struct {
    AllVar *login;
    AllVar *password;
    AllVar *email;
    ClientInfo *currentLyConnectedUsers[numberOfConnectedClients]; // change for dict ?
    int32_t numberOfConnectedClientsC;
}accountInfo;

typedef struct OperationInfo {
    struct OperationInfo *next;   // a struct cannot use its typedef name inside itself
    struct OperationInfo *prev;
    ClientInfo *client;           // set by addOperationToQueue
}OperationInfo;

typedef struct {
    accountInfo *accounts[numberOfAccounts];
    int32_t numberOfAccountsC;
    OperationInfo *head;          // head / tail NULL: create the queue zeroed (calloc or = {0})
    OperationInfo *tail;
}operationQueue;


// adds the operation only for a connected client (ipAdress — where it came from), sets operation->client
// and resets the client's start time (nowTime(), ms)
// returns 0, -1 when no client with this ip is connected — the operation is not added
int8_t addOperationToQueue(operationQueue *queue, OperationInfo *operation, uint32_t ipAdress) {
    ClientInfo *client = NULL;
    for (int i = 0; i < numberOfAccounts && client == NULL; i++) {
        if (queue->accounts[i] == NULL) continue;
        for (int j = 0; j < numberOfConnectedClients; j++) {
            ClientInfo *c = queue->accounts[i]->currentLyConnectedUsers[j];
            if (c != NULL && c->ipAdress == ipAdress) {
                client = c;
                break;
            }
        }
    }
    if (client == NULL) {
        LOG_DEBUG("No session active with this ip\n");
        return -1;
    }
    operation->client = client;
    client->start = (double)nowTime();   // client is active — its time starts again

    operation->next = NULL;
    operation->prev = NULL;
    if (queue->head == NULL) {
        queue->head = operation;
        queue->tail = operation;
    } else {
        queue->tail->next = operation; // adding to the end of the queue
        operation->prev = queue->tail; // setting the previous pointer of the new operation to last tail
        queue->tail = operation; // making tail new operation
    }
    return 0;
}

OperationInfo* getOpearation(operationQueue *queue) {
    OperationInfo *operation = queue->head;
    if (operation == NULL) return NULL;
    queue->head = operation->next;                       // move head to next operation
    if (queue->head != NULL) queue->head->prev = NULL;   // removeClientOperations follows prev — it must not point to a taken one
    else queue->tail = NULL;
    operation->next = NULL;
    return operation;
}

// removes and frees every operation of client c from the queue, without running them
// (op->arg is not freed — free it here too if it is allocated per operation)
void removeClientOperations(operationQueue *queue, ClientInfo *c) {
    OperationInfo *op = queue->head;
    while (op != NULL) {
        OperationInfo *next = op->next;
        if (op->client == c) {
            if (op->prev != NULL) op->prev->next = op->next; else queue->head = op->next;
            if (op->next != NULL) op->next->prev = op->prev; else queue->tail = op->prev;
            free(op);
        }
        op = next;
    }
}

/*
 * Frees a client that left (timeout or disconnect). Before free(c):
 *   - its operations leave the queue, not run — the loop would use the freed c through op->client
 *   - its query leaves the blocked table — mainLoop_tick would resume it into freed memory
 *   - a running transaction is rolled back — otherwise it stays TXN_ACTIVE forever: its rows block
 *     other clients' UPDATEs and getOldestXid keeps it, so vacuum stops removing anything newer
 * Uses dbEnv (setUpCaches.h) — the server runs dbEnv.mainLoop.
 */
void freeClient(operationQueue *queue, ClientInfo *c) {
    removeClientOperations(queue, c);
    if (c->query != NULL) {
        removeFromTabOfBlockedTransaction(c->query, &dbEnv.mainLoop.blocked);
        // no rows to free: they are in dbEnv.result, shared by every query and empty after every run with a client
        free(c->query);
    }
    // only a running one — a transaction that already committed must stay committed
    if (c->txn.xid != TXN_NONE_XID &&
        mvcc_is_txn_active(&dbEnv.mvcc, &dbEnv.mvccBuffor, NULL, c->txn.xid) == 1) {
        abortTransaction(&dbEnv.mvcc, &c->txn);
    }
    free(c);
}

void createNewAccount(operationQueue *queue, AllVar login, AllVar password, AllVar email) {
    for (int i=0;i<numberOfAccounts;i++) {
        if (queue->accounts[i] == NULL) {
            accountInfo *newAccount = (accountInfo *)calloc(1, sizeof(accountInfo));   // currentLyConnectedUsers all NULL
            newAccount->login = (AllVar *)malloc(sizeof(AllVar));
            newAccount->password = (AllVar *)malloc(sizeof(AllVar));
            newAccount->email = (AllVar *)malloc(sizeof(AllVar));
            *(newAccount->login) = login;
            *(newAccount->password) = password;
            *(newAccount->email) = email;
            queue->accounts[i] = newAccount;
            queue->numberOfAccountsC++;
            LOG_DEBUG("New account created: %s", login);
            return;
        }
    }
    LOG_DEBUG("No space for new account");
}
void connectUser(operationQueue* queue,Allvar login ,Allvar password,AllVar *email, uint32_t ipAdress) {
    for (int i=0;i<numberOfConnectedClients;i++) {
        if (queue->accounts[i].login == login && queue->accounts[i].password == password) {
            ClientInfo *freeClientSpace = NULL;
            for (int j = 0; j < numberOfConnectedClients; j++) {
                if (queue->accounts[i].currentLyConnectedUsers[j] == NULL) {
                    freeClientSpace = (ClientInfo *)malloc(sizeof(ClientInfo));
                    continue;
                }
                if (queue->accounts[i].currentLyConnectedUsers[j]->ipAdress == ipAdress) {
                    LOG_DEBUG("User already connected");
                    return;
                }
            }
            if (freeClientSpace != NULL) {
                freeClientSpace->ipAdress = ipAdress;
                freeClientSpace->query = NULL;       // freeClient frees it — must not be garbage from malloc
                freeClientSpace->txn = TXN_NONE;     // no transaction until BEGIN
                queue->accounts[i].currentLyConnectedUsers[i] = freeClientSpace;
                LOG_DEBUG("User, %s, connected", queue->accounts[i].login);
                return;
            } else {
                LOG_DEBUG("No space for new connection");
                return;
            }
        }
    }
}

// mainLoop calls it every timeExceedSession seconds (mainLoop_dropClients = dropExpiredClients, mainLoop_clients = &queue):
// removes from currentLyConnectedUsers every connection without an operation for longer than its limit (ms)
void dropExpiredClients(void *clients) {
    operationQueue *queue = (operationQueue *)clients;
    double now = (double)nowTime();
    for (int i = 0; i < numberOfAccounts; i++) {
        accountInfo *account = queue->accounts[i];
        if (account == NULL) continue;
        for (int j = 0; j < numberOfConnectedClients; j++) {
            ClientInfo *c = account->currentLyConnectedUsers[j];
            if (c == NULL || now - c->start <= c->limit) continue;
            LOG_DEBUG("Connection dropped: no operation for %.0f ms\n", now - c->start);
            freeClient(queue, c);   // allocated by connectUser
            account->currentLyConnectedUsers[j] = NULL;
            account->numberOfConnectedClientsC--;
        }
    }
}




#endif //QUAKEDB3_0_QUAKELISTENER_H
