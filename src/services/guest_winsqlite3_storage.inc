/* 增量 BLOB 與線上備份都保有連線。結束最後一個使用者時才釋放延遲關閉的連線。 */
typedef struct {SqlConnection *db;} SqlBlob;
typedef struct {SqlConnection *destination,*source;} SqlBackup;

unsigned char *SQLCALL sqlite3_serialize(SqlConnection *db,const char *schema,int64_t *size,unsigned flags){
    SqlDbRequest q={.op=SqlSerialize,.flags=flags,.db=(uintptr_t)db,.input=(uintptr_t)schema,
                    .extra=(uintptr_t)sqlite3_realloc64,.value=UINT64_MAX};
    int rc=21;
    if(db){
        sqlite3_mutex_enter(db->mutex);
        rc=sql_db_call(&q);
        sqlite3_mutex_leave(db->mutex);
    }
    if(size)*size=(int64_t)q.value;
    return rc?NULL:(unsigned char *)(uintptr_t)q.output;
}
int SQLCALL sqlite3_deserialize(SqlConnection *db,const char *schema,unsigned char *data,
                                 int64_t size,int64_t capacity,unsigned flags){
    int rc=21;
    if(db && size>=0 && capacity>=size && (data || !capacity)){
        SqlDbRequest q={.op=SqlDeserialize,.flags=flags,.db=(uintptr_t)db,.input=(uintptr_t)schema,
                        .stmt=(uintptr_t)data,.value=(uint64_t)size,.extra=(uint64_t)capacity,
                        .output=(uintptr_t)sqlite3_realloc64};
        sqlite3_mutex_enter(db->mutex);
        rc=sql_db_call(&q);
        sqlite3_mutex_leave(db->mutex);
    }
    if(rc && (flags&1U))sqlite3_free(data);
    return rc;
}

int SQLCALL sqlite3_blob_open(SqlConnection *db,const char *schema,const char *table,const char *column,
                              int64_t row,int write,SqlBlob **output){
    if(!output)return 21;
    *output=NULL;
    if(!db)return 21;
    SqlBlob *blob=sqlite3_malloc(sizeof(*blob));
    if(!blob){sqlite3_set_errmsg(db,7,NULL);return 7;}
    blob->db=db;
    SqlDbRequest q={.op=SqlBlobOpen,.flags=write!=0,.db=(uintptr_t)db,.stmt=(uintptr_t)blob,
                    .input=(uintptr_t)schema,.extra=(uintptr_t)table,.output=(uintptr_t)column,.value=(uint64_t)row};
    sqlite3_mutex_enter(db->mutex);
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(db->mutex);
    if(!rc && q.present)*output=blob;
    else sqlite3_free(blob);
    return rc;
}
int SQLCALL sqlite3_blob_close(SqlBlob *blob){
    if(!blob)return 0;
    SqlConnection *db=blob->db;
    SqlDbRequest q={.op=SqlBlobClose,.db=(uintptr_t)db,.stmt=(uintptr_t)blob};
    sqlite3_mutex_enter(db->mutex);
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(db->mutex);
    if(q.output){sqlite3_free(blob);if(!q.present)sql_db_free(db);}
    return rc;
}
static int sql_blob_call(SqlBlob *blob,unsigned op,const void *data,int length,int offset,int64_t row){
    if(!blob)return op==SqlBlobBytes?0:21;
    SqlDbRequest q={.op=op,.db=(uintptr_t)blob->db,.stmt=(uintptr_t)blob,.input=(uintptr_t)data,
                    .length=length,.index=offset,.value=(uint64_t)row};
    sqlite3_mutex_enter(blob->db->mutex);
    int rc=sql_db_call(&q);
    sqlite3_mutex_leave(blob->db->mutex);
    return op==SqlBlobBytes?(rc?0:(int)q.value):rc;
}
int SQLCALL sqlite3_blob_bytes(SqlBlob *blob){return sql_blob_call(blob,SqlBlobBytes,NULL,0,0,0);}
int SQLCALL sqlite3_blob_reopen(SqlBlob *blob,int64_t row){return sql_blob_call(blob,SqlBlobReopen,NULL,0,0,row);}
int SQLCALL sqlite3_blob_read(SqlBlob *blob,void *buffer,int length,int offset){
    return sql_blob_call(blob,SqlBlobRead,buffer,length,offset,0);
}
int SQLCALL sqlite3_blob_write(SqlBlob *blob,const void *buffer,int length,int offset){
    return sql_blob_call(blob,SqlBlobWrite,buffer,length,offset,0);
}

static void sql_backup_lock(const SqlBackup *backup,BOOL enter){
    SqlConnection *first=backup->destination,*last=backup->source;
    if((uintptr_t)first>(uintptr_t)last){SqlConnection *swap=first;first=last;last=swap;}
    if(enter){sqlite3_mutex_enter(first->mutex);if(last!=first)sqlite3_mutex_enter(last->mutex);}
    else{if(last!=first)sqlite3_mutex_leave(last->mutex);sqlite3_mutex_leave(first->mutex);}
}
SqlBackup *SQLCALL sqlite3_backup_init(SqlConnection *destination,const char *dest_name,
                                      SqlConnection *source,const char *src_name){
    if(!source || !destination)return NULL;
    SqlBackup *backup=sqlite3_malloc(sizeof(*backup));
    if(!backup){sqlite3_set_errmsg(destination,7,NULL);return NULL;}
    *backup=(SqlBackup){destination,source};
    SqlDbRequest q={.op=SqlBackupInit,.db=(uintptr_t)destination,.stmt=(uintptr_t)backup,
                    .input=(uintptr_t)source,.extra=(uintptr_t)dest_name,.output=(uintptr_t)src_name};
    sql_backup_lock(backup,TRUE);
    int rc=sql_db_call(&q);
    sql_backup_lock(backup,FALSE);
    if(rc || !q.present){sqlite3_free(backup);return NULL;}
    return backup;
}
static int sql_backup_call(SqlBackup *backup,unsigned op,int pages){
    if(!backup)return op==SqlBackupStep?21:0;
    SqlDbRequest q={.op=op,.db=(uintptr_t)backup->destination,.stmt=(uintptr_t)backup,.index=pages};
    sql_backup_lock(backup,TRUE);
    int rc=sql_db_call(&q);
    sql_backup_lock(backup,FALSE);
    if(op==SqlBackupFinish && q.output){
        if(!(q.present&1))sql_db_free(backup->destination);
        if(!(q.present&2))sql_db_free(backup->source);
        sqlite3_free(backup);
    }
    if(op==SqlBackupRemaining || op==SqlBackupPagecount)return rc?0:(int)q.value;
    return rc;
}
int SQLCALL sqlite3_backup_step(SqlBackup *backup,int pages){return sql_backup_call(backup,SqlBackupStep,pages);}
int SQLCALL sqlite3_backup_remaining(SqlBackup *backup){return sql_backup_call(backup,SqlBackupRemaining,0);}
int SQLCALL sqlite3_backup_pagecount(SqlBackup *backup){return sql_backup_call(backup,SqlBackupPagecount,0);}
int SQLCALL sqlite3_backup_finish(SqlBackup *backup){return sql_backup_call(backup,SqlBackupFinish,0);}
