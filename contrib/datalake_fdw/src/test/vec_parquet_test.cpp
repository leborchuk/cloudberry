#include "format/vec_kernel.h"

extern "C" {
#include "access/genam.h"
#include "catalog/pg_aggregate.h"
#include "executor/executor.h"
#include "executor/nodeAgg.h"
#include "parser/parse_func.h"
#include "utils/lsyscache.h"
#include "utils/syscache.h"
}

#include "common/dl_wrappers.h"
extern "C" {
#include "format/arrow_decode.h"
}

namespace {

struct Session {
  std::unique_ptr<pax::vec::KernelEngine> engine;
};

Oid AggregateOid(const char *name) {
  Oid arguments[1] = {INT8OID};
  return LookupFuncName(
      list_make2(makeString(const_cast<char *>("pg_catalog")),
                 makeString(const_cast<char *>(name))),
      1, arguments, false);
}

Oid SerialFunction(Oid aggregate) {
  HeapTuple tuple = SearchSysCache1(AGGFNOID, ObjectIdGetDatum(aggregate));
  if (!HeapTupleIsValid(tuple))
    elog(ERROR, "cache lookup failed for aggregate %u", aggregate);
  Oid result = reinterpret_cast<Form_pg_aggregate>(GETSTRUCT(tuple))->aggserialfn;
  ReleaseSysCache(tuple);
  return result;
}

void FinalizeSerialized(Oid aggregate, Datum partial, Datum *result,
                        bool *isnull) {
  HeapTuple tuple = SearchSysCache1(AGGFNOID, ObjectIdGetDatum(aggregate));
  if (!HeapTupleIsValid(tuple))
    elog(ERROR, "cache lookup failed for aggregate %u", aggregate);
  auto form = reinterpret_cast<Form_pg_aggregate>(GETSTRUCT(tuple));
  Oid deserialize = form->aggdeserialfn;
  Oid finalize = form->aggfinalfn;
  ReleaseSysCache(tuple);

  auto aggregate_context =
      reinterpret_cast<AggState *>(newNode(sizeof(AggState), T_AggState));
  aggregate_context->curaggcontext = CreateStandaloneExprContext();
  FunctionCallInfo call = static_cast<FunctionCallInfo>(
      palloc0(sizeof(FunctionCallInfoBaseData) + 2 * sizeof(NullableDatum)));
  FmgrInfo deserializer;
  fmgr_info(deserialize, &deserializer);
  InitFunctionCallInfoData(*call, &deserializer, 2, InvalidOid,
                           reinterpret_cast<Node *>(aggregate_context), nullptr);
  call->args[0].value = partial;
  call->args[0].isnull = false;
  call->args[1].value = 0;
  call->args[1].isnull = true;
  Datum state = FunctionCallInvoke(call);
  if (call->isnull) elog(ERROR, "aggregate deserializer returned null");

  FmgrInfo finalizer;
  fmgr_info(finalize, &finalizer);
  InitFunctionCallInfoData(*call, &finalizer, 1, InvalidOid,
                           reinterpret_cast<Node *>(aggregate_context), nullptr);
  call->args[0].value = state;
  call->args[0].isnull = false;
  *result = FunctionCallInvoke(call);
  *isnull = call->isnull;
  pfree(call);
  FreeExprContext(aggregate_context->curaggcontext, false);
  pfree(aggregate_context);
}

}  // namespace

extern "C" void *datalake_vec_agg_open(void) {
  void *result = nullptr;
  DL_TRY {
    Oid average = AggregateOid("avg");
    Oid sum = AggregateOid("sum");
    std::vector<pax::vec::AggregateSpec> specifications = {
        {pax::vec::AggregateOp::kCount, INT8OID, 0, InvalidOid},
        {pax::vec::AggregateOp::kAvg, INT8OID, 0, SerialFunction(average)},
        {pax::vec::AggregateOp::kSum, INT8OID, 0, SerialFunction(sum)},
        {pax::vec::AggregateOp::kMin, INT8OID, 0, InvalidOid},
        {pax::vec::AggregateOp::kMax, INT8OID, 0, InvalidOid},
    };
    auto session = std::make_unique<Session>();
    session->engine = pax::vec::OpenNativeEngine(specifications, {}, 0);
    result = session.release();
  }
  DL_CATCH_END();
  return result;
}

extern "C" void datalake_vec_agg_push(void *opaque, ArrowArray *batch,
                                       ArrowSchema *schema) {
  DL_TRY {
    auto session = static_cast<Session *>(opaque);
    if (schema->n_children != 1)
      elog(ERROR, "vector Parquet aggregate expects one column");
    if (strcmp(schema->children[0]->format, "l") != 0)
      elog(ERROR, "vector Parquet aggregate requires an Arrow int64 column");
    DlErrCode rc = dl_arrow_decode_check(schema->children[0], INT8OID, -1,
                                         nullptr);
    if (rc != DL_OK) dl_error_report(ERROR, rc, "check Parquet aggregate column");
    std::vector<int> children{0};
    session->engine->Push(*batch, *schema, children, nullptr);
  }
  DL_CATCH_END();
}

extern "C" void datalake_vec_agg_finish(void *opaque, Datum *values,
                                         bool *nulls) {
  DL_TRY {
    auto session = static_cast<Session *>(opaque);
    if (session->engine->Finish() != 1)
      elog(ERROR, "ungrouped vector aggregate did not produce one state");
    Datum partial[5];
    bool partial_nulls[5];
    session->engine->ReadGroup(0, nullptr, nullptr, partial, partial_nulls);
    values[0] = partial[0];
    nulls[0] = partial_nulls[0];
    FinalizeSerialized(AggregateOid("avg"), partial[1], &values[1], &nulls[1]);
    FinalizeSerialized(AggregateOid("sum"), partial[2], &values[2], &nulls[2]);
    values[3] = partial[3];
    values[4] = partial[4];
    nulls[3] = partial_nulls[3];
    nulls[4] = partial_nulls[4];
  }
  DL_CATCH_END();
}

extern "C" void datalake_vec_agg_close(void *opaque) {
  delete static_cast<Session *>(opaque);
}
