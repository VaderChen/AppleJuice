#include "sqlite_rtree_call.h"

typedef struct {
    void *context;
    int nparam;
    double *params;
    void *user;
    SqlRelease destroy;
} SqlRtreeGeometry;
typedef struct {
    SqlRtreeGeometry geometry;
    double *coords;
    unsigned *queue;
    int ncoord,level,max_level;
    int64_t rowid;
    double parent_score;
    int parent_within,within;
    double score;
    SqlValue **sql_params;
} SqlRtreeQuery;
typedef int (SQLCALL *SqlGeometryFn)(SqlRtreeGeometry *,int,double *,int *);
typedef int (SQLCALL *SqlQueryFn)(SqlRtreeQuery *);

int SQLCALL sqlite3_rtree_geometry_callback(SqlConnection *db,const char *name,SqlGeometryFn fn,void *context){
    SqlDbRequest q={.flags=SqlRegisterRtreeGeometry,.input=(uintptr_t)name,.extra=(uintptr_t)fn,.value=(uintptr_t)context};
    return sql_install_callback(db,&q);
}
int SQLCALL sqlite3_rtree_query_callback(SqlConnection *db,const char *name,SqlQueryFn fn,void *context,SqlRelease destroy){
    SqlDbRequest q={.flags=SqlRegisterRtreeQuery,.input=(uintptr_t)name,.extra=(uintptr_t)fn,
                    .value=(uintptr_t)context,.output=(uintptr_t)destroy};
    int rc=sql_install_callback(db,&q);
    if(destroy && !q.present)destroy(context);
    return rc;
}
static int sql_invoke_rtree(const SqlHookFrame *frame){
    const SqlRtreeInput *in=(const SqlRtreeInput *)((const char *)frame+frame->first);
    SqlRtreeOutput *out=(SqlRtreeOutput *)((char *)frame+frame->second);
    double *params=(double *)(in+1);
    SqlRtreeQuery query={
        .geometry={(void *)(uintptr_t)frame->context,in->nparam,params,
                   (void *)(uintptr_t)out->user,(SqlRelease)(uintptr_t)out->destroy},
        .coords=params+in->nparam,.queue=(unsigned *)(params+in->nparam+in->ncoord),
        .ncoord=in->ncoord,.level=in->level,.max_level=in->max_level,.rowid=in->rowid,
        .parent_score=in->parent_score,.parent_within=in->parent_within,.within=out->within,.score=out->score
    };
    int rc;
    if(frame->kind==SqlRtreeGeometryEvent){
        rc=((SqlGeometryFn)(uintptr_t)frame->function)(&query.geometry,query.ncoord,query.coords,&out->matched);
    }else{
        const int n=in->has_sql_values?in->nparam:0;
        SqlValue *values=sql_allocate_arguments(frame,n,&query.sql_params);
        if(n && !values)return 7;
        rc=((SqlQueryFn)(uintptr_t)frame->function)(&query);
        sql_free_arguments(values,n);
        out->within=query.within;
        out->score=query.score;
    }
    out->user=(uintptr_t)query.geometry.user;
    out->destroy=(uintptr_t)query.geometry.destroy;
    return rc;
}
