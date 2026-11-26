# QuakeDB3.0

## Vacuum
Vacuum is a process that is necessary to maintain the hierarchy of the transactions in 32-bit systems. As we know, we could have a lot of transactions in the system, and we
need to keep track of them. In a 32-bit system we have a limit of 2^32 transactions. It may sound huge, but in fact it is not. What are the advantages of a 32-bit system
compared to a 64-bit system? It uses less memory, which can be really important in some cases. It also has an advantage in CPU cache locality because we can pack more tuples
into one block (in our case 8KB).

The second thing is to recover space from dead tuples. Vacuum checks if a dead tuple is older than the oldest active transaction (`t_xmax < oldestXid`) so nobody needs it
anymore, clears its data, and marks the slot as free (`INFOMASK_UNUSED`) so new tuples can overwrite it. If the dead tuple is a root of a chain, we free its data and keep
only the header with `t_cid` as a redirect pointer to the newer version. Another thing is to reconnect the chain of a tuple with other versions (`t_cid`) of the same tuple —
it speeds up the database so we do not have to walk through dead versions in the chain (we also do this on the fly during normal `SELECT` and `UPDATE` when two versions are
in the same block). Another job of Vacuum is to keep updating the FreeSpaceMap (FSM), which is used to find free space in the table and more efficiently insert new tuples
into the table.

### AutoVacuum
AutoVacuum is a process which runs in the background and checks if there is a need to vacuum some table. It checks the number of dead tuples in the table, and if the average
density of dead tuples per block is bigger than the value set by us (`densityDeadTuplesPerBlockMax`), it automatically starts Vacuum.

Another important thing is the Bucket Queue (`bq`), which is optional, but it is really useful in cases where we have a small amount of updates in the table, or if we update
the same tuples in the table many times. It really speeds up the Vacuum process because it keeps track of the number of dead tuples in each block in O(1) time, so we don't
have to scan all the blocks in the table to find dead tuples. Also, we start scanning from the block with the most dead tuples and stop as soon as the average dead tuple
density drops below our limit, which makes the Vacuum process much faster.

### RecyclingXids
RecyclingXids is a mechanism that allows the reuse of transaction IDs (XIDs) in a 32-bit system. As we know, the number of available XIDs is limited to 2^32. When a transaction is committed or aborted, its XID can be recycled and assigned to a new transaction. This helps to extend the lifespan of the system and avoid running out of XIDs.