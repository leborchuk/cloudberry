#include "access/vec_topk.h"

#ifdef IsPowerOf2
#undef IsPowerOf2
#endif
#include <arrow/util/bit_util.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <queue>
#include <string>

extern "C" {
#include "datatype/timestamp.h"
#include "mb/pg_wchar.h"
#include "utils/builtins.h"
#include "utils/fmgrprotos.h"
#include "utils/timestamp.h"
#include "utils/varlena.h"
extern bool lc_collate_is_c(Oid collid);
}

namespace pax::vec {
namespace {

struct Value {
  uint64 bits = 0;
  std::string bytes;
  bool isnull = true;
};

Value ReadValue(const ArrowArray &array, Oid type, int64 row) {
  if (array.null_count > 0 && array.buffers[0] == nullptr) return {};
  if (array.null_count != 0 && array.buffers[0] != nullptr &&
      !arrow::bit_util::GetBit(
           static_cast<const uint8_t *>(array.buffers[0]), row + array.offset))
    return {};
  int64 adjusted = row + array.offset;
  Value value;
  value.isnull = false;
  switch (type) {
    case BOOLOID:
      value.bits = arrow::bit_util::GetBit(
          static_cast<const uint8_t *>(array.buffers[1]), adjusted);
      break;
    case CHAROID:
      value.bits = static_cast<uint8>(
          static_cast<const int8 *>(array.buffers[1])[adjusted]);
      break;
    case INT2OID:
      value.bits = static_cast<uint16>(
          static_cast<const int16 *>(array.buffers[1])[adjusted]);
      break;
    case INT4OID:
    case DATEOID:
      value.bits = static_cast<uint32>(
          static_cast<const int32 *>(array.buffers[1])[adjusted]);
      break;
    case INT8OID:
    case TIMESTAMPOID:
    case TIMESTAMPTZOID:
      value.bits = static_cast<uint64>(
          static_cast<const int64 *>(array.buffers[1])[adjusted]);
      break;
    case FLOAT4OID: {
      float input = static_cast<const float *>(array.buffers[1])[adjusted];
      std::memcpy(&value.bits, &input, sizeof(input));
      break;
    }
    case FLOAT8OID: {
      double input = static_cast<const double *>(array.buffers[1])[adjusted];
      std::memcpy(&value.bits, &input, sizeof(input));
      break;
    }
    case TEXTOID:
    case VARCHAROID:
    case BPCHAROID: {
      const int32 *offsets = static_cast<const int32 *>(array.buffers[1]);
      value.bytes.assign(
          static_cast<const char *>(array.buffers[2]) + offsets[adjusted],
          offsets[adjusted + 1] - offsets[adjusted]);
      break;
    }
    default:
      elog(ERROR, "unsupported vector top-k key type %u", type);
  }
  return value;
}

size_t TextLength(const char *data, size_t length) {
  static constexpr uint64 high_bits = UINT64CONST(0x8080808080808080);
  size_t offset = 0;
  while (length - offset >= sizeof(uint64)) {
    uint64 word;
    std::memcpy(&word, data + offset, sizeof(word));
    if ((word & high_bits) != 0) break;
    offset += sizeof(word);
  }
  bool ascii = true;
  for (; offset < length; offset++) {
    if ((static_cast<unsigned char>(data[offset]) & 0x80) != 0) {
      ascii = false;
      break;
    }
  }
  return ascii ? length : pg_mbstrlen_with_len(data, length);
}

Value ReadLengthValue(const ArrowArray &array, int64 row) {
  Value value;
  if (array.null_count > 0 && array.buffers[0] == nullptr) return value;
  if (array.null_count != 0 && array.buffers[0] != nullptr &&
      !arrow::bit_util::GetBit(static_cast<const uint8_t *>(array.buffers[0]),
                               row + array.offset))
    return value;
  const int32 *offsets = static_cast<const int32 *>(array.buffers[1]);
  int64 adjusted = row + array.offset;
  int32 begin = offsets[adjusted];
  int32 length = offsets[adjusted + 1] - begin;
  value.isnull = false;
  value.bits = TextLength(static_cast<const char *>(array.buffers[2]) + begin,
                          length);
  return value;
}

Value ReadExpressionValue(const ArrowArray &array, const ExpressionSpec &spec,
                          Oid source_type, int64 row) {
  if (spec.op == ExpressionOp::kLength) return ReadLengthValue(array, row);
  Value input = ReadValue(array, source_type, row);
  if (spec.op == ExpressionOp::kDirect || input.isnull) return input;

  Value result;
  result.isnull = false;
  if (spec.op == ExpressionOp::kDateTrunc) {
    int64 timestamp = static_cast<int64>(input.bits);
    if (!TIMESTAMP_IS_NOBEGIN(timestamp) && !TIMESTAMP_IS_NOEND(timestamp))
      timestamp += static_cast<int64>(POSTGRES_EPOCH_JDATE - UNIX_EPOCH_JDATE) *
                   USECS_PER_DAY;
    Datum argument = PointerGetDatum(cstring_to_text(spec.argument.c_str()));
    Datum truncated = OidFunctionCall2Coll(spec.function, spec.collation,
                                           argument, Int64GetDatum(timestamp));
    result.bits = static_cast<uint64>(DatumGetInt64(truncated));
    pfree(DatumGetPointer(argument));
    return result;
  }

  if (spec.op != ExpressionOp::kRegexpReplace)
    elog(ERROR, "unsupported vector top-k expression");
  Datum source = PointerGetDatum(
      cstring_to_text_with_len(input.bytes.data(), input.bytes.size()));
  Datum argument = PointerGetDatum(cstring_to_text(spec.argument.c_str()));
  Datum replacement = PointerGetDatum(cstring_to_text(spec.replacement.c_str()));
  Datum replaced;
  if (spec.has_flags) {
    Datum flags = PointerGetDatum(cstring_to_text(spec.flags.c_str()));
    replaced = OidFunctionCall4Coll(spec.function, spec.collation, source,
                                    argument, replacement, flags);
    pfree(DatumGetPointer(flags));
  } else {
    replaced = OidFunctionCall3Coll(spec.function, spec.collation, source,
                                    argument, replacement);
  }
  text *output = DatumGetTextPP(replaced);
  result.bytes.assign(VARDATA_ANY(output), VARSIZE_ANY_EXHDR(output));
  pfree(DatumGetPointer(replaced));
  pfree(DatumGetPointer(replacement));
  pfree(DatumGetPointer(argument));
  pfree(DatumGetPointer(source));
  return result;
}

template <typename T>
int Compare(T left, T right) {
  if constexpr (std::is_floating_point<T>::value) {
    bool left_nan = std::isnan(left);
    bool right_nan = std::isnan(right);
    if (left_nan || right_nan) {
      if (left_nan && right_nan) return 0;
      return left_nan ? 1 : -1;
    }
  }
  return left < right ? -1 : left > right ? 1 : 0;
}

template <typename T>
int CompareBits(uint64 left, uint64 right) {
  T l;
  T r;
  std::memcpy(&l, &left, sizeof(l));
  std::memcpy(&r, &right, sizeof(r));
  return Compare(l, r);
}

int Compare(const Value &left, const Value &right, Oid type, Oid collation) {
  switch (type) {
    case BOOLOID:
    case CHAROID:
      return Compare(static_cast<uint8>(left.bits),
                     static_cast<uint8>(right.bits));
    case INT2OID:
      return Compare(static_cast<int16>(left.bits),
                     static_cast<int16>(right.bits));
    case INT4OID:
    case DATEOID:
      return Compare(static_cast<int32>(left.bits),
                     static_cast<int32>(right.bits));
    case INT8OID:
    case TIMESTAMPOID:
    case TIMESTAMPTZOID:
      return Compare(static_cast<int64>(left.bits),
                     static_cast<int64>(right.bits));
    case FLOAT4OID:
      return CompareBits<float>(left.bits, right.bits);
    case FLOAT8OID:
      return CompareBits<double>(left.bits, right.bits);
    case TEXTOID:
    case VARCHAROID:
    case BPCHAROID: {
      if (lc_collate_is_c(collation)) {
        size_t common = std::min(left.bytes.size(), right.bytes.size());
        int result = common == 0 ? 0 : std::memcmp(left.bytes.data(),
                                                  right.bytes.data(), common);
        if (result != 0) return result < 0 ? -1 : 1;
        return left.bytes.size() < right.bytes.size()
                   ? -1
                   : left.bytes.size() > right.bytes.size() ? 1 : 0;
      }
      return varstr_cmp(left.bytes.data(), left.bytes.size(),
                        right.bytes.data(), right.bytes.size(), collation);
    }
    default:
      elog(ERROR, "unsupported vector top-k key type %u", type);
  }
}

struct Row {
  uint64 rowid;
  std::vector<Value> keys;
};

class NativeTopK final : public TopK {
 public:
  NativeTopK(const std::vector<TopKKeySpec> &keys, int ctid_column, int64 limit)
      : keys_(keys), ctid_column_(ctid_column), limit_(limit),
        compare_{keys_}, heap_(compare_) {}

