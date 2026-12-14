#pragma once

#include <arrow/c/abi.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "comm/cbdb_api.h"
#include "format/vec_kernel.h"

namespace pax::vec {

struct TopKKeySpec {
  Oid type;
  int input_column;
  bool descending;
  bool nulls_first;
  ExpressionSpec expression;
};

class TopK {
 public:
  virtual ~TopK() = default;
  virtual void Push(const ArrowArray &batch,
                    const std::vector<uint8_t> *selection) = 0;
  virtual std::vector<uint64> Finish() = 0;
};

std::unique_ptr<TopK> OpenTopK(const std::vector<TopKKeySpec> &keys,
                               int ctid_column, int64 limit);

}  // namespace pax::vec
