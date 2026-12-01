#pragma once
#include <stdint.h>

/* 客體持有的資料庫與陳述式位址只是表格鍵。宿主的 sqlite3 / sqlite3_stmt 指標不跨越此介面。 */
typedef struct {
    uint32_t op, flags;
    uint64_t db, stmt, input, extra, output, value;
    int32_t index, length;
    uint32_t capacity, present;
} SqlDbRequest;

enum {
    SqlOpen, SqlClose, SqlPrepare, SqlStep, SqlReset, SqlFinalize,
    SqlDbNumber, SqlDbString, SqlStmtNumber, SqlStmtString, SqlBind, SqlClearBindings,
    SqlTransferBindings, SqlInterrupt, SqlIsInterrupted, SqlSetError, SqlValueCall,
    SqlBlobOpen, SqlBlobClose, SqlBlobBytes, SqlBlobReopen, SqlBlobRead, SqlBlobWrite,
    SqlBackupInit, SqlBackupStep, SqlBackupRemaining, SqlBackupPagecount, SqlBackupFinish, SqlDetach,
    SqlSetHook, SqlWalCheckpoint, SqlExec, SqlDbStatus, SqlFlushCache, SqlTableMetadata,
    SqlRegisterFunction, SqlFunctionContext, SqlRegisterCallback, SqlSerialize, SqlDeserialize
};
static inline int sql_file_operation(uint32_t op){
    return op==SqlOpen || op==SqlPrepare || op==SqlStep || op==SqlReset || op==SqlFinalize || op==SqlClose ||
           (op>=SqlBlobOpen && op<=SqlBlobWrite) || op==SqlBackupInit || op==SqlBackupStep || op==SqlBackupFinish ||
           op==SqlWalCheckpoint || op==SqlExec || op==SqlFlushCache || op==SqlTableMetadata ||
           op==SqlSerialize || op==SqlDeserialize;
}
enum { SqlEncodingUtf8=1, SqlEncodingUtf16Le=2, SqlEncodingUtf16Be=3 };
enum {
    SqlErrCode,SqlExtendedErrCode,SqlErrorOffset,SqlExtendedResults,SqlChanges,SqlChanges64,
    SqlTotalChanges,SqlTotalChanges64,SqlLastRow,SqlSetLastRow,SqlAutoCommit,SqlLimit,
    SqlDbReadOnly,SqlTxnState,SqlReleaseDbMemory,SqlBusyTimeout,SqlWalAutocheckpoint
};
enum { SqlErrMessage, SqlErrMessage16, SqlDbName, SqlDbFile };
enum {
    SqlColumnCount,SqlDataCount,SqlColumnType,SqlColumnInt,SqlColumnInt64,SqlColumnDouble,
    SqlColumnBytes,SqlColumnBytes16,SqlBindCount,SqlBindIndex,SqlStmtBusy,SqlStmtReadOnly,
    SqlStmtStatus,SqlStmtIsExplain,SqlStmtExplain,SqlStmtExpired
};
enum {
    SqlColumnText,SqlColumnText16,SqlColumnBlob,SqlColumnName,SqlColumnName16,SqlColumnDeclType,
    SqlColumnDeclType16,SqlColumnDatabase,SqlColumnDatabase16,SqlColumnTable,SqlColumnTable16,
    SqlColumnOrigin,SqlColumnOrigin16,SqlBindName,SqlOriginalSql,SqlExpandedSql
};
enum { SqlBindNull,SqlBindInt,SqlBindInt64,SqlBindDouble,SqlBindZero,SqlBindZero64,SqlBindBlob,SqlBindText,
       SqlBindValue,SqlBindPointer };