  void Push(const ArrowArray &batch,
            const std::vector<uint8_t> *selection) override {
    if (limit_ == 0) return;
    const ArrowArray &rowids = *batch.children[ctid_column_];
    for (int64 row = 0; row < batch.length; row++) {
      if (selection != nullptr && !(*selection)[row]) continue;
      Row winner{static_cast<uint64>(static_cast<const int64 *>(
                     rowids.buffers[1])[row + rowids.offset]),
                 {}};
      winner.keys.reserve(keys_.size());
      for (size_t i = 0; i < keys_.size(); i++) {
        const auto &key = keys_[i];
        Value value = ReadExpressionValue(
            *batch.children[key.input_column], key.expression,
            key.expression.op == ExpressionOp::kDirect
                ? key.type
                : key.expression.source_type,
            row);
        winner.keys.push_back(std::move(value));
      }
      if (heap_.size() < static_cast<size_t>(limit_)) {
        heap_.push(std::move(winner));
      } else if (Before(winner, heap_.top())) {
        heap_.pop();
        heap_.push(std::move(winner));
      }
    }
  }

  std::vector<uint64> Finish() override {
    std::vector<Row> rows;
    rows.reserve(heap_.size());
    while (!heap_.empty()) {
      rows.push_back(std::move(const_cast<Row &>(heap_.top())));
      heap_.pop();
    }
    std::sort(rows.begin(), rows.end(), [this](const Row &left, const Row &right) {
      return Before(left, right);
    });
    std::vector<uint64> rowids;
    rowids.reserve(rows.size());
    for (const auto &row : rows) rowids.push_back(row.rowid);
    return rowids;
  }

