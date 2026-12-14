#ifdef USE_VELOX
#define GLOG_NO_ABBREVIATED_SEVERITIES
#include <velox/common/memory/HashStringAllocator.h>
#include <velox/common/memory/Memory.h>
#include <velox/exec/Aggregate.h>
#include <velox/exec/AggregateFunctionRegistry.h>
#include <velox/functions/prestosql/aggregates/RegisterAggregateFunctions.h>
#include <velox/vector/FlatVector.h>
#include <velox/vector/arrow/Bridge.h>

#include <mutex>

#undef LOG
#include "format/vec_kernel.h"

extern "C" {
#include "catalog/pg_type_d.h"
#include "utils/date.h"
}

namespace pax::vec {
namespace {

using facebook::velox::BaseVector;
using facebook::velox::RowVector;
using facebook::velox::SelectivityVector;
using facebook::velox::TypePtr;
using facebook::velox::core::AggregationNode;
using facebook::velox::core::QueryConfig;
using facebook::velox::exec::Aggregate;

constexpr int kRowSizeOffset = 8;
constexpr int kAccumulatorOffset = 16;

TypePtr VeloxType(Oid type) {
  switch (type) {
    case BOOLOID:
      return facebook::velox::BOOLEAN();
    case INT2OID:
      return facebook::velox::SMALLINT();
    case INT4OID:
      return facebook::velox::INTEGER();
    case INT8OID:
      return facebook::velox::BIGINT();
    case FLOAT4OID:
      return facebook::velox::REAL();
    case FLOAT8OID:
      return facebook::velox::DOUBLE();
    case DATEOID:
      return facebook::velox::DATE();
    case TEXTOID:
      return facebook::velox::VARCHAR();
    default:
      return nullptr;
  }
}

const char *VeloxFunction(AggregateOp op) {
  switch (op) {
    case AggregateOp::kCount:
    case AggregateOp::kCountStar:
      return "count";
    case AggregateOp::kSum:
      return "sum";
    case AggregateOp::kMin:
      return "min";
    case AggregateOp::kMax:
      return "max";
    default:
      return nullptr;
  }
}

bool Supported(const AggregateSpec &spec) {
  if (spec.expression.op != ExpressionOp::kDirect) return false;
  if (spec.op == AggregateOp::kCountStar) return true;
  if (VeloxType(spec.input_type) == nullptr) return false;
  if (spec.op == AggregateOp::kSum)
    return spec.input_type == INT2OID || spec.input_type == INT4OID;
  if (spec.op == AggregateOp::kCount) return true;
  return (spec.op == AggregateOp::kMin || spec.op == AggregateOp::kMax) &&
         spec.input_type != TEXTOID && spec.input_type != BOOLOID;
}

struct FunctionState {
  AggregateSpec spec;
  std::unique_ptr<Aggregate> function;
  std::vector<char> group;
  facebook::velox::VectorPtr result;
};

class VeloxEngine final : public KernelEngine {
 public:
  VeloxEngine(const std::vector<AggregateSpec> &aggregates) {
    static std::once_flag initialize;
    std::call_once(initialize, []() {
      facebook::velox::memory::MemoryManager::initialize(
          facebook::velox::memory::MemoryManager::Options{});
      facebook::velox::aggregate::prestosql::registerAllAggregateFunctions();
    });
    pool_ = facebook::velox::memory::memoryManager()->addLeafPool("pax_velox");
    allocator_ = std::make_unique<facebook::velox::HashStringAllocator>(
        pool_.get());

    for (const auto &spec : aggregates) {
      FunctionState state;
      state.spec = spec;
      std::vector<TypePtr> arguments;
      if (spec.op != AggregateOp::kCountStar)
        arguments.push_back(VeloxType(spec.input_type));
      const char *name = VeloxFunction(spec.op);
      auto result_type = facebook::velox::exec::resolveIntermediateType(
          name, arguments);
      state.function = Aggregate::create(
          name, AggregationNode::Step::kPartial, arguments, result_type,
          QueryConfig({}));
      state.function->setAllocator(allocator_.get());
      state.function->setOffsets(kAccumulatorOffset, 0, 1, 0, 2,
                                 kRowSizeOffset);
      state.group.resize(kAccumulatorOffset +
                         state.function->accumulatorFixedWidthSize());
      char *groups[] = {state.group.data()};
      std::vector<facebook::velox::vector_size_t> indices{0};
      state.function->initializeNewGroups(groups, indices);
      functions_.push_back(std::move(state));
    }
  }

