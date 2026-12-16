/*-------------------------------------------------------------------------
 *
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *  http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 *
 * rptregion.cpp
 *	  Extract the RPT+ join graph -- base-scan vertices and equijoin
 *	  edges -- from a finished PlannedStmt.
 *
 * This pass replaces the RPT+ artifact's TableOperatorManager
 * (embryo-labs/dynamic-predicate-transfer): where DuckDB builds its transfer
 * graph from the logical operator tree before join ordering, we read the
 * finished plan after set_plan_references, so the join clauses are already
 * in OUTER_VAR/INNER_VAR form and the key columns must be traced back to
 * their base scans.  The traversal mirrors anser_inject_walk and the key
 * descent and equality validation mirror AnserResolveKeyScan and
 * anser_hashjoin_keys (all in gpcontrib/anser/src/anserplan.c), widened as
 * noted at each site.
 *
 * Graph extraction does not modify the plan tree.
 *
 * IDENTIFICATION
 *	  gpcontrib/robust_predicate_transfer/src/rptregion.cpp
 *
 *-------------------------------------------------------------------------
 */
#include "rpt.h"

extern "C"
{
#include "postgres.h"

#include "catalog/gp_distribution_policy.h"
#include "catalog/pg_class.h"
#include "catalog/pg_statistic.h"
#include "utils/syscache.h"
#include "nodes/parsenodes.h"
#include "nodes/pg_list.h"
#include "optimizer/optimizer.h"
#include "parser/parsetree.h"
#include "utils/fmgroids.h"
#include "utils/lsyscache.h"
#include "utils/typcache.h"

#include "anserplan.h"
#include "anserplanutils.h"
#include "rptlocal.h"
}


struct RptResolvedKey
{
	Plan *scan = NULL;
	AttrNumber attno = 0;
	ShareInputScan *consumer = NULL;
	bool through_aggregate = false;
};

static bool rpt_is_vertex_scan(const Plan *plan);
static bool rpt_scan_is_filtered(const Plan *plan);
static RptVertexInfo *rpt_vertex_for_scan(PlannedStmt *stmt,
										  RptTransferMgr *mgr, Plan *scan, int occurrence_rtindex = 0);
static bool rpt_resolve_key_scan(RptTransferMgr *mgr, Plan *top, AttrNumber key_attno,
								 RptResolvedKey *resolved);
static void rpt_add_edge(PlannedStmt *stmt, RptTransferMgr *mgr,
						 JoinType jointype,
						 Plan *outer_plan, AttrNumber outer_attno,
						 Plan *inner_plan, AttrNumber inner_attno,
						 Oid key_type);
static void rpt_collect_clauses(PlannedStmt *stmt, RptTransferMgr *mgr,
								JoinType jointype, Plan *outer, Plan *inner,
								List *clauses);
static void rpt_walk(PlannedStmt *stmt, RptTransferMgr *mgr, Plan *plan);

/*
 * True for the scan nodes a reducer pass could replay, the only accepted
 * vertices of the join graph.
 */
static bool
rpt_is_vertex_scan(const Plan *plan)
{
	return IsA(plan, SeqScan) ||
		IsA(plan, IndexScan) ||
		IsA(plan, IndexOnlyScan) ||
		IsA(plan, BitmapHeapScan);
}

/*
 * Does the scan carry restriction quals?  Index and bitmap scans restrict
 * through their index quals as well as through plan.qual.
 */
static bool
rpt_scan_is_filtered(const Plan *plan)
{
	if (plan->qual != NIL)
		return true;

	switch (nodeTag(plan))
	{
		case T_IndexScan:
			return ((IndexScan *) plan)->indexqual != NIL;
		case T_IndexOnlyScan:
			return ((IndexOnlyScan *) plan)->indexqual != NIL;
		case T_BitmapHeapScan:
			return ((BitmapHeapScan *) plan)->bitmapqualorig != NIL;
		default:
			return false;
	}
}

