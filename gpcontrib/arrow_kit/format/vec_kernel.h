#pragma once

#include <arrow/c/abi.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

extern "C" {
#include "postgres.h"
}

namespace pax::vec {

enum class AggregateOp { kCount, kCountStar, kCountDistinct, kSum, kAvg, kMin, kMax };
enum class ExpressionOp { kDirect, kLength, kDateTrunc, kRegexpReplace };

struct ExpressionSpec {
  ExpressionOp op = ExpressionOp::kDirect;
  Oid source_type = InvalidOid;
  Oid output_type = InvalidOid;
  Oid function = InvalidOid;
  Oid collation = InvalidOid;
  std::string argument;
  std::string replacement;
  std::string flags;
  bool has_flags = false;
};

struct AggregateSpec {
  AggregateOp op;
  Oid input_type;
  int input_column;
  Oid serial_function;
  ExpressionSpec expression;
};

struct KeySpec {
  Oid type;
  int32 typmod;
  int input_column;
  ExpressionSpec expression;
};

class KernelEngine {
 public:
  virtual ~KernelEngine() = default;

  virtual void Push(const ArrowArray &batch, const ArrowSchema &schema,
                    const std::vector<int> &child_columns,
                    const std::vector<uint8_t> *selection) = 0;
  virtual size_t Finish() = 0;
  virtual void ReadGroup(size_t index, Datum *keys, bool *key_nulls,
                         Datum *values, bool *value_nulls) = 0;
};

std::unique_ptr<KernelEngine> OpenNativeEngine(
    const std::vector<AggregateSpec> &aggregates,
    const std::vector<KeySpec> &keys, Size memory_budget);

#ifdef USE_VELOX
std::unique_ptr<KernelEngine> OpenVeloxEngine(
    const std::vector<AggregateSpec> &aggregates,
    const std::vector<KeySpec> &keys, Size memory_budget);
#endif

}  // namespace pax::vec