  void Push(const ArrowArray &batch, const ArrowSchema &schema,
            const std::vector<int> &child_columns,
            const std::vector<uint8_t> *selection) override {
    try {
      auto input = std::dynamic_pointer_cast<RowVector>(
          facebook::velox::importFromArrowAsViewer(schema, batch, pool_.get()));
      if (input == nullptr) elog(ERROR, "Velox expected a struct Arrow batch");
      SelectivityVector rows(batch.length, selection == nullptr);
      if (selection != nullptr) {
        for (int64 row = 0; row < batch.length; row++)
          rows.setValid(row, (*selection)[row] != 0);
        rows.updateBounds();
      }
      if (!rows.hasSelections()) return;
      for (auto &state : functions_) {
        std::vector<facebook::velox::VectorPtr> arguments;
        if (state.spec.op != AggregateOp::kCountStar)
          arguments.push_back(input->childAt(
              child_columns[state.spec.input_column]));
        state.function->addSingleGroupRawInput(state.group.data(), rows,
                                               arguments, false);
      }
    } catch (const std::exception &error) {
      elog(ERROR, "Velox aggregate input failed: %s", error.what());
    }
  }

  size_t Finish() override {
    try {
      for (auto &state : functions_) {
        state.result = BaseVector::create(state.function->resultType(), 1,
                                          pool_.get());
        char *groups[] = {state.group.data()};
        state.function->extractAccumulators(groups, 1, &state.result);
      }
    } catch (const std::exception &error) {
      elog(ERROR, "Velox aggregate output failed: %s", error.what());
    }
    return 1;
  }

  void ReadGroup(size_t index, Datum *keys, bool *key_nulls, Datum *values,
                 bool *value_nulls) override {
    (void)keys;
    (void)key_nulls;
    if (index != 0) elog(ERROR, "invalid global Velox aggregate group");
    for (size_t i = 0; i < functions_.size(); i++) {
      auto &state = functions_[i];
      value_nulls[i] = state.result->isNullAt(0);
      if (value_nulls[i]) {
        values[i] = 0;
        continue;
      }
      if (state.spec.op == AggregateOp::kCount ||
          state.spec.op == AggregateOp::kCountStar) {
        values[i] = Int64GetDatum(
            state.result->asFlatVector<int64_t>()->valueAt(0));
        continue;
      }
      switch (state.spec.input_type) {
        case INT2OID:
          if (state.spec.op == AggregateOp::kSum ||
              state.spec.op == AggregateOp::kCount)
            values[i] = Int64GetDatum(
                state.result->asFlatVector<int64_t>()->valueAt(0));
          else
            values[i] = Int16GetDatum(
                state.result->asFlatVector<int16_t>()->valueAt(0));
          break;
        case INT4OID:
          if (state.spec.op == AggregateOp::kSum ||
              state.spec.op == AggregateOp::kCount)
            values[i] = Int64GetDatum(
                state.result->asFlatVector<int64_t>()->valueAt(0));
          else
            values[i] = Int32GetDatum(
                state.result->asFlatVector<int32_t>()->valueAt(0));
          break;
        case INT8OID:
          values[i] = Int64GetDatum(
              state.result->asFlatVector<int64_t>()->valueAt(0));
          break;
        case FLOAT4OID:
          values[i] = Float4GetDatum(
              state.result->asFlatVector<float>()->valueAt(0));
          break;
        case FLOAT8OID:
          values[i] = Float8GetDatum(
              state.result->asFlatVector<double>()->valueAt(0));
          break;
        case DATEOID: {
          int32 result = state.result->asFlatVector<int32_t>()->valueAt(0);
          if (!DATE_NOT_FINITE(result))
            result -= POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE;
          values[i] = Int32GetDatum(result);
          break;
        }
        default:
          elog(ERROR, "unsupported Velox aggregate output type %u",
               state.spec.input_type);
      }
    }
  }

  ~VeloxEngine() override {
    for (auto &state : functions_) {
      if (state.function->accumulatorUsesExternalMemory()) {
        char *groups[] = {state.group.data()};
        state.function->destroy(folly::Range(groups, 1));
      }
    }
  }

 private:
  std::shared_ptr<facebook::velox::memory::MemoryPool> pool_;
  std::unique_ptr<facebook::velox::HashStringAllocator> allocator_;
  std::vector<FunctionState> functions_;
};

}  // namespace

std::unique_ptr<KernelEngine> OpenVeloxEngine(
    const std::vector<AggregateSpec> &aggregates,
    const std::vector<KeySpec> &keys, Size memory_budget) {
  (void)memory_budget;
  if (!keys.empty()) return nullptr;
  for (const auto &spec : aggregates)
    if (!Supported(spec)) return nullptr;
  try {
    return std::make_unique<VeloxEngine>(aggregates);
  } catch (const std::exception &error) {
    elog(ERROR, "could not initialize Velox aggregate: %s", error.what());
  }
}

}  // namespace pax::vec
#endif