/*
 * Find or create the vertex for a base scan.  One vertex per rangetable
 * index, deduplicated through mgr->by_rti; vertices are created lazily, only
 * when a resolved equijoin edge reaches the scan, so a scan no key resolves
 * to never becomes a vertex.  The classification fields (intermediate,
 * unfiltered) are rptgraph.cpp's; join_keys accumulates here as edges are
 * recorded.
 */
static RptVertexInfo *
rpt_vertex_for_scan(PlannedStmt *stmt, RptTransferMgr *mgr, Plan *scan,
					int occurrence_rtindex)
{
	int			base_rtindex = ((Scan *) scan)->scanrelid;
	int			rtindex = occurrence_rtindex > 0 ? occurrence_rtindex : base_rtindex;
	std::map<int, int>::iterator it;
	RptVertexInfo v;

	it = mgr->vertex_index_by_rtindex.find(rtindex);
	if (it != mgr->vertex_index_by_rtindex.end())
		return &mgr->vertices[it->second];

	v.rtindex = rtindex;
	v.scan = scan;
	v.cardinality = (int64) scan->plan_rows;
	v.filtered = occurrence_rtindex == 0 && rpt_scan_is_filtered(scan);
	v.intermediate = false;
	v.unfiltered = false;
	v.shared_occurrence = occurrence_rtindex > 0;

	if (base_rtindex >= 1 && base_rtindex <= list_length(stmt->rtable))
	{
		RangeTblEntry *rte = rt_fetch(base_rtindex, stmt->rtable);

		if (rte->rtekind == RTE_RELATION)
		{
			v.relid = rte->relid;
			GpPolicy *policy = RptPgCall([&]() { return GpPolicyFetch(rte->relid); });
			v.replicated = policy->ptype == POLICYTYPE_REPLICATED;
			v.numsegments = policy->numsegments;
			if (policy->ptype == POLICYTYPE_PARTITIONED && policy->nattrs > 0)
			{
				v.distkeys.assign(policy->attrs, policy->attrs + policy->nattrs);
				v.distopclasses.assign(policy->opclasses, policy->opclasses + policy->nattrs);
			}
			RptPgCall([&]() { pfree(policy); });
		}
	}

	mgr->vertex_index_by_rtindex[rtindex] = (int) mgr->vertices.size();
	mgr->vertices.push_back(v);
	return &mgr->vertices.back();
}

/* RPT's policy accepts index/bitmap scan termini and additional transparent
 * joins and unary nodes. The shared walker handles output positions, base
 * attributes and identity-filter children; RPT needs the table coordinate. */
static bool
rpt_identity_filter(const Plan *plan)
{
	return AnserIsRuntimeFilterScan(plan) || RptIsLocalScan(plan);
}

static bool
rpt_key_passthrough(const Plan *plan)
{
	return AnserKeyPassthroughNode(plan) || IsA(plan, MergeJoin) ||
		IsA(plan, NestLoop) || IsA(plan, Sort) || IsA(plan, Material) ||
		IsA(plan, Agg);
}

static bool
rpt_agg_key_passthrough(const Agg *agg, const Var *var)
{
	if (agg->groupingSets != NIL || agg->numCols <= 0 || agg->grpColIdx == NULL ||
		var == NULL || var->varno != OUTER_VAR || var->varattno <= 0)
		return false;
	for (int i = 0; i < agg->numCols; ++i)
		if (agg->grpColIdx[i] == var->varattno)
			return true;
	return false;
}

