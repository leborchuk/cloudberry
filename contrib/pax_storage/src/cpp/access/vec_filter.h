#pragma once

#include <arrow/c/abi.h>

#include <cstdint>
#include <memory>
#include <vector>

#include "comm/cbdb_api.h"

namespace pax::vec {

class Filter {
 public:
  virtual ~Filter() = default;
  virtual void Evaluate(const ArrowArray &batch,
  std::vector<uint8_t> &selection) = 0;
};

std::unique_ptr<Filter> CompileFilter(
  List *quals, TupleDesc descriptor, const std::vector<int> &projection,
  bool allow_deterministic_text_equality = false,
  bool allow_deterministic_text_like = false);

}  // namespace pax::vec
