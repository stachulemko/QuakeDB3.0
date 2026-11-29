#ifndef CONFIG_H
#define CONFIG_H

/* Maximum number of columns per table */
#define MAX_COLUMNS          32
/* Maximum column name length (including null terminator) */
#define MAX_COL_NAME_LEN     64
/* Maximum string value length in a tuple cell (including null terminator) */
#define MAX_STR_LEN          128
/* Maximum number of tuples per 8 kb block */
#define MAX_TUPLES_PER_BLOCK 64
/* Maximum number of blocks per table */
#define MAX_BLOCKS           1024
/* Data block size in bytes */
#define BLOCK_SIZE           8192

#define BLOCK_FREE_SPACE  2000

#define BLOCK_USABLE_SIZE  (BLOCK_SIZE - BLOCK_FREE_SPACE)

/* Directories of the table and index files. CMakeLists.txt sets them to <repo>/core/data and
 * <repo>/core/indexes, so moving or renaming the repo does not break them.
 * The defaults below are only for builds without CMake (relative to the working directory). */
#ifndef DATA_TABLE_PATH
#define DATA_TABLE_PATH "core/data"
#endif

#ifndef INDEX_TABLE_PATH
#define INDEX_TABLE_PATH "core/indexes"
#endif

#ifndef VIEW_MODE
#define VIEW_MODE 1    // 1 - Repeatable Read , 2 - Read Committed
#endif

#define RESULT_SPACE 10

#define MAX_INDEX_BLOCKS 12  // number of block have to be divide by 3 wthout change

#define M 4

#define btreeFreeSpace 2000

#define btreeBufforSize 4

#define mvccBufforSize 10  // number of txn statuses in one MVCC buffer window

#define timeExceedTransaction 100 // when transaction are blocked time to whait to exceed

#define pathToIndexOfRecycledTransactionFile "/home/stas/dev/QuakeDB3.0B/core"

#define dataBufforSize 16 // number of data blocks kept in RAM

#define bqDefaultBuckets 256 // vacuum queue buckets for a new table

#define xidMapPoolSize 4 // xid recycler flatMap pages kept in RAM

#define xidMapPages 64 // xid recycler flatMap pages in total (64 * 512 xids); changing it loses saved entries

#define resultPoolSize numberOfConnectedClients // shared ResultTuple slots (one query per client at a time)

#define numberOfAccounts 2000 // maximum number of accounts

#define numberOfConnectedClients 100 // maximum number of connecte to each account

#define maxOperations 1000 // maximum number of operations in queue for each client

#define timeExceedSession 100 // check for life without operation: every timeExceedSession seconds mainLoop drops connections idle longer than their limit (default timeExceedSession)
#endif