static bool
rpt_resolve_key_scan(RptTransferMgr *mgr, Plan *top, AttrNumber key_attno,
					 RptResolvedKey *resolved)
{
	Plan *node = top;
	AttrNumber position = key_attno;

	while (node != NULL)
	{
		bool terminus = rpt_is_vertex_scan(node);
		Var *var;

		if (IsA(node, ShareInputScan))
		{
			ShareInputScan *consumer = (ShareInputScan *) node;
			ShareInputScan *producer;

			if (consumer->scan.plan.lefttree != NULL)
			{
				auto found = mgr->shared_producers.find(consumer->share_id);
				if (found == mgr->shared_producers.end() || found->second != node)
					return false;
				node = consumer->scan.plan.lefttree;
				continue;
			}
			if (resolved->consumer != NULL)
			{
				mgr->refusals.insert("nested Shared Scan key mappings are ambiguous");
				return false;
			}
			if (!bms_is_empty(node->extParam))
			{
				mgr->refusals.insert("shared CTE has external parameters");
				return false;
			}
			if (AnserPlanOutputVar(node, position) == NULL)
				return false;
			auto found = mgr->shared_producers.find(consumer->share_id);
			if (found == mgr->shared_producers.end())
				return false;
			producer = (ShareInputScan *) found->second;
			if (producer->scan.plan.lefttree == NULL ||
				position > list_length(producer->scan.plan.targetlist) ||
				position > list_length(producer->scan.plan.lefttree->targetlist))
				return false;
			resolved->consumer = consumer;
			node = producer->scan.plan.lefttree;
			continue;
		}
		if (!terminus && !rpt_key_passthrough(node) && !rpt_identity_filter(node))
			return false;
		var = terminus ? AnserScanOutputVar((Scan *) node, position) :
			AnserPlanOutputVar(node, position);
		if (var == NULL)
			return false;
		if (IsA(node, Agg))
		{
			if (resolved->consumer == NULL ||
				!rpt_agg_key_passthrough((Agg *) node, var))
				return false;
			resolved->through_aggregate = true;
		}
		if (terminus)
		{
			resolved->scan = node;
			resolved->attno = var->varattno;
			return true;
		}
		if (var->varno == OUTER_VAR)
			node = outerPlan(node);
		else if (var->varno == INNER_VAR &&
				 (IsA(node, HashJoin) || IsA(node, MergeJoin) || IsA(node, NestLoop)))
			node = innerPlan(node);
		else if (var->varno == INDEX_VAR && rpt_identity_filter(node))
		{
			List *children = ((CustomScan *) node)->custom_plans;
			if (list_length(children) != 1)
				return false;
			node = (Plan *) linitial(children);
		}
		else
			return false;
		position = var->varattno;
	}
	return false;
}

static int
rpt_endpoint_vertex(PlannedStmt *stmt, RptTransferMgr *mgr,
					const RptResolvedKey &resolved, Oid key_type)
{
	int base_rtindex = ((Scan *) resolved.scan)->scanrelid;
	int rtindex = resolved.consumer ? resolved.consumer->scan.scanrelid : base_rtindex;

	rpt_vertex_for_scan(stmt, mgr, resolved.scan, 0);
	rpt_vertex_for_scan(stmt, mgr, resolved.scan, resolved.consumer ? rtindex : 0);
	if (resolved.consumer)
	{
		RptKey alias_key = {rtindex, resolved.attno};
		RptKey base_key = {base_rtindex, resolved.attno};
		RptEdgeInfo identity;
		int left = std::min(rtindex, base_rtindex);
		int right = std::max(rtindex, base_rtindex);
		RptEdgeInfo &edge = mgr->neighbor_matrix[left][right];

		mgr->vertices[mgr->vertex_index_by_rtindex[base_rtindex]].shared_consumers.insert(rtindex);
		mgr->vertices[mgr->vertex_index_by_rtindex[base_rtindex]].shared_id = resolved.consumer->share_id;
		identity.left_rtindex = left;
		identity.right_rtindex = right;
		identity.key_type = key_type;
		identity.protect_left = left == rtindex;
		identity.protect_right = right == rtindex;
		identity.shared_identity = true;
		identity.shared_consumers.insert(rtindex);
		identity.shared_consumers_by_key.push_back(identity.shared_consumers);
		identity.clauses.push_back(left == rtindex ?
			std::make_pair(alias_key, base_key) : std::make_pair(base_key, alias_key));
		if (edge.clauses.empty())
			edge = identity;
		else
		{
			edge.shared_identity = true;
			edge.shared_consumers.insert(rtindex);
			edge.shared_consumers_by_key.resize(edge.clauses.size());
			auto existing = std::find(edge.clauses.begin(), edge.clauses.end(),
				identity.clauses.front());
			if (existing == edge.clauses.end())
			{
				edge.clauses.push_back(identity.clauses.front());
				edge.shared_consumers_by_key.push_back(identity.shared_consumers);
			}
			else
				edge.shared_consumers_by_key[std::distance(edge.clauses.begin(), existing)].insert(rtindex);
		}
		mgr->neighbor_matrix[right][left] = edge;
		mgr->vertices[mgr->vertex_index_by_rtindex[rtindex]].join_keys.insert(alias_key);
		mgr->vertices[mgr->vertex_index_by_rtindex[base_rtindex]].join_keys.insert(base_key);
	}
	return rtindex;
}