 private:
  struct CompareRows {
    const std::vector<TopKKeySpec> &keys;
    bool operator()(const Row &left, const Row &right) const {
      return Before(left, right, keys);
    }
  };

  static bool Before(const Row &left, const Row &right,
                     const std::vector<TopKKeySpec> &keys) {
    for (size_t i = 0; i < keys.size(); i++) {
      const auto &l = left.keys[i];
      const auto &r = right.keys[i];
      if (l.isnull || r.isnull) {
        if (l.isnull != r.isnull)
          return l.isnull ? keys[i].nulls_first : !keys[i].nulls_first;
        continue;
      }
      int comparison = Compare(l, r, keys[i].type, keys[i].expression.collation);
      if (comparison != 0)
        return keys[i].descending ? comparison > 0 : comparison < 0;
    }
    return left.rowid < right.rowid;
  }

  bool Before(const Row &left, const Row &right) const {
    return Before(left, right, keys_);
  }

  std::vector<TopKKeySpec> keys_;
  int ctid_column_;
  int64 limit_;
  CompareRows compare_;
  std::priority_queue<Row, std::vector<Row>, CompareRows> heap_;
};

}  // namespace

std::unique_ptr<TopK> OpenTopK(const std::vector<TopKKeySpec> &keys,
                               int ctid_column, int64 limit) {
  return std::make_unique<NativeTopK>(keys, ctid_column, limit);
}

}  // namespace pax::vec
