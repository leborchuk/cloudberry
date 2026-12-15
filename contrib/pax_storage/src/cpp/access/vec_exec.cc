#include "access/vec_exec.h"

#include <arrow/c/bridge.h>
#include <arrow/record_batch.h>

#include <algorithm>
#include <new>
#include <string>

#include "comm/cbdb_api.h"

#include "access/pax_access_handle.h"
#include "access/pax_scanner.h"
#include "access/vec_filter.h"
#include "format/vec_kernel.h"
#include "access/vec_topk.h"
#include "storage/pax_itemptr.h"

extern "C" {
#include "catalog/pg_aggregate.h"
#include "commands/explain.h"
#include "format/arrow_decode.h"
#include "mb/pg_wchar.h"
#include "nodes/makefuncs.h"
#include "nodes/nodeFuncs.h"
#include "optimizer/optimizer.h"
#include "optimizer/planner.h"
#include "nodes/extensible.h"
#include "utils/guc.h"
#include "utils/lsyscache.h"
extern bool lc_collate_is_c(Oid collid);
}

#include "common/dl_err.h"

using namespace pax;

namespace {

enum VecExecMode {
  VEC_EXEC_OFF,
  VEC_EXEC_EXPLAIN,
  VEC_EXEC_ON,
};

struct VecPlanContext {
  PlannedStmt *stmt;
  const char *reason;
  bool apply;
  bool allow_deterministic_text_equality = false;
  bool allow_deterministic_text_like = false;
};

extern const CustomScanMethods vec_scan_methods;
extern const CustomExecMethods vec_exec_methods;

enum VecRegionKind {
  VEC_SCAN_REGION,
  VEC_AGG_REGION,
  VEC_TOPK_REGION,
  VEC_FILTER_REGION,
};

struct VecScanState {
  CustomScanState css;
  TableScanDesc scan;
  ArrowSchema schema;
  ArrowArray batch;
  int64 next_row;
  bool eof;
  bool checked;
  int kind;
  int num_keys;
  int num_aggs;
  std::vector<int> source_columns;
  std::vector<int> child_columns;
  std::unique_ptr<pax::vec::KernelEngine> engine;
  std::unique_ptr<pax::vec::Filter> filter;
  std::unique_ptr<pax::vec::TopK> topk;
  IndexFetchTableData *fetch;
  Snapshot fetch_snapshot;
  std::vector<uint64> topk_rowids;
  std::vector<uint8_t> selection;
  size_t result_index;
  size_t result_count;
  bool results_ready;
};

void VecReleaseBatch(VecScanState *state);

void VecCleanupCallback(void *opaque) {
  auto state = static_cast<VecScanState *>(opaque);
  VecReleaseBatch(state);
  state->engine.reset();
  state->filter.reset();
  state->topk.reset();
  if (state->fetch != nullptr) {
    CCPaxAccessMethod::IndexFetchEnd(state->fetch);
    state->fetch = nullptr;
  }
  std::vector<int>().swap(state->source_columns);
  std::vector<int>().swap(state->child_columns);
  std::vector<uint64>().swap(state->topk_rowids);
  std::vector<uint8_t>().swap(state->selection);
}

int vec_exec_mode = VEC_EXEC_OFF;
int vec_exec_engine = 0;
planner_hook_type prev_planner_hook = nullptr;

const config_enum_entry vec_exec_modes[] = {
    {"off", VEC_EXEC_OFF, false},
    {"explain", VEC_EXEC_EXPLAIN, false},
    {"on", VEC_EXEC_ON, false},
    {nullptr, 0, false},
};

const config_enum_entry vec_exec_engines[] = {
    {"native", 0, false},
    {nullptr, 0, false},
};

bool VecSupportedType(Oid type) {
  switch (type) {
    case BOOLOID:
    case CHAROID:
    case INT2OID:
    case INT4OID:
    case INT8OID:
    case FLOAT4OID:
    case FLOAT8OID:
    case TEXTOID:
    case VARCHAROID:
    case BPCHAROID:
    case DATEOID:
    case TIMESTAMPOID:
    case TIMESTAMPTZOID:
      return true;
    default:
      return false;
  }
}

bool VecParamWalker(Node *node, void *) {
  if (node == nullptr) return false;
  if (IsA(node, Param)) return true;
  return expression_tree_walker(node, VecParamWalker, nullptr);
}

int VecCheapColumn(TupleDesc desc) {
  int selected = -1;
  int selected_len = -1;
  for (int i = 0; i < desc->natts; i++) {
    auto attr = TupleDescAttr(desc, i);
    if (attr->attlen < 0 || !attr->attbyval) continue;
    if (selected < 0 || attr->attlen < selected_len) {
      selected = i;
      selected_len = attr->attlen;
    }
  }
  return selected >= 0 ? selected : 0;
}

const char *VecScanRefusal(VecPlanContext *context, SeqScan *scan,
                           Relation *relation) {
  if (scan->scan.scanrelid <= 0 ||
      static_cast<int>(scan->scan.scanrelid) > list_length(context->stmt->rtable))
    return "the scan has no base relation";
  auto rte = (RangeTblEntry *)list_nth(context->stmt->rtable,
                                       scan->scan.scanrelid - 1);
  if (rte->rtekind != RTE_RELATION)
    return "the range table entry is not a plain relation";
  if (!bms_is_empty(scan->scan.plan.extParam) ||
      !bms_is_empty(scan->scan.plan.allParam) ||
      VecParamWalker(reinterpret_cast<Node *>(scan->scan.plan.targetlist), nullptr) ||
      VecParamWalker(reinterpret_cast<Node *>(scan->scan.plan.qual), nullptr))
    return "the scan is parameterized";
  if (scan->scan.plan.parallel_aware)
    return "parallel scan is outside the initial region";

  *relation = table_open(rte->relid, NoLock);
  if (!RelationIsPAX(*relation)) {
    table_close(*relation, NoLock);
    *relation = nullptr;
    return "the relation is not PAX";
  }

  TupleDesc desc = RelationGetDescr(*relation);
  std::vector<bool> columns(desc->natts, false);
  PaxcExtractcolumnContext extract(columns);
  bool found = cbdb::ExtractcolumnsFromNode(
      reinterpret_cast<Node *>(scan->scan.plan.targetlist), &extract);
  found = cbdb::ExtractcolumnsFromNode(
              reinterpret_cast<Node *>(scan->scan.plan.qual), &extract) ||
          found;

  for (AttrNumber i = SelfItemPointerAttributeNumber;
       i > FirstLowInvalidHeapAttributeNumber; i--) {
    if (cbdb::IsSystemAttrNumExist(&extract, i))
      return "the scan uses a system column";
  }
  if (!found && desc->natts > 0) columns[VecCheapColumn(desc)] = true;

  for (int i = 0; i < desc->natts; i++) {
    if (!columns[i]) continue;
    auto attr = TupleDescAttr(desc, i);
    if (!VecSupportedType(attr->atttypid))
      return "the projection contains an unsupported type";
    if ((attr->atttypid == TEXTOID || attr->atttypid == VARCHAROID ||
         attr->atttypid == BPCHAROID) &&
        GetDatabaseEncoding() != PG_UTF8)
      return "text conversion requires a UTF-8 database";
  }
  return nullptr;
}

const char *VecNodeRefusal(Plan *plan) {
  if (plan == nullptr) return nullptr;
  switch (nodeTag(plan)) {
    case T_NestLoop:
    case T_MergeJoin:
    case T_HashJoin:
      return "joins and runtime-filter targets are outside the initial region";
    case T_DynamicSeqScan:
      return "dynamic scans are outside the initial region";
    case T_ShareInputScan:
      return "a shared scan can be rescanned";
    case T_ModifyTable:
    case T_LockRows:
      return "the scan is below a modifying or locking node";
    default:
      return nullptr;
  }
}

const char *VecPlanRefusal(Plan *plan, VecPlanContext *context) {
  if (plan == nullptr) return nullptr;
  const char *reason = VecNodeRefusal(plan);
  if (reason != nullptr) return reason;

  ListCell *lc;
  if (IsA(plan, Append)) {
    foreach (lc, ((Append *)plan)->appendplans) {
      reason = VecPlanRefusal(static_cast<Plan *>(lfirst(lc)), context);
      if (reason != nullptr) return reason;
    }
  } else if (IsA(plan, MergeAppend)) {
    foreach (lc, ((MergeAppend *)plan)->mergeplans) {
      reason = VecPlanRefusal(static_cast<Plan *>(lfirst(lc)), context);
      if (reason != nullptr) return reason;
    }
  } else if (IsA(plan, SubqueryScan)) {
    return VecPlanRefusal(((SubqueryScan *)plan)->subplan, context);
  } else {
    reason = VecPlanRefusal(plan->lefttree, context);
    if (reason != nullptr) return reason;
    return VecPlanRefusal(plan->righttree, context);
  }
  return nullptr;
}

Node *VecRewriteNode(Node *node, void *opaque) {
  auto context = static_cast<VecPlanContext *>(opaque);
  if (node == nullptr || !IsA(node, SeqScan)) return node;

  auto scan = reinterpret_cast<SeqScan *>(node);
  Relation relation = nullptr;
  const char *reason = VecScanRefusal(context, scan, &relation);
  List *vector_quals = NIL;
  List *remaining_quals = NIL;
  if (relation != nullptr) {
    if (reason == nullptr) {
      ListCell *lc;
      foreach (lc, scan->scan.plan.qual) {
        Expr *qual = static_cast<Expr *>(lfirst(lc));
        List *singleton = list_make1(qual);
        if (pax::vec::CompileFilter(
                singleton, RelationGetDescr(relation), {},
                context->allow_deterministic_text_equality,
                context->allow_deterministic_text_like))
          vector_quals = lappend(vector_quals, qual);
        else
          remaining_quals = lappend(remaining_quals, qual);
      }
    }
    table_close(relation, NoLock);
  }
  if (reason != nullptr) {
    if (vec_exec_mode == VEC_EXEC_EXPLAIN)
      ereport(INFO, errmsg("vec_exec: scan remains stock: %s", reason));
    return node;
  }

  if (vec_exec_mode == VEC_EXEC_EXPLAIN)
    ereport(INFO, errmsg("vec_exec: matched VecScan(pax)"));
  auto custom = makeNode(CustomScan);
  memcpy(&custom->scan, &scan->scan, sizeof(Scan));
  custom->scan.plan.type = T_CustomScan;
  custom->scan.plan.qual = remaining_quals;
  custom->custom_relids = bms_make_singleton(custom->scan.scanrelid);
  custom->methods = &vec_scan_methods;
  if (vector_quals != NIL)
    custom->custom_private =
        list_make5(makeInteger(VEC_SCAN_REGION), makeInteger(0), makeInteger(0),
                   NIL, vector_quals);
  return reinterpret_cast<Node *>(custom);
}

Plan *VecAggregateRegion(Agg *agg, VecPlanContext *context);
int VecSourceColumn(const Expr *input, SeqScan *scan, List *input_tlist);
int VecCompileExpression(Expr *expr, SeqScan *scan, List *input_tlist,
                         pax::vec::ExpressionSpec *spec);
List *VecExpressionSpecNode(const pax::vec::ExpressionSpec &spec);
bool VecSupportedGroupKey(Expr *expr, bool order_sensitive);

CustomScan *VecTopKRegion(Sort *sort, Limit *limit, VecPlanContext *context) {
  if (sort == nullptr || sort->plan.lefttree == nullptr ||
      !IsA(sort->plan.lefttree, SeqScan) || sort->numCols <= 0 ||
      limit->limitOption != LIMIT_OPTION_COUNT ||
      limit->limitCount == nullptr || !IsA(limit->limitCount, Const))
    return nullptr;
  auto count = reinterpret_cast<Const *>(limit->limitCount);
  if (count->consttype != INT8OID || count->constisnull ||
      DatumGetInt64(count->constvalue) < 0)
    return nullptr;
  if (limit->limitOffset != nullptr) {
    if (!IsA(limit->limitOffset, Const)) return nullptr;
    auto offset = reinterpret_cast<Const *>(limit->limitOffset);
    if (offset->consttype != INT8OID || offset->constisnull ||
        DatumGetInt64(offset->constvalue) != 0)
      return nullptr;
  }
  auto scan = reinterpret_cast<SeqScan *>(sort->plan.lefttree);
  if (contain_volatile_functions(
          reinterpret_cast<Node *>(scan->scan.plan.targetlist)))
    return nullptr;

  VecPlanContext topk_context = *context;
  topk_context.allow_deterministic_text_equality = true;
  topk_context.allow_deterministic_text_like = true;
  Relation relation = nullptr;
  const char *reason = VecScanRefusal(context, scan, &relation);
  if (relation != nullptr) {
    if (reason == nullptr && scan->scan.plan.qual != NIL &&
        !pax::vec::CompileFilter(scan->scan.plan.qual,
                                 RelationGetDescr(relation), {}, true, true))
      reason = "top-k input contains an unsupported filter";
    table_close(relation, NoLock);
  }
  if (reason != nullptr) return nullptr;

  List *sources = NIL;
  List *expressions = NIL;
  List *descending = NIL;
  List *nulls_first = NIL;
  for (int i = 0; i < sort->numCols; i++) {
    if (sort->sortColIdx[i] <= 0 ||
        sort->sortColIdx[i] > list_length(sort->plan.targetlist))
      return nullptr;
    auto entry = static_cast<TargetEntry *>(
        list_nth(sort->plan.targetlist, sort->sortColIdx[i] - 1));
    pax::vec::ExpressionSpec spec;
    int column = VecCompileExpression(entry->expr, scan,
                                      scan->scan.plan.targetlist, &spec);
    if (column == 0) return nullptr;
    Oid key_type = exprType(reinterpret_cast<Node *>(entry->expr));
    if ((key_type == TEXTOID || key_type == VARCHAROID)
            ? !OidIsValid(sort->collations[i])
            : !VecSupportedGroupKey(entry->expr, true))
      return nullptr;
    spec.collation = sort->collations[i];
    expressions = lappend(expressions, VecExpressionSpecNode(spec));
    char *name = get_opname(sort->sortOperators[i]);
    if (name == nullptr ||
        (strcmp(name, "<") != 0 && strcmp(name, ">") != 0))
      return nullptr;
    sources = lappend_int(sources, column);
    descending = lappend(descending, makeBoolean(strcmp(name, ">") == 0));
    nulls_first = lappend(nulls_first, makeBoolean(sort->nullsFirst[i]));
  }

  auto custom = reinterpret_cast<CustomScan *>(
      VecRewriteNode(reinterpret_cast<Node *>(scan), &topk_context));
  if (custom->scan.plan.qual != NIL) return nullptr;
  List *filters = custom->custom_private == NIL
                      ? NIL
                      : static_cast<List *>(list_nth(custom->custom_private, 4));
  custom->custom_private =
      list_make5(makeInteger(VEC_TOPK_REGION), makeInteger(0), makeInteger(0),
                 sources, filters);
  custom->custom_private = lappend(custom->custom_private, copyObject(count));
  custom->custom_private = lappend(custom->custom_private, descending);
  custom->custom_private = lappend(custom->custom_private, nulls_first);
  custom->custom_private = lappend(custom->custom_private, expressions);
  custom->scan.plan.plan_rows =
      Min(scan->scan.plan.plan_rows, DatumGetInt64(count->constvalue));
  return custom;
}

Plan *VecSelectiveScanRegion(SeqScan *scan, VecPlanContext *context) {
  if (scan->scan.plan.qual == NIL ||
      contain_volatile_functions(
          reinterpret_cast<Node *>(scan->scan.plan.targetlist)))
    return nullptr;
  ListCell *projection_cell;
  foreach (projection_cell, scan->scan.plan.targetlist) {
    auto entry = static_cast<TargetEntry *>(lfirst(projection_cell));
    if (VecSourceColumn(entry->expr, scan, scan->scan.plan.targetlist) == 0)
      return nullptr;
  }

  Relation relation = nullptr;
  const char *reason = VecScanRefusal(context, scan, &relation);
  if (relation != nullptr) {
    if (reason == nullptr &&
        !pax::vec::CompileFilter(scan->scan.plan.qual,
                                 RelationGetDescr(relation), {}, true, true))
      reason = "selective scan contains an unsupported filter";
    table_close(relation, NoLock);
  }
  if (reason != nullptr) return nullptr;

  VecPlanContext filter_context = *context;
  filter_context.allow_deterministic_text_equality = true;
  filter_context.allow_deterministic_text_like = true;
  auto custom = reinterpret_cast<CustomScan *>(
      VecRewriteNode(reinterpret_cast<Node *>(scan), &filter_context));
  if (custom->scan.plan.qual != NIL || custom->custom_private == NIL)
    return nullptr;
  List *filters = static_cast<List *>(list_nth(custom->custom_private, 4));
  custom->custom_private =
      list_make5(makeInteger(VEC_FILTER_REGION), makeInteger(0), makeInteger(0),
                 NIL, filters);
  return reinterpret_cast<Plan *>(custom);
}

Plan *VecRewritePlan(Plan *plan, VecPlanContext *context) {
  if (plan == nullptr) return nullptr;
  if (IsA(plan, Limit)) {
    auto limit = reinterpret_cast<Limit *>(plan);
    Sort *sort = nullptr;
    Plan *sort_node = limit->plan.lefttree;
    if (sort_node != nullptr && IsA(sort_node, Motion))
      sort_node = sort_node->lefttree;
    while (sort_node != nullptr && IsA(sort_node, Result) &&
           sort_node->qual == NIL)
      sort_node = sort_node->lefttree;
    if (sort_node != nullptr && IsA(sort_node, Sort))
      sort = reinterpret_cast<Sort *>(sort_node);
    auto custom = VecTopKRegion(sort, limit, context);
    if (custom != nullptr) {
      if (context->apply) sort->plan.lefttree = reinterpret_cast<Plan *>(custom);
      return plan;
    }
  }
  if (IsA(plan, Agg)) {
    auto region = VecAggregateRegion(reinterpret_cast<Agg *>(plan), context);
    if (region != nullptr) return reinterpret_cast<Plan *>(region);
  }
  if (IsA(plan, SeqScan)) {
    auto region = VecSelectiveScanRegion(reinterpret_cast<SeqScan *>(plan), context);
    if (region != nullptr) return region;
    return reinterpret_cast<Plan *>(
        VecRewriteNode(reinterpret_cast<Node *>(plan), context));
  }

  ListCell *lc;
  if (IsA(plan, Append)) {
    foreach (lc, ((Append *)plan)->appendplans) {
      Plan *child = VecRewritePlan(static_cast<Plan *>(lfirst(lc)), context);
      if (context->apply) lfirst(lc) = child;
    }
  } else if (IsA(plan, MergeAppend)) {
    foreach (lc, ((MergeAppend *)plan)->mergeplans) {
      Plan *child = VecRewritePlan(static_cast<Plan *>(lfirst(lc)), context);
      if (context->apply) lfirst(lc) = child;
    }
  } else if (IsA(plan, SubqueryScan)) {
    auto subquery = reinterpret_cast<SubqueryScan *>(plan);
    Plan *child = VecRewritePlan(subquery->subplan, context);
    if (context->apply) subquery->subplan = child;
  } else {
    Plan *left = VecRewritePlan(plan->lefttree, context);
    Plan *right = VecRewritePlan(plan->righttree, context);
    if (context->apply) {
      plan->lefttree = left;
      plan->righttree = right;
    }
  }
  return plan;
}

int VecSourceColumn(const Expr *input, SeqScan *scan, List *input_tlist) {
  auto expr = const_cast<Expr *>(input);
  while (expr != nullptr && IsA(expr, RelabelType))
    expr = reinterpret_cast<RelabelType *>(expr)->arg;
  if (expr == nullptr || !IsA(expr, Var)) return 0;
  auto var = reinterpret_cast<Var *>(expr);
  if (var->varno == static_cast<int>(scan->scan.scanrelid))
    return var->varattno > 0 ? var->varattno : 0;
  if ((var->varno != OUTER_VAR && var->varno != INNER_VAR) ||
      var->varattno <= 0 || var->varattno > list_length(input_tlist))
    return 0;
  auto entry = static_cast<TargetEntry *>(
      list_nth(input_tlist, var->varattno - 1));
  return VecSourceColumn(entry->expr, scan, scan->scan.plan.targetlist);
}

bool VecSupportedGroupKey(Expr *expr, bool order_sensitive) {
  Oid type = exprType(reinterpret_cast<Node *>(expr));
  switch (type) {
    case BOOLOID:
    case CHAROID:
    case INT2OID:
    case INT4OID:
    case INT8OID:
    case FLOAT4OID:
    case FLOAT8OID:
    case DATEOID:
    case TIMESTAMPOID:
    case TIMESTAMPTZOID:
      return true;
    case TEXTOID:
    case VARCHAROID:
      return order_sensitive
                 ? lc_collate_is_c(exprCollation(reinterpret_cast<Node *>(expr)))
                 : get_collation_isdeterministic(
                       exprCollation(reinterpret_cast<Node *>(expr)));
    default:
      return false;
  }
}

bool VecTextConstant(Expr *expr, std::string *value) {
  if (expr == nullptr || !IsA(expr, Const)) return false;
  auto constant = reinterpret_cast<Const *>(expr);
  if (constant->consttype != TEXTOID || constant->constisnull) return false;
  char *cstring = text_to_cstring(DatumGetTextPP(constant->constvalue));
  *value = cstring;
  pfree(cstring);
  return true;
}

bool VecIntegerConstant(Expr *expr, int64 *value) {
  while (expr != nullptr && IsA(expr, RelabelType))
    expr = reinterpret_cast<RelabelType *>(expr)->arg;
  if (expr == nullptr || !IsA(expr, Const)) return false;
  auto constant = reinterpret_cast<Const *>(expr);
  if (constant->constisnull) return false;
  switch (constant->consttype) {
    case INT2OID:
      *value = DatumGetInt16(constant->constvalue);
      return true;
    case INT4OID:
      *value = DatumGetInt32(constant->constvalue);
      return true;
    case INT8OID:
      *value = DatumGetInt64(constant->constvalue);
      return true;
    default:
      return false;
  }
}

Node *VecResolveScanExpression(Node *node, void *opaque) {
  if (node == nullptr) return nullptr;
  auto scan = static_cast<SeqScan *>(opaque);
  if (IsA(node, Var)) {
    auto var = reinterpret_cast<Var *>(node);
    if ((var->varno == OUTER_VAR || var->varno == INNER_VAR) &&
        var->varattno > 0 &&
        var->varattno <= list_length(scan->scan.plan.targetlist)) {
      auto input = static_cast<TargetEntry *>(
          list_nth(scan->scan.plan.targetlist, var->varattno - 1));
      return reinterpret_cast<Node *>(copyObject(input->expr));
    }
  }
  return expression_tree_mutator(node, VecResolveScanExpression, opaque);
}

int VecCompileArithmetic(OpExpr *expr, SeqScan *scan, List *input_tlist,
                         pax::vec::ExpressionSpec *spec) {
  if (list_length(expr->args) != 2 ||
      get_func_namespace(get_opcode(expr->opno)) != PG_CATALOG_NAMESPACE)
    return 0;
  char *name = get_opname(expr->opno);
  if (name == nullptr) return 0;
  pax::vec::ExpressionOp op;
  if (strcmp(name, "+") == 0)
    op = pax::vec::ExpressionOp::kAdd;
  else if (strcmp(name, "-") == 0)
    op = pax::vec::ExpressionOp::kSubtract;
  else if (strcmp(name, "*") == 0)
    op = pax::vec::ExpressionOp::kMultiply;
  else
    return 0;

  auto left = static_cast<Expr *>(linitial(expr->args));
  auto right = static_cast<Expr *>(lsecond(expr->args));
  Oid source_type = exprType(reinterpret_cast<Node *>(left));
  Oid output_type = exprType(reinterpret_cast<Node *>(expr));
  if ((source_type != INT2OID && source_type != INT4OID &&
       source_type != INT8OID) ||
      (output_type != INT2OID && output_type != INT4OID &&
       output_type != INT8OID))
    return 0;

  int64 constant;
  bool constant_left = VecIntegerConstant(left, &constant);
  auto column_expr = constant_left ? right : left;
  if (!constant_left && !VecIntegerConstant(right, &constant)) return 0;
  int column = VecSourceColumn(column_expr, scan, input_tlist);
  if (column == 0) return 0;

  spec->op = op;
  spec->source_type = source_type;
  spec->output_type = output_type;
  spec->function = get_opcode(expr->opno);
  spec->collation = expr->inputcollid;
  spec->constant = constant;
  spec->constant_left = constant_left;
  return column;
}

int VecCompileExpression(Expr *expr, SeqScan *scan, List *input_tlist,
                         pax::vec::ExpressionSpec *spec) {
  (void)input_tlist;
  *spec = pax::vec::ExpressionSpec();
  expr = reinterpret_cast<Expr *>(
      VecResolveScanExpression(reinterpret_cast<Node *>(expr), scan));
  if (IsA(expr, OpExpr))
    return VecCompileArithmetic(reinterpret_cast<OpExpr *>(expr), scan,
                                input_tlist, spec);
  if (!IsA(expr, FuncExpr)) {
    spec->output_type = exprType(reinterpret_cast<Node *>(expr));
    return VecSourceColumn(expr, scan, input_tlist);
  }

  spec->output_type = exprType(reinterpret_cast<Node *>(expr));
  auto function = reinterpret_cast<FuncExpr *>(expr);
  char *name = get_func_name(function->funcid);
  if (name == nullptr || get_func_namespace(function->funcid) != PG_CATALOG_NAMESPACE)
    return 0;
  int argc = list_length(function->args);
  if (strcmp(name, "length") == 0 && argc == 1 &&
      exprType(reinterpret_cast<Node *>(expr)) == INT4OID) {
    auto input = static_cast<Expr *>(linitial(function->args));
    Oid source_type = exprType(reinterpret_cast<Node *>(input));
    if (source_type != TEXTOID && source_type != VARCHAROID)
      return 0;
    int column = VecSourceColumn(input, scan, scan->scan.plan.targetlist);
    if (column != 0) {
      spec->op = pax::vec::ExpressionOp::kLength;
      spec->source_type = source_type;
    }
    return column;
  }

  if (strcmp(name, "date_trunc") == 0 && argc == 2) {
    auto input = static_cast<Expr *>(lsecond(function->args));
    Oid source_type = exprType(reinterpret_cast<Node *>(input));
    if ((source_type != TIMESTAMPOID && source_type != TIMESTAMPTZOID) ||
        !VecTextConstant(static_cast<Expr *>(linitial(function->args)),
                         &spec->argument))
      return 0;
    int column = VecSourceColumn(input, scan, scan->scan.plan.targetlist);
    if (column != 0) {
      spec->op = pax::vec::ExpressionOp::kDateTrunc;
      spec->source_type = source_type;
      spec->function = function->funcid;
      spec->collation = function->inputcollid;
    }
    return column;
  }

  if ((strcmp(name, "date_part") == 0 || strcmp(name, "extract") == 0) &&
      argc == 2 && exprType(reinterpret_cast<Node *>(expr)) == NUMERICOID) {
    auto input = static_cast<Expr *>(lsecond(function->args));
    Oid source_type = exprType(reinterpret_cast<Node *>(input));
    if ((source_type != TIMESTAMPOID && source_type != TIMESTAMPTZOID) ||
        !VecTextConstant(static_cast<Expr *>(linitial(function->args)),
                         &spec->argument) ||
        pg_strcasecmp(spec->argument.c_str(), "minute") != 0)
      return 0;
    int column = VecSourceColumn(input, scan, scan->scan.plan.targetlist);
    if (column != 0) {
      spec->op = pax::vec::ExpressionOp::kDatePartMinute;
      spec->source_type = source_type;
      spec->function = function->funcid;
      spec->collation = function->inputcollid;
    }
    return column;
  }

  if (strcmp(name, "regexp_replace") == 0 && (argc == 3 || argc == 4)) {
    auto input = static_cast<Expr *>(linitial(function->args));
    Oid source_type = exprType(reinterpret_cast<Node *>(input));
    if ((source_type != TEXTOID && source_type != VARCHAROID) ||
        !VecTextConstant(static_cast<Expr *>(lsecond(function->args)),
                         &spec->argument) ||
        !VecTextConstant(static_cast<Expr *>(lthird(function->args)),
                         &spec->replacement))
      return 0;
    if (argc == 4 &&
        !VecTextConstant(static_cast<Expr *>(lfourth(function->args)),
                         &spec->flags))
      return 0;
    int column = VecSourceColumn(input, scan, scan->scan.plan.targetlist);
    if (column != 0) {
      spec->op = pax::vec::ExpressionOp::kRegexpReplace;
      spec->source_type = source_type;
      spec->function = function->funcid;
      spec->collation = function->inputcollid;
      spec->has_flags = argc == 4;
    }
    return column;
  }
  return 0;
}

List *VecExpressionSpecNode(const pax::vec::ExpressionSpec &spec) {
  List *result = list_make1(makeInteger(static_cast<int>(spec.op)));
  result = lappend(result, makeInteger(spec.source_type));
  result = lappend(result, makeInteger(spec.output_type));
  result = lappend(result, makeInteger(spec.function));
  result = lappend(result, makeInteger(spec.collation));
  result = lappend(result, makeString(pstrdup(spec.argument.c_str())));
  result = lappend(result, makeString(pstrdup(spec.replacement.c_str())));
  result = lappend(result, makeString(pstrdup(spec.flags.c_str())));
  result = lappend(result, makeBoolean(spec.has_flags));
  if (spec.op == pax::vec::ExpressionOp::kAdd ||
      spec.op == pax::vec::ExpressionOp::kSubtract ||
      spec.op == pax::vec::ExpressionOp::kMultiply) {
    result = lappend(result, makeString(psprintf("%lld", (long long)spec.constant)));
    result = lappend(result, makeBoolean(spec.constant_left));
  }
  return result;
}

pax::vec::ExpressionSpec VecExpressionSpecValue(Node *node) {
  List *items = reinterpret_cast<List *>(node);
  pax::vec::ExpressionSpec spec;
  spec.op = static_cast<pax::vec::ExpressionOp>(intVal(list_nth(items, 0)));
  spec.source_type = intVal(list_nth(items, 1));
  spec.output_type = intVal(list_nth(items, 2));
  spec.function = intVal(list_nth(items, 3));
  spec.collation = intVal(list_nth(items, 4));
  spec.argument = strVal(list_nth(items, 5));
  spec.replacement = strVal(list_nth(items, 6));
  spec.flags = strVal(list_nth(items, 7));
  spec.has_flags = boolVal(list_nth(items, 8));
  if (spec.op == pax::vec::ExpressionOp::kAdd ||
      spec.op == pax::vec::ExpressionOp::kSubtract ||
      spec.op == pax::vec::ExpressionOp::kMultiply) {
    spec.constant = std::stoll(strVal(list_nth(items, 9)));
    spec.constant_left = boolVal(list_nth(items, 10));
  }
  return spec;
}

bool VecSupportedAggregate(Aggref *aggref) {
  if (aggref->aggfilter != nullptr || aggref->aggorder != NIL ||
      aggref->aggdirectargs != NIL || !OidIsValid(aggref->aggtranstype))
    return false;
  if (aggref->aggstar) return aggref->args == NIL;
  if (list_length(aggref->args) != 1) return false;

  char *name = get_func_name(aggref->aggfnoid);
  if (name == nullptr ||
      get_func_namespace(aggref->aggfnoid) != PG_CATALOG_NAMESPACE ||
      (aggref->aggdistinct != NIL && strcmp(name, "count") != 0))
    return false;
  auto arg = static_cast<TargetEntry *>(linitial(aggref->args));
  Oid type = exprType(reinterpret_cast<Node *>(arg->expr));
  if (strcmp(name, "count") == 0)
    return aggref->aggdistinct == NIL ||
           VecSupportedGroupKey(arg->expr, false);
  if (strcmp(name, "avg") == 0 || strcmp(name, "sum") == 0) {
    if (type == INT2OID || type == INT4OID || type == FLOAT4OID ||
        type == FLOAT8OID)
      return true;
#ifdef HAVE_INT128
    return type == INT8OID;
#else
    return false;
#endif
  }
  if (strcmp(name, "min") == 0 || strcmp(name, "max") == 0)
    return type == INT2OID || type == INT4OID || type == INT8OID ||
           type == FLOAT4OID || type == FLOAT8OID || type == DATEOID ||
           type == TIMESTAMPOID || type == TIMESTAMPTZOID ||
           (type == TEXTOID && OidIsValid(aggref->inputcollid));
  return false;
}

CustomScan *VecMakeAggregate(SeqScan *scan, List *partial_tlist,
                             List *source_columns, List *expressions,
                             int num_keys, bool final_states,
                             VecPlanContext *context) {
  auto custom = reinterpret_cast<CustomScan *>(
      VecRewriteNode(reinterpret_cast<Node *>(scan), context));
  List *filters = custom->custom_private == NIL
                      ? NIL
                      : static_cast<List *>(list_nth(custom->custom_private, 4));
  int num_aggs = list_length(partial_tlist) - num_keys;
  custom->custom_private =
      list_make5(makeInteger(VEC_AGG_REGION), makeInteger(num_keys),
                 makeInteger(num_aggs), source_columns, filters);
  custom->custom_private = lappend(custom->custom_private, makeBoolean(final_states));
  custom->custom_private = lappend(custom->custom_private, makeInteger(0));
  custom->custom_private = lappend(custom->custom_private, makeInteger(0));
  custom->custom_private = lappend(custom->custom_private, expressions);
  custom->custom_scan_tlist = copyObject(partial_tlist);
  for (int i = 0; i < num_keys; i++) {
    auto entry = static_cast<TargetEntry *>(
        list_nth(custom->custom_scan_tlist, i));
    int column = list_nth_int(source_columns, i);
    auto spec = VecExpressionSpecValue(
        static_cast<Node *>(list_nth(expressions, i)));
    if (spec.op == pax::vec::ExpressionOp::kDirect) {
      entry->expr = reinterpret_cast<Expr *>(makeVar(
          scan->scan.scanrelid, column,
          exprType(reinterpret_cast<Node *>(entry->expr)),
          exprTypmod(reinterpret_cast<Node *>(entry->expr)),
          exprCollation(reinterpret_cast<Node *>(entry->expr)), 0));
    } else {
      entry->expr = reinterpret_cast<Expr *>(
          VecResolveScanExpression(reinterpret_cast<Node *>(entry->expr), scan));
    }
  }
  for (int i = 0; i < num_aggs; i++) {
    auto entry = static_cast<TargetEntry *>(
        list_nth(custom->custom_scan_tlist, num_keys + i));
    auto aggref = reinterpret_cast<Aggref *>(entry->expr);
    if (aggref->aggstar) continue;
    int column = list_nth_int(source_columns, num_keys + i);
    auto original_arg = static_cast<TargetEntry *>(linitial(aggref->args));
    auto spec = VecExpressionSpecValue(static_cast<Node *>(
        list_nth(expressions, num_keys + i)));
    if (spec.op == pax::vec::ExpressionOp::kDirect) {
      Oid type = exprType(reinterpret_cast<Node *>(original_arg->expr));
      aggref->args = list_make1(makeTargetEntry(
          reinterpret_cast<Expr *>(makeVar(
              scan->scan.scanrelid, column, type,
              exprTypmod(reinterpret_cast<Node *>(original_arg->expr)),
              aggref->inputcollid, 0)),
          1, nullptr, false));
    } else {
      aggref->args = list_make1(makeTargetEntry(
          reinterpret_cast<Expr *>(VecResolveScanExpression(
              reinterpret_cast<Node *>(original_arg->expr), scan)),
          1, nullptr, false));
    }
  }
  custom->scan.plan.targetlist = NIL;
  int index = 1;
  ListCell *lc;
  foreach (lc, partial_tlist) {
    auto entry = static_cast<TargetEntry *>(lfirst(lc));
    custom->scan.plan.targetlist = lappend(
        custom->scan.plan.targetlist,
        makeTargetEntry(reinterpret_cast<Expr *>(makeVar(
                            INDEX_VAR, index, exprType((Node *)entry->expr),
                            exprTypmod((Node *)entry->expr),
                            exprCollation((Node *)entry->expr), 0)),
                        index,
                        entry->resname != nullptr ? pstrdup(entry->resname)
                                                  : nullptr,
                        false));
    index++;
  }
  custom->scan.plan.plan_rows =
      num_keys == 0 ? 1 : Max(scan->scan.plan.plan_rows, 1);
  custom->scan.plan.plan_width = 8 * list_length(partial_tlist);
  return custom;
}

Plan *VecAggregateRegion(Agg *agg, VecPlanContext *context) {
  if ((agg->aggsplit != AGGSPLIT_INITIAL_SERIAL &&
       agg->aggsplit != AGGSPLIT_SIMPLE) ||
      agg->plan.lefttree == nullptr || !IsA(agg->plan.lefttree, SeqScan))
    return nullptr;
  if ((agg->aggstrategy != AGG_PLAIN && agg->aggstrategy != AGG_HASHED &&
       agg->aggstrategy != AGG_SORTED && agg->aggstrategy != AGG_MIXED) ||
      agg->groupingSets != NIL || agg->chain != NIL || agg->plan.qual != NIL ||
      (agg->numCols == 0) != (agg->aggstrategy == AGG_PLAIN))
    return nullptr;

  auto scan = reinterpret_cast<SeqScan *>(agg->plan.lefttree);
  if (contain_volatile_functions(
          reinterpret_cast<Node *>(scan->scan.plan.targetlist)))
    return nullptr;

  VecPlanContext aggregate_context = *context;
  aggregate_context.allow_deterministic_text_equality = true;
  aggregate_context.allow_deterministic_text_like = true;
  Relation relation = nullptr;
  const char *reason = VecScanRefusal(context, scan, &relation);
  if (relation != nullptr) {
    if (reason == nullptr && scan->scan.plan.qual != NIL &&
        !pax::vec::CompileFilter(scan->scan.plan.qual,
                                 RelationGetDescr(relation), {}, true, true))
      reason = "aggregate input contains an unsupported filter";
    table_close(relation, NoLock);
  }
  if (reason != nullptr) return nullptr;

  List *source_columns = NIL;
  List *key_expressions = NIL;
  List *aggregate_expressions = NIL;
  List *aggregates = NIL;
  List *input_tlist = scan->scan.plan.targetlist;

  ListCell *lc;
  foreach (lc, agg->plan.targetlist) {
    auto entry = static_cast<TargetEntry *>(lfirst(lc));
    if (IsA(entry->expr, Aggref))
      aggregates = lappend(aggregates, entry->expr);
    else if (!IsA(entry->expr, Var) && entry->resno > agg->numCols)
      return nullptr;
  }
  if (aggregates == NIL && agg->numCols == 0) return nullptr;
  if (agg->aggstrategy == AGG_SORTED && aggregates != NIL) return nullptr;
  if (list_length(agg->plan.targetlist) !=
      agg->numCols + list_length(aggregates))
    return nullptr;

  for (int i = 0; i < agg->numCols; i++) {
    if (agg->grpColIdx[i] <= 0 ||
        agg->grpColIdx[i] > list_length(input_tlist))
      return nullptr;
    auto input = static_cast<TargetEntry *>(list_nth(agg->plan.targetlist, i));
    pax::vec::ExpressionSpec spec;
    int column = VecCompileExpression(input->expr, scan, input_tlist, &spec);
    if (column == 0 ||
        (!VecSupportedGroupKey(input->expr, false) &&
         spec.op != pax::vec::ExpressionOp::kDatePartMinute))
      return nullptr;
    source_columns = lappend_int(source_columns, column);
    key_expressions = lappend(key_expressions, VecExpressionSpecNode(spec));
  }

  foreach (lc, aggregates) {
    auto aggref = reinterpret_cast<Aggref *>(lfirst(lc));
    if (agg->aggsplit == AGGSPLIT_SIMPLE) {
      char *name = get_func_name(aggref->aggfnoid);
      if (name == nullptr ||
          (strcmp(name, "count") != 0 && strcmp(name, "sum") != 0 &&
           strcmp(name, "avg") != 0 && strcmp(name, "min") != 0 &&
           strcmp(name, "max") != 0) ||
          aggref->aggdistinct != NIL)
        return nullptr;
    }
    if (!VecSupportedAggregate(aggref) ||
        (agg->numCols > 0 && aggref->aggdistinct != NIL))
      return nullptr;
    int column = 0;
    pax::vec::ExpressionSpec spec;
    if (!aggref->aggstar) {
      auto arg = static_cast<TargetEntry *>(linitial(aggref->args));
      column = VecCompileExpression(arg->expr, scan, input_tlist, &spec);
      if (column == 0) return nullptr;
    }
    aggregate_expressions =
        lappend(aggregate_expressions, VecExpressionSpecNode(spec));
    source_columns = lappend_int(source_columns, column);
  }

  List *expressions = list_concat(key_expressions, aggregate_expressions);
  return reinterpret_cast<Plan *>(VecMakeAggregate(
      scan, agg->plan.targetlist, source_columns, expressions, agg->numCols,
      agg->aggsplit == AGGSPLIT_SIMPLE, &aggregate_context));
}

PlannedStmt *VecPlanner(Query *parse, const char *query_string,
                        int cursor_options, ParamListInfo bound_params,
                        OptimizerOptions *optimizer_options) {
  PlannedStmt *stmt;
  if (prev_planner_hook)
    stmt = prev_planner_hook(parse, query_string, cursor_options, bound_params,
                             optimizer_options);
  else
    stmt = standard_planner(parse, query_string, cursor_options, bound_params,
                            optimizer_options);

  if (vec_exec_mode == VEC_EXEC_OFF || stmt->commandType != CMD_SELECT ||
      stmt->rowMarks != NIL || stmt->subplans != NIL)
    return stmt;
  if (parse->hasRowSecurity) {
    if (vec_exec_mode == VEC_EXEC_EXPLAIN)
      ereport(INFO, errmsg("vec_exec: plan remains stock: row security is present"));
    return stmt;
  }

  VecPlanContext context{stmt, nullptr, vec_exec_mode == VEC_EXEC_ON};
  const char *reason = VecPlanRefusal(stmt->planTree, &context);
  if (reason != nullptr) {
    if (vec_exec_mode == VEC_EXEC_EXPLAIN)
      ereport(INFO, errmsg("vec_exec: plan remains stock: %s", reason));
    return stmt;
  }

  Plan *rewritten = VecRewritePlan(stmt->planTree, &context);
  if (vec_exec_mode == VEC_EXEC_ON) stmt->planTree = rewritten;
  return stmt;
}

void VecReleaseBatch(VecScanState *state) {
  if (state->batch.release != nullptr) {
    state->batch.release(&state->batch);
    state->batch.release = nullptr;
  }
  if (state->schema.release != nullptr) {
    state->schema.release(&state->schema);
    state->schema.release = nullptr;
  }
  state->next_row = 0;
  state->checked = false;
}

bool VecNextBatch(VecScanState *state) {
  VecReleaseBatch(state);
  auto scan = PaxScanDesc::ToDesc(state->scan);
  auto batch = scan->ReadBatch();
  if (batch == nullptr) {
    state->eof = true;
    return false;
  }

  auto status = arrow::ExportRecordBatch(*batch, &state->batch, &state->schema);
  CBDB_CHECK(status.ok(), cbdb::CException::kExTypeArrowExportError,
             status.ToString());

  const auto &projection = scan->GetColumnProjectionIndex();
  CBDB_CHECK(state->schema.n_children == static_cast<int64>(projection.size()),
             cbdb::CException::kExTypeSchemaNotMatch,
             "PAX batch projection does not match the scan");
  for (size_t i = 0; i < projection.size(); i++) {
    if (projection[i] == SelfItemPointerAttributeNumber) continue;
    auto attr = TupleDescAttr(
        RelationGetDescr(state->css.ss.ss_currentRelation), projection[i]);
    DlErrCode rc = dl_arrow_decode_check(state->schema.children[i],
                                         attr->atttypid, attr->atttypmod,
                                         nullptr);
    if (rc != DL_OK) dl_error_report(ERROR, rc, "check a PAX batch column");
  }
  if (state->filter) state->filter->Evaluate(state->batch, state->selection);
  return state->batch.length > 0;
}

TupleTableSlot *VecAccess(VecScanState *state) {
  TupleTableSlot *slot = state->css.ss.ss_ScanTupleSlot;
  auto scan = PaxScanDesc::ToDesc(state->scan);

  for (;;) {
    while (!state->eof && state->next_row >= state->batch.length) {
      if (!VecNextBatch(state)) break;
    }
    if (state->eof) return ExecClearTuple(slot);
    if (!state->filter || state->selection[state->next_row]) break;
    state->next_row++;
  }

  const auto &projection = scan->GetColumnProjectionIndex();
  ExecClearTuple(slot);
  MemoryContext old_context = MemoryContextSwitchTo(
      state->css.ss.ps.ps_ExprContext->ecxt_per_tuple_memory);
  for (size_t i = 0; i < projection.size(); i++) {
    int index = projection[i];
    auto attr = TupleDescAttr(RelationGetDescr(state->css.ss.ss_currentRelation),
                              index);
    DlErrCode rc = dl_arrow_decode_value(
        state->schema.children[i], state->batch.children[i], state->next_row,
        attr->atttypid, DL_ARROW_POSTGRES_EPOCH,
        &slot->tts_values[index], &slot->tts_isnull[index]);
    if (rc != DL_OK) {
      MemoryContextSwitchTo(old_context);
      dl_error_report(ERROR, rc, "decode a PAX batch");
    }
  }
  MemoryContextSwitchTo(old_context);
  state->next_row++;
  ExecStoreVirtualTuple(slot);
  return slot;
}

TupleTableSlot *VecTopKAccess(VecScanState *state) {
  TupleTableSlot *slot = state->css.ss.ss_ScanTupleSlot;
  if (!state->results_ready) {
    while (!state->eof) {
      CHECK_FOR_INTERRUPTS();
      if (VecNextBatch(state))
        state->topk->Push(state->batch,
                          state->filter ? &state->selection : nullptr);
    }
    state->topk_rowids = state->topk->Finish();
    std::sort(state->topk_rowids.begin(), state->topk_rowids.end());
    state->result_index = 0;
    state->results_ready = true;
    state->fetch = CCPaxAccessMethod::IndexFetchBegin(
        state->css.ss.ss_currentRelation);
  }
  while (state->result_index < state->topk_rowids.size()) {
    uint64 encoded = state->topk_rowids[state->result_index++];
    ItemPointerData tid;
    tid.ip_blkid.bi_hi = (encoded >> 48) & 0xffff;
    tid.ip_blkid.bi_lo = (encoded >> 32) & 0xffffffff;
    tid.ip_posid = encoded & 0xffff;
    if (!CCPaxAccessMethod::IndexFetchTuple(
            state->fetch, &tid, state->fetch_snapshot, slot, nullptr, nullptr))
      elog(ERROR, "PAX rowid failed visibility recheck during late materialization");
    return slot;
  }
  return ExecClearTuple(slot);
}

bool VecRecheck(ScanState *, TupleTableSlot *) { return true; }

Node *VecCreateState(CustomScan *) {
  auto state = reinterpret_cast<VecScanState *>(
      newNode(sizeof(VecScanState), T_CustomScanState));
  new (state) VecScanState;
  state->css.methods = &vec_exec_methods;
  return reinterpret_cast<Node *>(state);
}

void VecInitializeEngine(VecScanState *state) {
  if (state->kind != VEC_AGG_REGION) return;
  auto plan = reinterpret_cast<CustomScan *>(state->css.ss.ps.plan);
  auto scan = PaxScanDesc::ToDesc(state->scan);
  const auto &projection = scan->GetColumnProjectionIndex();
  state->child_columns.clear();
  for (int column : state->source_columns) {
    int child = 0;
    if (column > 0) {
      auto found = std::find(projection.begin(), projection.end(), column - 1);
      CBDB_CHECK(found != projection.end(), cbdb::CException::kExTypeLogicError,
                 "aggregate source column is missing from the PAX projection");
      child = found - projection.begin();
    }
    state->child_columns.push_back(child);
  }

  std::vector<pax::vec::KeySpec> keys;
  std::vector<pax::vec::AggregateSpec> aggregates;
  List *expressions = static_cast<List *>(list_nth(plan->custom_private, 8));
  for (int i = 0; i < state->num_keys; i++) {
    auto entry = static_cast<TargetEntry *>(
        list_nth(plan->custom_scan_tlist, i));
    keys.push_back({exprType(reinterpret_cast<Node *>(entry->expr)),
                    exprTypmod(reinterpret_cast<Node *>(entry->expr)), i,
                    VecExpressionSpecValue(static_cast<Node *>(
                        list_nth(expressions, i)))});
  }
  for (int i = 0; i < state->num_aggs; i++) {
    auto entry = static_cast<TargetEntry *>(
        list_nth(plan->custom_scan_tlist, state->num_keys + i));
    auto aggref = reinterpret_cast<Aggref *>(entry->expr);
    char *name = get_func_name(aggref->aggfnoid);
    pax::vec::AggregateOp op;
    if (strcmp(name, "count") == 0)
      op = aggref->aggstar
               ? pax::vec::AggregateOp::kCountStar
               : aggref->aggdistinct != NIL
                     ? pax::vec::AggregateOp::kCountDistinct
                     : pax::vec::AggregateOp::kCount;
    else if (strcmp(name, "sum") == 0)
      op = pax::vec::AggregateOp::kSum;
    else if (strcmp(name, "avg") == 0)
      op = pax::vec::AggregateOp::kAvg;
    else if (strcmp(name, "min") == 0)
      op = pax::vec::AggregateOp::kMin;
    else
      op = pax::vec::AggregateOp::kMax;
    Oid input_type = InvalidOid;
    if (!aggref->aggstar) {
      auto arg = static_cast<TargetEntry *>(linitial(aggref->args));
      input_type = exprType(reinterpret_cast<Node *>(arg->expr));
    }
    HeapTuple tuple = SearchSysCache1(AGGFNOID,
                                      ObjectIdGetDatum(aggref->aggfnoid));
    if (!HeapTupleIsValid(tuple))
      elog(ERROR, "cache lookup failed for aggregate %u", aggref->aggfnoid);
    Oid serial = reinterpret_cast<Form_pg_aggregate>(GETSTRUCT(tuple))->aggserialfn;
    Oid final = reinterpret_cast<Form_pg_aggregate>(GETSTRUCT(tuple))->aggfinalfn;
    ReleaseSysCache(tuple);
    pax::vec::AggregateSpec aggregate{
        op, input_type, state->num_keys + i, serial,
        VecExpressionSpecValue(static_cast<Node *>(
            list_nth(expressions, state->num_keys + i)))};
    aggregate.collation = aggref->inputcollid;
    aggregate.final_function = final;
    aggregates.push_back(std::move(aggregate));
  }
  state->engine = pax::vec::OpenNativeEngine(
      aggregates, keys, static_cast<Size>(work_mem) * 1024,
      boolVal(list_nth(plan->custom_private, 5)));
  state->result_index = 0;
  state->result_count = 0;
  state->results_ready = false;
}

void VecInitializeTopK(VecScanState *state) {
  auto plan = reinterpret_cast<CustomScan *>(state->css.ss.ps.plan);
  auto scan = PaxScanDesc::ToDesc(state->scan);
  const auto &projection = scan->GetColumnProjectionIndex();
  state->child_columns.clear();
  for (int column : state->source_columns) {
    auto found = std::find(projection.begin(), projection.end(), column - 1);
    CBDB_CHECK(found != projection.end(), cbdb::CException::kExTypeLogicError,
               "top-k source column is missing from the PAX projection");
    state->child_columns.push_back(found - projection.begin());
  }
  auto ctid = std::find(projection.begin(), projection.end(),
                        SelfItemPointerAttributeNumber);
  CBDB_CHECK(ctid != projection.end(), cbdb::CException::kExTypeLogicError,
             "top-k CTID is missing from the PAX projection");
  std::vector<pax::vec::TopKKeySpec> keys;
  List *descending = static_cast<List *>(list_nth(plan->custom_private, 6));
  List *nulls_first = static_cast<List *>(list_nth(plan->custom_private, 7));
  List *expressions = static_cast<List *>(list_nth(plan->custom_private, 8));
  for (size_t i = 0; i < state->source_columns.size(); i++) {
    auto spec = VecExpressionSpecValue(
        static_cast<Node *>(list_nth(expressions, i)));
    keys.push_back({spec.output_type, state->child_columns[i],
                    boolVal(list_nth(descending, i)),
                    boolVal(list_nth(nulls_first, i)), spec});
  }
  auto count = reinterpret_cast<Const *>(list_nth(plan->custom_private, 5));
  state->topk = pax::vec::OpenTopK(keys, ctid - projection.begin(),
                                   DatumGetInt64(count->constvalue));
  state->topk_rowids.clear();
  state->result_index = 0;
  state->results_ready = false;
}

void VecBegin(CustomScanState *base, EState *estate, int) {
  auto state = reinterpret_cast<VecScanState *>(base);
  auto plan = reinterpret_cast<CustomScan *>(state->css.ss.ps.plan);
  state->kind = plan->custom_private == NIL
                    ? VEC_SCAN_REGION
                    : intVal(linitial(plan->custom_private));
  CBDB_TRY();
  {
    List *saved_targetlist = plan->scan.plan.targetlist;
    List *saved_qual = plan->scan.plan.qual;
    List *filters = plan->custom_private == NIL
                        ? NIL
                        : static_cast<List *>(list_nth(plan->custom_private, 4));
    plan->scan.plan.qual =
        list_concat(copyObject(saved_qual), copyObject(filters));
    if (state->kind == VEC_AGG_REGION || state->kind == VEC_TOPK_REGION) {
      if (state->kind == VEC_AGG_REGION) {
        state->num_keys = intVal(list_nth(plan->custom_private, 1));
        state->num_aggs = intVal(list_nth(plan->custom_private, 2));
      }
      List *sources = static_cast<List *>(list_nth(plan->custom_private, 3));
      List *open_targetlist = NIL;
      int result_index = 1;
      ListCell *lc;
      foreach (lc, sources) {
        int column = lfirst_int(lc);
        state->source_columns.push_back(column);
        if (column == 0) continue;
        auto attr = TupleDescAttr(
            RelationGetDescr(state->css.ss.ss_currentRelation), column - 1);
        open_targetlist = lappend(
            open_targetlist,
            makeTargetEntry(reinterpret_cast<Expr *>(makeVar(
                                plan->scan.scanrelid, column, attr->atttypid,
                                attr->atttypmod, attr->attcollation, 0)),
                            result_index++, nullptr, false));
      }
      if (state->kind == VEC_TOPK_REGION)
        open_targetlist = lappend(
            open_targetlist,
            makeTargetEntry(reinterpret_cast<Expr *>(makeVar(
                                plan->scan.scanrelid,
                                SelfItemPointerAttributeNumber, TIDOID, -1,
                                InvalidOid, 0)),
                            result_index++, nullptr, false));
      plan->scan.plan.targetlist = open_targetlist;
    }
    state->scan = CCPaxAccessMethod::ScanExtractColumns(
        state->css.ss.ss_currentRelation, estate->es_snapshot, 0, nullptr,
        nullptr, &state->css.ss.ps, SO_TYPE_VECTOR);
    plan->scan.plan.targetlist = saved_targetlist;
    plan->scan.plan.qual = saved_qual;
    auto pax_scan = PaxScanDesc::ToDesc(state->scan);
    state->filter = pax::vec::CompileFilter(
        filters, RelationGetDescr(state->css.ss.ss_currentRelation),
        pax_scan->GetColumnProjectionIndex(),
        state->kind == VEC_AGG_REGION || state->kind == VEC_FILTER_REGION ||
            state->kind == VEC_TOPK_REGION,
        state->kind == VEC_TOPK_REGION || state->kind == VEC_AGG_REGION ||
            state->kind == VEC_FILTER_REGION);
    VecInitializeEngine(state);
    if (state->kind == VEC_TOPK_REGION) {
      state->fetch_snapshot = estate->es_snapshot;
      VecInitializeTopK(state);
    }
    MemoryContext old_context = MemoryContextSwitchTo(estate->es_query_cxt);
    auto cleanup = static_cast<MemoryContextCallback *>(
        palloc0(sizeof(MemoryContextCallback)));
    cleanup->func = VecCleanupCallback;
    cleanup->arg = state;
    MemoryContextRegisterResetCallback(estate->es_query_cxt, cleanup);
    MemoryContextSwitchTo(old_context);
  }
  CBDB_CATCH_DEFAULT();
  CBDB_END_TRY();
}

TupleTableSlot *VecAggregate(VecScanState *state) {
  TupleTableSlot *result = state->css.ss.ps.ps_ResultTupleSlot;
  if (!state->results_ready) {
    while (!state->eof) {
      CHECK_FOR_INTERRUPTS();
      if (VecNextBatch(state))
        state->engine->Push(state->batch, state->schema, state->child_columns,
                            state->filter ? &state->selection : nullptr);
    }
    state->result_count = state->engine->Finish();
    state->results_ready = true;
  }
  if (state->result_index >= state->result_count)
    return ExecClearTuple(result);

  ExecClearTuple(result);
  MemoryContext old_context = MemoryContextSwitchTo(
      state->css.ss.ps.ps_ExprContext->ecxt_per_tuple_memory);
  state->engine->ReadGroup(state->result_index++, result->tts_values,
                           result->tts_isnull,
                           result->tts_values + state->num_keys,
                           result->tts_isnull + state->num_keys);
  MemoryContextSwitchTo(old_context);
  result->tts_nvalid = result->tts_tupleDescriptor->natts;
  ExecStoreVirtualTuple(result);
  return result;
}

TupleTableSlot *VecExec(CustomScanState *base) {
  auto state = reinterpret_cast<VecScanState *>(base);
  CBDB_TRY();
  {
    if (state->kind == VEC_AGG_REGION) return VecAggregate(state);
    if (state->kind == VEC_TOPK_REGION)
      return ExecScan(&state->css.ss,
                      reinterpret_cast<ExecScanAccessMtd>(VecTopKAccess),
                      reinterpret_cast<ExecScanRecheckMtd>(VecRecheck));
    return ExecScan(&state->css.ss,
                    reinterpret_cast<ExecScanAccessMtd>(VecAccess),
                    reinterpret_cast<ExecScanRecheckMtd>(VecRecheck));
  }
  CBDB_CATCH_DEFAULT();
  CBDB_END_TRY();
  pg_unreachable();
}

void VecEnd(CustomScanState *base) {
  auto state = reinterpret_cast<VecScanState *>(base);
  CBDB_TRY();
  {
    VecReleaseBatch(state);
    state->engine.reset();
    state->filter.reset();
    state->topk.reset();
    if (state->fetch != nullptr) {
      CCPaxAccessMethod::IndexFetchEnd(state->fetch);
      state->fetch = nullptr;
    }
    if (state->scan != nullptr) {
      CCPaxAccessMethod::ScanEnd(state->scan);
      state->scan = nullptr;
    }
  }
  CBDB_CATCH_DEFAULT();
  CBDB_END_TRY();
}

void VecReScan(CustomScanState *base) {
  auto state = reinterpret_cast<VecScanState *>(base);
  CBDB_TRY();
  {
    VecReleaseBatch(state);
    state->eof = false;
    state->engine.reset();
    state->topk.reset();
    if (state->fetch != nullptr) {
      CCPaxAccessMethod::IndexFetchEnd(state->fetch);
      state->fetch = nullptr;
    }
    CCPaxAccessMethod::ScanRescan(state->scan, nullptr, false, false, false,
                                  false);
    VecInitializeEngine(state);
    if (state->kind == VEC_TOPK_REGION) VecInitializeTopK(state);
  }
  CBDB_CATCH_DEFAULT();
  CBDB_END_TRY();
}

void VecExplain(CustomScanState *base, List *, ExplainState *es) {
  auto state = reinterpret_cast<VecScanState *>(base);
  auto plan = reinterpret_cast<CustomScan *>(state->css.ss.ps.plan);
  int kind = plan->custom_private == NIL
                 ? VEC_SCAN_REGION
                 : intVal(linitial(plan->custom_private));
  bool has_filter = plan->custom_private != NIL &&
                    list_nth(plan->custom_private, 4) != nullptr;
  std::string operators = "VecScan(pax)";
  if (has_filter) operators += " -> VecFilter";
  if (kind == VEC_AGG_REGION) {
    int num_keys = intVal(list_nth(plan->custom_private, 1));
    int num_aggs = intVal(list_nth(plan->custom_private, 2));
    if (num_aggs == 0)
      operators += " -> VecDistinct";
    else
      operators += num_keys > 0 ? " -> VecHashAgg(" : " -> VecAgg(";
    for (int i = 0; i < num_aggs; i++) {
      auto entry = static_cast<TargetEntry *>(
          list_nth(plan->custom_scan_tlist, num_keys + i));
      auto aggref = reinterpret_cast<Aggref *>(entry->expr);
      if (i > 0) operators += ", ";
      operators += get_func_name(aggref->aggfnoid);
    }
    if (num_aggs > 0) operators += ")";
    ExplainPropertyText("Operators", operators.c_str(), es);
    bool final_states = boolVal(list_nth(plan->custom_private, 5));
    const char *boundary;
    if (num_aggs == 0)
      boundary = "segment-local distinct keys";
    else if (final_states)
      boundary = num_keys > 0
                     ? "group keys and stock final aggregate states"
                     : "stock final aggregate states; one tuple per segment";
    else
      boundary = num_keys > 0
                     ? "group keys and stock partial aggregate states"
                     : "stock partial aggregate states; one tuple per segment";
    ExplainPropertyText("Boundary", boundary, es);
  } else if (kind == VEC_TOPK_REGION) {
    operators += " -> VecTopK";
    ExplainPropertyText("Operators", operators.c_str(), es);
    ExplainPropertyText("Boundary", "CTID late materialization; stock Sort/Limit above",
                        es);
  } else {
    ExplainPropertyText("Operators", operators.c_str(), es);
    ExplainPropertyText("Boundary", "Arrow->TupleTableSlot", es);
  }
}

const CustomScanMethods vec_scan_methods = {
    "Vectorized Region",
    VecCreateState,
};

const CustomExecMethods vec_exec_methods = {
    .CustomName = "Vectorized Region",
    .BeginCustomScan = VecBegin,
    .ExecCustomScan = VecExec,
    .EndCustomScan = VecEnd,
    .ReScanCustomScan = VecReScan,
    .ExplainCustomScan = VecExplain,
};

}  // namespace

void PaxVecExecInit(void) {
  static bool initialized = false;
  if (initialized) return;
  initialized = true;

  DefineCustomEnumVariable("vec_exec.mode", "Vectorized executor mode", nullptr,
                           &vec_exec_mode, VEC_EXEC_OFF, vec_exec_modes,
                           PGC_USERSET, GUC_GPDB_NEED_SYNC, nullptr, nullptr,
                           nullptr);
  DefineCustomEnumVariable("vec_exec.engine", "Vectorized kernel engine", nullptr,
                           &vec_exec_engine, 0, vec_exec_engines, PGC_USERSET,
                           GUC_GPDB_NEED_SYNC, nullptr, nullptr, nullptr);
  RegisterCustomScanMethods(&vec_scan_methods);
  prev_planner_hook = planner_hook;
  planner_hook = VecPlanner;
}