/*
 * Resolve one validated equijoin clause to its two base scans and record the
 * edge between their vertices.
 *
 * left_rtindex/right_rtindex are canonicalized (lower rtindex on the left), not the
 * join's outer/inner: every clause of a vertex pair merges into one
 * RptEdgeInfo and the neighbor matrix is symmetric, so a second join over
 * the same pair with the opposite orientation must land on the same edge
 * rather than colliding with its mirror image.  The clause's key pair is
 * stored in the same canonical order, and the protect flags name the
 * protected *vertex*: JOIN_LEFT protects the outer side's vertex (its rows
 * survive whether or not they match, so it must never be reduced by the
 * other side's keys), JOIN_RIGHT the inner side's, INNER and SEMI neither,
 * and every other join type (ANTI, FULL, LASJ_NOTIN, ...) makes no edge at
 * all.  protect_left therefore means left must NOT be reduced by right's
 * keys.
 *
 * key_type is the validated equality input type of the first clause recorded
 * for the edge; the data model carries one type per edge even though
 * different clauses of a pair could equate different types.
 */
static void
rpt_add_edge(PlannedStmt *stmt, RptTransferMgr *mgr, JoinType jointype,
			 Plan *outer_plan, AttrNumber outer_attno,
			 Plan *inner_plan, AttrNumber inner_attno, Oid key_type)
{
	RptResolvedKey outer_resolved;
	RptResolvedKey inner_resolved;
	int			outer_rtindex;
	int			inner_rtindex;
	RptVertexInfo *outer_v;
	RptVertexInfo *inner_v;
	int			left_rtindex;
	int			right_rtindex;
	RptKey		left_key;
	RptKey		right_key;
	int			protected_rtindex = 0;
	RptEdgeInfo *edge;

	/* ANTI, FULL and the GP extras make no usable edge at all. */
	if (!AnserJoinSideReducible(jointype, false) &&
		!AnserJoinSideReducible(jointype, true))
		return;

	if (!rpt_resolve_key_scan(mgr, outer_plan, outer_attno,
							  &outer_resolved))
		return;
	if (!rpt_resolve_key_scan(mgr, inner_plan, inner_attno,
							  &inner_resolved))
		return;

	if (outer_resolved.consumer && inner_resolved.consumer)
	{
		mgr->refusals.insert("join between Shared Scan consumer occurrences");
		return;
	}
	outer_rtindex = rpt_endpoint_vertex(stmt, mgr, outer_resolved, key_type);
	inner_rtindex = rpt_endpoint_vertex(stmt, mgr, inner_resolved, key_type);

	/*
	 * Create both vertices before taking pointers into mgr.vertices: creating
	 * the second can reallocate the vector the first pointer refers into.
	 */
	rpt_vertex_for_scan(stmt, mgr, outer_resolved.scan,
						outer_resolved.consumer ? outer_rtindex : 0);
	rpt_vertex_for_scan(stmt, mgr, inner_resolved.scan,
						inner_resolved.consumer ? inner_rtindex : 0);
	outer_v = &mgr->vertices[mgr->vertex_index_by_rtindex[outer_rtindex]];
	inner_v = &mgr->vertices[mgr->vertex_index_by_rtindex[inner_rtindex]];

	/* The preserved side of an outer join is protected from reduction. */
	if (!AnserJoinSideReducible(jointype, false))
		protected_rtindex = outer_rtindex;
	else if (!AnserJoinSideReducible(jointype, true))
		protected_rtindex = inner_rtindex;

	if (outer_rtindex <= inner_rtindex)
	{
		left_rtindex = outer_rtindex;
		left_key.rtindex = outer_rtindex;
		left_key.attno = outer_resolved.attno;
		right_rtindex = inner_rtindex;
		right_key.rtindex = inner_rtindex;
		right_key.attno = inner_resolved.attno;
	}
	else
	{
		left_rtindex = inner_rtindex;
		left_key.rtindex = inner_rtindex;
		left_key.attno = inner_resolved.attno;
		right_rtindex = outer_rtindex;
		right_key.rtindex = outer_rtindex;
		right_key.attno = outer_resolved.attno;
	}

	edge = &mgr->neighbor_matrix[left_rtindex][right_rtindex];
	if (edge->clauses.empty())
	{
		edge->left_rtindex = left_rtindex;
		edge->right_rtindex = right_rtindex;
		edge->key_type = key_type;
		edge->protect_left = false;
		edge->protect_right = false;
	}
	edge->clauses.push_back(std::make_pair(left_key, right_key));
	edge->aggregate_key = edge->aggregate_key || outer_resolved.through_aggregate ||
		inner_resolved.through_aggregate;
	if (outer_resolved.consumer)
		edge->shared_consumers.insert(outer_rtindex);
	if (inner_resolved.consumer)
		edge->shared_consumers.insert(inner_rtindex);
	{
		std::set<int> coverage;
		if (outer_resolved.consumer)
			coverage.insert(outer_rtindex);
		if (inner_resolved.consumer)
			coverage.insert(inner_rtindex);
		edge->shared_consumers_by_key.resize(edge->clauses.size() - 1);
		edge->shared_consumers_by_key.push_back(coverage);
	}
	if (protected_rtindex == left_rtindex)
		edge->protect_left = true;
	else if (protected_rtindex == right_rtindex)
		edge->protect_right = true;

	outer_v->join_keys.insert(outer_rtindex == left_rtindex ? left_key : right_key);
	inner_v->join_keys.insert(inner_rtindex == left_rtindex ? left_key : right_key);

	/* The matrix is symmetric: both directions name the same edge value. */
	mgr->neighbor_matrix[right_rtindex][left_rtindex] = *edge;
}

