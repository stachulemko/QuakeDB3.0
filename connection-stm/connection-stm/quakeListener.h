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
    uint32_t ipAdress;
    uint16_t port;
} ClientInfoToOperation;

typedef struct {
    uint32_t ipAdress;
    uint16_t port;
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

typedef struct {
    Command fn;
    void   *arg;
    OperationInfo *next=NULL;
    OperationInfo *prev=NULL;
    ClientInfoToOperation* clientInfo;
}OperationInfo;

typedef struct {
    accountInfo *accounts[numberOfAccounts];
    int32_t numberOfAccountsC;
    OperationInfo *head=NULL;
    OperationInfo *tail=NULL;
}operationQueue;


// adds the operation only for a connected client (same ip and port) and resets its start time (nowTime(), ms)
// returns 0, -1 when no client with this ip and port is connected — the operation is not added
int8_t addOperationToQueue(operationQueue *queue, OperationInfo *operation) {
    ClientInfo *client = NULL;
    for (int i = 0; i < numberOfAccounts && client == NULL; i++) {
        if (queue->accounts[i] == NULL) continue;
        for (int j = 0; j < numberOfConnectedClients; j++) {
            ClientInfo *c = queue->accounts[i]->currentLyConnectedUsers[j];
            if (c != NULL && c->ipAdress == operation->clientInfo->ipAdress && c->port == operation->clientInfo->port) {
                client = c;
                break;
            }
        }
    }
    if (client == NULL) {
        LOG_DEBUG("No session active with this ip and port\n");
        return -1;
    }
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
    if (queue->head != NULL) {
        OperationInfo *operation = queue->head;
        queue->head = operation->next; // move head to next operation
        return operation;
    }
    return NULL;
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
void connectUser(operationQueue* queue,Allvar login ,Allvar password,AllVar *email, uint32_t ipAdress, uint16_t port) {
    for (int i=0;i<numberOfConnectedClients;i++) {
        if (queue->accounts[i].login == login && queue->accounts[i].password == password) {
            ClientInfo *freeClientSpace = NULL;
            for (int j = 0; j < numberOfConnectedClients; j++) {
                if (queue->accounts[i].currentLyConnectedUsers[j] == NULL) {
                    freeClientSpace = (ClientInfo *)malloc(sizeof(ClientInfo));
                    continue;
                }
                if (queue->accounts[i].currentLyConnectedUsers[j]->ipAdress == ipAdress && queue->accounts[i].currentLyConnectedUsers[j]->port == port) {
                    LOG_DEBUG("User already connected");
                    return;
                }
            }
            if (freeClientSpace != NULL) {
                freeClientSpace->ipAdress = ipAdress;
                freeClientSpace->port = port;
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
            free(c);   // allocated by connectUser
            account->currentLyConnectedUsers[j] = NULL;
            account->numberOfConnectedClientsC--;
        }
    }
}



#endif //QUAKEDB3_0_QUAKELISTENER_H
