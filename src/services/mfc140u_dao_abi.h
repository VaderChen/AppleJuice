#pragma once
#include "mfc140u_collections_abi.h"
#include "mfc140u_exception_abi.h"
#include <oleauto.h>
#include <dbdaoint.h>

typedef struct MfcDaoDatabase MfcDaoDatabase;
typedef struct MfcDaoRecordset MfcDaoRecordset;

typedef struct MfcDaoWorkspace {
    const void *vtable;
    DAOWorkspace *provider;
    DAOWorkspaces *workspaces;
    DAODatabases *databases;
    DWORD options;
    MfcMap open_databases;
    DWORD status, reserved;
} MfcDaoWorkspace;

typedef struct MfcDaoDatabaseVtable {
    const MfcRuntimeClass *(__attribute__((thiscall)) *runtime_class)(const MfcDaoDatabase *);
    void *(__attribute__((thiscall)) *destroy)(MfcDaoDatabase *, UINT);
    void *before_create[3];
    void (__attribute__((thiscall)) *create)(MfcDaoDatabase *, LPCWSTR, LPCWSTR, int);
    void (__attribute__((thiscall)) *open)(MfcDaoDatabase *, LPCWSTR, BOOL, BOOL, LPCWSTR);
    void (__attribute__((thiscall)) *close)(MfcDaoDatabase *);
    void (__attribute__((thiscall)) *throw_error)(MfcDaoDatabase *, int);
} MfcDaoDatabaseVtable;

struct MfcDaoDatabase {
    const MfcDaoDatabaseVtable *vtable;
    MfcDaoWorkspace *workspace;
    DAODatabase *provider;
    DAOTableDefs *tables;
    DAOQueryDefs *queries;
    DAORelations *relations;
    DAORecordsets *records;
    DWORD status;
    MfcMap open_querydefs, open_tabledefs, open_recordsets;
    BOOL open;
};

typedef struct MfcDaoRecordsetVtable {
    const MfcRuntimeClass *(__attribute__((thiscall)) *runtime_class)(const MfcDaoRecordset *);
    void *(__attribute__((thiscall)) *destroy)(MfcDaoRecordset *, UINT);
    void *before_open[3];
    void (__attribute__((thiscall)) *open_table)(MfcDaoRecordset *, void *, int, int);
    void (__attribute__((thiscall)) *open_query)(MfcDaoRecordset *, void *, int, int);
    void (__attribute__((thiscall)) *open_sql)(MfcDaoRecordset *, int, LPCWSTR, int);
    void (__attribute__((thiscall)) *close)(MfcDaoRecordset *);
    void (__attribute__((thiscall)) *move)(MfcDaoRecordset *, LONG);
    BOOL (__attribute__((thiscall)) *find)(MfcDaoRecordset *, LONG, LPCWSTR);
    void *before_field_value[5];
    VARIANT *(__attribute__((thiscall)) *get_value_at)(MfcDaoRecordset *, VARIANT *, int);
    VARIANT *(__attribute__((thiscall)) *get_value_named)(MfcDaoRecordset *, VARIANT *, LPCWSTR);
    void (__attribute__((thiscall)) *read_value_at)(MfcDaoRecordset *, int, VARIANT *);
    void (__attribute__((thiscall)) *read_value_named)(MfcDaoRecordset *, LPCWSTR, VARIANT *);
    void (__attribute__((thiscall)) *write_value_at)(MfcDaoRecordset *, int, const VARIANT *);
    void (__attribute__((thiscall)) *write_value_named)(MfcDaoRecordset *, LPCWSTR, const VARIANT *);
    void *before_default_database[5];
    MfcString *(__attribute__((thiscall)) *default_database)(MfcDaoRecordset *, MfcString *);
    MfcString *(__attribute__((thiscall)) *default_sql)(MfcDaoRecordset *, MfcString *);
    void (__attribute__((thiscall)) *exchange_fields)(MfcDaoRecordset *, void *);
    void *after_exchange;
} MfcDaoRecordsetVtable;

struct MfcDaoRecordset {
    const MfcDaoRecordsetVtable *vtable;
    MfcDaoDatabase *database;
    DAORecordset *provider;
    MfcString filter, sort;
    UINT field_bindings, parameter_bindings;
    BOOL default_check_cache;
    MfcString sql;
    BYTE before_fields[12];
    DAOFields *fields;
    DAOIndexes *indexes;
    BYTE before_open[52];
    BOOL open;
    DWORD status;
    BOOL appendable, scrollable, deleted;
    int type, default_type, options;
    MfcString source, applied_filter, applied_sort;
};

typedef struct MfcDaoFieldInfo {
    MfcString name;
    short type;
    LONG size, attributes;
    short ordinal;
    BOOL required, allow_zero_length;
    LONG collating_order;
    MfcString foreign_name, source_field, source_table;
    MfcString validation_rule, validation_text, default_value;
} MfcDaoFieldInfo;

typedef struct MfcDaoDate { DATE value; int status; } MfcDaoDate;
typedef struct MfcDaoTableInfo {
    MfcString name;
    BOOL updatable;
    LONG attributes;
    MfcDaoDate created, updated;
    MfcString source_table, connect, validation_rule, validation_text;
    LONG record_count;
} MfcDaoTableInfo;

_Static_assert(sizeof(MfcDaoDatabase) == 120 && offsetof(MfcDaoDatabase, tables) == 12 &&
               offsetof(MfcDaoDatabase, open) == 116, "x86 CDaoDatabase");
_Static_assert(sizeof(MfcDaoRecordset) == 152 && offsetof(MfcDaoRecordset, fields) == 48 &&
               offsetof(MfcDaoRecordset, open) == 108 && offsetof(MfcDaoRecordset, appendable) == 116,
               "x86 CDaoRecordset");
_Static_assert(sizeof(MfcDaoWorkspace) == 56 && offsetof(MfcDaoWorkspace, provider) == 4 &&
               offsetof(MfcDaoWorkspace, open_databases) == 20, "x86 CDaoWorkspace");
_Static_assert(offsetof(MfcDaoRecordsetVtable, move) == 36 && offsetof(MfcDaoRecordsetVtable, default_sql) == 112,
               "x86 CDaoRecordset vtable");
_Static_assert(sizeof(MfcDaoFieldInfo) == 56 && offsetof(MfcDaoFieldInfo, collating_order) == 28, "x86 CDaoFieldInfo");
_Static_assert(sizeof(MfcDaoTableInfo) == 72 && offsetof(MfcDaoTableInfo, created) == 16 &&
               offsetof(MfcDaoTableInfo, record_count) == 64, "x86 CDaoTableDefInfo");
_Static_assert(offsetof(DAORecordsetVtbl, get_Fields) == 0xb4 && offsetof(DAORecordsetVtbl, get_Updatable) == 0x74 &&
               offsetof(DAODatabaseVtbl, get_TableDefs) == 0x44 && offsetof(DAOFieldsVtbl, get_Item) == 0x30,
               "x86 DAO automation vtable");