/*
 * Run one join's clause list through validation, resolution and edge
 * recording.  Clauses that fail validation or resolution are skipped
 * individually; a join contributes an edge only for the clauses that
 * survive.
 */
static void
rpt_collect_clauses(PlannedStmt *stmt, RptTransferMgr *mgr, JoinType jointype,
					Plan *outer, Plan *inner, List *clauses)
{
	ListCell   *lc;

	foreach(lc, clauses)
	{
		Var		   *outer_var;
		Var		   *inner_var;
		Oid			key_type;

		if (!RptPgCall([&]() {
			return AnserEqualityKeys((Node *) lfirst(lc),
									 &outer_var, &inner_var, &key_type);
		}))
			continue;

		rpt_add_edge(stmt, mgr, jointype,
					 outer, outer_var->varattno,
					 inner, inner_var->varattno, key_type);
	}
}

/*
 * Manual recursive walk, after anser_inject_walk
 * (gpcontrib/anser/src/anserplan.c): the outerPlan/innerPlan spine plus the
 * child lists anser's walk omits (Append, MergeAppend, Sequence, BitmapAnd,
 * BitmapOr, SubqueryScan, CustomScan custom_plans), widened the same way
 * anser_max_plan_node_id widens its own.  plan->initPlan is skipped on
 * purpose: the SubPlan's Plan tree sits in stmt->subplans, which
 * RptCollectGraph walks separately.  Descending these lists finds joins
 * behind region boundaries; the resolver still refuses to cross them, so a
 * join inside a UNION arm can link scans of that arm but never out of it.
 */
