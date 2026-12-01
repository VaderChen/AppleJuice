#pragma once
#include <stdint.h>

enum { SqlHookBusy, SqlHookProgress, SqlHookCommit, SqlHookRollback, SqlHookUpdate, SqlHookWal, SqlHookCount };
enum { SqlExecRow=SqlHookCount,SqlUdfScalar,SqlUdfStep,SqlUdfFinal,SqlUdfValue,SqlUdfInverse,SqlGuestDestructor,
       SqlCompareEvent,SqlNeed8Event,SqlNeed16Event,SqlAuthorizeEvent,SqlVacuumEvent,
       SqlTraceLegacyEvent,SqlProfileEvent,SqlTraceEvent,SqlTraceBorrow,SqlTraceRelease,SqlRtreeGeometryEvent,SqlRtreeQueryEvent,
       SqlImageResize };
enum { SqlRegisterCompare8,SqlRegisterCompare16,SqlRegisterNeed8,SqlRegisterNeed16,SqlRegisterAuthorize,SqlRegisterVacuum,
       SqlRegisterRtreeGeometry,SqlRegisterRtreeQuery };
/* 字串偏移以此結構的客體位址為基準；零代表 NULL。rowid 維持 64 位元。 */
typedef struct {
    uint64_t function,context,database;
    int64_t value;
    uint32_t kind;
    int32_t event;
    uint32_t first,second;
} SqlHookFrame;
