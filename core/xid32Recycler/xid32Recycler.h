//
// Created by stas on 13.10.2026.
//

#ifndef QUAKEDB3_0_XID32RECYCLER_H
#define QUAKEDB3_0_XID32RECYCLER_H

#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "log.h"
#include "../../memory-mgmt/memory-mgmt/config.h"
#include "../../indexes/indexes/flatMap.h"

struct xid32Recycler {
    uint32_t mapped_size;   // multiples of blockSize
    uint64_t counter;
};
void addXid(int32_t xidNum,int64_t val,FlatMapBuffered *fm) {
    if (flatmap_insert(fm, xidNum, val) != 0) {
        LOG_ERROR("addXid: failed to insert xid %d into flat map", xidNum);
    }
}
    
uint8_t checkIfBefore(int32_t xid1,int32_t xid2,FlatMapBuffered *fm) {
    int found1 = 0, found2 = 0;
    int64_t r1 = flatmap_search(fm, xid1, &found1);
    int64_t r2 = flatmap_search(fm, xid2, &found2);
    if (!found1 || !found2) {
        LOG_ERROR("chekcIfBefore: failed to find xid %d or %d in flat map", xid1, xid2);
        return 0;
    }
    if (r1 < r2) {
        return 1;
    } else {
        return 0;
    }
}








#endif //QUAKEDB3_0_XID32RECYCLER_H