static void
rpt_walk(PlannedStmt *stmt, RptTransferMgr *mgr, Plan *plan)
{
	struct WalkContext { PlannedStmt *stmt; RptTransferMgr *mgr; } context = {stmt, mgr};

	if (plan == NULL)
		return;

	switch (nodeTag(plan))
	{
		case T_HashJoin:
			rpt_collect_clauses(stmt, mgr, ((HashJoin *) plan)->join.jointype,
								outerPlan(plan), innerPlan(plan),
								((HashJoin *) plan)->hashclauses);
			break;
		case T_MergeJoin:
			rpt_collect_clauses(stmt, mgr, ((MergeJoin *) plan)->join.jointype,
								outerPlan(plan), innerPlan(plan),
								((MergeJoin *) plan)->mergeclauses);
			break;
		case T_NestLoop:
			rpt_collect_clauses(stmt, mgr, ((NestLoop *) plan)->join.jointype,
								outerPlan(plan), innerPlan(plan),
								((NestLoop *) plan)->join.joinqual);
			break;
		default:
			break;
	}

	AnserForEachChildPlan(plan, [](Plan *child, void *arg) {
		WalkContext *context = (WalkContext *) arg;
		rpt_walk(context->stmt, context->mgr, child);
	}, &context);
}

static bool
rpt_shared_subtree_volatile(Plan *plan)
{
	struct WalkContext { bool found_volatile; } context = {false};
	auto volatile_expr = [](Node *node) {
		return RptPgCall([&]() { return contain_volatile_functions(node); });
	};

	if (plan == NULL)
		return false;
	if (volatile_expr((Node *) plan->targetlist) || volatile_expr((Node *) plan->qual))
		return true;
	switch (nodeTag(plan))
	{
		case T_HashJoin:
			if (volatile_expr((Node *) ((HashJoin *) plan)->join.joinqual) ||
				volatile_expr((Node *) ((HashJoin *) plan)->hashclauses) ||
				volatile_expr((Node *) ((HashJoin *) plan)->hashqualclauses))
				return true;
			break;
		case T_MergeJoin:
			if (volatile_expr((Node *) ((MergeJoin *) plan)->join.joinqual) ||
				volatile_expr((Node *) ((MergeJoin *) plan)->mergeclauses))
				return true;
			break;
		case T_NestLoop:
			if (volatile_expr((Node *) ((NestLoop *) plan)->join.joinqual))
				return true;
			break;
		case T_Motion:
			if (volatile_expr((Node *) ((Motion *) plan)->hashExprs))
				return true;
			break;
		case T_Result:
			if (volatile_expr((Node *) ((Result *) plan)->resconstantqual))
				return true;
			break;
		case T_IndexScan:
			if (volatile_expr((Node *) ((IndexScan *) plan)->indexqual) ||
				volatile_expr((Node *) ((IndexScan *) plan)->indexqualorig))
				return true;
			break;
		case T_IndexOnlyScan:
			if (volatile_expr((Node *) ((IndexOnlyScan *) plan)->indexqual))
				return true;
			break;
		case T_BitmapIndexScan:
			if (volatile_expr((Node *) ((BitmapIndexScan *) plan)->indexqual))
				return true;
			break;
		case T_BitmapHeapScan:
			if (volatile_expr((Node *) ((BitmapHeapScan *) plan)->bitmapqualorig))
				return true;
			break;
		default:
			break;
	}
	AnserForEachChildPlan(plan, [](Plan *child, void *arg) {
		WalkContext *context = (WalkContext *) arg;
		if (rpt_shared_subtree_volatile(child))
			context->found_volatile = true;
	}, &context);
	return context.found_volatile;
}

static void
rpt_register_shared(PlannedStmt *stmt, RptTransferMgr *mgr, Plan *plan,
					std::set<int> *subplan_occurrences = NULL)
{
	struct WalkContext { PlannedStmt *stmt; RptTransferMgr *mgr;
		std::set<int> *subplan_occurrences; } context = {stmt, mgr, subplan_occurrences};

	if (plan == NULL)
		return;
	if (IsA(plan, RecursiveUnion))
		mgr->refusals.insert("recursive CTE");
	if (IsA(plan, ModifyTable))
		mgr->refusals.insert("writable CTE");
	if (IsA(plan, ShareInputScan))
	{
		ShareInputScan *share = (ShareInputScan *) plan;
		if (subplan_occurrences)
			subplan_occurrences->insert(share->share_id);
		if (plan->lefttree == NULL)
			mgr->shared_references[share->share_id].insert(share->scan.scanrelid);
		else
		{
			mgr->shared_references[share->share_id];
			if (rpt_shared_subtree_volatile(plan))
				mgr->refusals.insert("volatile CTE expression");
			else if (subplan_occurrences == NULL)
				mgr->shared_producers[share->share_id] = plan;
		}
	}
	AnserForEachChildPlan(plan, [](Plan *child, void *arg) {
		WalkContext *context = (WalkContext *) arg;
		rpt_register_shared(context->stmt, context->mgr, child,
			context->subplan_occurrences);
	}, &context);
}

/*
 * Extract the join graph of a finished statement: walk the main plan tree
 * and every subplan, create a vertex for each base scan a resolved equijoin
 * edge reaches, and record the edges in the (symmetric) neighbor matrix.
 * Only vertices, by_rti and neighbor_matrix are filled here; the
 * classification, equivalence classes and the transfer plan itself are
 * rptgraph.cpp's and rptplan.cpp's passes over the same manager.
 */
void
RptCollectGraph(PlannedStmt *stmt, RptTransferMgr *mgr)
{
	ListCell   *lc;

	if (stmt == NULL || stmt->planTree == NULL)
		return;
	if (stmt->hasModifyingCTE)
	{
		mgr->refusals.insert("writable CTE");
		return;
	}

	std::set<int> subplan_occurrences;
	rpt_register_shared(stmt, mgr, stmt->planTree);
	foreach(lc, stmt->subplans)
		rpt_register_shared(stmt, mgr, (Plan *) lfirst(lc), &subplan_occurrences);
	for (int share_id : subplan_occurrences)
		if (mgr->shared_producers.erase(share_id) > 0)
			mgr->refusals.insert("Shared Scan consumer inside a SubPlan");
	for (const auto &reference : mgr->shared_references)
		if (reference.second.size() < 2)
		{
			mgr->shared_producers.erase(reference.first);
			mgr->refusals.insert("single-reference Shared Scan CTE");
		}
	if (mgr->shared_producers.size() > 1)
	{
		mgr->shared_producers.clear();
		mgr->refusals.insert("multiple shared CTE producers in one plan");
	}
	rpt_walk(stmt, mgr, stmt->planTree);
	foreach(lc, stmt->subplans)
		rpt_walk(stmt, mgr, (Plan *) lfirst(lc));
}

/* Catalog NDV is global. A negative stadistinct is a fraction of reltuples.
 * This is a survey estimate, never a predicate-transfer correctness input. */
double
RptEstimateDistinct(const RptVertexInfo &vertex, AttrNumber attno)
{
	if (!OidIsValid(vertex.relid) || attno <= 0)
		return -1;
	HeapTuple stats = RptPgCall([&]() { return SearchSysCache3(STATRELATTINH,
		ObjectIdGetDatum(vertex.relid), Int16GetDatum(attno), BoolGetDatum(false)); });
	if (!HeapTupleIsValid(stats))
		return -1;
	double distinct = ((Form_pg_statistic) GETSTRUCT(stats))->stadistinct;
	RptPgCall([&]() { ReleaseSysCache(stats); });
	if (distinct < 0)
	{
		HeapTuple relation = RptPgCall([&]() { return SearchSysCache1(RELOID,
			ObjectIdGetDatum(vertex.relid)); });
		if (!HeapTupleIsValid(relation))
			return -1;
		double rows = ((Form_pg_class) GETSTRUCT(relation))->reltuples;
		RptPgCall([&]() { ReleaseSysCache(relation); });
		if (rows < 0)
			return -1;
		distinct *= -rows;
	}
	return distinct > 0 ? distinct : -1;
}
